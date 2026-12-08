// [sa] Foliage distance (sa_foliage.cpp).
#pragma once

class PS2Runtime;

namespace gtasa::foliage
{
    // Main thread, after the ELF is loaded: wraps CRenderer::SetupEntityVisibility (0x271260) for vegetation models and
    // adds the `foliage` control command. SA_FOLIAGE=0: the game's own culling (the wrapper only observes for `foliage track`).
    void install(PS2Runtime &runtime);
    // F2 Image > Distance: graphics.foliage_distance (SA_FOLIAGE_DIST)
    void registerSettings();
    // Percent of the detail distance (100 = as the detail distance); any thread, live from the next frame
    void setPercent(int percent);
    // The current percent (50..300) and whether SA_FOLIAGE=0 switched the feature off for this run
    int percent();
    bool disabledByEnv();
}
