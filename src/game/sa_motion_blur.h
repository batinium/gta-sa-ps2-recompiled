// [sa] Motion blur setting (sa_motion_blur.cpp).
#pragma once

namespace gtasa::motionblur
{
    // F2 Image > Effects: graphics.motion_blur (SA_MOTION_BLUR = 0|1|2) and the `motionblur` control command
    void registerSettings();
    // 0 Off, 1 PS2 (as the game), 2 Strong; any thread, live from the next frame
    void setMode(int mode);
    int mode();
    // Adds the `motionblur [0|1|2]` control command (main thread, once)
    void installCommand();
}
