// [sa] Sound mods: see sa_sfxmod.h.
#include "game/sa_sfxmod.h"
#include "game/sa_sfxmod_remap.h" // [sa] PC GENRL numbering -> the console's
#include "util/bytes.h" // le16 / le32
#include "util/u8path.h" // sa_util::u8 / pathOf
#include "util/str.h" // sa_util string helpers
#include "util/clock.h" // sa_clock: the one steady clock
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "game/sa_diag.h" // [sa] plugin health (docs/REPORTING.md)

#include "game/sa_mod_formats.h"
#include "game/sa_mods.h"
#include "ps2x/iop/iop_spu2.h"
#include "runtime/ps2_audio_out.h"
#include "runtime/ps2_control.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#define DR_WAV_NO_STDIO
#include "../../third_party/audio_decoders/dr_wav.h"
#define DR_MP3_NO_STDIO
#include "../../third_party/audio_decoders/dr_mp3.h"
#define STB_VORBIS_HEADER_ONLY
#include "../../third_party/audio_decoders/stb_vorbis.c"
#undef STB_VORBIS_HEADER_ONLY
#undef L
#undef C
#undef R

namespace sa::sfxmod
{
    namespace
    {
        namespace fs = std::filesystem;
        using gtasa::mods::ModDisc;
        using ps2x::iop::detail::HostPcm;
        using ps2x::iop::detail::HostSound;
        using ps2x::iop::detail::IopSpu2;

        // the console's sound paks (AUDIO/CONFIG/PAKFILES.DAT order); a mod names one by a folder of that name
        using sa::sfxremap::kPaks;
        constexpr uint32_t kBankHeader = 4804; // u16 count, pad, 400 x {u32 offset, u32 loop, u16 rate, u16 headroom}
        constexpr uint32_t kMaxSounds = 400;
        constexpr size_t kKeyBytes = 64;     // bytes hashed at a key-on
        constexpr size_t kCompareBytes = 2048; // bytes compared from the voice's start to tell sounds apart
        constexpr size_t kMaxMidCandidates = 8; // a key shared by more mid-sound windows than this is not indexed further
        constexpr uint64_t kMaxFileBytes = 0x7FFFFFFFull; // what the decoders take

        using sa_util::lower; // util/str.h
        using sa_util::u8, sa_util::pathOf; // util/u8path.h: a path as UTF-8 text and back
        using sa_clock::nowMs; // util/clock.h

        // ---- what a mod file replaces ---------------------------------------------------------------------------------
        struct Target
        {
            int pak = 1;      // index into kPaks (GENRL unless a folder names another pak)
            int bank = -1;    // 0-based disc bank within the pak
            int sound = -1;   // 0-based sound within the bank (the console's numbering; -1: the console has no such sound)
            int pcSound = -1; // 0-based PC sound the file names (sound_M - 1); differs from `sound` in the remapped banks below
        };

        bool remapOn() // SA_SFXMOD_REMAP=0: PC numbers used as they are
        {
            static const bool on = sa_env::defaultOn("SA_SFXMOD_REMAP");
            return on;
        }
        // the console sound a PC GENRL sound is (t.pcSound set): t.sound = console sound, -1 when the console lacks it
        void remapPc(Target &t)
        {
            t.sound = t.pcSound;
            if (!remapOn() || t.pak != 1)
                return;
            t.sound = sa::sfxremap::consoleSound(t.bank, t.pcSound);
        }
        std::vector<int> numbersIn(const std::string &s)
        {
            std::vector<int> out;
            for (size_t i = 0; i < s.size();)
            {
                if (!std::isdigit(static_cast<unsigned char>(s[i])))
                {
                    ++i;
                    continue;
                }
                size_t j = i;
                while (j < s.size() && std::isdigit(static_cast<unsigned char>(s[j])) && j - i < 6)
                    ++j;
                out.push_back(std::atoi(s.substr(i, j - i).c_str()));
                while (j < s.size() && std::isdigit(static_cast<unsigned char>(s[j])))
                    ++j;
                i = j;
            }
            return out;
        }
        // [sa] what an audio file outside a Bank_N folder is: "cleo" (CLEO_AUDIO), "radio" (audio/streams, User Tracks, a station's
        // name), "vehicle" (vehaudio / a car's folder), "ambient" (ambience, speech, mission audio), "" (unknown)
        std::string nonBankKind(const std::string &rel)
        {
            const fs::path p = pathOf(rel);
            std::vector<std::string> parts;
            for (const fs::path &part : p.parent_path())
                parts.push_back(lower(u8(part)));
            const std::string stem = lower(u8(p.stem()));
            auto has = [&](const char *w) {
                for (const std::string &s : parts)
                    if (s.find(w) != std::string::npos)
                        return true;
                return false;
            };
            if (has("cleo"))
                return "cleo";
            if (has("user track") || has("usertrack") || has("radio") || has("streams") || has("station"))
                return "radio";
            if (has("vehaudio") || has("vehicle") || has("engine") || has("siren") || has("horn"))
                return "vehicle";
            if (has("ambien") || has("speech") || has("mission") || has("cutscene") || has("voice") || has("adverts"))
                return "ambient";
            (void)stem;
            return "";
        }
        bool bankName(const std::string &stem) // SA_SFXMOD_ANYNAME=1: any name with two numbers, as before
        {
            static const bool any = sa_env::is1("SA_SFXMOD_ANYNAME");
            return any || sa::sfxremap::isBankFileName(stem);
        }
        // `GENRL/<any>/Bank_096/sound_001.wav`, `Bank_096/1.wav`, or a file `bank_096_sound_001.wav` / `genrl_096_001.wav`
        bool parseTarget(const std::string &rel, Target &t, std::string &why)
        {
            const fs::path p = pathOf(rel);
            int bank = -1;
            for (const fs::path &part : p.parent_path())
            {
                const std::string s = lower(u8(part));
                for (int i = 0; i < int(std::size(kPaks)); ++i)
                    if (s == kPaks[i])
                        t.pak = i;
                if (s.rfind("bank", 0) == 0)
                {
                    const auto n = numbersIn(s);
                    if (n.size() == 1)
                        bank = n[0];
                }
            }
            const std::string stem = lower(u8(p.stem()));
            const auto n = numbersIn(stem);
            int sound = -1;
            if (bank >= 0 && !n.empty())
                sound = n.back();
            else if (bank < 0 && n.size() >= 2 && bankName(stem))
            {
                bank = n[n.size() - 2];
                sound = n.back();
                for (int i = 0; i < int(std::size(kPaks)); ++i)
                    if (stem.rfind(kPaks[i], 0) == 0)
                        t.pak = i;
            }
            if (bank < 1 || sound < 1)
            {
                why = "sound file outside a Bank_N folder (PC layout GENRL/Bank_096/sound_001.wav) and not named bank_N_sound_M";
                return false;
            }
            t.bank = bank - 1; // PC Bank_N / sound_M are 1-based: disc bank N-1, sound M-1
            t.pcSound = sound - 1;
            remapPc(t); // [sa] the console's number of that sound (GENRL banks whose numbering differs from the PC's)
            return true;
        }
        std::string targetName(const Target &t)
        {
            char b[64];
            if (t.sound < 0 && t.pcSound >= 0)
                std::snprintf(b, sizeof(b), "%s bank %d (no console sound for PC sound %d)", kPaks[t.pak], t.bank, t.pcSound + 1);
            else
                std::snprintf(b, sizeof(b), "%s bank %d sound %d", kPaks[t.pak], t.bank, t.sound);
            return b;
        }
        std::string pcName(const Target &t)
        {
            char b[64];
            std::snprintf(b, sizeof(b), "Bank_%03d/sound_%03d", t.bank + 1, (t.pcSound >= 0 ? t.pcSound : t.sound) + 1);
            return b;
        }

