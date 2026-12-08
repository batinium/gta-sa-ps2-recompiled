// [sa] CLEO audio streams: see sa_cleo_audio.h. Decoders: dr_mp3, dr_wav (public domain / MIT-0), stb_vorbis (public domain).
#include "game/sa_cleo_audio.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "runtime/ps2_audio_out.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

#include "../../third_party/audio_decoders/dr_mp3.h"
#include "../../third_party/audio_decoders/dr_wav.h"
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#pragma GCC diagnostic ignored "-Wsign-compare"
#endif
#define STB_VORBIS_HEADER_ONLY
#include "../../third_party/audio_decoders/stb_vorbis.c"
#undef STB_VORBIS_HEADER_ONLY
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
// stb_vorbis leaves short macro names behind
#undef L
#undef C
#undef R

namespace gtasa::cleo::audio
{
    namespace
    {
        constexpr uint32_t kOutRate = 48000;
        constexpr size_t kMaxStreams = 64;

        struct Stream
        {
            enum Kind { Mp3, Wav, Ogg } kind = Mp3;
            drmp3 mp3{};
            drwav wav{};
            stb_vorbis *ogg = nullptr;
            uint32_t rate = 44100, channels = 2;
            uint64_t frames = 0;
            const void *owner = nullptr;
            int state = -1; // -1 stopped, 1 playing, 2 paused
            bool loop = false, is3d = false;
            float volume = 1.0f;
            std::atomic<float> distGain{1.0f};
            int srcKind = 0;
            uint32_t entity = 0;
            float x = 0, y = 0, z = 0;
            // resampling: the two input frames around the read position
            double frac = 0;
            int16_t cur[2] = {}, nxt[2] = {};
            bool primed = false;
            std::vector<int16_t> buf;

            ~Stream()
            {
                if (kind == Mp3)
                    drmp3_uninit(&mp3);
                else if (kind == Wav)
                    drwav_uninit(&wav);
                else if (ogg)
                    stb_vorbis_close(ogg);
            }
            void rewind()
            {
                if (kind == Mp3)
                    drmp3_seek_to_pcm_frame(&mp3, 0);
                else if (kind == Wav)
                    drwav_seek_to_pcm_frame(&wav, 0);
                else
                    stb_vorbis_seek_start(ogg);
                primed = false;
                frac = 0;
            }
            // one input frame as stereo; false at the end
            bool next(int16_t out[2])
            {
                int16_t tmp[8] = {};
                const uint32_t ch = std::min<uint32_t>(channels, 8);
                uint64_t got = 0;
                if (kind == Mp3)
                    got = drmp3_read_pcm_frames_s16(&mp3, 1, tmp);
                else if (kind == Wav)
                    got = drwav_read_pcm_frames_s16(&wav, 1, tmp);
                else
                    got = static_cast<uint64_t>(stb_vorbis_get_samples_short_interleaved(ogg, static_cast<int>(ch), tmp, static_cast<int>(ch)));
                if (!got)
                    return false;
                out[0] = tmp[0];
                out[1] = ch > 1 ? tmp[1] : tmp[0];
                return true;
            }
            bool pull(int16_t out[2])
            {
                if (!primed)
                {
                    if (!next(cur))
                        return false;
                    if (!next(nxt))
                        std::copy(cur, cur + 2, nxt);
                    primed = true;
                }
                for (int c = 0; c < 2; ++c)
                    out[c] = static_cast<int16_t>(cur[c] + (nxt[c] - cur[c]) * frac);
                frac += static_cast<double>(rate) / kOutRate;
                while (frac >= 1.0)
                {
                    frac -= 1.0;
                    std::copy(nxt, nxt + 2, cur);
                    if (!next(nxt))
                    {
                        if (!loop)
                            return false;
                        rewind();
                        primed = true;
                        if (!next(nxt))
                            return false;
                    }
                }
                return true;
            }
        };

        std::mutex g_mutex;
        std::map<int, std::shared_ptr<Stream>> g_streams;
        int g_next = 1;
        bool g_mixerSet = false;
        const bool g_silent = sa_env::off("SA_CLEO_AUDIO");

        void mix(int16_t *out, uint32_t frames)
        {
            std::unique_lock<std::mutex> lock(g_mutex, std::try_to_lock);
            if (!lock.owns_lock() || g_silent) // the game thread is changing the list: skip this block rather than wait
                return;
            for (auto &[h, sp] : g_streams)
            {
                Stream &s = *sp;
                if (s.state != 1)
                    continue;
                const float g = s.volume * (s.is3d ? s.distGain.load(std::memory_order_relaxed) : 1.0f);
                for (uint32_t i = 0; i < frames; ++i)
                {
                    int16_t v[2];
                    if (!s.pull(v))
                    {
                        s.state = -1;
                        s.rewind();
                        break;
                    }
                    if (g <= 0.0f)
                        continue;
                    for (int c = 0; c < 2; ++c)
                    {
                        const int x = out[i * 2 + c] + static_cast<int>(v[c] * g);
                        out[i * 2 + c] = static_cast<int16_t>(std::clamp(x, -32768, 32767));
                    }
                }
            }
        }

