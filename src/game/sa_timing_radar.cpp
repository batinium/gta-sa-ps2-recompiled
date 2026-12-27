// [sa] The minimap's runway at frame rates above 30 fps (SLUS_209.46 v1.03).
//
// In a plane the minimap shows the nearest runway with a light that runs along it. 0x2689C0 draws the light and moves it on by
// 100 units per frame (inside the minimap not sooner than 4 ms after the last step; outside always): 3000 units a second at
// 30 fps, 12000 at 120, 39000 measured at 390.
//
// Below the 30 fps step it moves 30 times a second: in the frames between it is drawn where it is, its state put back after the
// draw. The clock is the one the light itself uses. SA_TIMING_RADAR=0: as is. `timing radar [0|1|reset]`: switch live / the numbers.
// (The runway's blip does not blink: 0x26BE90 looks for the nearest runway only while m_FrameCounter & 4, and keeps the blip.)
#include "game/sa_timing.h"
#include "core/guest/whole_call.h"
#include "game/sa_addr.h" // game addresses (SLUS_209.46)
#include "game/sa_guest.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <array>
#include <cstdio>
#include <cstring>
#include <string>

namespace gtasa::timing
{
    namespace
    {
        PS2Runtime::RecompiledFunction g_origBlip = nullptr;
        bool g_on = true;
        uint32_t g_tick = 0, g_moved = 0, g_held = 0;

        uint32_t ps2Frames() // 30 a second
        {
            return static_cast<uint32_t>(static_cast<uint64_t>(sa_guest::rd32(addr::kTimerTimeMsNonClipped)) * 3u / 100u);
        }

        core::hook::WholeSite g_blipSite{"radar blip", core::hook::WholeSite::Kind::Watch};
        // 0x2689C0 (blip, ..)
        PS2_GUEST_CC void radarBlip(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            std::array<uint8_t, 24> before;
            std::memcpy(before.data(), rdram + addr::kRunwayLight, before.size());
            core::hook::callWhole(g_blipSite, g_origBlip, rdram, ctx, runtime);
            if (!std::memcmp(before.data() + 4, rdram + addr::kRunwayLight + 4, 2)) // any other blip, or no step
                return;
            const uint32_t tick = ps2Frames();
            if (!g_on || tick != g_tick)
            {
                g_tick = tick;
                ++g_moved;
                return;
            }
            std::memcpy(rdram + addr::kRunwayLight, before.data(), before.size());
            ++g_held;
        }
    }

    std::string radarCommand(const std::string &args)
    {
        if (args == "reset")
            g_moved = g_held = 0;
        else if (!args.empty())
            g_on = args != "0";
        char buf[128];
        std::snprintf(buf, sizeof buf, "ok radar=%d moved=%u held=%u light=%d", g_on && g_origBlip ? 1 : 0, g_moved, g_held,
                      static_cast<int16_t>(sa_guest::rd32(addr::kRunwayLight + 4u)));
        return buf;
    }

    // dup-ok: each repair reads its own switch and names its own hook, two calls and a line in the log
    void installRadarFix(PS2Runtime &runtime)
    {
        g_on = sa_env::defaultOn("SA_TIMING_RADAR");
        hookIfFound(runtime, addr::kFnRadarBlip, g_origBlip, &radarBlip);
        std::fprintf(stderr, "[timing] the minimap's runway light below the 30 fps step: %s\n", g_on && g_origBlip ? "on" : "off (SA_TIMING_RADAR=0)");
    }
}