        // ---- the disc's banks ----------------------------------------------------------------------------------------
        struct DiscSound
        {
            Target id;
            uint32_t rate = 0, loopByte = 0xFFFFFFFFu, size = 0;
            std::vector<uint8_t> data; // the sound's ADPCM
            double rms = 0.0;            // of the disc sound, decoded (level matching)
            bool loops() const { return loopByte != 0xFFFFFFFFu; }
        };
        struct DiscIndex
        {
            std::vector<std::string> pakNames;                     // PAKFILES.DAT order, lower case
            std::vector<std::vector<std::pair<uint32_t, uint32_t>>> banks; // per pak: {offset, size} in the pak file
            std::map<std::pair<int, int>, std::vector<std::shared_ptr<const DiscSound>>> loaded; // (pak, bank) -> sounds
            std::string error;
        };

        using sa_util::le32; // little endian at p (util/bytes.h; was a file-local rd32)
        using sa_util::le16; // little endian at p (util/bytes.h; was a file-local rd16)

        double adpcmRms(const uint8_t *d, size_t n) // SPU ADPCM, for the level comparison only
        {
            static const int fp[5] = {0, 60, 115, 98, 122}, fn[5] = {0, 0, -52, -55, -60};
            int32_t h1 = 0, h2 = 0;
            double sum = 0;
            size_t count = 0;
            for (size_t b = 0; b + 16 <= n; b += 16)
            {
                int shift = d[b] & 0xF;
                if (shift > 12)
                    shift = 9;
                const int f = std::min(4, (d[b] >> 4) & 7);
                for (int i = 0; i < 28; ++i)
                {
                    const int nib = (d[b + 2 + i / 2] >> ((i & 1) * 4)) & 0xF;
                    int32_t s = (int16_t(uint16_t(nib << 12)) >> shift) + ((h1 * fp[f] + h2 * fn[f] + 32) >> 6);
                    s = std::clamp(s, -32768, 32767);
                    h2 = h1;
                    h1 = s;
                    sum += double(s) * s;
                    ++count;
                }
                if ((d[b + 1] & 1) && !(d[b + 1] & 2))
                    break;
            }
            return count ? std::sqrt(sum / double(count)) : 0.0;
        }

        bool loadConfig(const ModDisc &disc, DiscIndex &ix)
        {
            std::vector<uint8_t> paks, lookup;
            if (!disc.discLooseFile("AUDIO/CONFIG/PAKFILES.DAT", paks) || !disc.discLooseFile("AUDIO/CONFIG/BANKLKUP.DAT", lookup))
            {
                ix.error = "AUDIO/CONFIG/PAKFILES.DAT or BANKLKUP.DAT not on the disc";
                return false;
            }
            for (size_t i = 0; i + 52 <= paks.size(); i += 52)
                ix.pakNames.push_back(lower(std::string(reinterpret_cast<const char *>(&paks[i]), strnlen(reinterpret_cast<const char *>(&paks[i]), 52))));
            ix.banks.resize(ix.pakNames.size());
            for (size_t i = 0; i + 12 <= lookup.size(); i += 12)
                if (lookup[i] < ix.banks.size())
                    ix.banks[lookup[i]].push_back({le32(&lookup[i + 4]), le32(&lookup[i + 8])});
            return !ix.pakNames.empty();
        }

        // the sounds of one bank (pak index in kPaks): header + each sound's first bytes
        std::vector<std::shared_ptr<const DiscSound>> loadBank(const ModDisc &disc, const DiscIndex &ix, int pak, int bank, std::string &log)
        {
            std::vector<std::shared_ptr<const DiscSound>> out;
            const auto it = std::find(ix.pakNames.begin(), ix.pakNames.end(), kPaks[pak]);
            if (it == ix.pakNames.end())
                return out;
            const size_t p = size_t(it - ix.pakNames.begin());
            if (bank < 0 || size_t(bank) >= ix.banks[p].size())
                return out;
            const auto [off, size] = ix.banks[p][size_t(bank)];
            std::string upper = kPaks[pak];
            for (char &c : upper)
                c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            const std::string file = "AUDIO/SFX/" + upper + "01.PAK";
            std::vector<uint8_t> head, data;
            if (!disc.discLooseRange(file, off, kBankHeader, head) || !disc.discLooseRange(file, uint64_t(off) + kBankHeader, size, data))
            {
                log += "[sa-sfxmod] " + file + " bank " + std::to_string(bank) + ": not readable\n";
                return out;
            }
            const uint32_t count = std::min<uint32_t>(le16(head.data()), kMaxSounds);
            for (uint32_t i = 0; i < count; ++i)
            {
                const uint8_t *e = &head[4 + 12 * i];
                auto s = std::make_shared<DiscSound>();
                s->id = {pak, bank, int(i)};
                const uint32_t start = le32(e), end = i + 1 < count ? le32(&head[4 + 12 * (i + 1)]) : size;
                s->loopByte = le32(e + 4);
                s->rate = le16(e + 8);
                if (start >= size || end <= start || end > size)
                    continue;
                s->size = end - start;
                s->data.assign(data.begin() + start, data.begin() + end);
                s->rms = adpcmRms(&data[start], s->size);
                out.push_back(std::move(s));
            }
            return out;
        }

