// [sa] See sa_cooling.h; the decision is sa_cooling_core.h's. Frame interpolation needs nothing here: it only draws
// while frames are paced on the host clock, which a cap of 30 is not. Lossless Scaling frame generation stays as the
// player has it and follows the real frames (30 in, 60 out at 2x: half the generation work of 60 in).
#include "game/sa_cooling.h"

#if defined(__ANDROID__)

#include "android/power.h"
#include "game/sa_cooling_core.h"
#include "game/sa_timing.h"
#include "game/sa_trainer.h" // showToast
#include "settings/settings.h"
#include "util/clock.h"
#include "util/settings_rows.h"

#include <cstdio>

namespace gtasa::cooling
{
    namespace
    {
        constexpr const char *kKey = "display.hot_30";
        constexpr float kNoteSeconds = 5.0f;

        Hold g_hold;
        int g_restore = kHeldFps; // what setFrameCap gets when the hold ends

        // the ADPF session, the power log and the frame counters know about the hold too
        void tell(bool held)
        {
            sa_android::setCooling(held);
            sa_android::setPreferPowerEfficiency(held);
        }
    }

    void registerSettings()
    {
        settings::Spec s = settings::Rows{"Display", "Pacing"}.spec(
            kKey, "30 fps when hot", "Holds 30 fps while the phone is very hot, then returns to your frame rate.",
            settings::Type::Toggle, 1, "SA_COOLING");
        s.helpExtra = [] { return std::string(g_hold.held() ? "Holding 30 fps now." : ""); };
        settings::add(s);
    }

    void frame()
    {
        Input in;
        in.nowMs = sa_clock::nowNs() / 1000000;
        in.status = sa_android::thermalStatus();
        in.enabled = settings::value(kKey) != 0;
        in.savedCap = settings::value("display.frame_cap");
        in.runningCap = timing::frameCap();
        switch (g_hold.step(in))
        {
        case Action::Engage:
            // "Match display" is handed back as itself, so it is worked out again for the screen of that moment
            g_restore = in.savedCap == timing::kCapMatchDisplay ? in.savedCap : in.runningCap;
            timing::setFrameCap(kHeldFps);
            tell(true);
            std::fprintf(stderr, "[power] cooling on: thermal status %d, 30 fps (was %d)\n", in.status, in.runningCap);
            trainer::showToast("Phone is hot: 30 fps for now", kNoteSeconds);
            break;
        case Action::Release:
            timing::setFrameCap(g_restore);
            tell(false);
            std::fprintf(stderr, "[power] cooling off (%s): frame cap %d again\n", in.enabled ? "cooled down" : "setting off",
                         timing::frameCap());
            trainer::showToast(in.enabled ? "Phone cooled down: your frame rate is back" : "Your frame rate is back", kNoteSeconds);
            break;
        case Action::PlayerChose:
            timing::setFrameCap(in.savedCap);
            tell(false);
            std::fprintf(stderr, "[power] cooling off: the frame rate was changed (%d)\n", timing::frameCap());
            break;
        case Action::None:
            // the same saved rate applied again (a settings profile loaded): the hold stays
            if (g_hold.held() && in.runningCap != kHeldFps)
                timing::setFrameCap(kHeldFps);
            break;
        }
    }
}

#else

namespace gtasa::cooling
{
    void registerSettings() {}
    void frame() {}
}

#endif
