// [sa] Sky animation at frame rates above 30 fps (SLUS_209.46 v1.03; $gp = 0x66B0F0).
//
// The PS2 game animates parts of its sky by a fixed amount per frame, not by the frame's time step; it always ran at
// 30 fps (or less), so these looked right there. With a higher frame cap they run as many times faster:
// - CClouds::Update (0x2EC130, once a frame): CloudRotation ($gp+0xEDC) += Wind ($gp+0xC74) x 0.001 x
//   sin(camera heading - 0.85) per frame, with no step at all; IndividualRotation ($gp+0xEE0, u32) +=
//   (0.3 + 0.5 x Wind x step) x 60 per frame, i.e. 18 a frame plus a time-based part. CloudRotation turns the low cloud
//   ring of CClouds::Render (0x2EC240, its sin / cos at the top).
// - Stars (CClouds::Render, the loop at 0x2ECC08, 11 stars, and the single bright star after it): each star's
//   brightness is taken from rand() (0x550248) every frame (1 - 0.015 x (rand & 31), 0.5 + 0.0025 x (rand & 127)), so
//   the twinkle changes as often as frames are drawn: at 144 fps or more the stars shimmer instead of twinkling.
// The moon (clock based), the sky colours (CTimeCycle) and the clock itself follow game time and are left alone.
//
// Corrected below the 30 fps step (50/30): the CloudRotation change of the call and the 18-a-frame part of
// IndividualRotation are scaled by step / (50/30) (IndividualRotation kept with its fraction on the host); the stars'
// rand() results are kept and given again until 50/30 of game time (one PS2 frame) has passed. Nothing changes at a
// step of 50/30 or more (cap 30, or a game slower than 30 fps).
// SA_TIMING_SKY=0: as is. `timing sky [0|1|reset]`: switch live / the measured rates (per second of game time).
#include "game/sa_ramview.h"
#include "core/guest/whole_call.h"
#include "game/sa_timing.h"
#include "game/sa_addr.h" // game addresses (SLUS_209.46)
#include "game/sa_guest.h" // [sa] bugs3: inSpan / load / store
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ps2_memory.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>

namespace gtasa::timing
{
    namespace
    {
        constexpr float kRefStep = 50.0f / 30.0f;       // the PS2's 30 fps frame
        constexpr float kIndPerFrame = 0.3f * 60.0f;          // IndividualRotation's per-frame part
        constexpr int kStarSlots = 16;

        gtasa::RamPtr g_ram; // game/sa_ramview.h
        PS2Runtime::RecompiledFunction g_origUpdate = nullptr, g_origRand = nullptr;
        bool g_on = true;

        // star twinkle: rand() results of the current PS2 frame, by call order within the game frame
        uint32_t g_starFrame = 0xFFFFFFFFu; // game frame of the last star call
        int g_starCall = 0;                 // calls so far in that frame
        uint32_t g_starHeldMs = 0;          // game time the held values were drawn
        bool g_starRefresh = true;          // this frame draws new values
        uint32_t g_starValue[kStarSlots] = {};
        bool g_starValid[kStarSlots] = {};

        // IndividualRotation with its fraction
        double g_indAcc = 0.0;
        uint32_t g_indLast = 0;
        bool g_indValid = false;

        // measurements (`timing sky`): per second of game time, since the last reset
        double g_sumRot = 0.0, g_sumInd = 0.0, g_sumMs = 0.0, g_sumWindMs = 0.0;
        uint32_t g_updates = 0, g_starDraws = 0, g_starHeld = 0;

        // [sa] bugs3: through sa_guest (null RAM / outside it: 0, nothing written); these had no bound or null check
        float rdF(uint32_t a) { return sa_guest::load<float>(g_ram, a, sa_guest::inSpan(a, 4)); }
        void wrF(uint32_t a, float f) { sa_guest::store(g_ram, a, sa_guest::inSpan(a, 4), f); }
        uint32_t rd32(uint32_t a) { return sa_guest::load<uint32_t>(g_ram, a, sa_guest::inSpan(a, 4)); }
        void wr32(uint32_t a, uint32_t v) { sa_guest::store(g_ram, a, sa_guest::inSpan(a, 4), v); }

        core::hook::WholeSite g_cloudSite{"clouds"};
        PS2_GUEST_CC void cloudsUpdate(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const float rot0 = rdF(addr::kCloudRotation);
            const uint32_t ind0 = rd32(addr::kCloudIndividualRotation);
            if (!core::hook::callWhole(g_cloudSite, g_origUpdate, rdram, ctx, runtime))
                return;
            const float s = rdF(addr::kTimerTimeStep);
            const bool fix = g_on && s > 0.0f && s < kRefStep * 0.999f;
            const float k = fix ? s / kRefStep : 1.0f;
            const float rot1 = rdF(addr::kCloudRotation);
            float dRot = rot1 - rot0;
            if (fix && std::isfinite(dRot))
            {
                dRot *= k;
                wrF(addr::kCloudRotation, rot0 + dRot);
            }
            if (fix)
            {
                // the game's own float sum: (0.3 + 0.5 x wind x step) x 60; the per-frame part scaled
                if (!g_indValid || ind0 != g_indLast)
                    g_indAcc = static_cast<double>(ind0);
                const double d = (kIndPerFrame * k + 0.5 * 60.0 * rdF(addr::kWeatherWind) * s);
                g_indAcc = std::fmod(g_indAcc + d, 4294967296.0);
                if (g_indAcc < 0.0)
                    g_indAcc += 4294967296.0;
                g_indLast = static_cast<uint32_t>(g_indAcc);
                g_indValid = true;
                wr32(addr::kCloudIndividualRotation, g_indLast);
            }
            else
                g_indValid = false;
            const uint32_t ind1 = rd32(addr::kCloudIndividualRotation);
            g_sumRot += std::fabs(dRot);
            g_sumInd += static_cast<double>(static_cast<uint32_t>(ind1 - ind0));
            g_sumMs += s * 20.0;
            g_sumWindMs += std::fabs(rdF(addr::kWeatherWind)) * s * 20.0;
            ++g_updates;
        }