        uint64_t fnv(const uint8_t *p, size_t n)
        {
            uint64_t h = 1469598103934665603ull;
            for (size_t i = 0; i < n; ++i)
                h = (h ^ p[i]) * 1099511628211ull;
            return h;
        }

        // ---- the mods' sounds ----------------------------------------------------------------------------------------
        struct Entry
        {
            Target id;
            std::string mod, rel, ext;
            fs::path path;
            int64_t stamp = 0;
            uint64_t fileBytes = 0;
            std::shared_ptr<const DiscSound> disc; // null: no such sound on the disc
            std::string whyNoDisc;                 // then: why (the console's bank is smaller than the PC's)
            std::shared_ptr<HostSound> hs;
            std::atomic<int> state{0}; // 0 not decoded, 1 queued, 2 decoded, 3 failed, 4 evicted (decoded again on use)
            std::atomic<int64_t> lastUse{0};
            std::atomic<uint64_t> hits{0};
            // worker-only
            std::string error, format;
            uint64_t pcmBytes = 0;
            double rms = 0.0;
            uint32_t rate = 0, frames = 0, loopStart = 0;
            bool loop = false;
            int64_t decodeMs = 0;
        };
        struct Candidate
        {
            std::shared_ptr<Entry> entry;          // null: a disc sound no mod replaces (identified for the log)
            std::shared_ptr<const DiscSound> disc;
            uint32_t offset = 0;                   // bytes of the sound before the voice's start (a 16-byte block boundary)
        };
        struct Table
        {
            uint64_t modsGen = 0;
            std::vector<std::shared_ptr<Entry>> entries;
            std::unordered_map<uint64_t, std::vector<Candidate>> byKey;
            size_t unmatched = 0;
            size_t keys = 0;
        };

        std::mutex g_mutex; // the table pointer, the request queue, the key-on log
        std::condition_variable g_cv;
        std::shared_ptr<const Table> g_table;
        std::deque<std::weak_ptr<Entry>> g_requests;
        bool g_forceRebuild = false, g_preloadAll = false;
        std::atomic<bool> g_enabled{true};
        std::atomic<bool> g_match{false}; // scale each replacement to the disc sound's level
        std::atomic<bool> g_log{false};
        std::atomic<bool> g_tail{true};
        std::atomic<float> g_capDb{3.0f}; // a replacement is never louder than the disc sound by more than this (dB RMS); < 0: no cap
        std::mutex g_infoMutex; // an entry's decode details (worker writes, the control command reads)
        float g_gain = 1.0f;
        int64_t g_budget = 96ll << 20;
        std::atomic<int64_t> g_pcmBytes{0};
        std::atomic<uint64_t> g_keyOns{0}, g_identified{0}, g_replaced{0}, g_evictions{0};
        std::shared_ptr<DiscIndex> g_index; // worker
        std::string g_indexState = "not built";

        struct KeyOnLog
        {
            int64_t ms;
            uint32_t ssa;
            Target id;
            char what; // 'R' replaced, 'P' replacement still decoding, 'D' a disc sound without a replacement, '?' unknown
            uint8_t head[16]; // the sound's first bytes past the 16-byte lead-in (unknown sounds: found with tools offline)
            uint32_t offset = 0; // bytes into the sound where the voice started
        };
        std::deque<KeyOnLog> g_keyLog;

        // ---- the key-on hook (the IOP thread) ------------------------------------------------------------------------
        bool matches(const uint16_t *ram, uint32_t halfwords, uint32_t ssa, const DiscSound &d, uint32_t offset)
        {
            const size_t n = std::min<size_t>(d.data.size() - offset, kCompareBytes);
            for (size_t i = 0; i + 1 < n; i += 2)
            {
                const uint16_t w = ram[(ssa + i / 2) & (halfwords - 1)];
                if (uint8_t(w) != d.data[offset + i] || uint8_t(w >> 8) != d.data[offset + i + 1])
                    return false;
            }
            return true;
        }
        // where a voice that starts `offset` bytes into the disc sound is in time (its first 16-byte block is a silent
        // lead-in the PC file does not have)
        double secondsAt(const DiscSound &d, uint32_t offset)
        {
            return offset <= 16 || !d.rate ? 0.0 : double(offset / 16 - 1) * 28.0 / double(d.rate);
        }
        // 64 bytes of ADPCM whose samples are all zero (many sounds have such stretches: no use as a key)
        bool silentWindow(const uint8_t *p)
        {
            for (size_t b = 0; b < kKeyBytes; b += 16)
                for (size_t i = 2; i < 16; ++i)
                    if (p[b + i])
                        return false;
            return true;
        }

