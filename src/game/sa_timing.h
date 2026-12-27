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

    // [sa] Script guard observer, before a native command executes: retain a short-lived school failure snapshot.
    void schoolFailure(uint32_t script, uint32_t ip);

    // The game's frame cap: 30 (the PS2's: a flip every 2nd VBlank, the PS2's clock), or 60 / 120 / 144 / 240 /
    // kCapUnlimited (frames paced on the host clock, flipped as they are finished, CTimer on the host clock). Other values
    // go to the nearest of these. Any thread; live.
    void setFrameCap(int fps);
    int frameCap();

    // [sa] Fast forward: up to `times` game frames in the time of one, each as long as at 30 fps (never one long step); 0: off, the player's
    // cap again. Game thread, sa_sceneskip.cpp. False: not on (never with SA_TIMING_PACE=vblank).
    bool setFastForward(int times);

    // [sa] Main thread, every host frame: no more pictures than anybody can see. Minimised, the game runs at 60 fps at most (nothing
    // waits for the display there, V-sync or not: an unlimited game ran as fast as the computer can); in the pause menu without V-sync
    // at the display's refresh rate at most. A lower cap stays. SA_IDLE_CAP=0: no such limit, as before; hidden test runs have none.
    void limitUnseenFrames();

    // Game frames (CTimer updates) per second over the last second of host time: the real frame rate, whatever the
    // VBlank rate (any thread).
    double gameFps();
    // The longest of the same second's frames, in ms (0: none). Any thread.
    double longestFrameMs();

    // Game thread: the time one frame has at the cap (unlimited: at the highest paced rate), and how long the last one waited for its turn
    int64_t framePeriodNs();
    int64_t lastPaceWaitNs();

    // [sa jrec] The game time stamp (ns) the current game frame sent to the renderer with its picture (the key the present
    // timeline's rows carry: presentlog stampNs). Game thread, after CTimer::Update. 0 before the first frame.
    int64_t lastFrameStampNs();

    // Tests (`timing script`): what the pad holds at this moment of the game's clock, the same at every frame rate (report bits
    // and the left stick, -1..1, y down). False: no script runs.
    bool padScript(uint32_t &buttons, float &x, float &y);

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

    // Called by install: the engine sounds of cars and bikes chosen 30 times a game second below the 30 fps step
    // (sa_timing_engine.cpp). SA_TIMING_ENGINE=0: as is. `timing engine [0|1|reset]`: switch live / the numbers
    void installEngineSoundFix(PS2Runtime &runtime);
    std::string engineSoundCommand(const std::string &args);

    // Called by install: the light that runs along the minimap's runway as at 30 fps (sa_timing_radar.cpp).
    // SA_TIMING_RADAR=0: as is. `timing radar [0|1|reset]`: switch live / the numbers
    void installRadarFix(PS2Runtime &runtime);
    std::string radarCommand(const std::string &args);

    // Called by install: dumper beds, dozer blades and forklift forks keep the part of a unit that each frame loses below the 30 fps
    // step (sa_timing_beds.cpp). SA_TIMING_BEDS=0: as is. `timing beds [0|1|reset]`: switch live / the numbers
    void installBedsFix(PS2Runtime &runtime);
    std::string bedsCommand(const std::string &args);

    // Called by install: the water of the fire truck's and the riot tank's hose reaches as far as at 30 fps (sa_timing_hose.cpp).
    // SA_TIMING_HOSE=0: as is. `timing hose [0|1|reset]`: switch live / the numbers
    void installHoseFix(PS2Runtime &runtime);
    std::string hoseCommand(const std::string &args);

    // Called by install: the script camera's timed moves (0936 / 0920 vector move / track, FOV lerp) computed on the game
    // clock rebased to the move's start, so a long-played save (clock past float's exact range) still moves the camera
    // every frame (sa_timing_scriptcam.cpp). SA_SCRIPTCAM_60=0: as is. `timing scriptcam [0|1|reset]`: switch live / numbers
    void installScriptCamFix(PS2Runtime &runtime);
    std::string scriptCamCommand(const std::string &args);

    // Called by install: what the mission scripts count per frame (Supply Lines' fuel, meters, fades, doors, the arcade games,
    // the gym) counted as at 30 fps (sa_timing_scripts.cpp). SA_TIMING_SCRIPTS=0: as is. `timing scripts [0|1|reset]`
    void installScriptsFix(PS2Runtime &runtime);
    std::string scriptsCommand(const std::string &args);

    // Called by install: the clocks of the scripts (TIMERA, TIMERB) and the mission clock on screen keep the part of a millisecond that each
    // frame loses below the 30 fps step (sa_timing_script_ms.cpp). SA_TIMING_SCRIPT_MS=0: as is. `timing clocks [0|1|reset]`
    void installScriptClocksFix(PS2Runtime &runtime);
    std::string scriptClocksCommand(const std::string &args);

    // Called by install: dancing and the lowrider contests: the beat times, half pressed diagonals and the hydraulics' frame counter as
    // at 30 fps (sa_timing_rhythm.cpp). SA_TIMING_BEAT / _CHORD / _HYDRAULICS=0: as is. `timing rhythm ...`: switch live, a test player
    void installRhythmFix(PS2Runtime &runtime);
    void registerRhythmSettings(); // optional lowrider timing assistance
    // the lowrider contest reads the right stick now, and the mouse and the finger are to be it (SA_HOP_DRAG)
    bool hopWantsStick();
    // [sa] Clock stamp of the last dance's beats, once they have stopped (0 outside the short hint window).
    int64_t recentDanceEnd();
    bool danceRuns(); // a dance runs now, its question whether to quit included
    bool danceTakesArrows(); // the dance reads its beats now: arrow keys and D-pad are its steps (SA_DANCE_ARROWS)
    bool danceShowsArrows(); // its steps are drawn as arrows: keyboard, Xbox and Nintendo prompts
    std::string rhythmCommand(const std::string &args);
    // Tests (`timing rhythm bot`): what its player holds now (report bits and the right stick, -1..1, y down). False: nothing.
    bool rhythmPad(uint32_t &buttons, float &x, float &y);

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