        std::shared_ptr<Stream> get(int h)
        {
            auto it = g_streams.find(h);
            return it == g_streams.end() ? nullptr : it->second;
        }
    } // namespace

    int load(const std::filesystem::path &file, bool is3d, const void *owner, std::string &err)
    {
        auto s = std::make_shared<Stream>();
        std::string ext = file.extension().string();
        for (char &c : ext)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        const std::string path = file.string();
        if (ext == ".mp3")
        {
            if (!drmp3_init_file(&s->mp3, path.c_str(), nullptr))
                return err = "not a readable mp3", 0;
            s->kind = Stream::Mp3;
            s->rate = s->mp3.sampleRate;
            s->channels = s->mp3.channels;
            s->frames = drmp3_get_pcm_frame_count(&s->mp3);
            drmp3_seek_to_pcm_frame(&s->mp3, 0);
        }
        else if (ext == ".wav")
        {
            if (!drwav_init_file(&s->wav, path.c_str(), nullptr))
                return err = "not a readable wav", 0;
            s->kind = Stream::Wav;
            s->rate = s->wav.sampleRate;
            s->channels = s->wav.channels;
            s->frames = s->wav.totalPCMFrameCount;
        }
        else if (ext == ".ogg")
        {
            int e = 0;
            s->ogg = stb_vorbis_open_filename(path.c_str(), &e, nullptr);
            if (!s->ogg)
                return err = "not a readable ogg", 0;
            s->kind = Stream::Ogg;
            const stb_vorbis_info info = stb_vorbis_get_info(s->ogg);
            s->rate = info.sample_rate;
            s->channels = static_cast<uint32_t>(info.channels);
            s->frames = stb_vorbis_stream_length_in_samples(s->ogg);
        }
        else
            return err = "only .mp3, .wav and .ogg files play", 0;
        if (!s->rate || !s->channels)
            return err = "no sound in the file", 0;
        s->owner = owner;
        s->is3d = is3d;
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_streams.size() >= kMaxStreams)
            return err = "too many audio streams (64)", 0;
        if (!g_mixerSet)
        {
            ps2AudioSetExtraMixer(&mix);
            g_mixerSet = true;
        }
        const int h = g_next++;
        g_streams[h] = s;
        return h;
    }

    void setState(int h, int st)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (auto s = get(h))
        {
            if (st == 0)
            {
                s->state = -1;
                s->rewind();
            }
            else if (st == 1)
            {
                if (s->state == -1)
                    s->rewind();
                s->state = 1;
            }
            else if (st == 2 && s->state == 1)
                s->state = 2;
            else if (st == 3 && s->state == 2)
                s->state = 1;
        }
    }
    int state(int h)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        auto s = get(h);
        return s ? s->state : -1;
    }
    void remove(int h)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_streams.erase(h);
    }
    void removeOwner(const void *owner)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        for (auto it = g_streams.begin(); it != g_streams.end();)
            it = it->second->owner == owner ? g_streams.erase(it) : std::next(it);
    }
    void removeAll()
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_streams.clear();
    }
    float lengthSeconds(int h)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        auto s = get(h);
        return s && s->rate ? static_cast<float>(s->frames) / static_cast<float>(s->rate) : 0.0f;
    }
    void setVolume(int h, float v)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (auto s = get(h))
            s->volume = std::clamp(v, 0.0f, 2.0f);
    }
    float volume(int h)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        auto s = get(h);
        return s ? s->volume : 0.0f;
    }
    void setLooped(int h, bool loop)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (auto s = get(h))
            s->loop = loop;
    }
    bool valid(int h)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        return get(h) != nullptr;
    }
    bool is3d(int h)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        auto s = get(h);
        return s && s->is3d;
    }
    void setSource(int h, int kind, uint32_t handle, float x, float y, float z)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (auto s = get(h))
        {
            s->srcKind = kind;
            s->entity = handle;
            s->x = x;
            s->y = y;
            s->z = z;
        }
    }
    void forEach3d(void (*fn)(const Source &, void *), void *ctx)
    {
        std::vector<Source> list;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            for (auto &[h, s] : g_streams)
                if (s->is3d && s->state == 1)
                    list.push_back({h, s->srcKind, s->entity, s->x, s->y, s->z});
        }
        for (const Source &src : list)
            fn(src, ctx);
    }
    void setDistanceGain(int h, float g)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (auto s = get(h))
            s->distGain.store(g, std::memory_order_relaxed);
    }
    size_t count()
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        return g_streams.size();
    }
}
