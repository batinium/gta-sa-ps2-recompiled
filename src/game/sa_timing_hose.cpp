// [sa] The water of the fire truck and the riot tank at frame rates above 30 fps (SLUS_209.46 v1.03).
//
// A hose is a ring of 32 points. The vehicle writes the nozzle into the current one each frame (CWaterCannons::UpdateOne, 0x303160), and
// CWaterCannon::Update_OncePerFrame (0x301C80) moves all of them, puts out what they touch and goes on to the next point, in every frame.
// So the water lives for 32 frames: 1.07 s at 30 fps, which carries it about 25 m, but 0.23 s at 142: it ended about 5 m before the truck, and
// the firefighter had to touch the fire with it. People were pushed in every fourth frame, five times as often.
//
// Below the 30 fps step the ring goes on 30 times a game second. In between the function finds the water just started (its own wait of 150 ms, +8),
// which leaves the current point in place, so the nozzle writes it again; moving and putting out run in every frame by the game's own step.
// SA_TIMING_HOSE=0: as is. `timing hose [0|1|reset]`: switch live / the numbers.
#include "game/sa_timing.h"
#include "core/guest/whole_call.h"
#include "game/sa_addr.h" // game addresses (SLUS_209.46)
#include "game/sa_guest.h"
#include "game/sa_timing_hose_core.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <cstdio>
#include <string>

namespace gtasa::timing
{
    namespace
    {
        constexpr uint32_t kSince = 0x08u; // the cannon's clock value when its water began

        PS2Runtime::RecompiledFunction g_origUpdate = nullptr;
        bool g_on = true;
        HoseClock g_clock;
        uint32_t g_next = 0, g_kept = 0;

        core::hook::WholeSite g_updateSite{"hose", core::hook::WholeSite::Kind::Watch};
        // 0x301C80 (cannon, its number)
        PS2_GUEST_CC void hoseUpdate(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t cannon = GPR_U32(ctx, 4) & PS2_RAM_MASK;
            const float step = sa_guest::rdf(addr::kTimerTimeStep);
            if (!g_on || ps2FramePart(step) >= 1.0f)
            {
                core::hook::callWhole(g_updateSite, g_origUpdate, rdram, ctx, runtime);
                return;
            }
            const HoseClock::Frame f = g_clock.frame(sa_guest::rd32(addr::kFrameCounter), GPR_U32(ctx, 5), step);
            ++(f.next ? g_next : g_kept);
            SET_GPR_S32(ctx, 5, static_cast<int32_t>(f.cannon));
            const uint32_t since = sa_guest::rd32(cannon + kSince);
            if (!f.next)
                sa_guest::wr32(cannon + kSince, sa_guest::rd32(addr::kTimerMs));
            core::hook::callWhole(g_updateSite, g_origUpdate, rdram, ctx, runtime);
            if (!f.next)
                sa_guest::wr32(cannon + kSince, since);
        }
    }

    std::string hoseCommand(const std::string &args)
    {
        if (args == "reset")
            g_next = g_kept = 0;
        else if (!args.empty())
            g_on = args != "0";
        char buf[96];
        std::snprintf(buf, sizeof buf, "ok hose=%d next=%u kept=%u", g_on && g_origUpdate ? 1 : 0, g_next, g_kept);
        return buf;
    }

    // dup-ok: each repair reads its own switch and names its own hook, two calls and a line in the log
    void installHoseFix(PS2Runtime &runtime)
    {
        g_on = sa_env::defaultOn("SA_TIMING_HOSE");
        hookIfFound(runtime, addr::kFnWaterCannonUpdate, g_origUpdate, &hoseUpdate);
        std::fprintf(stderr, "[timing] water of the hoses below the 30 fps step: %s\n", g_on && g_origUpdate ? "on" : "off (SA_TIMING_HOSE=0)");
    }
}
