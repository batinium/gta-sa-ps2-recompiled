// [sa] Android: 30 fps while the phone is hot (docs/ANDROID.md "Power and heat"). The player's frame rate setting is
// never written: only the running cap changes (gtasa::timing::setFrameCap). Both calls do nothing on other platforms.
#pragma once

namespace gtasa::cooling
{
    // The row "30 fps when hot" (display.hot_30; SA_COOLING=0 off). Call right after display.frame_cap is added.
    void registerSettings();
    // Main thread, once per host frame inside the UI frame.
    void frame();
}
