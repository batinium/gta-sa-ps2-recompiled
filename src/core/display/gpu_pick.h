// [sa] Performance profiles for phones and tablets (docs/ANDROID.md "Speed on phones"), the part that knows no game: the levels
// Battery, Balanced and High, the pick for a device from its GPU's name and its memory, the "probably very slow" GPU classes and
// a computer's starting render scale. Plain C++ without a game, the settings registry or SDL, so the launcher (Setup) and
// tests/profile (tools/profile_check.py) use it too. What a level sets is the game's: San Andreas' values are in
// src/game/sa_profile_pick.h, applied by sa_profile.h.
#pragma once

#include <cstdint>
#include <string>

namespace core::profile
{
    enum Level : int
    {
        kCustom = 0, // none of the three (the player changed something)
        kBattery = 1,
        kBalanced = 2,
        kHigh = 3,
    };

    struct Pick
    {
        Level level = kBalanced;
        std::string reason; // "Adreno 840, 15.2 GB"
    };

    const char *name(Level level);
    // The profile for a device: the GPU's class from its name (the Vulkan / Metal adapter name: "Adreno (TM) 840",
    // "Mali-G715", "Apple M2 GPU"), then capped by the memory (ramMb 0: unknown, no cap).
    Pick recommend(const std::string &gpuName, uint64_t ramMb);

    // The GPU is a class we know is low-end (Adreno 610-619, Mali-G31 / G51 / G52 / G57), from its name alone: the memory,
    // software renderers, PowerVR, unknown names and every newer part answer false, though some of them get Battery in
    // `recommend`. The launcher's "probably very slow" note (Setup) asks this; the only run so far is one Mali-G52 MC2, about 5 fps.
    bool isKnownLowEndGpu(const std::string &gpuName);

    // A phone GPU of a family nobody here has tested: Arm Mali / Immortalis (MediaTek, Tensor, older Exynos), Samsung Xclipse, PowerVR.
    // The same rule as DeviceCheck.java's `untested`; Adreno, Apple, software renderers and unknown names answer false.
    bool isUntestedPhoneGpu(const std::string &gpuName);

    // The render scale a new install on a computer starts with (display.scale: 0 Match window, else 2, 3 or 4 times the PS2's
    // 640x448): 2x stretched over a big window looks blurred, Match window costs a 4K picture's pixels. `cardMb`: the graphics
    // card's own memory (0: it shares the computer's). The size: the window's or its screen's, whichever has more pixels (the
    // window may go full screen).
    //   a card with 10 GB or more                       Match window up to 4K, above it 4x
    //   a card with 6 GB or more, Apple M Pro/Max/Ultra Match window up to 2560x1600, above it 4x
    //   a card with 2 GB or more, another Apple M       Match window up to 1920x1200, above it 3x
    //   a chip in the processor, a Steam Deck, unknown  2x
    // `heavy`: a game whose picture costs the graphics chip about twice San Andreas' (GTA Stories): each chip is taken for the row
    // below its own.
    // A computer that should start gently: an Apple M chip that is not a Pro / Max / Ultra (M1 .. M4) with 8 GB of memory or less (ramMb 0:
    // unknown, false). The graphics chip shares the memory with the game, the system and the browser, and a retina picture at 3x or Match
    // window is a lot of pixels for it. startScale answers 2x at most for it (RecompLauncher report, 0.1.2: lag in long grass, M1 / 8 GB).
    bool isGentleStart(const std::string &gpuName, uint64_t ramMb);

    int startScale(const std::string &gpuName, uint64_t cardMb, int windowW, int windowH, bool heavy = false);
}
