// [sa] Distant lights: corona range, far lamp / neon / car glows (sa_lodlights.cpp).
#pragma once

#include <string>

class PS2Runtime;

namespace gtasa::lodlights
{
    // Main thread, after the ELF is loaded: hooks CCoronas and adds the `lodlights` control command.
    // SA_LODLIGHTS=0: nothing is hooked (the PS2's coronas exactly).
    void install(PS2Runtime &runtime);
    // F2 Image > Distance: graphics.light_distance (SA_LIGHT_DIST), graphics.distant_lights (SA_DISTANT_LIGHTS),
    // graphics.distant_light_count (SA_DISTANT_LIGHT_MAX)
    void registerSettings();

    // Any thread; used from the next frame.
    //  light distance: percent of the game's corona range (100 = the PS2's); the part beyond the game's own range is
    //  drawn as distant glows
    //  distant lights: night lamps of buildings, street lights and cars beyond the range at which the game handles them
    //  count: the most distant glows drawn in a frame (nearest first)
    void setLightDistancePercent(int percent);
    void setDistantLights(bool on);
    void setMaxDistantLights(int n);
    // Where the lights learned from streamed-in models are kept between runs (before install; empty: not kept)
    void setCacheFile(const std::string &path);

    constexpr int kMinLightDistance = 100;
    constexpr int kMaxLightDistance = 400;
    constexpr int kDefaultLightDistance = 300;
    constexpr int kDefaultMaxLights = 128;
    constexpr int kMaxLightsCap = 192; // [sa] 254 glows (4 more Render passes) took the frame from 11 to 44 ms

    struct CoronaStats
    {
        int used = 0;
        int peak = 0;
        int cap = 64;
        int overflow = 0;
        int dropped = 0;
    };
    CoronaStats coronaStats();
}