        std::set<uint32_t> g_freeze;
        bool g_freezeAll = false;
        std::map<uint32_t, uint32_t> g_raHist; // return address of every rand() call: diagnostics (`timing sky rand`)

        PS2_GUEST_CC void rand(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t ra = GPR_U32(ctx, 31);
            ++g_raHist[ra];
            if (g_freezeAll || g_freeze.count(ra)) // diagnostics: this call site always gets the same number
            {
                SET_GPR_U32(ctx, 2, 0x20000000u);
                ctx->pc = ra;
                return;
            }
            if (ra != addr::kStarRandRa && ra != addr::kBigStarRandRa)
                return g_origRand(rdram, ctx, runtime);
            const uint32_t frame = rd32(addr::kFrameCounter), now = rd32(addr::kTimerMs);
            if (frame != g_starFrame)
            {
                g_starFrame = frame;
                g_starCall = 0;
                const float s = rdF(addr::kTimerTimeStep);
                // a new PS2 frame's worth of game time has passed (or the time went back: a load, a cutscene)
                g_starRefresh = !g_on || !(s > 0.0f) || s >= kRefStep * 0.999f || now < g_starHeldMs ||
                                static_cast<float>(now - g_starHeldMs) >= kRefStep * 20.0f - 0.5f;
                if (g_starRefresh)
                    g_starHeldMs = now;
            }
            const int slot = g_starCall++;
            if (g_starRefresh || slot >= kStarSlots || !g_starValid[slot])
            {
                g_origRand(rdram, ctx, runtime);
                if (slot < kStarSlots)
                {
                    g_starValue[slot] = GPR_U32(ctx, 2);
                    g_starValid[slot] = true;
                }
                ++g_starDraws;
                return;
            }
            SET_GPR_U32(ctx, 2, g_starValue[slot]);
            ++g_starHeld;
            ctx->pc = ra;
        }
    }

    std::string skyCommand(const std::string &args)
    {
        if (args == "0" || args == "1")
        {
            g_on = args == "1";
            g_indValid = false;
        }
        if (args.rfind("freeze", 0) == 0) // `freeze` (clear) | `freeze all` | `freeze 4f3acc 4f3b28 ...`
        {
            g_freeze.clear();
            g_freezeAll = args.find("all") != std::string::npos;
            const char *c = args.c_str() + 6;
            while (*c)
            {
                char *e = nullptr;
                const unsigned long v = std::strtoul(c, &e, 16);
                if (e == c)
                    break;
                g_freeze.insert(static_cast<uint32_t>(v));
                c = e;
            }
            return "ok frozen " + std::to_string(g_freeze.size()) + (g_freezeAll ? " + all" : "");
        }
        if (args == "rand")
        {
            std::string o = "ok rand callers (return address:calls)";
            for (const auto &[ra, n] : g_raHist)
            {
                char t[40];
                std::snprintf(t, sizeof t, " %06x:%u", ra, n);
                o += t;
            }
            g_raHist.clear();
            return o;
        }
        const bool reset = args == "reset";
        char buf[384];
        const double sec = g_sumMs > 0.0 ? g_sumMs / 1000.0 : 0.0;
        std::snprintf(buf, sizeof buf,
                      "ok sky=%d hooked=%d updates=%u game_s=%.2f cloud_rot_per_s=%.5f mean_wind=%.3f cloud_rot_per_wind_s=%.5f ind_rot_per_s=%.1f "
                      "star_draws=%u star_held=%u star_draws_per_s=%.1f cloud_rot=%.5f ind_rot=%u wind=%.3f",
                      g_on ? 1 : 0, g_origUpdate ? 1 : 0, g_updates, sec, sec > 0.0 ? g_sumRot / sec : 0.0,
                      sec > 0.0 ? g_sumWindMs / g_sumMs : 0.0, g_sumWindMs > 0.0 ? g_sumRot / (g_sumWindMs / 1000.0) : 0.0,
                      sec > 0.0 ? g_sumInd / sec : 0.0, g_starDraws, g_starHeld, sec > 0.0 ? g_starDraws / sec : 0.0,
                      g_ram ? rdF(addr::kCloudRotation) : 0.0f, g_ram ? rd32(addr::kCloudIndividualRotation) : 0u, g_ram ? rdF(addr::kWeatherWind) : 0.0f);
        if (reset)
        {
            g_sumRot = g_sumInd = g_sumMs = g_sumWindMs = 0.0;
            g_updates = g_starDraws = g_starHeld = 0;
        }
        return buf;
    }

    void installSkyFixes(PS2Runtime &runtime)
    {
        g_ram = runtime.memory().getRDRAM();
        if (sa_env::off("SA_TIMING_SKY"))
            g_on = false;
        // hooked in both cases so `timing sky 1` / the measurements work; off = the game's own values
        hookIfFound(runtime, addr::kFnCloudsUpdate, g_origUpdate, &cloudsUpdate);
        hookIfFound(runtime, addr::kFnRand, g_origRand, &rand);
        std::fprintf(stderr, "[timing] sky animation below the 30 fps step (clouds, star twinkle): %s\n",
                     g_on && g_origUpdate && g_origRand ? "on" : "off (SA_TIMING_SKY=0)");
    }
}
