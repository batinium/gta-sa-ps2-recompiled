// [sa] The dumper's bed, the dozer's blade, the forklift's fork and the like at frame rates above 30 fps (SLUS_209.46 v1.03).
//
// CAutomobile::UpdateMovingCollision (0x143870) asks the pad for the stick and turns the part by trunc(rate * stick * step / 128) units.
// The part's angle is a whole number, so each frame loses what is behind the point (sa_timing_beds_core.h): the quarry's dumper took
// 5.2 s to tip at 30 fps and 5.9 s at 142.
//
// The two vehicles with a part that sinks back by itself (524, 544) ask at other places and are left as they are: not seen in play.
// Below the 30 fps step the pad's answer to exactly those questions becomes the stick that moves the part by the units due, the lost part
// of a unit carried to the next frame. The game's limits, sounds and collision are its own. Every other reader of the stick gets it as is.
// SA_TIMING_BEDS=0: as is. `timing beds [0|1|reset]`: switch live / the numbers.
#include "game/sa_timing.h"
#include "core/guest/whole_call.h"
#include "game/sa_addr.h" // game addresses (SLUS_209.46)
#include "game/sa_guest.h"
#include "game/sa_timing_beds_core.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <cstdio>
#include <string>

namespace gtasa::timing
{
    namespace
    {
        PS2Runtime::RecompiledFunction g_origStick = nullptr;
        bool g_on = true;
        WholeSteps g_steps;
        uint32_t g_frames = 0, g_units = 0;
        int g_stick = 0;

        core::hook::WholeSite g_stickSite{"bed stick", core::hook::WholeSite::Kind::Watch};
        // CPad::GetCarGunUpDown (0x248FB0) -> the stick, -128 .. 128
        PS2_GUEST_CC void bedStick(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t ra = GPR_U32(ctx, 31);
            const uint32_t car = GPR_U32(ctx, 20); // UpdateMovingCollision keeps its car there; only read for its own questions
            core::hook::callWhole(g_stickSite, g_origStick, rdram, ctx, runtime);
            const bool turn = ra == addr::kBedTurnRa, again = ra == addr::kBedTurnAgainRa;
            if (!g_on || !(turn || again))
                return;
            const double step = sa_guest::rdf(addr::kTimerTimeStep);
            if (!(step > 0.0) || step >= 1.6) // 30 fps and slower: as is
                return;
            const int stick = GPR_S32(ctx, 2);
            const bool fork = sa_guest::rd16s(car + addr::kEntModelIndex) == 530;
            const double rate = fork && stick >= 0 ? 20.0 : 10.0; // the game's own factors
            const int units = again ? g_steps.units : g_steps.next(rate, stick, step); // the second question of one frame
            const int moved = stickForUnits(rate, units, step);
            if (!again)
            {
                ++g_frames;
                g_units += static_cast<uint32_t>(units);
                g_stick = stick;
            }
            SET_GPR_S32(ctx, 2, stick < 0 ? -moved : moved);
        }
    }

    std::string bedsCommand(const std::string &args)
    {
        if (args == "reset")
            g_frames = g_units = 0;
        else if (!args.empty())
            g_on = args != "0";
        char buf[128];
        std::snprintf(buf, sizeof buf, "ok beds=%d frames=%u units=%u stick=%d", g_on && g_origStick ? 1 : 0, g_frames, g_units, g_stick);
        return buf;
    }

    // dup-ok: each repair reads its own switch and names its own hook, two calls and a line in the log
    void installBedsFix(PS2Runtime &runtime)
    {
        g_on = sa_env::defaultOn("SA_TIMING_BEDS");
        hookIfFound(runtime, addr::kFnCarGunUpDown, g_origStick, &bedStick);
        std::fprintf(stderr, "[timing] dumper beds, blades and forks below the 30 fps step: %s\n", g_on && g_origStick ? "on" : "off (SA_TIMING_BEDS=0)");
    }
}
