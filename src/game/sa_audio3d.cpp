// [sa] 3D sound report: see sa_audio3d.h and docs/AUDIO.md "3D sound".
//
// How the game places a sound (SLUS_209.46 v1.03, read from the code):
// - CAESoundManager (0x881C70) keeps 200 CAESound (0x74 bytes each) from +0x2204. Its Service (0x56A5E0, once per game
//   frame from CAudioEngine) gives every used sound
//       final = volume + DistanceAttenuation(distance / soundDistance) + DirectionalMike(direction) - headroom
//   with distance = |position - listener| (frontend sounds: final = volume, no position). DistanceAttenuation (0x5574A0)
//   is a 1280-entry dB table (0x62B300) indexed by floor(10 * distance / soundDistance), -103 dB from 128 on;
//   DirectionalMike (0x557510) is 0 dB in front, down to -6 dB behind.
// - The listener (CAEAudioEnvironment::GetPositionRelativeToCamera 0x556FA0) is the camera: TheCamera's matrix position
//   (TheCamera.m_matrix 0x6FE544, else its placement 0x6FE534), moved along the camera's forward axis
//   (m_mCameraMatrix 0x6FEEB0) by clamp(|player - camera| - 0.5, 0, 0.5) in the third-person views, and 2 m back in
//   sniper / rocket launcher / first person (modes 7, 8, 16). The relative position also gives the pan (the audio
//   hardware's angle, 0x558C40 / 0x558F20), so a sound is panned and attenuated from the camera, not from the player.
// Nothing here changes the game: the Service wrapper reads the sound list right after the game filled it in.
#include "game/sa_audio3d.h"
#include "game/sa_addr.h" // its guest addresses
#include "game/sa_hook.h" // [sa] sa_hook::tryReplace / replace
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ps2_control.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace gtasa::audio3d
{
    namespace
    {
        // kFnService (CAESoundManager::Service), kSoundManager (AESoundManager), kHardware (AEAudioHardware), kAttenTable
        // (float[1280], dB), kFnInitialise (CAESound::Initialise): src/game/sa_addr.h
        using namespace ::gtasa::addr::byfile::audio3d;
        constexpr uint32_t kSounds = kSoundManager + 0x2204u;
        constexpr uint32_t kSoundSize = 0x74u;
        constexpr int kNumSounds = 200;
        // TheCamera's matrix pointer / placement (the names sa_lodlights gave them), its active CCam index, CCam[i].Mode (int16)
        using ::gtasa::addr::worldrender::lodlights::kCamMatrixPtr;
        using ::gtasa::addr::worldrender::lodlights::kCamPos;
        using ::gtasa::addr::kCamActiveIndex;
        using ::gtasa::addr::kCamModes;
        using ::gtasa::addr::kCamStride;
        using ::gtasa::addr::kCameraMatrix; // m_mCameraMatrix: right, forward, up, pos
        using ::gtasa::addr::kPlayersPed;   // CWorld::Players[0].m_pPed
        using ::gtasa::addr::kFrameCounter;
        using ::gtasa::addr::kTimerMs;

        // CAESound fields
        constexpr uint32_t kSlot = 0x00, kSfx = 0x02, kAudioEnt = 0x04, kPhysEnt = 0x08, kEvent = 0x0C, kVolume = 0x14,
                           kSoundDist = 0x18, kPos = 0x24, kLastFrame = 0x3C, kFlags = 0x56, kUsed = 0x58, kFinal = 0x60,
                           kHeadroom = 0x6C;

        PS2Runtime::RecompiledFunction g_orig = nullptr;
        PS2Runtime *g_runtime = nullptr;
        uint8_t *g_ram = nullptr;
        std::mutex g_installMutex;
        std::atomic<bool> g_hooked{false};
        std::atomic<bool> g_trace{false};
        std::atomic<int> g_every{30};       // trace: one dump every N Service calls
        std::atomic<float> g_minDist{0.0f}; // trace: only sounds at least this far from the listener
        std::atomic<uint64_t> g_calls{0};
        std::atomic<uint64_t> g_badSeen{0}, g_hwBad{0};

        struct Pending
        {
            ps2control::Reply reply;
            std::atomic<bool> done{false};
            int max = 24;
        };
        std::mutex g_pendingMutex;
        std::vector<std::shared_ptr<Pending>> g_pending;

        struct V3
        {
            float x = 0, y = 0, z = 0;
        };
        V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
        V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
        V3 operator*(V3 a, float k) { return {a.x * k, a.y * k, a.z * k}; }
        float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
        float len(V3 a) { return std::sqrt(dot(a, a)); }

        bool ok(uint32_t a, uint32_t n) { return a >= ::gtasa::addr::kGuestRamLow && a < PS2_RAM_SIZE && n <= PS2_RAM_SIZE - a; }
        uint32_t u32(uint32_t a)
        {
            uint32_t v = 0;
            if (g_ram && ok(a & 0x1FFFFFFFu, 4))
                std::memcpy(&v, g_ram + (a & 0x1FFFFFFFu), 4);
            return v;
        }
        uint16_t u16(uint32_t a)
        {
            uint16_t v = 0;
            if (g_ram && ok(a & 0x1FFFFFFFu, 2))
                std::memcpy(&v, g_ram + (a & 0x1FFFFFFFu), 2);
            return v;
        }
        float f32(uint32_t a)
        {
            const uint32_t v = u32(a);
            float f;
            std::memcpy(&f, &v, 4);
            return f;
        }
        V3 v3(uint32_t a) { return {f32(a), f32(a + 4), f32(a + 8)}; }
        // CPlaceable position: its matrix (+0x14) position, else the placement (+0x04)
        bool placeablePos(uint32_t ent, V3 &out)
        {
            ent &= 0x1FFFFFFFu;
            if (!ok(ent, 0x40))
                return false;
            const uint32_t m = u32(ent + 0x14) & 0x1FFFFFFFu;
            out = (m && ok(m, 0x40)) ? v3(m + 0x30) : v3(ent + 0x04);
            return std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z);
        }

        float attenuation(float ratio)
        {
            if (!(ratio < 128.0f))
                return -103.0f; // the game's value beyond the table
            const int i = static_cast<int>(std::floor(10.0f * ratio));
            return f32(kAttenTable + 4u * static_cast<uint32_t>(std::clamp(i, 0, 1279)));
        }
        float mike(V3 rel)
        {
            const float l = len(rel);
            const float y = l > 0.0f ? rel.y / l : 1.0f;
            if (y >= 0.707f)
                return 0.0f;
            if (y <= -0.707f)
                return -6.0f;
            return (0.707f - y) / (0.707f + 0.707f) * -6.0f;
        }

        void add(std::string &s, const char *f, ...)
        {
            char buf[512];
            va_list ap;
            va_start(ap, f);
            std::vsnprintf(buf, sizeof(buf), f, ap);
            va_end(ap);
            s += buf;
        }

        struct Row
        {
            int idx;
            float final;
            std::string text;
        };

        // The listener and every used sound, loudest first, one per `sep` (the control channel answers one line). maxRows < 0: all; minDist: only sounds this far or farther.
        std::string snapshot(int maxRows, float minDist, const char *sep = " | ")
        {
            std::string s;
            if (!g_ram)
                return "error no game";
            const uint32_t frame = u32(kFrameCounter), ms = u32(kTimerMs);
            const uint8_t active = g_ram[kCamActiveIndex];
            const int16_t mode = active <= 2 ? static_cast<int16_t>(u16(kCamModes + kCamStride * active)) : -1;
            const uint32_t cm = u32(kCamMatrixPtr) & 0x1FFFFFFFu;
            const V3 cam = (cm && ok(cm, 0x40)) ? v3(cm + 0x30) : v3(kCamPos);
            const V3 right = v3(kCameraMatrix), fwd = v3(kCameraMatrix + 0x10), up = v3(kCameraMatrix + 0x20);
            V3 player{};
            const uint32_t ped = u32(kPlayersPed);
            const bool havePlayer = ped && placeablePos(ped, player);
            const float camPlayer = havePlayer ? len(player - cam) : 0.0f;
            V3 listener;
            if (mode == 7 || mode == 8 || mode == 16)
                listener = cam - fwd * 2.0f;
            else
                listener = cam + fwd * std::clamp(camPlayer - 0.5f, 0.0f, 0.5f);
            add(s, "ok frame=%u ms=%u cam_mode=%d cam=(%.1f %.1f %.1f) fwd=(%.2f %.2f %.2f) player=(%.1f %.1f %.1f) cam_player=%.1f "
                   "listener=(%.1f %.1f %.1f)",
                frame, ms, mode, cam.x, cam.y, cam.z, fwd.x, fwd.y, fwd.z, player.x, player.y, player.z, camPlayer, listener.x,
                listener.y, listener.z);
            std::vector<Row> rows;
            int used = 0, far = 0, loudFar = 0, stale = 0, moved = 0;
            for (int i = 0; i < kNumSounds; ++i)
            {
                const uint32_t a = kSounds + kSoundSize * static_cast<uint32_t>(i);
                if (u16(a + kUsed) == 0)
                    continue;
                ++used;
                const uint16_t flags = u16(a + kFlags);
                const bool frontEnd = (flags & 1u) != 0;
                const V3 pos = v3(a + kPos);
                const float vol = f32(a + kVolume), sd = f32(a + kSoundDist), fin = f32(a + kFinal), hr = f32(a + kHeadroom);
                const V3 d = pos - listener;
                const V3 rel{-dot(d, right), dot(d, fwd), dot(d, up)};
                const float dist = frontEnd ? len(pos) : len(d);
                const float ratio = sd > 0.0f ? dist / sd : 0.0f;
                const float att = frontEnd ? 0.0f : attenuation(ratio);
                const float mk = frontEnd ? 0.0f : mike(rel);
                const float expect = vol + att + mk - hr;
                const float distPlayer = havePlayer && !frontEnd ? len(pos - player) : 0.0f;
                if (!frontEnd && dist >= 40.0f)
                    ++far;
                // a far sound (>= 40 m) the game still plays at most 6 dB under its own volume
                const bool flagLoudFar = !frontEnd && dist >= 40.0f && fin > vol - hr - 6.0f;
                loudFar += flagLoudFar;
                // the sound's entity is somewhere else than the sound (> 5 m): a position not followed
                V3 entPos{};
                const uint32_t phys = u32(a + kPhysEnt);
                const bool haveEnt = phys && placeablePos(phys, entPos);
                const float entOff = haveEnt && !frontEnd ? len(entPos - pos) : 0.0f;
                moved += entOff > 5.0f;
                const uint32_t last = u32(a + kLastFrame);
                const int age = last ? static_cast<int>(frame - last) : -1;
                stale += !frontEnd && age > 30;
                if (!frontEnd && dist < minDist)
                    continue;
                Row r;
                r.idx = i;
                r.final = fin;
                const uint32_t ae = u32(a + kAudioEnt) & 0x1FFFFFFFu;
                add(r.text,
                    "%s#%d bank=%d sfx=%d ev=%d ent=%08x vt=%08x phys=%08x%s pos=(%.1f %.1f %.1f) dist=%.1f sd=%.2f r=%.1f vol=%.1f "
                    "att=%.1f mike=%.1f hr=%.1f final=%.1f (check %.1f) d_player=%.1f age=%d",
                    sep, i, static_cast<int16_t>(u16(a + kSlot)), static_cast<int16_t>(u16(a + kSfx)), static_cast<int32_t>(u32(a + kEvent)), ae,
                    ae && ok(ae, 4) ? u32(ae) : 0u, phys, frontEnd ? " FE" : "", pos.x, pos.y, pos.z, dist, sd, ratio, vol, att, mk, hr, fin,
                    expect, distPlayer, age);
                if (haveEnt && !frontEnd)
                    add(r.text, " ent_off=%.1f", entOff);
                if (flagLoudFar)
                    r.text += " LOUD-FAR";
                if (entOff > 5.0f)
                    r.text += " NOT-AT-ENTITY";
                if (!frontEnd && std::fabs(expect - fin) > 1.0f && fin > -100.0f)
                    r.text += " MISMATCH";
                rows.push_back(std::move(r));
            }
            // the audio hardware's 48 channels (CAEAudioHardware 0x876990): dB volume as set (+0x932C), the level the mix
            // is pulled down by (the loudest channel, +0x94C8 / +0x94C4), volume after it (+0x93EC)
            int hwBad = 0;
            float hwMax = 0.0f;
            for (uint32_t c = 0; c < 48; ++c)
            {
                const float db = f32(kHardware + 0x932Cu + 4u * c), lin = f32(kHardware + 0x93ECu + 4u * c);
                hwBad += !std::isfinite(db) || !std::isfinite(lin);
                if (std::isfinite(lin))
                    hwMax = std::max(hwMax, lin);
            }
            // hw_top: the dB the mix is pulled down by (>= 0 when every volume is a number); hw_max: the largest channel
            // volume after it (the SPU2 scale, capped at 16383)
            add(s, " hw_top=%.1f/%.1f hw_nonfinite=%d hw_max=%.0f", f32(kHardware + 0x94C8u), f32(kHardware + 0x94C4u), hwBad, hwMax);
            add(s, " used=%d far40=%d loud_far=%d not_at_entity=%d stale=%d", used, far, loudFar, moved, stale);
            std::sort(rows.begin(), rows.end(), [](const Row &x, const Row &y) { return x.final > y.final; });
            const size_t n = maxRows < 0 ? rows.size() : std::min(rows.size(), static_cast<size_t>(maxRows));
            for (size_t i = 0; i < n; ++i)
                s += rows[i].text;
            return s;
        }

        PS2_GUEST_CC void serviceHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            g_orig(rdram, ctx, runtime);
            const uint64_t n = g_calls.fetch_add(1) + 1;
            if (g_trace.load(std::memory_order_relaxed))
                for (int i = 0; i < kNumSounds; ++i)
                {
                    const uint32_t a = kSounds + kSoundSize * static_cast<uint32_t>(i);
                    if (u16(a + kUsed) && (!std::isfinite(f32(a + kVolume)) || !std::isfinite(f32(a + kFinal))))
                    {
                        const uint64_t k = g_badSeen.fetch_add(1);
                        if (k < 64 || (k & 255u) == 0)
                            std::fprintf(stderr, "[audio3d] not-a-number volume: sound #%d bank %d sfx %d event %d entity %08x volume bits %08x final bits %08x (#%llu)\n  %s\n", i,
                                         static_cast<int16_t>(u16(a + kSlot)), static_cast<int16_t>(u16(a + kSfx)), static_cast<int32_t>(u32(a + kEvent)),
                                         u32(a + kAudioEnt), u32(a + kVolume), u32(a + kFinal), static_cast<unsigned long long>(k + 1),
                                         snapshot(8, 0.0f, "\n  ").c_str());
                    }
                }
            if (g_trace.load(std::memory_order_relaxed))
            {
                // the audio hardware after the last frame's mix: a channel volume or the mix level that is not an IEEE
                // number (PS2 +-max bit patterns 7fffffff / ffffffff)
                std::string bad;
                for (uint32_t c = 0; c < 48; ++c)
                {
                    const uint32_t db = u32(kHardware + 0x932Cu + 4u * c), lin = u32(kHardware + 0x93ECu + 4u * c);
                    float fdb, flin;
                    std::memcpy(&fdb, &db, 4);
                    std::memcpy(&flin, &lin, 4);
                    if (!std::isfinite(fdb) || !std::isfinite(flin))
                        add(bad, " ch%u db=%08x lin=%08x", c, db, lin);
                }
                const uint32_t top0 = u32(kHardware + 0x94C8u), top1 = u32(kHardware + 0x94C4u);
                float t0, t1;
                std::memcpy(&t0, &top0, 4);
                std::memcpy(&t1, &top1, 4);
                if (!bad.empty() || !std::isfinite(t0) || !std::isfinite(t1))
                {
                    const uint64_t k = g_hwBad.fetch_add(1);
                    if (k < 64 || (k & 255u) == 0)
                    {
                        std::string full;
                        for (uint32_t c = 0; c < 48; ++c)
                        {
                            const float lin = f32(kHardware + 0x93ECu + 4u * c);
                            if (std::isfinite(lin) && lin >= 0.5f)
                                add(full, " ch%u=%.2f", c, lin);
                        }
                        std::fprintf(stderr, "[audio3d] hardware mix: top %08x/%08x%s; volumes:%s (#%llu)\n", top0, top1, bad.c_str(),
                                     full.c_str(), static_cast<unsigned long long>(k + 1));
                    }
                }
            }
            if (g_trace.load(std::memory_order_relaxed) && n % static_cast<uint64_t>(std::max(1, g_every.load())) == 0)
                std::fprintf(stderr, "[audio3d] %s\n", snapshot(-1, g_minDist.load(), "\n  ").c_str());
            std::vector<std::shared_ptr<Pending>> take;
            {
                std::lock_guard<std::mutex> lock(g_pendingMutex);
                take.swap(g_pending);
            }
            for (auto &p : take)
                if (!p->done.exchange(true))
                    p->reply(snapshot(p->max, 0.0f));
        }

        // CAESound::Initialise (0x569F60): a0 sound, a1 bank slot, a2 sfx, a3 audio entity, t0 &position, f12 volume,
        // f13 sound distance. Trace only: reports sounds created with a volume that is not a finite number.
        PS2Runtime::RecompiledFunction g_origInit = nullptr;
        std::atomic<uint64_t> g_badInit{0};
        PS2_GUEST_CC void initHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const float vol = ctx->f[12], sd = ctx->f[13];
            if (!std::isfinite(vol) || !std::isfinite(sd))
            {
                const uint64_t n = g_badInit.fetch_add(1);
                if (n < 64 || (n & 255u) == 0)
                    std::fprintf(stderr, "[audio3d] sound created with volume %g distance %g (bits %08x): bank %d sfx %d entity %08x caller %08x (#%llu)\n",
                                 vol, sd, std::bit_cast<uint32_t>(vol), static_cast<int16_t>(getRegU32(ctx, 5)),
                                 static_cast<int16_t>(getRegU32(ctx, 6)), getRegU32(ctx, 7), getRegU32(ctx, 31),
                                 static_cast<unsigned long long>(n + 1));
            }
            g_origInit(rdram, ctx, runtime);
        }

        bool ensureHook()
        {
            std::lock_guard<std::mutex> lock(g_installMutex);
            if (g_hooked.load())
                return true;
            if (!g_runtime)
                return false;
            if (!sa_hook::tryReplace(*g_runtime, kFnService, &serviceHook, g_orig))
            {
                std::fprintf(stderr, "[audio3d] cannot wrap the sound manager (0x%x)\n", kFnService);
                return false;
            }
            g_hooked.store(true);
            if (g_trace.load())
            {
                g_origInit = g_runtime->lookupFunction(kFnInitialise);
                if (g_origInit)
                    g_runtime->replaceFunction(kFnInitialise, &initHook);
            }
            return true;
        }
    }

    void install(PS2Runtime &runtime)
    {
        g_runtime = &runtime;
        g_ram = runtime.memory().getRDRAM();
        if (const auto e = sa_env::optInt("SA_AUDIO_TRACE_EVERY"))
            g_every.store(std::max(1, *e));
        if (const auto e = sa_env::optDouble("SA_AUDIO_TRACE_MIN_DIST"))
            g_minDist.store(static_cast<float>(*e));
        if (sa_env::is1("SA_AUDIO_TRACE"))
        {
            g_trace.store(true);
            if (ensureHook())
                std::fprintf(stderr, "[audio3d] trace on: every %d sound-manager updates (SA_AUDIO_TRACE_EVERY), min distance %.0f m\n",
                             g_every.load(), g_minDist.load());
        }

        // audio3d [N|all]           -> snapshot after the next sound-manager update (the N loudest, default 24)
        // audio3d trace on [every N] [min D] | off -> stderr lines "[audio3d] ..." every N updates
        ps2control::addCommand("audio3d", [](const std::string &args, ps2control::Reply reply) {
            if (args.rfind("trace", 0) == 0)
            {
                const bool on = args.find("off") == std::string::npos;
                if (const size_t p = args.find("every"); p != std::string::npos)
                    g_every.store(std::max(1, std::atoi(args.c_str() + p + 5)));
                if (const size_t p = args.find("min"); p != std::string::npos)
                    g_minDist.store(static_cast<float>(std::atof(args.c_str() + p + 3)));
                if (on && !ensureHook())
                    return reply("error cannot wrap the sound manager");
                g_trace.store(on);
                char buf[128];
                std::snprintf(buf, sizeof(buf), "ok trace=%d every=%d min=%.0f", on ? 1 : 0, g_every.load(), g_minDist.load());
                return reply(buf);
            }
            if (!ensureHook())
                return reply("error cannot wrap the sound manager");
            auto p = std::make_shared<Pending>();
            p->reply = std::move(reply);
            if (args.rfind("all", 0) == 0)
                p->max = -1;
            else if (!args.empty() && std::atoi(args.c_str()) > 0)
                p->max = std::atoi(args.c_str());
            {
                std::lock_guard<std::mutex> lock(g_pendingMutex);
                g_pending.push_back(p);
            }
            // no sound-manager update within a second (a menu, a load): read it from here (a racy read, report only)
            std::thread([p] {
                std::this_thread::sleep_for(std::chrono::seconds(1));
                if (!p->done.exchange(true))
                    p->reply(snapshot(p->max, 0.0f) + " | (no sound-manager update for 1 s: read outside the game thread)");
            }).detach();
        });
    }
}
