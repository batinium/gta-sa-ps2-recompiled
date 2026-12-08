// [sa] Motion blur: the PS2 game blends the previous picture over each new one (strongest at speed). The PC version has
// none, so the default is Off. The runtime's native frame copy (gs_hw.cpp, nativeFrameCopy) consumes the blended
// full-screen copy for Off; the colour grading / light smear composite is a different pass and is left alone.
#include "game/sa_motion_blur.h"
#include "runtime/gs/gs_hw.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "util/settings_rows.h" // settings::Rows

#include <atomic>
#include <cstdlib>
#include <string>

namespace gtasa::motionblur
{
    namespace
    {
        std::atomic<int> g_mode{0};
    }

    void setMode(int m)
    {
        m = m < 0 ? 0 : (m > 2 ? 2 : m);
        g_mode.store(m);
        gsHwSetMotionBlurMode(m);
    }

    int mode() { return g_mode.load(); }

    void registerSettings()
    {
        const settings::Rows imageEffects{"Image", "Effects"}; // util/settings_rows.h
        imageEffects.choice("graphics.motion_blur", "Motion blur",
                            "The blur when driving fast. Off looks like the PC version.",
                            {{"Off", 0}, {"PS2 (as the game)", 1}, {"Strong", 2}}, 0, "SA_MOTION_BLUR",
                            [](int v) { setMode(v); });
        setMode(0); // before the settings are applied: the default
    }

    void installCommand()
    {
        ps2control::addCommand("motionblur", [](const std::string &args, ps2control::Reply reply) {
            if (!args.empty())
            {
                const int v = std::atoi(args.c_str());
                if (v < 0 || v > 2 || (args[0] < '0' || args[0] > '2'))
                    return reply("error motionblur 0|1|2 (off, PS2, strong)");
                setMode(v);
            }
            uint64_t consumed = 0, drawn = 0;
            gsHwMotionBlurStats(consumed, drawn);
            reply("ok mode=" + std::to_string(mode()) + " consumed=" + std::to_string(consumed) + " drawn=" + std::to_string(drawn));
        });
    }
}
