// [sa] Performance profiles for phones and tablets (docs/ANDROID.md "Speed on phones"): Battery, Balanced and High, each
// a set of settings values, and the pick for a device from its GPU's name and its memory. Plain C++ without the game,
// the settings registry or SDL, so tests/profile checks it on a computer (tools/profile_check.py). sa_profile.h applies
// them.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace gtasa::profile
{
    enum Level : int
    {
        kCustom = 0, // none of the three (the player changed something)
        kBattery = 1,
        kBalanced = 2,
        kHigh = 3,
    };

    struct Value
    {
        const char *key; // a settings key (sa.ini)
        int value;
    };

    struct Pick
    {
        Level level = kBalanced;
        std::string reason; // "Adreno 840, 15.2 GB"
    };

    const char *name(Level level);
    // The settings a profile sets; the same keys for every profile.
    const std::vector<Value> &values(Level level);
    // The profile for a device: the GPU's class from its name (the Vulkan / Metal adapter name: "Adreno (TM) 840",
    // "Mali-G715", "Apple M2 GPU"), then capped by the memory (ramMb 0: unknown, no cap).
    Pick recommend(const std::string &gpuName, uint64_t ramMb);

    // External frame generation / scaling (Display > External frame generation; docs/ANDROID.md "Using Lossless Scaling or
    // similar apps"): the settings that give a third-party screen-capture app the steadiest input. A fixed frame rate
    // (30 or 60, `cap`) on the panel's v-sync, none of the game's own in-between frames or upscaler, the original
    // resolution; `hideTouch` also turns the on-screen controls off (a gamepad plays; the top row stays).
    std::vector<Value> extFramegenValues(int cap, bool hideTouch);
}
