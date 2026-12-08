// [sa] Heat haze setting (sa_heat_haze.cpp).
#pragma once

class PS2Runtime;

namespace gtasa::heathaze
{
    // F2 Graphics > Quality: graphics.heat_haze (SA_HEAT_HAZE = 0|1) and the `heathaze` control command
    void registerSettings();
    // 0 Off, 1 as the game; any thread, live from the next frame
    void setHazeMode(int mode);
    int hazeMode();
    // Wraps CPostEffects::HeatHazeFX and adds the `heathaze [0|1]` control command (main thread, once)
    void install(PS2Runtime &runtime);
}
