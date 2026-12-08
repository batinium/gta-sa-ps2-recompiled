// [sa] SCRIPTCAM60: the script camera's timed moves on a long-running game clock (SLUS_209.46 v1.03; $gp = 0x66B0F0).
//
// The script's camera moves (0936 vector move of the position, 0920 vector track of the point looked at, the FOV lerp and
// one more timed lerp) keep their start and end as FLOATS of CTimer::m_snTimeInMilliseconds (TheCamera +0xCC8 / +0xCCC,
// +0xC68 / +0xC6C, +0xCA0 / +0xCA4, +0xCB0 / +0xCB4), and every frame CCamera::Process (through 0x227560) runs
//     if (float(now) <= end) apply((float(now) - start) / (end - start));
// (0x226C30, 0x226BA0, 0x226CC0, 0x226D40). The game clock is saved with the game, so it keeps growing over the hours a
// save is played: above 2^24 ms (4.7 h) float(now) is rounded to 2 ms, above 2^27 (37 h) to 16 ms, above 2^28 (75 h)
// to 32 ms. A save at 447 000 000 ms (124 h) moved the camera only when float(now) changed: every second frame at
// 60 fps (a 60 fps recording of a slow pan: every other frame a duplicate), every frame at the PS2's 30 fps (33 ms > 32).
// A new game (small clock) is not affected.
//
// Fix: while the process function runs, the clock and the two times are rebased to the move's start (clock - start,
// 0, end - start: all exact in a float), then put back. The ratio is then exact to the ms, so the camera gets a new
// pose every frame; start, end and so the duration are the game's own (the end may come up to half a float step,
// <= 16 ms, earlier or later than before, as float(now) rounded either way). Cuts (015F / 0160, a new move) are the
// game's own as before: nothing is interpolated or held. Below 2^24 ms nothing changes.
// SA_SCRIPTCAM_60=0: as is. `timing scriptcam [0|1|reset]`: switch live / the counters.
#include "game/sa_timing.h"
#include "game/sa_addr.h" // game addresses (SLUS_209.46)
#include "game/sa_guest.h" // rd32 / wr32 / rdf / wrf
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "util/strfmt.h" // sa_str::fmt

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ee_scheduler.h" // deferCheckpoints around the rebased call
#include "runtime/ps2_memory.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

namespace gtasa::timing
{
    namespace
    {
        constexpr float kExactLimit = 16777216.0f; // 2^24: below it float(now) is exact to the ms

        bool g_on = true;
        PS2Runtime::RecompiledFunction g_orig[4] = {};
        uint64_t g_calls[4] = {}, g_rebased[4] = {};

        using sa_guest::rd32, sa_guest::wr32, sa_guest::rdf, sa_guest::wrf; // the live guest RAM (trainer::guestRam)

        // the process function `I` with its start field at TheCamera + `kStart` (end at + kStart + 4); a0 = the camera
        template <int I, uint32_t kStart>
        PS2_GUEST_CC void process(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            ++g_calls[I];
            const uint32_t cam = GPR_U32(ctx, 4);
            const float start = rdf(cam + kStart), end = rdf(cam + kStart + 4u);
            const uint32_t now = rd32(addr::kTimerMs);
            // only a running move on a clock past float's exact range (the fields are -1 / 0 when no move was set up)
            if (!g_on || !(start >= kExactLimit) || !(end >= start) || !std::isfinite(end) || static_cast<float>(now) < kExactLimit)
                return g_orig[I](rdram, ctx, runtime);
            const uint32_t base = static_cast<uint32_t>(start); // start is a whole number here (float step >= 2 ms)
            const int64_t rel = static_cast<int64_t>(now) - static_cast<int64_t>(base);
            const float relEnd = end - start; // exact: both on the same float grid
            if (rel < -(int64_t(1) << 20) || rel > (int64_t(1) << 24)) // far from the move: not this move's time line
                return g_orig[I](rdram, ctx, runtime);
            const uint32_t relClock = rel < 0 ? 0u : static_cast<uint32_t>(rel); // up to half a float step before the start: at it
            // put back what the game had on every way out (a dispatcher transfer is an exception), unless the call itself set
            // up something new; EE checkpoints are deferred so the body is not resumed later on the rebased values
            struct Restore
            {
                EeScheduler &s;
                uint32_t cam, now, relClock;
                float start, end, relEnd;
                ~Restore()
                {
                    if (rd32(addr::kTimerMs) == relClock)
                        wr32(addr::kTimerMs, now);
                    if (rdf(cam + kStart) == 0.0f)
                        wrf(cam + kStart, start);
                    if (rdf(cam + kStart + 4u) == relEnd)
                        wrf(cam + kStart + 4u, end);
                    s.resumeCheckpoints();
                }
            } restore{runtime->eeScheduler(), cam, now, relClock, start, end, relEnd};
            restore.s.deferCheckpoints();
            wr32(addr::kTimerMs, relClock);
            wrf(cam + kStart, 0.0f);
            wrf(cam + kStart + 4u, relEnd);
            ++g_rebased[I];
            g_orig[I](rdram, ctx, runtime);
        }
    }

    std::string scriptCamCommand(const std::string &args)
    {
        if (args == "0" || args == "1")
            g_on = args == "1";
        const std::string r = sa_str::fmt("ok scriptcam=%d hooked=%d%d%d%d clock_ms=%u calls=%llu/%llu/%llu/%llu rebased=%llu/%llu/%llu/%llu",
                                          g_on ? 1 : 0, g_orig[0] ? 1 : 0, g_orig[1] ? 1 : 0, g_orig[2] ? 1 : 0, g_orig[3] ? 1 : 0,
                                          rd32(addr::kTimerMs), (unsigned long long)g_calls[0], (unsigned long long)g_calls[1],
                                          (unsigned long long)g_calls[2], (unsigned long long)g_calls[3], (unsigned long long)g_rebased[0],
                                          (unsigned long long)g_rebased[1], (unsigned long long)g_rebased[2], (unsigned long long)g_rebased[3]);
        if (args == "reset")
            for (int i = 0; i < 4; ++i)
                g_calls[i] = g_rebased[i] = 0;
        return r;
    }

    void installScriptCamFix(PS2Runtime &runtime)
    {
        g_on = sa_env::defaultOn("SA_SCRIPTCAM_60");
        // hooked in both cases so `timing scriptcam 1` works; off = the game's own float clock
        const bool ok = hookIfFound(runtime, addr::kFnCamVecMoveProcess, g_orig[0], &process<0, 0xCC8u>) &
                        hookIfFound(runtime, addr::kFnCamVecTrackProcess, g_orig[1], &process<1, 0xC68u>) &
                        hookIfFound(runtime, addr::kFnCamFovLerpProcess, g_orig[2], &process<2, 0xCA0u>) &
                        hookIfFound(runtime, addr::kFnCamLerp4Process, g_orig[3], &process<3, 0xCB0u>);
        std::fprintf(stderr, "[timing] script camera moves on the exact game clock (SCRIPTCAM60): %s\n",
                     g_on && ok ? "on" : "off (SA_SCRIPTCAM_60=0 or not found)");
    }
}