        std::shared_ptr<HostSound> keyOnHook(const uint16_t *ram, uint32_t halfwords, uint32_t ssa, double &startSeconds)
        {
            g_keyOns.fetch_add(1, std::memory_order_relaxed);
            std::shared_ptr<const Table> t;
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                t = g_table;
            }
            if (!t || t->byKey.empty())
                return nullptr;
            uint8_t key[kKeyBytes];
            for (size_t i = 0; i < kKeyBytes / 2; ++i)
            {
                const uint16_t w = ram[(ssa + i) & (halfwords - 1)];
                key[2 * i] = uint8_t(w);
                key[2 * i + 1] = uint8_t(w >> 8);
            }
            KeyOnLog rec{nowMs(), ssa, {}, '?', {}};
            std::memcpy(rec.head, key + 16, sizeof(rec.head));
            std::shared_ptr<HostSound> result;
            std::shared_ptr<Entry> wanted;
            if (const auto it = t->byKey.find(fnv(key, kKeyBytes)); it != t->byKey.end())
                for (const Candidate &c : it->second)
                {
                    if (!matches(ram, halfwords, ssa, *c.disc, c.offset))
                        continue;
                    startSeconds = secondsAt(*c.disc, c.offset);
                    rec.offset = c.offset;
                    g_identified.fetch_add(1, std::memory_order_relaxed);
                    rec.id = c.disc->id;
                    rec.what = 'D';
                    if (c.entry && c.entry->hs)
                    {
                        Entry &e = *c.entry;
                        e.hits.fetch_add(1, std::memory_order_relaxed);
                        e.lastUse.store(rec.ms, std::memory_order_relaxed);
                        if (e.hs->pcm())
                        {
                            rec.what = 'R';
                            g_replaced.fetch_add(1, std::memory_order_relaxed);
                        }
                        else
                        {
                            rec.what = 'P';
                            int expected = 0;
                            if (e.state.compare_exchange_strong(expected, 1) || (expected = 4, e.state.compare_exchange_strong(expected, 1)))
                                wanted = c.entry;
                        }
                        result = e.hs;
                    }
                    break;
                }
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                g_keyLog.push_back(rec);
                if (g_keyLog.size() > 256)
                    g_keyLog.pop_front();
                if (wanted)
                    g_requests.push_back(wanted);
            }
            if (wanted)
                g_cv.notify_one();
            if (g_log.load(std::memory_order_relaxed) && rec.what != '?')
                std::fprintf(stderr, "[sa-sfxmod] key-on ssa %05x %s %s\n", ssa, targetName(rec.id).c_str(),
                             rec.what == 'R' ? "replaced" : rec.what == 'P' ? "replacement decoding" : "disc");
            return result;
        }

        // ---- decoding (worker) ---------------------------------------------------------------------------------------
        bool readFile(const fs::path &p, std::vector<uint8_t> &out)
        {
            std::error_code ec;
            const uint64_t n = fs::file_size(p, ec);
            if (ec || n == 0 || n > kMaxFileBytes)
                return false;
            out.resize(size_t(n));
            std::ifstream in(p, std::ios::binary);
            return bool(in.read(reinterpret_cast<char *>(out.data()), std::streamsize(n)));
        }
        // a RIFF wave's first `smpl` loop: [start, end] in frames
        bool smplLoop(const std::vector<uint8_t> &b, uint32_t &start, uint32_t &end)
        {
            if (b.size() < 12 || std::memcmp(b.data(), "RIFF", 4) || std::memcmp(&b[8], "WAVE", 4))
                return false;
            for (size_t i = 12; i + 8 <= b.size();)
            {
                const uint32_t n = le32(&b[i + 4]);
                if (!std::memcmp(&b[i], "smpl", 4) && n >= 36 + 24 && i + 8 + n <= b.size() && le32(&b[i + 8 + 28]) > 0)
                {
                    start = le32(&b[i + 8 + 36 + 8]);
                    end = le32(&b[i + 8 + 36 + 12]);
                    return end > start;
                }
                i += 8 + n + (n & 1);
            }
            return false;
        }

        bool decode(Entry &e, HostPcm &pcm)
        {
            std::vector<uint8_t> file;
            if (!readFile(e.path, file))
            {
                e.error = "unreadable, empty or over 64 MB";
                return false;
            }
            std::vector<int16_t> inter;
            unsigned channels = 0, rate = 0;
            if (e.ext == ".wav")
            {
                drwav_uint64 frames = 0;
                drwav_int16 *d = drwav_open_memory_and_read_pcm_frames_s16(file.data(), file.size(), &channels, &rate, &frames, nullptr);
                if (!d)
                {
                    e.error = "not a readable wave file";
                    return false;
                }
                inter.assign(d, d + frames * channels);
                drwav_free(d, nullptr);
                e.format = "wav";
            }
            else if (e.ext == ".mp3")
            {
                drmp3_config cfg{};
                drmp3_uint64 frames = 0;
                drmp3_int16 *d = drmp3_open_memory_and_read_pcm_frames_s16(file.data(), file.size(), &cfg, &frames, nullptr);
                if (!d)
                {
                    e.error = "not a readable mp3 file";
                    return false;
                }
                channels = cfg.channels;
                rate = cfg.sampleRate;
                inter.assign(d, d + frames * channels);
                drmp3_free(d, nullptr);
                e.format = "mp3";
            }
            else if (e.ext == ".ogg")
            {
                int ch = 0, r = 0;
                short *d = nullptr;
                const int frames = stb_vorbis_decode_memory(file.data(), int(file.size()), &ch, &r, &d);
                if (frames <= 0 || !d)
                {
                    e.error = "not a readable ogg vorbis file";
                    std::free(d);
                    return false;
                }
                channels = unsigned(ch);
                rate = unsigned(r);
                inter.assign(d, d + size_t(frames) * size_t(ch));
                std::free(d);
                e.format = "ogg";
            }
            if (channels == 0 || rate < 1000 || rate > 192000 || inter.empty())
            {
                e.error = "no samples";
                return false;
            }
            const size_t frames = inter.size() / channels;
            pcm.samples.resize(frames);
            double sum = 0;
            for (size_t i = 0; i < frames; ++i)
            {
                int32_t s = 0;
                for (unsigned c = 0; c < channels; ++c)
                    s += inter[i * channels + c];
                pcm.samples[i] = int16_t(s / int32_t(channels));
                sum += double(pcm.samples[i]) * pcm.samples[i];
            }
            pcm.rate = rate;
            e.rms = std::sqrt(sum / double(frames));
            e.format += (channels > 1 ? " stereo->mono " : " ") + std::to_string(rate) + " Hz";
            // loops: the disc sound decides whether it loops; the file's smpl loop, else the disc loop point by time
            const DiscSound &d = *e.disc;
            pcm.loop = d.loops();
            if (pcm.loop)
            {
                uint32_t ls = 0, le = 0;
                if (e.ext == ".wav" && smplLoop(file, ls, le) && ls < frames)
                {
                    pcm.loopStart = ls;
                    if (le + 1 < frames)
                        pcm.samples.resize(le + 1);
                }
                else if (d.loopByte > 16 && d.rate)
                {
                    // the disc's first 16-byte block is a silent lead-in the PC file does not have
                    const double discSample = double(d.loopByte / 16 - 1) * 28.0;
                    pcm.loopStart = uint32_t(std::min<double>(discSample * rate / d.rate, double(frames - 1)));
                }
            }
            e.rate = rate;
            e.frames = uint32_t(pcm.samples.size());
            e.loop = pcm.loop;
            e.loopStart = pcm.loopStart;
            return true;
        }

        float gainFor(const Entry &e)
        {
            float g = g_gain;
            if (g_match.load() && e.disc && e.rms > 1.0 && e.disc->rms > 1.0)
                g *= float(std::clamp(e.disc->rms / e.rms, 0.125, 8.0));
            // [sa] the level cap: PC packs are mastered much hotter than the console's sounds (+6..+8 dB RMS over the disc sound is
            // common); the game's own volumes sit on top of that. Only ever turns a replacement down, and only the part above
            // the cap, so a file that is quieter than the disc sound keeps its level.
            const float cap = g_capDb.load();
            if (cap >= 0.0f && e.disc && e.rms > 1.0 && e.disc->rms > 1.0)
            {
                const double limit = e.disc->rms * std::pow(10.0, double(cap) / 20.0);
                if (e.rms * double(g) > limit)
                    g = float(limit / e.rms);
            }
            return g;
        }

        void evict(const std::vector<std::shared_ptr<Entry>> &entries)
        {
            while (g_pcmBytes.load() > g_budget)
            {
                Entry *oldest = nullptr;
                for (const auto &e : entries)
                {
                    if (e->state.load() != 2 || !e->hs)
                        continue;
                    const auto p = e->hs->pcm();
                    if (!p || p.use_count() > 2) // a voice plays it (ours + the HostSound's = 2)
                        continue;
                    if (!oldest || e->lastUse.load() < oldest->lastUse.load())
                        oldest = e.get();
                }
                if (!oldest)
                    return;
                oldest->hs->setPcm(nullptr);
                oldest->state.store(4);
                g_pcmBytes -= int64_t(oldest->pcmBytes);
                oldest->pcmBytes = 0;
                g_evictions.fetch_add(1);
            }
        }

        void serve(const std::shared_ptr<Entry> &e, const std::vector<std::shared_ptr<Entry>> &all)
        {
            if (!e->disc || !e->hs || e->state.load() == 2 || e->state.load() == 3)
                return;
            const int64_t t0 = nowMs();
            auto pcm = std::make_shared<HostPcm>();
            Entry info; // the decode's details, published under g_infoMutex
            info.id = e->id;
            info.path = e->path;
            info.ext = e->ext;
            info.disc = e->disc;
            const bool ok = decode(info, *pcm);
            {
                std::lock_guard<std::mutex> lock(g_infoMutex);
                e->error = info.error;
                e->format = info.format;
                e->rms = info.rms;
                e->rate = info.rate;
                e->frames = info.frames;
                e->loopStart = info.loopStart;
                e->loop = info.loop;
                e->decodeMs = nowMs() - t0;
                e->pcmBytes = ok ? pcm->samples.size() * sizeof(int16_t) : 0;
            }
            if (!ok)
            {
                e->state.store(3);
                std::fprintf(stderr, "[sa-sfxmod] %s/%s: %s (the disc sound plays)\n", e->mod.c_str(), e->rel.c_str(), info.error.c_str());
                gtasa::diag::health::refusal("sfxmod", e->mod + "/" + e->rel + ": " + info.error);
                return;
            }
            e->hs->gain = gainFor(*e);
            e->hs->setPcm(std::move(pcm));
            e->state.store(2);
            g_pcmBytes += int64_t(e->pcmBytes);
            evict(all);
        }

        // ---- the table (worker) --------------------------------------------------------------------------------------
        std::map<std::string, std::shared_ptr<Entry>> g_entryOf; // identity -> entry, kept across rescans (decoded PCM survives)

        std::string identity(const Entry &e)
        {
            return targetName(e.id) + "|" + u8(e.path) + "|" + std::to_string(e.stamp) + "|" + std::to_string(e.fileBytes);
        }

        void rebuild(ModDisc &disc, uint64_t gen)
        {
            const int64_t t0 = nowMs();
            std::string log;
            auto table = std::make_shared<Table>();
            table->modsGen = gen;
            // the winners: a later mod replaces an earlier one's file for the same sound
            std::map<std::tuple<int, int, int>, std::shared_ptr<Entry>> byTarget;
            for (const ModDisc::ModReport &m : disc.reports())
            {
                if (!m.enabled)
                    continue;
                for (const ModDisc::FileReport &f : m.entries)
                {
                    if (f.status != ModDisc::FileStatus::Loaded || (f.ext != ".wav" && f.ext != ".ogg" && f.ext != ".mp3"))
                        continue;
                    Target t;
                    std::string why;
                    if (!parseTarget(f.rel, t, why))
                        continue;
                    auto e = std::make_shared<Entry>();
                    e->id = t;
                    e->mod = m.name;
                    e->rel = f.rel;
                    e->ext = f.ext;
                    e->path = m.dir / pathOf(f.rel);
                    std::error_code ec;
                    if (const auto w = fs::last_write_time(e->path, ec); !ec)
                        e->stamp = int64_t(w.time_since_epoch().count());
                    e->fileBytes = fs::file_size(e->path, ec);
                    byTarget[{t.pak, t.bank, t.sound >= 0 ? t.sound : 100000 + t.pcSound}] = e; // [sa] PC-only sounds stay apart
                }
            }
            if (!byTarget.empty() && !g_index)
            {
                g_index = std::make_shared<DiscIndex>();
                g_indexState = loadConfig(disc, *g_index) ? "ok" : "FAILED: " + g_index->error;
                if (!g_index->error.empty())
                    log += "[sa-sfxmod] " + g_index->error + "\n";
            }
            std::map<std::string, std::shared_ptr<Entry>> kept;
            std::set<std::pair<int, int>> banks;
            for (auto &[k, e] : byTarget)
                banks.insert({e->id.pak, e->id.bank});
            if (g_index && g_index->error.empty())
            {
                // GENRL is always indexed whole (641 sounds, ~2.5 MB): key-ons of sounds no mod replaces are named in the log
                const auto genrl = std::find(g_index->pakNames.begin(), g_index->pakNames.end(), "genrl");
                if (!byTarget.empty() && genrl != g_index->pakNames.end())
                    for (size_t b = 0; b < g_index->banks[size_t(genrl - g_index->pakNames.begin())].size(); ++b)
                        banks.insert({1, int(b)});
                for (const auto &[pak, bank] : banks)
                    if (!g_index->loaded.count({pak, bank}))
                        g_index->loaded[{pak, bank}] = loadBank(disc, *g_index, pak, bank, log);
            }
            for (auto &[k, e] : byTarget)
            {
                if (g_index)
                    if (const auto b = g_index->loaded.find({e->id.pak, e->id.bank}); b != g_index->loaded.end())
                        for (const auto &d : b->second)
                            if (d->id.sound == e->id.sound)
                                e->disc = d;
                if (!e->disc)
                {
                    ++table->unmatched;
                    // [sa] the PC's banks are bigger than the console's (GENRL Bank_137 has 89 sounds on the PC, 85 on the disc)
                    std::string why = "the disc has no " + targetName(e->id);
                    if (e->id.sound < 0) // [sa] a remapped bank: the PC sound has no counterpart on the console
                        why = "PC " + std::string(kPaks[e->id.pak]) + " " + pcName(e->id) +
                              " has no counterpart on the console (its bank lacks that sound; the PC's numbering differs here, "
                              "docs/MODS.md Sounds); not played, so it cannot land on another sound";
                    else if (g_index)
                    {
                        const auto pk = std::find(g_index->pakNames.begin(), g_index->pakNames.end(), kPaks[e->id.pak]);
                        if (pk == g_index->pakNames.end())
                            why += ": no such sound pack on the disc";
                        else if (size_t(e->id.bank) >= g_index->banks[size_t(pk - g_index->pakNames.begin())].size())
                            why += ": the console's pack has " + std::to_string(g_index->banks[size_t(pk - g_index->pakNames.begin())].size()) +
                                   " banks, the PC's has more";
                        else if (const auto b = g_index->loaded.find({e->id.pak, e->id.bank}); b != g_index->loaded.end())
                            why += ": the console's bank has " + std::to_string(b->second.size()) + " sounds, the PC's has more (the sound does not exist here)";
                    }
                    e->whyNoDisc = why;
                    log += "[sa-sfxmod] " + e->mod + "/" + e->rel + ": " + why + "\n";
                    static std::set<std::string> told; // once per file, not at every rescan
                    if (told.insert(e->mod + "/" + e->rel).second)
                        gtasa::diag::health::refusal("sfxmod", e->mod + "/" + e->rel + ": " + why);
                }
                // the same file as before keeps its HostSound and its decoded PCM
                if (const auto old = g_entryOf.find(identity(*e)); old != g_entryOf.end() && old->second->disc)
                    e = old->second;
                else if (e->disc)
                {
                    e->hs = std::make_shared<HostSound>();
                    e->hs->discRate = e->disc->rate ? e->disc->rate : 48000u;
                }
                kept[identity(*e)] = e;
                table->entries.push_back(e);
            }
            // the old table's decoded sounds that are gone: their memory leaves with the last voice that plays them
            for (const auto &[id, e] : g_entryOf)
                if (!kept.count(id) && e->state.load() == 2)
                    g_pcmBytes -= int64_t(e->pcmBytes);
            g_entryOf = std::move(kept);
            // the key-on index: every indexed disc sound keyed by its first 64 bytes from the start and past the silent
            // lead-in block (where voices start); a replaced sound also at every block inside it (the game starts some
            // sounds from the middle: tyre and skid loops at a random point)
            std::map<const DiscSound *, std::shared_ptr<Entry>> entryOfDisc;
            for (const auto &e : table->entries)
                if (e->disc)
                    entryOfDisc[e->disc.get()] = e;
            if (g_index)
                for (const auto &[bk, sounds] : g_index->loaded)
                    for (const auto &d : sounds)
                    {
                        const auto it = entryOfDisc.find(d.get());
                        const std::shared_ptr<Entry> entry = it != entryOfDisc.end() ? it->second : nullptr;
                        for (uint32_t off = 0; off + kKeyBytes <= d->data.size(); off += 16)
                        {
                            const bool mid = off > 16;
                            if (mid && (!entry || silentWindow(&d->data[off])))
                                continue;
                            auto &list = table->byKey[fnv(&d->data[off], kKeyBytes)];
                            if (mid && list.size() >= kMaxMidCandidates)
                                continue;
                            Candidate c;
                            c.disc = d;
                            c.offset = off;
                            c.entry = entry;
                            // sound starts before mid-sound windows, replaced sounds first: two disc sounds that start alike
                            // resolve to the replaced one
                            if (mid)
                                list.push_back(c);
                            else if (c.entry)
                                list.insert(list.begin(), c);
                            else
                                list.insert(std::find_if(list.begin(), list.end(), [](const Candidate &o) { return o.offset > 16; }), c);
                            ++table->keys;
                        }
                    }
            if (table->entries.empty())
                table->byKey.clear(); // nothing to replace: key-ons cost one lookup of an empty table
            for (const auto &e : table->entries)
                if (e->hs && e->state.load() == 2)
                    e->hs->gain = gainFor(*e);
            size_t sounds = 0;
            if (g_index)
                for (const auto &[bk, s] : g_index->loaded)
                    sounds += s.size();
            char b[256];
            std::snprintf(b, sizeof(b), "[sa-sfxmod] %zu replacement sounds (%zu match no disc sound), %zu disc sounds indexed in %zu banks, %zu keys, %lld ms\n",
                          table->entries.size(), table->unmatched, sounds, g_index ? g_index->loaded.size() : size_t(0), table->keys,
                          (long long)(nowMs() - t0));
            log += b;
            std::fputs(log.c_str(), stderr);
            std::lock_guard<std::mutex> lock(g_mutex);
            g_table = table;
            if (g_preloadAll)
                for (const auto &e : table->entries)
                {
                    int expected = 0;
                    if (e->disc && e->state.compare_exchange_strong(expected, 1))
                        g_requests.push_back(e);
                }
        }

        void workerMain()
        {
            uint64_t builtGen = 0;
            for (;;)
            {
                std::vector<std::shared_ptr<Entry>> todo;
                bool force = false;
                std::shared_ptr<const Table> table;
                {
                    std::unique_lock<std::mutex> lock(g_mutex);
                    g_cv.wait_for(lock, std::chrono::milliseconds(250), [] { return !g_requests.empty() || g_forceRebuild; });
                    while (!g_requests.empty())
                    {
                        if (auto e = g_requests.front().lock())
                            todo.push_back(std::move(e));
                        g_requests.pop_front();
                    }
                    force = g_forceRebuild;
                    g_forceRebuild = false;
                    table = g_table;
                }
                ModDisc *disc = gtasa::mods::current();
                if (!disc)
                    continue;
                const uint64_t gen = disc->generation();
                if (gen != builtGen || force)
                {
                    builtGen = gen;
                    rebuild(*disc, gen);
                    for (const auto &e : todo) // requests of the old table: decoded again when keyed on
                        if (e->state.load() == 1)
                            e->state.store(0);
                    continue;
                }
                if (!table)
                    continue;
                for (const auto &e : todo)
                {
                    serve(e, table->entries);
                    // the rest of its bank: an engine's other loops, a weapon's other shots
                    for (const auto &o : table->entries)
                    {
                        int expected = 0;
                        if (o != e && o->id.pak == e->id.pak && o->id.bank == e->id.bank && o->state.compare_exchange_strong(expected, 1))
                            serve(o, table->entries);
                    }
                }
            }
        }

        // ---- the control command -------------------------------------------------------------------------------------
        std::string entryLine(const Entry &e)
        {
            static const char *kState[] = {"not decoded (not played yet)", "decoding", "decoded", "FAILED", "dropped (budget), decoded again when played"};
            std::string s = targetName(e.id) + " (" + pcName(e.id) + ") <- " + e.mod + "/" + e.rel + " hits=" + std::to_string(e.hits.load());
            if (!e.disc)
                return s + " NO SUCH DISC SOUND";
            const int st = std::clamp(e.state.load(), 0, 4);
            s += std::string(" ") + kState[st];
            char b[200];
            std::snprintf(b, sizeof(b), " | disc %u Hz %u B%s", e.disc->rate, e.disc->size, e.disc->loops() ? " loop" : "");
            s += b;
            if (st == 2 || st == 4 || !e.format.empty())
            {
                std::snprintf(b, sizeof(b), " | file %s %u frames %.2f s%s loop@%u, level vs disc %+.1f dB, gain %.2f, %lld ms",
                              e.format.c_str(), e.frames, e.rate ? double(e.frames) / e.rate : 0.0, e.loop ? "" : " no",
                              e.loopStart, e.disc->rms > 1 && e.rms > 1 ? 20.0 * std::log10(e.rms / e.disc->rms) : 0.0,
                              e.hs ? e.hs->gain : 0.0f, (long long)e.decodeMs);
                s += b;
            }
            if (st == 3)
                s += ": " + e.error;
            if (e.hs)
                s += " voice-samples=" + std::to_string(e.hs->voiceSamples.load());
            return s;
        }

        void command(const std::string &args, ps2control::Reply reply)
        {
            if (args == "on" || args == "off")
            {
                g_enabled = args == "on";
                IopSpu2::setHostVoicesEnabled(g_enabled);
                return reply("ok sfxmod " + args);
            }
            if (args == "tail on" || args == "tail off")
            {
                g_tail = args == "tail on";
                IopSpu2::setHostTail(g_tail);
                return reply("ok sfxmod " + args);
            }
            if (args == "match on" || args == "match off")
            {
                g_match = args == "match on";
                std::lock_guard<std::mutex> lock(g_mutex);
                g_forceRebuild = true; // gains are set again
                g_cv.notify_one();
                return reply("ok sfxmod " + args);
            }
            if (args == "cap" || args.rfind("cap ", 0) == 0)
            {
                if (args.size() > 4)
                {
                    const std::string v = args.substr(4);
                    g_capDb = v == "off" ? -1.0f : std::max(0.0f, float(std::atof(v.c_str())));
                    std::lock_guard<std::mutex> lock(g_mutex);
                    g_forceRebuild = true; // gains are set again
                    g_cv.notify_one();
                }
                const float c = g_capDb.load();
                return reply(c < 0 ? "ok sfxmod cap off" : "ok sfxmod cap +" + std::to_string(c) + " dB over the disc sound (RMS)");
            }
            if (args == "unmapped")
            {
                std::shared_ptr<const Table> t;
                {
                    std::lock_guard<std::mutex> lock(g_mutex);
                    t = g_table;
                }
                if (!t)
                    return reply("ok no table yet");
                std::string out = "ok";
                size_t n = 0;
                for (const auto &e : t->entries)
                    if (!e->disc)
                    {
                        out += " ;; " + e->mod + "/" + e->rel + ": " + (e->whyNoDisc.empty() ? std::string("not indexed yet") : e->whyNoDisc);
                        ++n;
                    }
                return reply(n ? out : "ok every replacement maps to a disc sound");
            }
            if (args == "log on" || args == "log off")
            {
                g_log = args == "log on";
                return reply("ok sfxmod " + args);
            }
            if (args == "reload" || args == "preload")
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                g_forceRebuild = true;
                g_preloadAll = g_preloadAll || args == "preload";
                g_cv.notify_one();
                return reply("ok " + args + " requested (sfxmod shows the result)");
            }
            std::shared_ptr<const Table> table;
            std::vector<KeyOnLog> keyLog;
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                table = g_table;
                keyLog.assign(g_keyLog.begin(), g_keyLog.end());
            }
            if (args == "list" || args == "hits")
            {
                if (!table)
                    return reply("ok no table yet");
                std::string out = "ok";
                std::vector<std::shared_ptr<Entry>> list = table->entries;
                if (args == "hits")
                {
                    list.erase(std::remove_if(list.begin(), list.end(), [](const auto &e) { return e->hits.load() == 0; }), list.end());
                    std::sort(list.begin(), list.end(), [](const auto &a, const auto &b) { return a->hits.load() > b->hits.load(); });
                }
                std::lock_guard<std::mutex> lock(g_infoMutex);
                for (const auto &e : list)
                    out += " ;; " + entryLine(*e);
                return reply(out);
            }
            if (args == "keys" || args.rfind("keys ", 0) == 0)
            {
                size_t n = args.size() > 5 ? size_t(std::max(1, std::atoi(args.c_str() + 5))) : 32;
                std::string out = "ok";
                const int64_t now = nowMs();
                for (size_t i = keyLog.size() > n ? keyLog.size() - n : 0; i < keyLog.size(); ++i)
                {
                    const KeyOnLog &k = keyLog[i];
                    char b[200];
                    std::snprintf(b, sizeof(b), " ;; -%lld ms ssa %05x %s", (long long)(now - k.ms), k.ssa,
                                  k.what == '?' ? "unknown sound" : (targetName(k.id) + (k.what == 'R' ? " REPLACED" : k.what == 'P' ? " replacement decoding" : "")).c_str());
                    out += b;
                    if (k.what != '?' && k.offset > 16)
                        out += " from byte " + std::to_string(k.offset);
                    if (k.what == '?')
                    {
                        out += " head ";
                        for (uint8_t x : k.head)
                        {
                            std::snprintf(b, sizeof(b), "%02x", x);
                            out += b;
                        }
                    }
                }
                return reply(out);
            }
            if (!args.empty() && args != "status")
                return reply("err usage: sfxmod [status|list|hits|unmapped|keys [N]|on|off|tail on|off|match on|off|cap DB|off|log on|off|reload|preload]");
            const auto st = IopSpu2::hostVoiceStats();
            size_t decoded = 0, failed = 0;
            if (table)
                for (const auto &e : table->entries)
                {
                    decoded += e->state.load() == 2;
                    failed += e->state.load() == 3;
                }
            char b[760];
            std::snprintf(b, sizeof(b),
                          "ok sfxmod %s: %zu replacements (%zu decoded, %zu failed, %zu no disc sound), pcm %.1f / %lld MB, evictions %llu | "
                          "key-ons %llu, identified %llu, replaced %llu (spu2: asked %llu, played host %llu, pending %llu, late starts %llu, tails %llu, "
                          "voices now %u) | index %s, tail %s, match %s, cap %s, pc remap %s",
                          g_enabled ? "on" : "off", table ? table->entries.size() : size_t(0), decoded, failed, table ? table->unmatched : size_t(0),
                          double(g_pcmBytes.load()) / 1048576.0, (long long)(g_budget >> 20), (unsigned long long)g_evictions.load(),
                          (unsigned long long)g_keyOns.load(), (unsigned long long)g_identified.load(), (unsigned long long)g_replaced.load(),
                          (unsigned long long)st.keyOns, (unsigned long long)st.replaced, (unsigned long long)st.pending,
                          (unsigned long long)st.lateStarts, (unsigned long long)st.tails, st.activeNow, g_indexState.c_str(),
                          g_tail ? "on" : "off", g_match ? "on" : "off",
                          g_capDb.load() < 0 ? "off" : (std::string("+") + std::to_string(int(g_capDb.load() + 0.5f)) + " dB").c_str(), remapOn() ? "on" : "off");
            reply(b);
        }
    }

    void registerFormats()
    {
        if (sa_env::off("SA_SFXMOD"))
            return;
        namespace formats = gtasa::mods::formats;
        for (const char *ext : {".wav", ".ogg", ".mp3"})
        {
            const formats::Handler *old = formats::find(ext);
            if (!old)
                continue;
            formats::Handler h = *old;
            h.what = "sound";
            h.unsupported.clear();
            h.acceptLoose = [](const formats::HostFile &f, std::string &note) {
                Target t;
                if (parseTarget(f.rel, t, note))
                {
                    note = t.sound < 0 ? "sound: PC " + pcName(t) + " has no counterpart on the console, not played (sfxmod unmapped)" // [sa]
                                       : "sound: replaces " + targetName(t) + " (PC " + pcName(t) + "), mixed by the host (sfxmod list)";
                    return true;
                }
                // [sa] audio that is not a sound-bank sound: say what it is instead of "outside a Bank_N folder"
                const std::string kind = nonBankKind(f.rel);
                if (kind == "cleo")
                {
                    note = "CLEO audio: played when a CLEO script opens it (0AAC); not a sound-bank replacement";
                    return true;
                }
                if (kind == "radio")
                {
                    note = "radio / user track: not used. The console's radio is streamed ADPCM (AUDIO/STREAMS/<station>.PAK) read by the sound "
                           "IOP; replacing a station is not implemented (docs/MODS.md, Sounds > Radio)";
                    return false;
                }
                if (kind == "vehicle")
                {
                    note = "vehicle audio by car name: no such convention exists on the console; vehicle sounds are sound-bank sounds, "
                           "ship them as GENRL/Bank_N/sound_M (docs/MODS.md, Sounds > Vehicles)";
                    return false;
                }
                if (kind == "ambient")
                {
                    note = "ambience / speech / mission audio: streamed on the console (AUDIO/STREAMS), not a sound bank; not replaceable";
                    return false;
                }
                return false;
            };
            formats::registerHandler(h);
        }
    }

    void install()
    {
        gtasa::diag::health::add("sfxmod", "sound mods: .wav / .ogg / .mp3 in place of disc sounds (SA_SFXMOD=0: off)",
                                 !sa_env::off("SA_SFXMOD") && gtasa::mods::current(), [] { g_enabled = false; });
        if (sa_env::off("SA_SFXMOD") || !gtasa::mods::current())
            return;
        if (const int e = sa_env::intOr("SA_SFXMOD_BUDGET_MB", 0); e > 0)
            g_budget = int64_t(e) << 20;
        if (const double e = sa_env::doubleOr("SA_SFXMOD_GAIN", 0.0); e > 0)
            g_gain = float(e);
        if (sa_env::isNonEmpty("SA_SFXMOD_CAP_DB"))
            g_capDb = sa_env::equalsAny("SA_SFXMOD_CAP_DB", {"off"}).value_or(false) ? -1.0f : std::max(0.0f, float(sa_env::doubleOr("SA_SFXMOD_CAP_DB", 0.0)));
        g_match = sa_env::isSet("SA_SFXMOD_MATCH") && !sa_env::off("SA_SFXMOD_MATCH");
        g_log = sa_env::isSet("SA_SFXMOD_LOG") && !sa_env::off("SA_SFXMOD_LOG");
        g_preloadAll = sa_env::isSet("SA_SFXMOD_PRELOAD") && !sa_env::off("SA_SFXMOD_PRELOAD");
        g_tail = !sa_env::off("SA_SFXMOD_TAIL");
        IopSpu2::setHostTail(g_tail);
        IopSpu2::setHostVoiceHook(&keyOnHook);
        std::thread(workerMain).detach();
        // sfxmod [status|list|hits|unmapped|keys [N]|on|off|tail on|off|match on|off|cap DB|off|log on|off|reload|preload]
        ps2control::addCommand("sfxmod", [](const std::string &args, ps2control::Reply reply) { command(args, std::move(reply)); });
        // audio dump FILE | audio dump stop: the sound chip's output (replaced sounds included) as a wave file, to check levels
        // of a hidden run without listening
        ps2control::addCommand("audio", [](const std::string &args, ps2control::Reply reply) {
            if (args == "dump stop")
                return reply("ok audio dump stopped, " + std::to_string(ps2AudioDumpStop()) + " frames (48 kHz stereo)");
            if (args.rfind("dump ", 0) == 0 && args.size() > 5)
                return reply(ps2AudioDumpStart(args.c_str() + 5) ? "ok audio dump started: " + args.substr(5) : "err cannot create " + args.substr(5));
            reply("err usage: audio dump FILE.wav | audio dump stop (the SPU2's output, before host mixers and the player's volume)");
        });
    }
}
