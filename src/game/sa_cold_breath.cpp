// [sa] Breath in the cold: see sa_cold_breath.h.
//
// Game thread, every frame (trainer::addFrameCallback): every few frames the people in the ped pool within kRadius of the player
// (the player too) who are alive, on foot and outdoors (CGame::currArea 0) are looked at; each one breathes out every 3.2 to 5
// seconds (its own phase, from its handle). A breath is three script commands through script::call, as a script would run them:
// CREATE_FX_SYSTEM_ON_CHAR (0669) "exhale" at the mouth (the head bone, in the person's own frame, a little in front: the effect
// blows along the person's forward axis), PLAY_FX_SYSTEM (064C), and KILL_FX_SYSTEM (0650) kBreathMs later. At most kMaxActive
// breaths at once (the game's script effects are few). Off: nothing runs.
#include "game/sa_cold_breath.h"
#include "game/sa_addr.h"
#include "game/sa_cleo_render.h" // boneMatrixOf / boneNearPed
#include "game/sa_guest.h"
#include "game/sa_script.h"
#include "game/sa_trainer.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "util/clock.h"
#include "util/settings_rows.h" // settings::Rows

#include <atomic>
#include <cmath>
#include <cstdio>
#include <deque>
#include <mutex>
#include <string>
#include <unordered_map>

namespace gtasa::coldbreath
{
    namespace
    {
        using sa_guest::inRam;
        using sa_guest::rd32;
        using sa_guest::rdf;

        constexpr uint32_t kPedSize = 0x810u, kVehSize = 0xA80u, kPedFlags = 0x4A4u, kPedHealth = 0x580u, kPedVehicle = 0x5CCu; // as sa_trainer_world.cpp
        constexpr float kRadius = 16.0f;   // metres around the player
        constexpr int kMaxActive = 8;      // breaths alive at once
        constexpr int64_t kBreathMs = 2500; // the effect lasts 1.5 s, its smoke a little longer
        constexpr int kEveryFrames = 6;

        std::atomic<bool> g_on{false};
        std::atomic<bool> g_now{false};
        std::atomic<uint64_t> g_made{0}, g_failed{0};
        std::mutex g_errMutex;
        std::string g_lastError; // under g_errMutex
        int g_active = 0;        // game thread
        uint32_t g_frame = 0;
        struct Kill
        {
            int64_t at;
            int32_t fx;
        };
        std::deque<Kill> g_kills;                            // game thread
        std::unordered_map<int32_t, int64_t> g_due, g_seen; // ped handle -> next breath / last seen (ms)

        uint32_t phaseOf(uint32_t x)
        {
            x ^= x >> 16, x *= 0x7FEB352Du, x ^= x >> 15, x *= 0x846CA68Bu, x ^= x >> 16;
            return x;
        }

        void noteFailure(const std::string &e)
        {
            g_failed.fetch_add(1, std::memory_order_relaxed);
            std::lock_guard<std::mutex> lock(g_errMutex);
            if (g_lastError != e)
                std::fprintf(stderr, "[breath] %s\n", e.c_str());
            g_lastError = e;
        }

        // one breath of `ped` (handle h): offset in its own frame (right, forward, up from its position)
        void breathe(int32_t h, float ox, float oy, float oz)
        {
            using script::Arg;
            ++g_active;
            const bool queued = script::call(0x0669, {Arg::text("exhale"), Arg::integer(h), Arg::real(ox), Arg::real(oy), Arg::real(oz), Arg::integer(1), Arg::out()},
                                             [](const script::Result &r) {
                                                 if (!r.ok || r.out.empty())
                                                 {
                                                     --g_active;
                                                     return noteFailure("CREATE_FX_SYSTEM_ON_CHAR: " + (r.ok ? std::string("no handle") : r.error));
                                                 }
                                                 const int32_t fx = r.out[0].asInt();
                                                 script::call(0x064C, {Arg::integer(fx)}, [](const script::Result &p) {
                                                     if (!p.ok)
                                                         noteFailure("PLAY_FX_SYSTEM: " + p.error);
                                                 });
                                                 g_made.fetch_add(1, std::memory_order_relaxed);
                                                 g_kills.push_back({sa_clock::nowMs() + kBreathMs, fx});
                                             });
            if (!queued)
                --g_active;
        }

        // where the mouth is in the person's own frame; false: no matrix
        bool mouthOffset(uint32_t ped, float &ox, float &oy, float &oz)
        {
            const uint32_t m = rd32(ped + 0x14);
            if (!inRam(m, 0x40))
                return false;
            float row[4][3];
            for (int r = 0; r < 4; ++r)
                for (int k = 0; k < 3; ++k)
                    row[r][k] = rdf(m + 0x10u * r + 4u * k);
            ox = 0.0f, oy = 0.12f, oz = 0.62f; // a standing person, when the head bone is not known (not drawn yet)
            float bone[4][3];
            if (cleo::render::boneMatrixOf(ped, addr::kBoneHead, bone) && cleo::render::boneNearPed(ped, bone))
            {
                float d[3];
                for (int k = 0; k < 3; ++k)
                    d[k] = bone[3][k] - row[3][k];
                const auto dot = [&](int r) { return d[0] * row[r][0] + d[1] * row[r][1] + d[2] * row[r][2]; };
                ox = dot(0), oy = dot(1) + 0.12f, oz = dot(2) - 0.04f; // in front of the face, at the mouth
            }
            return std::isfinite(ox) && std::isfinite(oy) && std::isfinite(oz);
        }

