// [sa] Game timing: frame-rate cap, pacing and the game's clock (sa_timing.cpp).
#pragma once

#include <cstdint>
#include <string>

class PS2Runtime;

namespace gtasa::timing
{
    constexpr int kCapUnlimited = 0; // setFrameCap(0): no cap (up to the step floor's rate, sa_timing.cpp)
    // [sa] P3: display.frame_cap "Match display" (a stable ini value, not a rate): the window's display mode refresh rate
    // (platform::displayRefreshHz: the mode's rate, not an instantaneous Dynamic Refresh Rate) x kMatchDisplayFactor, a little
    // under the refresh as NVIDIA's Reflex guidance suggests for a frame limit
    constexpr int kCapMatchDisplay = 1;
    constexpr double kMatchDisplayFactor = 0.97;

    // Main thread, after the ELF is loaded: reads SA_TIMING*, hooks RenderWare's flip and CTimer, adds the `timing`
    // control command.
    void install(PS2Runtime &runtime);

    // The game's frame cap: 30 (the PS2's: a flip every 2nd VBlank, the PS2's clock), or 60 / 120 / 144 / 240 /
    // kCapUnlimited (frames paced on the host clock, flipped as they are finished, CTimer on the host clock). Other values
    // go to the nearest of these. Any thread; live.
    void setFrameCap(int fps);
    int frameCap();

    // Game frames (CTimer updates) per second over the last second of host time: the real frame rate, whatever the
    // VBlank rate (any thread).
    double gameFps();

    // [sa jrec] The game time stamp (ns) the current game frame sent to the renderer with its picture (the key the present
    // timeline's rows carry: presentlog stampNs). Game thread, after CTimer::Update. 0 before the first frame.
    int64_t lastFrameStampNs();

    // Called by install: hooks that make frame-rate dependent game logic act as at 30 fps when the step is smaller
    // (sa_timing_physics.cpp). SA_TIMING_PHYS=0: none.
    void installPhysicsFixes(PS2Runtime &runtime);
    // `timing phys [drive|jump|clamp|all 0|1]` (tests): switch the fixes live; answers their state
    std::string physicsCommand(const std::string &args);

    // Called by install: the sky's per-frame animation (cloud rotation, star twinkle) scaled to the step below the
    // 30 fps step (sa_timing_sky.cpp). SA_TIMING_SKY=0: as is.
    void installSkyFixes(PS2Runtime &runtime);
    // `timing sky [0|1|reset]`: switch live; answers the state and the measured rates
    std::string skyCommand(const std::string &args);

    // Called by install: the idle camera's start delay, sway and target retries counted in game time below the 30 fps step
    // (sa_timing_idlecam.cpp). SA_TIMING_IDLECAM=0: as is. `timing idlecam [0|1|reset]`: switch live / the numbers
    void installIdleCamFix(PS2Runtime &runtime);
    std::string idleCamCommand(const std::string &args);

    // Called by install: the script camera's timed moves (0936 / 0920 vector move / track, FOV lerp) computed on the game
    // clock rebased to the move's start, so a long-played save (clock past float's exact range) still moves the camera
    // every frame (sa_timing_scriptcam.cpp). SA_SCRIPTCAM_60=0: as is. `timing scriptcam [0|1|reset]`: switch live / numbers
    void installScriptCamFix(PS2Runtime &runtime);
    std::string scriptCamCommand(const std::string &args);

    // Called by install: CTimeCycle::Update with the PS2's rounding and one-level hysteresis (sa_timecyc.cpp).
    // SA_TIMECYC=0: as is, 1: rounding only, 2: hysteresis only.  `timing timecyc [0..3]`: switch live
    void installTimeCycleFix(PS2Runtime &runtime);
    std::string timecycCommand(const std::string &args);

    // [sa] The timing files' hooks: when the build has the game function at `at`, `orig` = its recompiled function and `fn`
    // replaces it (replaceFunction's answer is not checked); otherwise `orig` stays null. True when hooked.
    template <class Runtime, class Fn>
    bool hookIfFound(Runtime &runtime, uint32_t at, Fn &orig, Fn fn)
    {
        if ((orig = runtime.lookupFunction(at)))
            runtime.replaceFunction(at, fn);
        return orig != nullptr;
    }
}