        void frame()
        {
            const int64_t now = sa_clock::nowMs();
            while (!g_kills.empty() && (g_kills.front().at <= now || !g_on.load(std::memory_order_relaxed)))
            {
                const int32_t fx = g_kills.front().fx;
                g_kills.pop_front();
                --g_active;
                script::call(0x0650, {script::Arg::integer(fx)}, [](const script::Result &r) {
                    if (!r.ok)
                        noteFailure("KILL_FX_SYSTEM: " + r.error);
                });
            }
            const bool force = g_now.exchange(false);
            if ((!g_on.load(std::memory_order_relaxed) && !force) || ++g_frame % kEveryFrames != 0 && !force)
                return;
            if ((rd32(addr::kCurrArea) & 0xFFu) != 0) // indoors: warm
                return;
            const uint32_t me = rd32(addr::kPlayersPed);
            if (!inRam(me, kPedSize) || !inRam(rd32(me + 0x14), 0x40))
                return;
            const uint32_t mm = rd32(me + 0x14);
            const float c[3] = {rdf(mm + 0x30), rdf(mm + 0x34), rdf(mm + 0x38)};
            const uint32_t pl = rd32(addr::kPedPoolPtr);
            if (!inRam(pl, 0x14))
                return;
            const uint32_t objs = rd32(pl), flags = rd32(pl + 4), size = rd32(pl + 8);
            if (!inRam(objs, kPedSize) || !inRam(flags, 1) || size == 0 || size >= 0x10000u)
                return;
            for (uint32_t i = 0; i < size && g_active < kMaxActive; ++i)
            {
                const uint32_t fl = static_cast<uint32_t>(sa_guest::rd8(flags + i));
                if (fl & 0x80u)
                    continue;
                const uint32_t ped = objs + i * kPedSize;
                const int32_t h = static_cast<int32_t>(i << 8 | fl);
                if (rdf(ped + kPedHealth) <= 0.0f)
                    continue;
                if ((rd32(ped + kPedFlags) & 0x100u) && inRam(rd32(ped + kPedVehicle), kVehSize)) // in a vehicle
                    continue;
                const uint32_t m = rd32(ped + 0x14);
                if (!inRam(m, 0x40))
                    continue;
                const float dx = rdf(m + 0x30) - c[0], dy = rdf(m + 0x34) - c[1], dz = rdf(m + 0x38) - c[2];
                if (!(dx * dx + dy * dy + dz * dz <= kRadius * kRadius))
                    continue;
                g_seen[h] = now;
                auto due = g_due.find(h);
                if (due == g_due.end())
                    due = g_due.emplace(h, now + static_cast<int64_t>(phaseOf(static_cast<uint32_t>(h)) % 3000u)).first;
                if (!(force && ped == me) && now < due->second)
                    continue;
                due->second = now + 3200 + static_cast<int64_t>(phaseOf(static_cast<uint32_t>(h) ^ static_cast<uint32_t>(now)) % 1800u);
                float ox, oy, oz;
                if (mouthOffset(ped, ox, oy, oz))
                    breathe(h, ox, oy, oz);
            }
            if (g_seen.size() > 256) // people gone for a while
                for (auto it = g_seen.begin(); it != g_seen.end();)
                    if (now - it->second > 10000)
                        g_due.erase(it->first), it = g_seen.erase(it);
                    else
                        ++it;
        }
    }

    void registerSettings()
    {
        const settings::Rows imageEffects{"Image", "Effects"}; // util/settings_rows.h
        imageEffects.toggle("graphics.cold_breath", "Breath in the cold",
                            "People's breath shows as a little steam outdoors, for winter mods (the job of the PC plug-in Cold Steam).", 0, "SA_COLD_BREATH",
                            [](int v) { g_on.store(v != 0); });
    }

    void install()
    {
        trainer::addFrameCallback(&frame);
        // breath [0|1|now] -> ok on=<0|1> made=<breaths> failed=<commands that failed> last=<the last error>
        ps2control::addCommand("breath", [](const std::string &args, ps2control::Reply reply) {
            if (args == "0" || args == "1")
                g_on.store(args == "1");
            else if (args == "now") // the player breathes out at once (pictures)
                g_now.store(true);
            else if (!args.empty())
                return reply("error breath 0|1|now");
            std::string last;
            {
                std::lock_guard<std::mutex> lock(g_errMutex);
                last = g_lastError.empty() ? "-" : g_lastError;
            }
            char buf[256];
            std::snprintf(buf, sizeof(buf), "ok on=%d made=%llu failed=%llu last=%s", g_on.load() ? 1 : 0,
                          static_cast<unsigned long long>(g_made.load()), static_cast<unsigned long long>(g_failed.load()),
                          last.c_str());
            reply(buf);
        });
    }
}
