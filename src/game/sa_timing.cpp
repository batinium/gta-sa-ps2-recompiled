// [sa] Game timing (SLUS_209.46 v1.03).
//
// How SA paces itself: RenderWare's GS interrupt handler (0x34D598, VBlank start) flips to a finished frame only when
// at least N VBlanks have passed since the last flip (byte 0x6678CC, set once to 2 at engine start: 0x39B510 calls the
// setter 0x34F8F8 with 2). The flip is an entry in RenderWare's DMA queue: the queue processor 0x34D028 stops at it
// (flip pending, gp+0x108F) and only the VBlank handler takes it (DISPFB, then it restarts the queue). The game thread
// stalls when its packet buffer is still queued (0x34DC80), so the game runs at most one frame per 2 VBlanks = 30 fps.
// CTimer::Update (0x27B450) measures each frame from the bus clock (0x27B3B0 -> 0x546A08: TIMER1 + its overflow count,
// 147456 ticks per ms) and computes the step (0x27B5C0: ms / 20, at least 0.5 = 100 fps, at most 3.0;
// m_snTimeInMilliseconds gets at most 300 ms a frame). Game logic therefore already follows measured time.
//
// Every frame cap, 30 too ("host pacing"):
// - the flip limit is 0: a pending flip is taken by the next run of the handler, and as soon as the queue processor
//   stops at a flip the handler is run for it (EeScheduler::dispatchIrqHandler, only that handler: the other VBlank
//   consumers keep the emulated 60 Hz VBlank); each flip ends the GS frame (ps2PresentGameFrame), so frames are shown
//   as the game finishes them, not at VBlanks;
// - CTimer::Update starts each frame at the cap's deadline on the host clock (or at the main loop's tick when it runs at
//   the cap: runtime/ps2_present.h; at 30 the main loop runs at 60 and the deadline is limit_schedule.h's), the emulated
//   clock is brought up to real time there (VBlank events, timers, IOP);
// - CTimer's ticks come from the host clock in whole ms; its step floor of 0.5 (100 fps) is lowered to 50 / maxFps()
//   (above 100 fps the clamped step ran the game fast), and the ped movement branch that broke below 0.5 is bypassed
//   (kAnimMoveByte);
// - the HUD sees a 30 Hz frame counter (its items flash on m_FrameCounter & 4 / & 8).
// A cap of 30 was the PS2's own limit before (flip at the 2nd VBlank or a later one, the game waiting for the renderer at
// each VBlank): a frame that took 35 ms was shown after 50, and the game's and the renderer's time added up, so a device
// that made 40 fps without a limit made 20 with a limit of 30.
// SA_TIMING_PACE=vblank: that VBlank flip limit (cap 60 = a flip at every VBlank; above 60 not possible).
// RenderWare's part (the handler run for a pending flip, the hooks of the handler, the DMA queue and the packet flush) is
// shared with Bully: src/core/rw/flip_pacing.cpp, with San Andreas' addresses and answers handed in by install() here.
//
// [sa] Smooth pacing below the cap (host pacing only):
// - even pacing: a game that cannot keep up with the cap started its frames on the next host tick, so they lasted 1 or 2
//   host frames in turn (judder). Now it runs at cap / k (k = 1..4): each frame starts k host frames after the last.
//   k goes up when frames miss their tick (4 of 30 after 2 of the 30 before), down when the game's own frame time leaves
//   room (p75 below 0.92 of k - 1 host frames; a step down that fails waits twice as long before the next try, to 16 s). Not with an
//   unlimited cap. Off by default (on a loaded machine it lowered the frame rate without less judder):
//   SA_TIMING_EVEN=1 / `timing even 1`.
// - present-time stamps: CTimer gets the time the frame is expected on screen (its start plus the measured start-to-show
//   time, on the host frame grid when the frames keep it) instead of the time it starts, so the game time between two
//   shown frames is the real time between them. Off by default (no judder gain measured): SA_TIMING_STAMP=1 /
//   `timing stamp 1`.
// - each frame's game time goes with it to the renderer (ps2PushGameFrameStamp): the frame interpolation's time line
//   (gsHwSetFrameInterpolation, setting display.frame_interp / SA_INTERP=1, `timing interp 0|1|stats|reset`).
//
// Control command `timing` (hidden-run measurements): fps, host time, CTimer's counters, flips, the player's position and
// the clock; `timing cap 30|60|120|144|240|0`; `timing step <ms>` (tests: every frame exactly <ms> of game time, unpaced;
// 0 = off; needs host pacing); `timing reset` clears the step statistics; `timing trace <frames> [watches]` +
// `timing tracedump <file>`: per-frame trace (traceFrame). SA_PACE_LOG gets S (step, ms) and F (flip) notes. SA_TIMING_LOG=1 prints the
// game's frame rate, step and clock rate every 2 s.
#include "game/sa_ramview.h"
#include "core/guest/whole_call.h"
#include "game/sa_pardraw.h"
#include "game/sa_sceneskip.h"
#include "game/sa_timing.h"
#include "game/sa_timing_hud_core.h"
#include "game/sa_schoolflight_failure.h"
#include "debug/watch.h" // armWatch: the `watch` command
#include "game/sa_unfocused.h"
#include "util/strfmt.h" // sa_str::fmt
#include "game/sa_addr.h" // game addresses (SLUS_209.46)
#include "game/sa_guest.h" // guest RAM readers (load / asFloat)
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "game/sa_overlays.h"

#include "platform/platform.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ee_scheduler.h"
#include "runtime/gs/gs_hw.h"
#include "runtime/gs/gs_hw_host.h" // gsHwFewFrames
#include "runtime/ps2_chain_async.h" // asynchronous chain walk
#include "runtime/ps2_frame_stamp.h"
#include "game/sa_moddraw.h" // chainQueued
#include "core/rw/flip_pacing.h" // RenderWare's flip, shared with Bully
#include "core/timing/host_clock.h" // hostNs
#include "core/timing/limit_schedule.h" // LimitSchedule
#include "runtime/ps2_control.h"
#include "runtime/ps2_memory.h"
#include "runtime/ps2_overlay_table.h"
#include "runtime/ps2_perf.h"
#include "runtime/ps2_present.h"
#include "runtime/ps2_render_worker.h"
#include "render/presenter.h"
#include "settings/settings.h"
#include "rhi/present_log.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>


namespace gtasa::timing
{
    namespace
    {
        // CTimer (gp 0x66B0F0 + 0x924 ..)
        // Byte gp+0x954: cleared by CTimer::Initialise, read only by the ped's animation movement 0x193210, which turns the
        // frame's animation displacement into the target velocity (+0x590 / +0x594) with `if (step < 0.5 && !byte) v *=
        // 0.5; else v *= 1 / step` (0x193948 - 0x1939a0). The `< 0.5` branch never runs on the PS2 (the step floor) and
        // is wrong: below the floor peds moved at 0.5 x step of their speed (walk at 4 ms frames: 0.57 instead of 5.7
        // units/s). Set while the floor is lifted, the `1 / step` path runs for every step (>= 0.5: unchanged).
        // Swimming 0x4699D0 (task, ped): the target velocity is the frame's animation displacement (ped +0x510 / +0x514,
        // per frame, not divided by the step as walking does) blended in with pow(k, step); so the swim speed follows the
        // frame rate, on the PS2 too (at a fixed 4 ms step: 0.12 units/s instead of 2.8 at 33 ms; 60 fps: -30%). With
        // host pacing the displacement is scaled to the PS2's 30 fps step (50/30) for the call. SA_TIMING_SWIM=0: as is.
        // [sa] CCutsceneObject::ProcessControl (CUTSCENE.NM overlay, vtable 0x663010 slot +0x30) moves a cutscene character
        // or prop by the root motion its animation extracted into m_vecMoveSpeed (+0x44) this frame: `speed *= step < 0.5 ?
        // 2.0 : 1 / step` (0x890430 - 0x8904AC), then position += speed * step (ApplyMoveSpeed). The `< 0.5` branch never
        // runs on the PS2 (the step floor) and is wrong: below 0.5 an object moved 2 x step of its root motion (0.8 at
        // 125 fps, 0.4 at 250 fps) and drifted from its place for the rest of the scene (the intro: CJ and his suitcase
        // floating above the airport floor). Not attached (+0x17C 0) and 0 < step < 0.5: the speed is divided by 2 x step
        // first, so the branch's x 2 leaves speed / step and the object moves exactly its root motion. SA_TIMING_CUTOBJ=0
        // / `timing cutobj 0`: as is.
        constexpr uint32_t kCutObjAttachedTo = 0x17Cu, kPhysMoveSpeed = 0x44u;
        constexpr uint32_t kPedAnimShiftX = 0x510u, kPedAnimShiftY = 0x514u;
        constexpr uint64_t kTicksPerMs = 147456u;          // 0x66BA6C, set by CTimer::Initialise 0x27B3C0
        // the HUD's draw (addr::kFnHudDraw): its items flash on m_FrameCounter & 4 / & 8 (0x2A9940, 0x2AC760, 0x2AD960 ..)
        // RenderWare (sky): flip limit, VBlank handler, DMA queue (gp = 0x66B0F0, the handler's own gp is the same)
        // player and clock (sa_trainer.cpp)

        // The highest paced rate and the step floor that goes with it (1.0 = 20 ms): an unlimited cap paces at this rate.
        // SA_TIMING_MAX_FPS=<n> changes both.
        double maxFps()
        {
            static const double fps = [] {
                const double v = sa_env::doubleOr("SA_TIMING_MAX_FPS", 500.0);
                return std::clamp(v, 100.0, 2000.0);
            }();
            return fps;
        }
        float minStep() { return static_cast<float>(50.0 / maxFps()); }

        PS2Runtime *g_runtime = nullptr;
        gtasa::RamPtr g_ram; // game/sa_ramview.h
        PS2Runtime::RecompiledFunction g_origUpdate = nullptr, g_origSetFlip = nullptr, g_origHud = nullptr, g_origTicks = nullptr,
                                       g_origStep = nullptr, g_origFlip = nullptr, g_origQueue = nullptr, g_origFlush = nullptr,
                                       g_origSwim = nullptr, g_origCutObj = nullptr;
        std::atomic<bool> g_cutObjFix{true};
        std::atomic<uint64_t> g_cutObjFixed{0};
        int g_clockMode = 0;  // SA_TIMING_CLOCK: 0 auto (host unless the cap is 30 with SA_TIMING_PACE=vblank), 1 ps2 (no hook), 2 host
        bool g_vblankPace = false; // SA_TIMING_PACE=vblank: the flip limit only (cap 60 at most)
        std::atomic<int> g_cap{30};
        std::atomic<bool> g_rwSet{false}; // the game has set the flip limit (RenderWare is up)
        std::atomic<int> g_idleFps{0};    // limitUnseenFrames: the highest rate just now (0: no limit)
        std::atomic<int64_t> g_appliedMilli{-1}; // the pacing applyPresentRate set up last (fps x 1000, -1 = VBlank)

        // step statistics since the last `timing reset` (game thread writes, control thread reads)
        std::atomic<uint64_t> g_updates{0};
        std::atomic<double> g_stepSum{0.0}, g_stepMin{1e9}, g_stepMax{0.0};
        std::atomic<uint64_t> g_flips{0}, g_lifted{0}; // (the flips raised: core::rw::flip::raisedCount)
        // Tests: every frame exactly this many ms of game time, unpaced (`timing step <ms>`, SA_TIMING_STEP_MS; 0 = off).
        // Rates per game second at any step whatever the host manages (the game then runs faster or slower than real
        // time).
        std::atomic<int> g_fixedMs{0};
        std::atomic<int> g_jitterMs{0}, g_jitterEvery{0}; // [sa] `timing jitter <ms> <every>`: with a fixed step, every N-th frame lasts <ms> (measurements: uneven frames)
        // [sa] Fast forward (setFastForward, scenes: sa_sceneskip.h): up to g_ffTimes frames of kFfFrameMs in the real time of one, each a
        // whole game frame as at 30 fps. A device that takes longer for one gets longer ones (kFfFrameMsMost), so it is never slower than real time.
        constexpr int kFfFrameMs = 33, kFfFrameMsMost = 50;
        std::atomic<int> g_ffTimes{0};
        int g_ffMs = 0;           // this frame's (game thread); 0: no fast forward
        int64_t g_ffStartNs = 0;  // the last frame's start
        int fixedMs() // what every frame lasts; 0: the clock decides
        {
            const int test = g_fixedMs.load(std::memory_order_relaxed);
            return test > 0 ? test : g_ffMs;
        }
        uint64_t g_fixedClockMs = 0; // the fixed-step clock, advanced at each CTimer::Update (game thread)

        // even pacing and present-time stamps (see the top of the file); game thread unless atomic
        std::atomic<bool> g_evenOn{false}, g_stampOn{false}; // opt-in: no judder gain measured yet (see the top of the file)
        struct EvenPace
        {
            int k = 1;
            int64_t lastStart = 0;
            int n = 0, misses = 0, lastMisses = 0;
            float busy[30] = {};
            int64_t lastDown = 0, cooldown = 2000000000ll, until = 0;
            double fps = 0.0; // the paced rate it was found at (another cap: start over)
        } g_even;
        std::atomic<int> g_evenK{1};
        std::atomic<uint64_t> g_evenUps{0}, g_evenDowns{0};
        int64_t g_frameStartNs = 0, g_frameStampNs = 0, g_lastPredNs = 0, g_latencyNs = 0, g_clockNs = 0;
        int g_lastPredK = 0;
        bool g_inUpdate = false;
        // [sa] step smoothing (SA_STEP_SMOOTH=0 off): the host time of this Update's tick read (ns since the clock's start), whole-ms free
        int64_t g_exactNs = 0, g_exactPrevNs = -1;
        bool g_exactSet = false;
        std::atomic<bool> g_stepSmooth{true};
        // [sa] CJSPASM: CTimer::Update with EE checkpoints deferred (SA_TIMER_ATOMIC=0 off); updates still cut short (diagnostic)
        std::atomic<bool> g_timerAtomic{true};
        std::atomic<bool> g_stampsKept{true}; // ps2_frame_stamp.h; SA_STAMPS_KEPT=0 / `timing stamps 0`: as before
        std::atomic<uint64_t> g_timerCut{0};
        std::atomic<uint64_t> g_stepSmoothed{0};

        // the real frame rate: CTimer updates in the last second (ring of host times)
        constexpr int kFpsRing = 1024;
        std::mutex g_fpsMutex;
        uint64_t g_fpsTimes[kFpsRing] = {};
        int g_fpsHead = 0, g_fpsCount = 0;

        // Per-frame trace (`timing trace <frames> [watch,...]`, `timing tracedump <file.csv>`): for each game frame its
        // host time, game time, step, the player's (or his vehicle's) position and speed, and up to 24 watched floats
        // (`p:<off>` the ped, `v:<off>` his vehicle (the ped when on foot), `m:<off>` that one's matrix, `a:<addr>` absolute; hex).
        // `timing script <ms>:<buttons>:<left x>:<left y>,...`: what the pad holds from that game time on, counted from the start of
        // the next trace (report bits as in `padhold`, sticks -1..1, y down), so a run gets the same input at every step. Its answer
        // is the newest frame of a running trace, and `timing hold <ms>` lets the game wait (2 s at most) for a new script when the last
        // is that old in game time: a driver outside the game then decides equally often at every step and on every computer.
        // Measurements only.
        constexpr size_t kTraceWatches = 24;
        struct TraceRec
        {
            uint64_t ns;
            uint32_t timeMs;
            float step;
            float pos[3], vel[3], w[kTraceWatches];
            uint8_t inVeh;
        };
        struct TraceWatch
        {
            char base;
            uint32_t off;
        };
        std::mutex g_traceMutex;
        std::vector<TraceRec> g_trace;
        std::atomic<size_t> g_traceWant{0};
        struct PadStep
        {
            uint32_t ms, buttons;
            float x, y;
        };
        std::vector<PadStep> g_padScript; // g_traceMutex
        std::atomic<bool> g_padScriptOn{false};
        std::atomic<uint32_t> g_padScriptHold{0};
        uint32_t g_padScriptStart = 0; // the game time of the trace's first frame, 0: not begun (g_traceMutex)
        std::vector<TraceWatch> g_traceWatch;
        // SA_TIMING_DIAG=1: `timing forcelog <frames>` logs every ApplyMoveForce (0x24C580) / force-at-point (0x24C7C0) on
        // the player's vehicle (or ped): frame, step, caller, the speed change along the entity's right / forward / up
        // axes; `timing forcedump <file>` writes it. Diagnostics (which code changes the speed how much per step).
        struct ForceRec
        {
            uint32_t frame, ra;
            float step, dv[4];
        };
        std::vector<ForceRec> g_force;
        std::atomic<uint32_t> g_forceFrames{0}, g_forceTarget{0};
        uint32_t g_forceFrame = 0;
        PS2Runtime::RecompiledFunction g_origMoveForce = nullptr, g_origPointForce = nullptr, g_origWheel = nullptr;
        std::string g_pendingWatch; // `timing watch <spec>`: armed on the game thread at the next frame (g_traceMutex)

        using core::timing::hostNs;
        // [sa] bugs3: bound inSpan (was `a + 4 <= PS2_RAM_SIZE`, which wraps for a >= 0xFFFFFFFC); wrF had no bound or null check
        uint32_t rd32(uint32_t a) { return sa_guest::load<uint32_t>(g_ram, a, sa_guest::inSpan(a, 4)); }
        float rdF(uint32_t a) { return sa_guest::asFloat(rd32(a)); }
        void wrF(uint32_t a, float f) { sa_guest::store(g_ram, a, sa_guest::inSpan(a, 4), f); }
        using sa_str::fmt; // printf into a std::string (util/strfmt.h); the default cap 1024 is this file's old buffer

        int normalizeCap(int fps)
        {
            if (fps <= 0)
                return kCapUnlimited;
            if (fps == kCapMatchDisplay) // [sa] P3: the display's refresh rate x 0.97 (whole fps, at least 30)
            {
                const double hz = platform::displayRefreshHz();
                return std::max(30, static_cast<int>(hz * kMatchDisplayFactor));
            }
            static const int kCaps[] = {30, 60, 90, 120, 144, 165, 180, 240}; // [sa] P3: 90 / 165 / 180 added
            int best = 30;
            for (int c : kCaps)
                if (std::abs(c - fps) < std::abs(best - fps))
                    best = c;
            return best;
        }

        // host pacing: frames paced on the host clock and flipped as they are finished (see the top of the file)
        bool hostPaced() { return !g_vblankPace; }
        // the paced rate: the cap, unlimited = maxFps()
        double effectiveFps()
        {
            if (const int times = g_ffTimes.load(std::memory_order_relaxed); times > 0 && hostPaced())
                return std::min(1000.0 / kFfFrameMs * times, maxFps());
            const int cap = g_cap.load(std::memory_order_relaxed);
            const double fps = cap == kCapUnlimited ? maxFps() : std::min<double>(cap, maxFps());
            const int idle = g_idleFps.load(std::memory_order_relaxed);
            return idle > 0 ? std::min<double>(fps, idle) : fps;
        }
        uint8_t flipLimit()
        {
            if (hostPaced())
                return 0u;
            return g_cap.load(std::memory_order_relaxed) == 30 ? 2u : 1u;
        }

        // SA_TIMING_FLOOR=0: CTimer's step floor of 0.5 kept with host pacing (above 100 fps the game then runs fast)
        bool floorLifted()
        {
            static const bool lift = sa_env::defaultOn("SA_TIMING_FLOOR");
            return lift;
        }

        // The main loop's rate and how frames reach the screen. Host pacing: the main loop runs at the cap (at least 60)
        // and shows every game frame; the frames end at the flips, and start at the main loop's ticks when it runs at the cap.
        // Otherwise as before (60 Hz loop, frames end at VBlanks).
        constexpr double kMinLoopFps = 60.0;
        void applyPresentRate()
        {
            const bool host = hostPaced();
            const double fps = host ? effectiveFps() : 0.0;
            const int64_t milli = host ? static_cast<int64_t>(fps * 1000.0) : -1;
            if (g_appliedMilli.exchange(milli, std::memory_order_relaxed) == milli)
                return;
            static const bool tickPace = sa_env::defaultOn("SA_TIMING_HOSTTICK");
            const bool ticks = tickPace && fps >= kMinLoopFps && g_ffTimes.load(std::memory_order_relaxed) == 0;
            ps2SetPresentOnGameFrames(host);
            gsHwSetShowEveryFrame(host);
            gsHwPauseInterpolation(host && fps < kMinLoopFps);
            platform::setFrameRate(std::max(kMinLoopFps, fps), host && fps < kMinLoopFps);
            ps2SetHostPacedFrames(host && ticks);
            if (!host && g_runtime)
                g_runtime->eeScheduler().setGuestChargeShift(0);
            std::fprintf(stderr, "[timing] pacing: %s\n", host ? fmt("host clock, %.0f fps%s", fps, ticks ? " (main loop ticks)" : "").c_str()
                                                              : "VBlank flip limit");
        }

        // 0x34F8F8 (n): the flip limit, written as the cap wants (the game asks for 2)
        PS2_GUEST_CC void setFlipVBlanks(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t asked = GPR_U32(ctx, 4) & 0xFFu;
            if (asked == 2u)
            {
                SET_GPR_U32(ctx, 4, flipLimit());
                g_rwSet.store(true, std::memory_order_relaxed);
            }
            std::fprintf(stderr, "[timing] flip limit: game asked %u VBlanks, set %u\n", asked, GPR_U32(ctx, 4) & 0xFFu);
            g_origSetFlip(rdram, ctx, runtime);
        }

        // RenderWare's flip (core::rw::flip, installed with these answers): host pacing takes a pending flip at once
        bool mayRaiseFlip() { return hostPaced() && g_rwSet.load(std::memory_order_relaxed); }

        // 0x34D598, the VBlank handler: a flip it took ends the GS frame (host pacing: frames are shown at their flips).
        // It reads GS CSR for the field bit; that read waits for the render worker to finish every queued GS job (for
        // FINISH / SIGNAL), which right after a frame's flip is that whole frame: the game thread would wait for the
        // renderer each frame (game + render time in series, 57% of the game thread at 60 fps in Jefferson). With host
        // pacing the read takes the bit without the wait (the frame end posted at the flip is ordered after the frame's
        // GS work in the render worker's queue anyway). SA_TIMING_CSR_FENCE=1: the wait kept.
        bool flipCsrNoFence()
        {
            static const bool fence = sa_env::is1("SA_TIMING_CSR_FENCE");
            return !fence && hostPaced();
        }
        // the handler took a flip (core shows the frame after this when host paced)
        void flipTaken()
        {
            g_flips.fetch_add(1, std::memory_order_relaxed);
            if (present::paceLogOn())
                present::paceNote('F', rd32(addr::kTimerMs));
        }
        // ... else, VBlank pacing: the flip noted for the frame stamps
        void flipAtVBlank()
        {
            if (g_stampsKept.load(std::memory_order_relaxed))
                ps2NoteVBlankFlip();
        }

        // [sa] The VIF1 chains in the DMA queue that are not kicked yet. One may wait for the chain before it while the game goes
        // on, so what the PC model drawer needs to know of the game is noted as soon as a chain is there.
        void noteQueuedChains(const uint8_t *rdram)
        {
            const auto word = [&](uint32_t a) {
                uint32_t v;
                std::memcpy(&v, rdram + (a & PS2_RAM_MASK & ~3u), 4);
                return v;
            };
            uint32_t at = word(addr::kDmaQueueRead);
            const uint32_t end = word(addr::kDmaQueueWrite);
            for (int n = 0; at != end && n < 4096; ++n) // (the processor's own loop, 0x34D144)
            {
                const uint32_t kind = word(at), address = word(at + 4u);
                if ((kind & 0xFFu) == 0x7Fu) // the queue goes on at `address`
                {
                    at = address;
                    continue;
                }
                const bool both = (kind & 0xFFu) == 0x21u; // a VIF1 chain and the GIF channel's, two entries
                if (both || ((kind & 0xFFu) == 1u && (kind & 0x300u)))
                    sa::moddraw::chainQueued(address);
                at += both ? 16u : 8u;
            }
        }

        // 0x34D028, the DMA queue processor (core::rw::flip runs it, then raises a flip it stopped at unless SA_PARDRAW's
        // drawing thread takes it): the chains first
        void beforeDmaQueue(uint8_t *rdram) { noteQueuedChains(rdram); }

        // [sa] The asynchronous chain walk (ps2_chain_async.h; PS2X_CHAIN_ASYNC): the DMA of a kicked chain ends when its walk
        // does, and the game goes on until then. Where the game would wait for that DMA anyway, or sleep while its flip still
        // needs it, the walk in flight is waited for and the chains kicked until then are walked at once.
        bool g_dmaBeforeSleep = false;       // timerUpdate: sent back to the scheduler, the pacing wait comes next
        bool g_inFlush = false;              // packetFlush has not come back (it may have been unwound at a checkpoint) ...
        uint8_t g_flushHalf = 0;             // ... and waits as long as this half is the one being filled
        void settleRasterLocks();
        bool g_sideInFlush = false;          // the same of SA_PARDRAW's drawing thread
        bool walkChainNow()
        {
            if (t_ps2SideThread)
                return g_sideInFlush;
            settleRasterLocks();
            return g_dmaBeforeSleep || pardraw::handsOver() || (g_inFlush && g_ram && g_ram[addr::kPacketHalf] == g_flushHalf);
        }

        // [sa] Textures the game writes in place. RenderWare counts a raster's references from the chains (the Sky extension's first
        // word, up in 0x3674C8, down by a DMA queue entry when the DMA is done): a raster is freed (0x355848) and its memory moved
        // (0x244130) only at 0. Its lock does not look at them, and the PS2 got away with it: the rain's and the goggles' grain
        // (0x51A7E0) writes 4,096 new alphas into a texture the last frame's chain refers to. All pixels and palettes of a raster that
        // exists already are written between lock and unlock, or by the two themselves (they reorder the pixels in place), so that is
        // where the walk in flight is waited for; a chain kicked in between is walked at the kick (ps2chain::beginTextureWrite).
        struct RasterLock
        {
            PS2Runtime::RecompiledFunction orig = nullptr;
        };
        RasterLock g_rasterLock, g_rasterUnlock, g_paletteLock, g_paletteUnlock;
        struct UnsettledLock // the call was unwound at a checkpoint and goes on without its hook: the raster's flags tell when it is over
        {
            uint32_t raster;
            bool palette, unlock;
        };
        std::vector<UnsettledLock> g_unsettledLocks; // game thread
        uint32_t lockKey(uint32_t raster, bool palette) { return raster | (palette ? 1u : 0u); }
        void dropUnsettled(uint32_t raster, bool palette)
        {
            std::erase_if(g_unsettledLocks, [&](const UnsettledLock &l) { return l.raster == raster && l.palette == palette; });
        }
        void settleRasterLocks()
        {
            std::erase_if(g_unsettledLocks, [](const UnsettledLock &l) {
                const uint32_t flags = g_ram ? g_ram[(l.raster + addr::kRasterLockFlags) & PS2_RAM_MASK] : 0xFFu;
                const uint32_t read = l.palette ? 8u : 2u, written = l.palette ? 0x10u : 4u;
                const bool over = l.unlock ? (flags & (read | written)) == 0u : (flags & (read | written)) == read; // (a lock to write stays open)
                if (over)
                    ps2chain::endTextureWrite(lockKey(l.raster, l.palette));
                return over;
            });
        }
        template <RasterLock &L, bool Palette, bool Unlock>
        PS2_GUEST_CC void rasterLockHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ps2IsSide(runtime)) // SA_PARDRAW's drawing thread: its own walk only
            {
                ps2chain::waitAsyncWalk();
                return L.orig(rdram, ctx, runtime);
            }
            const uint32_t raster = GPR_U32(ctx, 5), mode = GPR_U32(ctx, 6), ra = GPR_U32(ctx, 31), key = lockKey(raster, Palette);
            dropUnsettled(raster, Palette);
            ps2chain::beginTextureWrite(key);
            struct Call // left at a checkpoint or by the scheduler's exception
            {
                uint32_t raster;
                bool finished = false;
                ~Call()
                {
                    if (!finished)
                        g_unsettledLocks.push_back({raster, Palette, Unlock});
                }
            } call{raster};
            L.orig(rdram, ctx, runtime);
            call.finished = !g_checkpointUnwind && ctx->pc == ra;
            if (call.finished && (Unlock || !(mode & 1u) || GPR_U32(ctx, 2) == 0u)) // (locked to read, or not locked: nobody writes)
                ps2chain::endTextureWrite(key);
        }
        using core::rw::flip::finishChainWalk;

        // 0x34DC80, packet buffer flush: it waits for the other buffer, which waits for a pending flip (core::rw::flip raises
        // that first, then runs these around the original). SA_PARDRAW's drawing thread runs it here (the marks of
        // beforePacketFlush / afterPacketFlush are the game thread's)
        bool sideFlush(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (!ps2IsSide(runtime))
                return false;
            finishChainWalk(rdram, runtime);
            g_sideInFlush = true;
            g_origFlush(rdram, ctx, runtime);
            noteQueuedChains(rdram);
            g_sideInFlush = false;
            return true;
        }
        // [sa] The flush below a hook that holds the checkpoints back (callWhole, CheckpointDefer): the handlers it waits for would never
        // run. A car taken away with its number plate in a packet on its way (0x1C5D80 .. 0x355848) stood still for good. So the handlers
        // run here, before the flush looks; nothing else of the game runs in between (core::rw::flip::runHeldHandlers). SA_WAITS_IN_HOOKS=0: not.
        void waitInHook(uint8_t *rdram, PS2Runtime *runtime)
        {
            static const bool on = sa_env::defaultOn("SA_WAITS_IN_HOOKS");
            if (on && !pardraw::g_deferredRuns) // (deferred runs: ownInterrupts, sa_pardraw.cpp)
                core::rw::flip::runHeldHandlers(rdram, runtime, {addr::kPacketQueueNext, addr::kPacketQueueEnd, addr::kPacketQueueWaits});
        }
        void beforePacketFlush(uint8_t *rdram, PS2Runtime *runtime)
        {
            finishChainWalk(rdram, runtime); // (it spins on the DMA queue otherwise, the emulated clock running ahead)
            waitInHook(rdram, runtime);
            g_flushHalf = rdram[addr::kPacketHalf];
            g_inFlush = true;
        }
        // for the test `heldflush`: the count of a raster in the texture cache that a packet uses now
        const uint32_t *usedRaster(const uint8_t *rdram)
        {
            const auto word = [&](uint32_t a) { return sa_guest::load<uint32_t>(rdram, a & PS2_RAM_MASK, (a & PS2_RAM_MASK) < PS2_RAM_SIZE - 4u); };
            const uint32_t entries = word(addr::kTexCache + addr::kTexCacheEntries), ext = word(addr::kTexCacheExt);
            for (uint32_t i = 0, n = std::min(word(addr::kTexCache + addr::kTexCacheAll), 4096u); entries && i < n; ++i)
                if (const uint32_t raster = word(entries + i * addr::kTexCacheEntrySize); raster >= addr::kGuestRamLow && !(raster & 0x0F000003u))
                    if (const uint32_t uses = word(raster + ext); uses != 0u && uses < 64u)
                        return reinterpret_cast<const uint32_t *>(rdram + ((raster + ext) & PS2_RAM_MASK));
            return nullptr;
        }
        void afterPacketFlush(uint8_t *rdram)
        {
            noteQueuedChains(rdram); // [sa] the queue processor was not called for it when a chain is on its way
            if (!g_checkpointUnwind)
                g_inFlush = false;
        }

        void noteFrame(uint64_t now)
        {
            std::lock_guard<std::mutex> lock(g_fpsMutex);
            g_fpsTimes[g_fpsHead] = now;
            g_fpsHead = (g_fpsHead + 1) % kFpsRing;
            g_fpsCount = std::min(g_fpsCount + 1, kFpsRing);
        }

        // Even pacing (see the top of the file), at the start of a game frame. ticks: the main loop's tick was just taken -
        // more are waited for until k host frames have passed since the last frame started. Returns k (the deadline
        // pacing multiplies its period by it). `entry`: when the game reached the start of this frame.
        int evenPace(int64_t entry, bool ticks)
        {
            EvenPace &e = g_even;
            if (!g_evenOn.load(std::memory_order_relaxed) || g_cap.load(std::memory_order_relaxed) == kCapUnlimited)
            {
                e = EvenPace{};
                g_evenK.store(1, std::memory_order_relaxed);
                return 1;
            }
            const double P = 1e9 / effectiveFps();
            if (e.fps != effectiveFps())
            {
                e = EvenPace{};
                e.fps = effectiveFps();
            }
            if (ticks && e.k > 1 && e.lastStart)
                while (static_cast<double>(static_cast<int64_t>(hostNs()) - e.lastStart) < (e.k - 0.5) * P &&
                       static_cast<int64_t>(hostNs()) - entry < 250000000ll)
                    if (!ps2WaitHostTick())
                        break;
            const int64_t now = static_cast<int64_t>(hostNs());
            if (e.lastStart && now - e.lastStart < 500000000ll)
            {
                e.busy[e.n] = static_cast<float>((entry - e.lastStart) / P);
                if (static_cast<double>(now - e.lastStart) > (e.k + 0.5) * P)
                    ++e.misses;
                if (++e.n == 30)
                {
                    // up: frames missed their start in two windows running (a load spike is not enough); down: the
                    // game's own frame time (p75) fits k - 1 host frames with a little room
                    if (e.misses >= 4 && e.lastMisses >= 2 && e.k < 4)
                    {
                        ++e.k;
                        g_evenUps.fetch_add(1, std::memory_order_relaxed);
                        if (e.lastDown && now - e.lastDown < 3000000000ll) // the step down did not hold: wait longer
                            e.cooldown = std::min<int64_t>(e.cooldown * 2, 16000000000ll);
                        e.until = now + e.cooldown;
                        std::fprintf(stderr, "[timing] even pacing: %.0f fps (cap / %d)\n", effectiveFps() / e.k, e.k);
                    }
                    else if (e.k > 1 && e.misses == 0 && now >= e.until)
                    {
                        std::sort(e.busy, e.busy + 30);
                        if (e.busy[22] < 0.92f * (e.k - 1))
                        {
                            --e.k;
                            e.lastDown = now;
                            g_evenDowns.fetch_add(1, std::memory_order_relaxed);
                            std::fprintf(stderr, "[timing] even pacing: %.0f fps (cap / %d)\n", effectiveFps() / e.k, e.k);
                        }
                    }
                    e.lastMisses = e.misses;
                    e.n = e.misses = 0;
                }
            }
            e.lastStart = now;
            g_evenK.store(e.k, std::memory_order_relaxed);
            return e.k;
        }

        // Present-time stamp of the frame starting now (see the top of the file): the game time CTimer gets
        void stampFrame(bool host)
        {
            const int64_t start = static_cast<int64_t>(hostNs());
            g_frameStartNs = start;
            if (!host || !g_stampOn.load(std::memory_order_relaxed) || fixedMs() > 0)
            {
                g_frameStampNs = start;
                g_lastPredNs = 0;
                return;
            }
            const int64_t lat = gsHwStartToShowNs();
            if (lat > 0 && lat < 200000000ll)
                g_latencyNs = g_latencyNs ? g_latencyNs + (lat - g_latencyNs) / 16 : lat;
            const int64_t raw = start + g_latencyNs;
            const int k = g_evenK.load(std::memory_order_relaxed);
            int64_t P = ps2HostFramePeriodNs();
            if (P <= 0)
                P = static_cast<int64_t>(1e9 / effectiveFps());
            int64_t pred = raw;
            if (g_lastPredNs && k == g_lastPredK && g_cap.load(std::memory_order_relaxed) != kCapUnlimited)
            {
                // the next point of the host frame grid k frames on, as long as the frames keep to it
                const int64_t grid = g_lastPredNs + k * P;
                if (std::llabs(grid - raw) < P / 2)
                    pred = grid;
            }
            pred = std::max<int64_t>(pred, g_lastPredNs + 1000000); // [android] int64_t is long there, not long long
            g_lastPredNs = pred;
            g_lastPredK = k;
            g_frameStampNs = pred;
        }

        int64_t g_paceWaitNs = 0; // game thread: how long the last frame waited for its turn (paceFrame)
        uint64_t g_heldNs = 0; // game thread: time the game was held (sa_unfocused.h), not yet taken off the game's clock
        core::timing::LimitSchedule g_schedule; // paceFrame's own deadlines (no main loop ticks)

        // [sa] whether paceFrame would wait now (game thread, host pacing)
        bool paceWouldWait()
        {
            if (unfocused::holdWanted())
                return true;
            if (g_fixedMs.load(std::memory_order_relaxed) > 0)
                return false;
            const int ticks = g_ffMs > 0 ? -1 : ps2HostTickState();
            if (ticks >= 0)
                return ticks == 0 || (g_evenOn.load(std::memory_order_relaxed) && g_even.k > 1);
            return g_schedule.wouldWait(hostNs(), static_cast<uint64_t>(1e9 / effectiveFps()));
        }

        // SA_TEST_SLOW_MS=<game>,<render>,<show>: a slow device for tests: each frame the game, the renderer behind it and the main
        // thread's new picture take that much longer (ms)
        struct SlowDevice
        {
            float game = 0.0f, render = 0.0f, show = 0.0f;
        };
        const SlowDevice &slowDevice()
        {
            static const SlowDevice slow = [] {
                SlowDevice d;
                if (const char *e = sa_env::nonEmpty("SA_TEST_SLOW_MS"))
                    std::sscanf(e, "%f,%f,%f", &d.game, &d.render, &d.show);
                return d;
            }();
            return slow;
        }
        void slowBy(float ms)
        {
            if (ms > 0.0f)
                platform::delayPrecise(static_cast<uint64_t>(ms * 1e6f));
        }

        // Host pacing, at the start of each game frame: wait for the cap's deadline (or the main loop's tick), then bring
        // the emulated clock up to real time.
        void paceFrame(PS2Runtime *runtime)
        {
            if (static_cast<int64_t>(effectiveFps() * 1000.0) != g_appliedMilli.load(std::memory_order_relaxed))
                applyPresentRate();
            const int64_t entry = static_cast<int64_t>(hostNs());
            if (g_fixedMs.load(std::memory_order_relaxed) > 0)
                g_schedule.reset(); // fixed step: unpaced
            else if (g_ffMs <= 0 && ps2WaitHostTick())
            {
                g_schedule.reset();
                evenPace(entry, true);
            }
            else
            {
                const uint64_t period = static_cast<uint64_t>(1e9 / effectiveFps() * evenPace(entry, false));
                const uint64_t now = hostNs(), deadline = g_schedule.start(now, period);
                if (deadline > now)
                {
                    ps2perf::PhaseScope waiting(ps2perf::Phase::Wait);
                    platform::delayPrecise(deadline - now);
                    g_schedule.settle(gsHwFrameWaitedNs(), static_cast<uint64_t>(1e9 / kMinLoopFps), period);
                }
            }
            g_paceWaitNs = static_cast<int64_t>(hostNs()) - entry;
            // emulated time follows real time (it advances only as guest code runs otherwise); guest work charged at a
            // quarter of its estimate, topped up here (at the full estimate the clock runs ahead above ~100 fps and the
            // EE is held at each VBlank). SA_TIMING_CHARGE_SHIFT=<n>: 1/2^n.
            static const uint32_t shift = [] {
                return static_cast<uint32_t>(sa_env::intOr("SA_TIMING_CHARGE_SHIFT", 2));
            }();
            EeScheduler &scheduler = runtime->eeScheduler();
            scheduler.setGuestChargeShift(shift);
            scheduler.syncToRealTime(static_cast<uint64_t>(0.2 * static_cast<double>(EeScheduler::kEeClockHz))); // a longer hitch is forgiven
        }

        // the player's ped and, when he is in one, his vehicle (0 = none)
        void playerEntities(uint32_t &ped, uint32_t &veh)
        {
            ped = rd32(addr::kPlayersPed);
            veh = 0;
            if (ped < addr::kGuestRamLow || ped >= PS2_RAM_SIZE - 0x600u)
            {
                ped = 0;
                return;
            }
            const uint32_t v = rd32(ped + 0x5CCu);   // m_pMyVehicle (kept after getting out)
            const bool inVeh = rd32(ped + 0x4A4u) & 0x100u; // bInVehicle
            if (inVeh && v >= addr::kGuestRamLow && v < PS2_RAM_SIZE - 0x800u)
                veh = v;
        }
        void entityPos(uint32_t e, float pos[3])
        {
            const uint32_t mat = rd32(e + 0x14u);
            const uint32_t at = (mat >= addr::kGuestRamLow && mat < PS2_RAM_SIZE - 0x40u) ? mat + 0x30u : e + 0x4u;
            for (int i = 0; i < 3; ++i)
                pos[i] = rdF(at + 4u * i);
        }

        /** One frame of the trace as a line of its csv file (under g_traceMutex). */
        std::string traceLine(const TraceRec &r)
        {
            std::string line = fmt("%llu,%u,%.6f,%u,%.5f,%.5f,%.5f,%.6f,%.6f,%.6f", static_cast<unsigned long long>(r.ns), r.timeMs, r.step, r.inVeh,
                                   r.pos[0], r.pos[1], r.pos[2], r.vel[0], r.vel[1], r.vel[2]);
            for (size_t i = 0; i < g_traceWatch.size() && i < kTraceWatches; ++i)
                line += fmt(",%.9g", r.w[i]);
            return line;
        }
        void traceFrame(uint64_t now)
        {
            std::lock_guard<std::mutex> lock(g_traceMutex);
            if (g_trace.size() >= g_traceWant)
                return;
            if (!g_padScriptStart)
                g_padScriptStart = rd32(addr::kTimerMs);
            TraceRec r{};
            r.ns = now;
            r.timeMs = rd32(addr::kTimerMs);
            r.step = rdF(addr::kTimerTimeStep);
            uint32_t ped, veh;
            playerEntities(ped, veh);
            const uint32_t moving = veh ? veh : ped;
            r.inVeh = veh ? 1 : 0;
            if (moving)
            {
                entityPos(moving, r.pos);
                for (int i = 0; i < 3; ++i)
                    r.vel[i] = rdF(moving + 0x44u + 4u * i);
            }
            for (size_t i = 0; i < g_traceWatch.size() && i < kTraceWatches; ++i)
            {
                const TraceWatch &w = g_traceWatch[i];
                const uint32_t base = w.base == 'a' ? 0u : w.base == 'p' ? ped : w.base == 'm' ? (moving ? rd32(moving + 0x14u) : 0u) : moving;
                if (w.base == 'a' || base)
                    r.w[i] = rdF(base + w.off);
            }
            g_trace.push_back(r);
        }
        // Passive aircraft history for F9. Sample at 10 Hz, retain at most five seconds, and never write files during play.
        // Gas is the game's pedal value, not an engine-power measurement. Gear and engine power are not yet verified.
        using schoolflight::FlightSample;
        using schoolflight::SchoolSample;
        constexpr size_t kFlightSamples = 50;
        std::array<FlightSample, kFlightSamples> g_flight{};
        std::mutex g_flightMutex;
        size_t g_flightHead = 0, g_flightCount = 0;
        uint32_t g_flightVehicle = 0, g_flightModel = 0;
        uint64_t g_flightLastNs = 0; // game thread only
        bool g_flightActive = false;

        // [sa] SCRIPT_NAME stores the lowercase name in the running script.
        constexpr char kFlightSchoolScriptName[] = "desert5";

        schoolflight::LastFailure &lastSchoolFailure()
        {
            static schoolflight::LastFailure last(sa_env::is1("SA_BARREL_FAIL_SNAPSHOT"));
            return last;
        }
        std::array<SchoolSample, kFlightSamples> g_school{};
        size_t g_schoolHead = 0, g_schoolCount = 0;

        // Called on the game thread, under g_flightMutex, at the same 10 Hz as the flight history.
        // Keep the last samples after leaving the aircraft: the script can fail and move CJ immediately.
        void sampleSchool(uint64_t now)
        {
            namespace script = addr::byfile::missionwait;
            namespace school = addr::byfile::schoolflight;
            if (rd32(addr::kMissionLocals + 4u * school::kLesson) != 11u)
                return;
            uint32_t s = rd32(addr::kActiveScripts);
            for (int i = 0; g_ram && i < 100 && sa_guest::inRam(s, 0xE0u); ++i, s = rd32(s))
            {
                if (!sa_guest::load<uint8_t>(g_ram, s + script::kScriptIsMission, true) ||
                    std::memcmp(g_ram + s + script::kScriptName, kFlightSchoolScriptName, sizeof(kFlightSchoolScriptName)) != 0)
                    continue;
                const uint32_t pc = rd32(s + script::kScriptIp) - rd32(s + script::kScriptBase);
                if (pc < school::kRollBegin || pc > school::kRollEnd)
                    continue;
                SchoolSample row{now, pc,
                                 static_cast<int32_t>(rd32(addr::kMissionLocals + 4u * school::kRollDone)),
                                 static_cast<int32_t>(rd32(addr::kMissionLocals + 4u * school::kDone)),
                                 static_cast<int32_t>(rd32(addr::kMissionLocals + 4u * school::kFailed)),
                                 rdF(addr::kScriptSpace + school::kRollForward),
                                 rdF(addr::kScriptSpace + school::kRollReverse)};
                if (!std::isfinite(row.forward) || !std::isfinite(row.reverse))
                    return;
                g_school[g_schoolHead] = row;
                g_schoolHead = (g_schoolHead + 1) % kFlightSamples;
                g_schoolCount = std::min(g_schoolCount + 1, kFlightSamples);
                return;
            }
        }

        void readFlightPad(FlightSample &s)
        {
            const auto pad = [](uint32_t off) {
                return sa_guest::load<int16_t>(g_ram, addr::kPad0 + off, sa_guest::inRam(addr::kPad0 + off, 2u));
            };
            s.lx = pad(addr::kPadLeftStickX);
            s.ly = pad(addr::kPadLeftStickY);
            s.cross = pad(addr::kPadCross);
            s.square = pad(addr::kPadSquare);
            s.l2 = pad(addr::kPadL2);
            s.r2 = pad(addr::kPadR2);
        }

        bool readFlightBody(uint32_t veh, FlightSample &s)
        {
            const uint32_t mat = rd32(veh + addr::net::kEntMatrix);
            if (!sa_guest::inRam(veh, addr::net::kVehSubClass + 4u) || !sa_guest::inRam(mat, 0x40u))
                return false;
            for (unsigned i = 0; i < 3; ++i)
            {
                s.pos[i] = rdF(mat + addr::net::kMatrixPos + i * 4u);
                s.vel[i] = rdF(veh + addr::net::kMoveSpeed + i * 4u);
            }
            s.rightZ = rdF(mat + 0x08u);
            s.frontZ = rdF(mat + 0x18u);
            s.upZ = rdF(mat + 0x28u);
            s.gas = rdF(veh + addr::net::kVehGas);
            s.health = rdF(veh + addr::net::kVehHealth);
            for (unsigned i = 0; i < 3; ++i)
                if (!std::isfinite(s.pos[i]) || !std::isfinite(s.vel[i]))
                    return false;
            return std::isfinite(s.rightZ) && std::isfinite(s.frontZ) && std::isfinite(s.upZ) &&
                   std::isfinite(s.gas) && std::isfinite(s.health);
        }

        bool isFlightVehicle(uint32_t veh)
        {
            const uint32_t type = veh ? rd32(veh + addr::net::kVehSubClass) & 0xFFu : 0u;
            return veh && (type == 3u || type == 4u || type == 7u || type == 8u);
        }

        void sampleFlight(uint64_t now)
        {
            if (g_flightLastNs && now - g_flightLastNs < 100000000ull)
                return;
            g_flightLastNs = now;
            uint32_t ped, veh;
            playerEntities(ped, veh);
            const bool aircraft = isFlightVehicle(veh);
            std::lock_guard<std::mutex> lock(g_flightMutex);
            sampleSchool(now);
            if (!aircraft)
            {
                g_flightActive = false; // keep the last few seconds after leaving the aircraft
                return;
            }
            const uint32_t model = sa_guest::load<uint16_t>(g_ram, veh + 0x22u, sa_guest::inRam(veh, 0x24u));
            if (!g_flightActive || veh != g_flightVehicle || model != g_flightModel)
            {
                g_flightHead = g_flightCount = 0;
                g_flightVehicle = veh;
                g_flightModel = model;
            }
            g_flightActive = true;
            FlightSample s{};
            s.ns = now;
            s.ms = rd32(addr::kTimerMs);
            if (!readFlightBody(veh, s))
                return;
            readFlightPad(s);
            g_flight[g_flightHead] = s;
            g_flightHead = (g_flightHead + 1) % kFlightSamples;
            g_flightCount = std::min(g_flightCount + 1, kFlightSamples);
        }

        std::string flightStatus()
        {
            std::lock_guard<std::mutex> lock(g_flightMutex);
            const uint64_t now = hostNs();
            std::string out = fmt("ok active=%d model=%u samples=%zu rate=10Hz gas=pedal engine_power=unknown gear=unknown velocity=m_per_20ms",
                                  g_flightActive ? 1 : 0, g_flightModel, g_flightCount);
            for (size_t i = 0; i < g_flightCount; ++i)
            {
                const FlightSample &s = g_flight[(g_flightHead + kFlightSamples - g_flightCount + i) % kFlightSamples];
                if (now < s.ns || now - s.ns > 5000000000ull)
                    continue;
                out += fmt(" ;; age_ms=%.0f game_ms=%u pos=%.1f,%.1f,%.1f vel=%.3f,%.3f,%.3f "
                           "right_z=%.3f front_z=%.3f up_z=%.3f gas=%.3f health=%.1f "
                           "pad_lx=%d pad_ly=%d cross=%d square=%d l2=%d r2=%d",
                           (now - s.ns) / 1e6, s.ms, s.pos[0], s.pos[1], s.pos[2], s.vel[0], s.vel[1], s.vel[2],
                           s.rightZ, s.frontZ, s.upZ, s.gas, s.health, s.lx, s.ly, s.cross, s.square, s.l2, s.r2);
            }
            for (size_t i = 0; i < g_schoolCount; ++i)
            {
                const SchoolSample &s = g_school[(g_schoolHead + kFlightSamples - g_schoolCount + i) % kFlightSamples];
                if (now < s.ns || now - s.ns > 5000000000ull)
                    continue;
                out += fmt(" ;; school83 age_ms=%.0f pc=%u phase=%d done=%d failed=%d roll_forward=%.2f roll_reverse=%.2f event=%s",
                           (now - s.ns) / 1e6, s.pc, s.phase, s.done, s.failed, s.forward, s.reverse, s.event);
            }
            if (const auto last = lastSchoolFailure().view(now))
            {
                const auto &r = last->failure;
                const auto &s = r.school;
                const auto &f = r.flight;
                out += fmt(" ;; school83_last_failure age_ms=%.0f game_ms=%u pc=%u first_ring=%d roll_done=%d phase=%d "
                           "done=%d failed=%d roll_forward=%.2f roll_reverse=%.2f event=%s "
                           "pad_lx=%d pad_ly=%d cross=%d square=%d l2=%d r2=%d",
                           last->ageNs / 1e6, f.ms, s.pc, r.firstRing, s.phase, s.phase, s.done, s.failed,
                           s.forward, s.reverse, s.event, f.lx, f.ly, f.cross, f.square, f.l2, f.r2);
                if (r.aircraft)
                    out += fmt(" model=%u pos=%.2f,%.2f,%.2f vel=%.3f,%.3f,%.3f right_z=%.3f front_z=%.3f up_z=%.3f gas=%.3f health=%.1f",
                               r.model, f.pos[0], f.pos[1], f.pos[2], f.vel[0], f.vel[1], f.vel[2],
                               f.rightZ, f.frontZ, f.upZ, f.gas, f.health);
                else
                    out += " aircraft=unavailable";
            }
            return out;
        }

        /** The game thread waits here for the driver outside (`timing hold`). */
        void waitForDriver()
        {
            const uint32_t hold = g_padScriptHold.load(std::memory_order_relaxed);
            for (int tries = 0; hold && g_padScriptOn && tries < 4000; ++tries)
            {
                {
                    std::lock_guard<std::mutex> lock(g_traceMutex);
                    if (!g_padScriptStart || g_trace.size() >= g_traceWant || rd32(addr::kTimerMs) - g_padScriptStart < hold)
                        return;
                }
                std::this_thread::sleep_for(std::chrono::microseconds(500));
            }
        }

        void noteForce(uint8_t *rdram, R5900Context *ctx)
        {
            const uint32_t ent = GPR_U32(ctx, 4) & PS2_RAM_MASK;
            if (!g_forceFrames.load(std::memory_order_relaxed) || ent != g_forceTarget.load(std::memory_order_relaxed))
                return;
            const uint32_t vec = GPR_U32(ctx, 5) & PS2_RAM_MASK, mat = rd32(ent + 0x14u);
            const float mass = rdF(ent + 0x8Cu);
            if (vec + 12u > PS2_RAM_SIZE || mat < addr::kGuestRamLow || !sa_guest::inSpan(mat, 0x40u) || !(mass > 0.0f)) // [sa] bugs3: no wrap
                return;
            ForceRec r{g_forceFrame, GPR_U32(ctx, 31), rdF(addr::kTimerTimeStep), {}};
            for (int axis = 0; axis < 3; ++axis)
                for (int i = 0; i < 3; ++i)
                    r.dv[axis] += rdF(vec + 4u * i) * rdF(mat + 0x10u * axis + 4u * i) / mass;
            std::lock_guard<std::mutex> lock(g_traceMutex);
            if (g_force.size() < 400000u)
                g_force.push_back(r);
        }
        PS2_GUEST_CC void moveForce(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            noteForce(rdram, ctx);
            g_origMoveForce(rdram, ctx, runtime);
        }
        // 0x169010, a vehicle's wheel (this, ..., f12 thrust, f13 brake, f14 adhesion, stack: wheel state*): logged as
        // ra = 0x169010 with dv = thrust, brake, adhesion, the state before
        PS2_GUEST_CC void wheelDiag(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t ent = GPR_U32(ctx, 4) & PS2_RAM_MASK;
            if (g_forceFrames.load(std::memory_order_relaxed) && ent == g_forceTarget.load(std::memory_order_relaxed))
            {
                const uint32_t statePtr = rd32((GPR_U32(ctx, 29) & PS2_RAM_MASK)) & PS2_RAM_MASK;
                ForceRec r{g_forceFrame, addr::kFnWheelForces, rdF(addr::kTimerTimeStep), {ctx->f[12], ctx->f[13], ctx->f[14], static_cast<float>(rd32(statePtr))}};
                std::lock_guard<std::mutex> lock(g_traceMutex);
                if (g_force.size() < 400000u)
                    g_force.push_back(r);
            }
            g_origWheel(rdram, ctx, runtime);
        }
        // powf 0x53B368 while a force log runs: ra = caller, dv = base, exponent, result (diagnostics)
        PS2Runtime::RecompiledFunction g_origPowDiag = nullptr;
        PS2_GUEST_CC void powDiag(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const float b = ctx->f[12], e = ctx->f[13];
            const uint32_t ra = GPR_U32(ctx, 31);
            g_origPowDiag(rdram, ctx, runtime);
            if (!g_forceFrames.load(std::memory_order_relaxed))
                return;
            ForceRec r{g_forceFrame, ra, rdF(addr::kTimerTimeStep), {b, e, ctx->f[0], -1.0f}};
            std::lock_guard<std::mutex> lock(g_traceMutex);
            if (g_force.size() < 400000u)
                g_force.push_back(r);
        }
        PS2_GUEST_CC void pointForce(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            noteForce(rdram, ctx);
            g_origPointForce(rdram, ctx, runtime);
        }

        // [sa] SA_ANIMTRACE=<file>: every RpAnimBlendClumpUpdateAnimations (0x102930, clump, dt seconds) call on the player's
        // clump: frame, timeMs, step, dt, then each association (id, flags, blend, current time, speed, time step) after it ran
        PS2Runtime::RecompiledFunction g_origAnimUpd = nullptr;
        std::FILE *g_animTrace = nullptr;
        PS2_GUEST_CC void animUpdateDiag(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t clump = GPR_U32(ctx, 4) & PS2_RAM_MASK;
            const float dt = ctx->f[12];
            const uint32_t arg1 = GPR_U32(ctx, 5); // [sa] CJSPASM: the second argument (on screen: interpolate the bones)
            g_origAnimUpd(rdram, ctx, runtime);
            const uint32_t ped = rd32(addr::kPlayersPed);
            if (!g_animTrace || ped < addr::kGuestRamLow || rd32(ped + 0x18u) != clump)
                return;
            if (g_checkpointUnwind) // [sa] CJSPASM: the update was cut short by an EE checkpoint (resumes later, unlogged)
            {
                std::fprintf(g_animTrace, "X %u %u\n", static_cast<unsigned>(g_updates.load()), rd32(addr::kTimerMs));
                return;
            }
            const uint32_t data = rd32(clump + rd32(addr::kGp + 0xC8u));
            // [sa] CJSPASM: SA_ANIMTRACE_BONES=1: each bone's interpolated key frame after the update (raw words, decoded offline)
            static const bool bones = sa_env::is1("SA_ANIMTRACE_BONES");
            if (bones && data >= addr::kGuestRamLow && data < PS2_RAM_SIZE - 0x20u)
            {
                const uint32_t nf = rd32(data + 8u), frames = rd32(data + 0x10u);
                static bool dumped = false;
                if (!dumped)
                {
                    dumped = true;
                    std::fprintf(g_animTrace, "D data");
                    for (uint32_t i = 0; i < 0x20u; i += 4)
                        std::fprintf(g_animTrace, " %08x", rd32(data + i));
                    std::fprintf(g_animTrace, " frames");
                    for (uint32_t i = 0; i < 0x60u && frames >= addr::kGuestRamLow; i += 4)
                        std::fprintf(g_animTrace, " %08x", rd32(frames + i));
                    std::fprintf(g_animTrace, "\n");
                }
                if (nf > 0 && nf < 64 && frames >= addr::kGuestRamLow && frames < PS2_RAM_SIZE - nf * 0x18u)
                {
                    std::fprintf(g_animTrace, "B %u %u", static_cast<unsigned>(g_updates.load()), nf);
                    for (uint32_t i = 0; i < nf; ++i)
                    {
                        const uint32_t kf = rd32(frames + i * 0x18u + 0x10u);
                        if (kf < addr::kGuestRamLow || kf >= PS2_RAM_SIZE - 0x20u)
                        {
                            std::fprintf(g_animTrace, " |");
                            continue;
                        }
                        std::fprintf(g_animTrace, " | %08x", kf);
                        for (uint32_t w = 0; w < 8; ++w)
                            std::fprintf(g_animTrace, " %.6g", rdF(kf + 4u * w));
                    }
                    std::fprintf(g_animTrace, "\n");
                }
            }
            std::fprintf(g_animTrace, "U %u %u %.4f %.5f a1=%x", static_cast<unsigned>(g_updates.load()), rd32(addr::kTimerMs), rdF(addr::kTimerTimeStep), dt, arg1);
            for (uint32_t a = rd32(data), n = 0; a >= addr::kGuestRamLow && a < PS2_RAM_SIZE - 0x40u && n < 12; a = rd32(a), ++n)
            {
                const uint32_t w = rd32(a + 0x28u);
                std::fprintf(g_animTrace, " | %u f%04x b%.3f t%.5f s%.3f d%.5f", w & 0xFFFFu, w >> 16, rdF(a + 0x14u), rdF(a + 0x1Cu),
                             rdF(a + 0x20u), rdF(a + 0x24u));
            }
            float pos[3];
            entityPos(ped, pos);
            std::fprintf(g_animTrace, " P %.4f %.4f\n", pos[0], pos[1]);
            std::fflush(g_animTrace);
        }

        int64_t g_lastPushedStampNs = 0; // [sa jrec] the stamp the last game frame sent to the renderer (game thread)

        // CTimer::Update = the start of a game frame: pacing, the frame counters, then the original
        PS2_GUEST_CC void timerUpdate(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const bool host = hostPaced();
            sa::moddraw::frameDrawn(); // [sa] the cars where they were drawn, before the simulation moves them
            // [sa] The frame just finished is flipped (and goes to the renderer) when its chain's DMA has ended. About to sleep:
            // first let that happen - back to the scheduler, which runs the DMAC handler and the flip, then comes here again.
            // Not about to sleep (the game sets the pace): on with the next frame, the DMA ends beside it.
            if (host && ps2chain::asyncWalkPending() && paceWouldWait())
            {
                g_dmaBeforeSleep = true;
                finishChainWalk(rdram, runtime);
                ctx->pc = addr::kFnTimerUpdate;
#ifdef PS2X_SIDE_SCRATCHPAD // the SA_PARDRAW experiment: a flag per thread (runtime/ps2_side_scratchpad.h)
                t_ps2CheckpointUnwind = true;
#else
                g_checkpointUnwind = true;
#endif
                return;
            }
            g_dmaBeforeSleep = false;
            // [sa] NVIDIA Reflex / PCL, on the game thread (docs/UPSCALING.md "Frame generation, the way shipping games do it"): the previous
            // frame's simulation ends here, before the pacing wait; slReflexSleep and the next simulation start come right after it,
            // before the pad is read. No-ops without Reflex (SA_REFLEX_THREADS=0: the present thread does it all, as before)
            present::latencyMark(rhi::LatencyMark::FrameEnd);
            g_heldNs += unfocused::hold(*runtime); // "When unfocused": Pause
            sceneskip::frame(); // [sa] may switch fast forward on or off, for this frame on
            if (const bool ff = host && g_ffTimes.load(std::memory_order_relaxed) > 0; ff != (g_ffMs > 0))
            {
                g_ffMs = ff ? kFfFrameMs : 0;
                g_ffStartNs = static_cast<int64_t>(hostNs());
                g_schedule.reset();
            }
            if (host)
            {
                paceFrame(runtime);
                core::rw::flip::frameStarted(rdram);
            }
            else if (g_appliedMilli.load(std::memory_order_relaxed) != -1)
                applyPresentRate();
            present::latencyMark(rhi::LatencyMark::FrameStart);
            if (g_ffMs > 0)
            {
                const int64_t start = static_cast<int64_t>(hostNs());
                g_ffMs = std::clamp(static_cast<int>((start - std::exchange(g_ffStartNs, start)) / 1000000), kFfFrameMs, kFfFrameMsMost);
            }
            if (const int fixed = fixedMs(); fixed > 0)
            {
                static uint32_t jitterCount = 0;
                const int every = g_jitterEvery.load(std::memory_order_relaxed), jit = g_jitterMs.load(std::memory_order_relaxed);
                g_fixedClockMs += static_cast<uint64_t>(every > 0 && jit > 0 && ++jitterCount % static_cast<uint32_t>(every) == 0 ? jit : fixed);
            }
            rdram[addr::kTimerAnimMoveByte] = host && floorLifted() ? 1u : 0u;
            stampFrame(host);
            const uint64_t now = hostNs();
            noteFrame(now);
            slowBy(slowDevice().game);
            if (const float ms = slowDevice().render; ms > 0.0f)
                ps2_render_worker::post([ms] { slowBy(ms); });
            // the performance monitor's frames are game frames (its game_fps was the VBlank rate).
            // SA_TIMING_PERF_FRAMES=0: VBlanks, as before.
            static const bool perfFrames = sa_env::defaultOn("SA_TIMING_PERF_FRAMES");
            if (perfFrames)
                ps2perf::markGameFrame();

            if (g_animTrace) // [sa] CJSPASM diag: frame start: frame, flips so far, host ms
                std::fprintf(g_animTrace, "F %u %llu %.3f\n", static_cast<unsigned>(g_updates.load()),
                             static_cast<unsigned long long>(g_flips.load()), now / 1e6);
            g_inUpdate = true;
            g_clockNs = 0;
            g_exactSet = false;
            {
                // [sa] CJSPASM: CTimer::Update runs whole (EE checkpoints deferred; a due one is taken right after it). Before, the
                // pacing wait above let a VBlank / timer deadline come due, the first checkpoint inside the original unwound it at
                // entry, and the guest resumed it later - every other frame only after the scheduler had waited ~17 ms for the
                // next VBlank's host time. The frame's clock was read that late: steps 85 / 48 ms alternating on even 66 ms
                // frames (hidden, cap 30 host pacing), so CJ's walk cycle and position advanced long / short / long / short
                // while the frames were shown evenly. Also, this hook's own code after the call ran before the guest's (the
                // stamp, step smoothing and the step statistics saw the previous frame). SA_TIMER_ATOMIC=0 / `timing atomic 0`:
                // the old behaviour. The guard resumes on every way out (a dispatcher transfer is an exception).
                struct Defer
                {
                    EeScheduler *s;
                    ~Defer()
                    {
                        if (s)
                            s->resumeCheckpoints();
                    }
                } defer{g_timerAtomic.load(std::memory_order_relaxed) ? &runtime->eeScheduler() : nullptr};
                if (defer.s)
                    defer.s->deferCheckpoints();
                g_origUpdate(rdram, ctx, runtime);
            }
            if (g_checkpointUnwind)
                g_timerCut.fetch_add(1, std::memory_order_relaxed);
            g_inUpdate = false;
            // the frame's game time (the clock CTimer took, whole ms; else the stamp) to the renderer with its frame end
            // the frames before this one that still wait for their flip: queued, or the one the queue stopped at
            if (!pardraw::frameIsOut()) // (the drawing thread counts the flips then; done at the hand-over, when both stand still)
                ps2KeepFrameStamps(g_stampsKept.load(std::memory_order_relaxed) ? rdram[addr::kFlipsQueued] + (rdram[addr::kFlipPending] ? 1 : 0) : -1);
            ps2PushGameFrameStamp(g_clockNs ? g_clockNs : g_frameStampNs, g_frameStartNs);
            g_lastPushedStampNs = g_clockNs ? g_clockNs : g_frameStampNs; // [sa jrec] lastFrameStampNs
            const double step = rdF(addr::kTimerTimeStep);
            g_updates.fetch_add(1, std::memory_order_relaxed);
            g_stepSum.store(g_stepSum.load(std::memory_order_relaxed) + step, std::memory_order_relaxed);
            if (step < g_stepMin.load(std::memory_order_relaxed))
                g_stepMin.store(step, std::memory_order_relaxed);
            if (step > g_stepMax.load(std::memory_order_relaxed))
                g_stepMax.store(step, std::memory_order_relaxed);
            sampleFlight(now);
            if (g_traceWant)
            {
                traceFrame(now);
                waitForDriver();
            }
            if (const uint32_t left = g_forceFrames.load(std::memory_order_relaxed))
            {
                uint32_t ped, veh;
                playerEntities(ped, veh);
                g_forceTarget.store(veh ? veh : ped, std::memory_order_relaxed);
                g_forceFrames.store(left - 1, std::memory_order_relaxed);
                ++g_forceFrame;
            }
            {
                std::lock_guard<std::mutex> lock(g_traceMutex);
                if (!g_pendingWatch.empty())
                {
                    gtasa::armWatch(g_pendingWatch.c_str());
                    g_pendingWatch.clear();
                }
            }
            if (present::paceLogOn())
                present::paceNote('S', step * 20.0);

            static const bool log = sa_env::nonZero("SA_TIMING_LOG");
            if (!log)
                return;
            static uint64_t t0 = 0, frames = 0, vb0 = 0, fl0 = 0;
            static uint32_t ms0 = 0;
            static double steps = 0.0;
            const uint64_t vb = runtime->memory().gs().vsyncTick.load();
            const uint64_t fl = g_flips.load(std::memory_order_relaxed);
            if (!t0)
            {
                t0 = now;
                ms0 = rd32(addr::kTimerMs);
                vb0 = vb;
                fl0 = fl;
            }
            ++frames;
            steps += step;
            if (now - t0 >= 2000000000ull)
            {
                const double s = (now - t0) / 1e9;
                std::fprintf(stderr, "[timing] game %.1f fps, %.1f flips/s, step %.3f avg, game clock %.3f of real time, %.1f VBlanks/s, cap %d (%s)\n",
                             frames / s, (fl - fl0) / s, steps / std::max<uint64_t>(frames, 1), (rd32(addr::kTimerMs) - ms0) / (s * 1000.0),
                             (vb - vb0) / s, g_cap.load(std::memory_order_relaxed), host ? "host" : "vblank");
                t0 = now;
                ms0 = rd32(addr::kTimerMs);
                vb0 = vb;
                fl0 = fl;
                frames = 0;
                steps = 0.0;
            }
        }

        // 0x27B5C0, CTimer's step: with host pacing the 0.5 floor (100 fps) is lowered to minStep(). The original
        // raised a step below 0.5 to 0.5 (unless paused); put back the step it computed, ticks * scale / ticks per ms /
        // 20, floored at minStep(), and the 3.0 clamp applied as it does. A leaf (no checkpoint): the code after the call
        // always runs. SA_TIMING_FLOOR=0: the PS2's floor kept.
        PS2_GUEST_CC void timerStep(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const float ticks = ctx->f[12];
            g_origStep(rdram, ctx, runtime);
            // [sa] CTimer's ticks are whole ms (8.33 ms frames come as 8, 8, 9: the step 0.40 / 0.40 / 0.45, +-6 %, 60 fps +-3 %):
            // the step from the host time of the frame instead (the same within 1 ms, the game clock keeps its whole ms)
            if (g_exactSet && g_stepSmooth.load(std::memory_order_relaxed) && hostPaced() && fixedMs() <= 0)
            {
                const int64_t prev = g_exactPrevNs;
                g_exactPrevNs = g_exactNs;
                const uint32_t tpm2 = rd32(addr::kTimerTicksPerMs);
                const float orig = rdF(addr::kTimerTimeStep), origNc = rdF(addr::kTimerTimeStepNonClipped);
                if (prev >= 0 && tpm2 && !rdram[addr::kMenuActive] && !rdram[addr::kTimerCodePause] && !rdram[addr::kStepPauseByte] && g_exactNs > prev &&
                    orig > 0.0f && orig < 3.0f)
                {
                    const double exactMs = static_cast<double>(g_exactNs - prev) / 1e6;
                    const double tickMs = static_cast<double>(ticks) / tpm2;
                    const bool lifted = floorLifted() && origNc == 0.5f && tickMs / 20.0 < 0.5;
                    if (std::fabs(exactMs - tickMs) < 1.0 && (origNc != 0.5f || lifted || tickMs / 20.0 >= 0.5))
                    {
                        const float st = std::max(static_cast<float>(exactMs / 20.0), lifted || origNc != 0.5f ? minStep() : 0.5f);
                        wrF(addr::kTimerTimeStepNonClipped, st);
                        wrF(addr::kTimerTimeStep, std::min(st, 3.0f));
                        g_stepSmoothed.fetch_add(1, std::memory_order_relaxed);
                        return;
                    }
                }
            }
            if (!floorLifted() || !hostPaced() || rdF(addr::kTimerTimeStepNonClipped) != 0.5f)
                return;
            const uint32_t tpm = rd32(addr::kTimerTicksPerMs);
            if (!tpm || rdram[addr::kMenuActive] || rdram[addr::kTimerCodePause] || rdram[addr::kStepPauseByte])
                return;
            const float step = ticks / static_cast<float>(tpm) / 20.0f;
            if (!(step < 0.5f))
                return;
            const float lifted = std::max(step, minStep());
            wrF(addr::kTimerTimeStepNonClipped, lifted);
            wrF(addr::kTimerTimeStep, std::min(lifted, 3.0f));
            g_lifted.fetch_add(1, std::memory_order_relaxed);
        }

        // 0x4699D0, swimming (see kFnSwimResistance): the ped's frame displacement as at the PS2's 30 fps step during it
        core::hook::WholeSite g_swimSite{"swimming"};
        PS2_GUEST_CC void swimResistance(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            static const bool on = sa_env::defaultOn("SA_TIMING_SWIM");
            const uint32_t ped = GPR_U32(ctx, 5) & PS2_RAM_MASK;
            const float step = rdF(addr::kTimerTimeStep);
            if (!on || !hostPaced() || !(step > 0.0f) || ped < addr::kGuestRamLow || ped + 0x600u > PS2_RAM_SIZE)
                return g_origSwim(rdram, ctx, runtime);
            const float k = (50.0f / 30.0f) / step;
            const float x = rdF(ped + kPedAnimShiftX), y = rdF(ped + kPedAnimShiftY);
            wrF(ped + kPedAnimShiftX, x * k);
            wrF(ped + kPedAnimShiftY, y * k);
            core::hook::callWhole(g_swimSite, g_origSwim, rdram, ctx, runtime); // reads them only
            wrF(ped + kPedAnimShiftX, x);
            wrF(ped + kPedAnimShiftY, y);
        }

        // CUTSCENE.NM 0x890310, CCutsceneObject::ProcessControl (see kFnCutsceneObjectControl)
        PS2_GUEST_CC void cutsceneObjectControl(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t obj = GPR_U32(ctx, 4) & PS2_RAM_MASK;
            const float step = rdF(addr::kTimerTimeStep);
            if (g_cutObjFix.load(std::memory_order_relaxed) && step > 0.0f && step < 0.5f && obj >= addr::kGuestRamLow &&
                obj + 0x200u <= PS2_RAM_SIZE && rd32(obj + kCutObjAttachedTo) == 0u)
            {
                const float k = 1.0f / (2.0f * step);
                for (uint32_t i = 0; i < 3; ++i)
                    wrF(obj + kPhysMoveSpeed + 4u * i, rdF(obj + kPhysMoveSpeed + 4u * i) * k);
                g_cutObjFixed.fetch_add(1, std::memory_order_relaxed);
            }
            g_origCutObj(rdram, ctx, runtime);
        }

        // The game clock: CTimer's ticks from the host clock instead of the emulated TIMER1 (host mode), so game time
        // follows real time even when the emulated clock falls behind it (a slow host: fewer VBlanks, the game in slow
        // motion). Whole milliseconds, the rest carried by the clock itself: CTimer adds each frame's ms truncated to its
        // m_snTimeInMilliseconds (with the PS2's 16.68 / 33.37 ms frames it lost 0.68 / 0.37 ms a frame: the clock ran
        // 4% / 1% slow). SA_TIMING_CLOCK=host / ps2 forces one; unset = host except at a VBlank-paced cap of 30. A switch
        // while playing continues from the last count (no jump); in PS2 mode with no switch yet the count is the original's.
        bool hostClockNow()
        {
            return fixedMs() > 0 || g_clockMode == 2 || (g_clockMode == 0 && (hostPaced() || g_cap.load(std::memory_order_relaxed) != 30));
        }
        core::hook::WholeSite g_ticksSite{"clock ticks"};
        uint64_t hostTicks(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            static int last = -1;
            static uint64_t base = 0, host0 = 0, emuOffset = 0, lastValue = 0;
            // [sa] CTimer::Update's read: the frame's present-time stamp (stampFrame); other reads: now (never less than
            // the last value: the clock does not run back)
            const bool stamped = g_inUpdate && g_frameStampNs > 0;
            const uint64_t nowNs = stamped ? static_cast<uint64_t>(g_frameStampNs) : hostNs();
            const int host = hostClockNow() ? 1 : 0;
            uint64_t value;
            const uint64_t held = std::exchange(g_heldNs, 0);
            if (host)
            {
                host0 += held; // the clock goes on where it stood
                if (last != 1)
                {
                    if (last < 0)
                    {
                        core::hook::callWhole(g_ticksSite, g_origTicks, rdram, ctx, runtime);
                        lastValue = GPR_U64(ctx, 2);
                    }
                    base = lastValue;
                    host0 = nowNs;
                    std::fprintf(stderr, "[timing] game clock: host\n");
                }
                // fixed step: the fixed clock instead (continuous both ways: the host clock restarts from it)
                static int lastFixed = 0;
                static uint64_t fixedBase = 0, fixed0 = 0;
                const int fixed = fixedMs();
                if ((fixed > 0) != (lastFixed > 0))
                {
                    if (fixed > 0)
                    {
                        fixedBase = lastValue;
                        fixed0 = g_fixedClockMs - (g_inUpdate ? static_cast<uint64_t>(fixed) : 0u); // (this frame's is in it already)
                    }
                    else
                    {
                        base = lastValue;
                        host0 = nowNs - (g_inUpdate ? 16000000u : 0u); // the first frame after it is no empty one
                    }
                    lastFixed = fixed;
                }
                const uint64_t ms = nowNs > host0 ? (nowNs - host0) / 1000000u : 0u;
                value = fixed > 0 ? fixedBase + (g_fixedClockMs - fixed0) * kTicksPerMs : std::max(lastValue, base + ms * kTicksPerMs);
                if (g_inUpdate && fixed <= 0 && !g_exactSet)
                {
                    g_exactNs = static_cast<int64_t>(nowNs > host0 ? nowNs - host0 : 0);
                    g_exactSet = true;
                }
                else if (fixed > 0)
                    g_exactSet = false;
                if (g_inUpdate && fixed <= 0)
                    g_clockNs = static_cast<int64_t>(host0 + (value - base) / kTicksPerMs * 1000000u);
            }
            else
            {
                core::hook::callWhole(g_ticksSite, g_origTicks, rdram, ctx, runtime);
                const uint64_t emu = GPR_U64(ctx, 2);
                if (last == 1)
                {
                    emuOffset = lastValue - emu;
                    std::fprintf(stderr, "[timing] game clock: emulated TIMER1\n");
                }
                value = emu + emuOffset;
            }
            last = host;
            lastValue = value;
            return value;
        }
        PS2_GUEST_CC void timerTicks(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint64_t t = hostTicks(rdram, ctx, runtime);
            // [sa] CJSPASM diag: SA_ANIMTRACE file gets every tick read: frame, caller, in CTimer::Update, host ms, value ms
            if (g_animTrace)
                std::fprintf(g_animTrace, "T %u %x %d %.3f %.3f\n", static_cast<unsigned>(g_updates.load()), GPR_U32(ctx, 31), g_inUpdate ? 1 : 0,
                             hostNs() / 1e6, static_cast<double>(t) / kTicksPerMs);
            SET_GPR_U64(ctx, 2, t);
            ctx->pc = GPR_U32(ctx, 31);
        }
        PS2_GUEST_CC void ticksSinceUpdate(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            uint64_t prev;
            std::memcpy(&prev, rdram + addr::kTimerPrevTicks, 8);
            const uint64_t t = hostTicks(rdram, ctx, runtime);
            if (g_animTrace) // [sa] CJSPASM diag
                std::fprintf(g_animTrace, "S %u %x %.3f\n", static_cast<unsigned>(g_updates.load()), GPR_U32(ctx, 31), hostNs() / 1e6);
            // [sa] stamped frames: CTimer's last ticks are the frame's present time (ahead of now): the time since the
            // frame started instead
            if (hostClockNow() && g_frameStampNs > g_frameStartNs && g_frameStartNs > 0 && fixedMs() <= 0)
            {
                const int64_t since = static_cast<int64_t>(hostNs()) - g_frameStartNs;
                SET_GPR_S64(ctx, 2, static_cast<int64_t>(static_cast<int32_t>(static_cast<uint32_t>(since / 1000000 * static_cast<int64_t>(kTicksPerMs)))));
                ctx->pc = GPR_U32(ctx, 31);
                return;
            }
            SET_GPR_S64(ctx, 2, static_cast<int64_t>(static_cast<int32_t>(static_cast<uint32_t>(t - prev))));
            ctx->pc = GPR_U32(ctx, 31);
        }

        // The HUD's draw: above 30 fps its flashing items (frame counter & 4 / & 8) flashed faster. While it draws it
        // sees a counter whose low 6 bits advance 30 times a game second (from the game clock); the real one is put back
        // after it. The camera's frame-identity guard keeps the same answer with that temporary counter.
        // SA_TIMING_HUD30=0: the real counter (flashing at the frame rate).
        core::hook::WholeSite g_hudSite{"HUD draw", core::hook::WholeSite::Kind::Watch};
        PS2_GUEST_CC void hudDraw(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            static const bool on = sa_env::defaultOn("SA_TIMING_HUD30");
            if (!on || (g_cap.load(std::memory_order_relaxed) == 30 && !hostPaced()))
                return g_origHud(rdram, ctx, runtime);
            const uint32_t at30 = static_cast<uint32_t>(static_cast<uint64_t>(rd32(addr::kTimerMs)) * 3u / 100u);
            const HudFrameClock hudClock(rdram + addr::kFrameCounter, rdram + addr::kCineyCamProcessedFrame, at30);
            core::hook::callWhole(g_hudSite, g_origHud, rdram, ctx, runtime);
        }

        std::string status()
        {
            uint32_t ped, veh;
            playerEntities(ped, veh);
            float pos[3] = {0, 0, 0}, spd[3] = {0, 0, 0};
            if (ped)
            {
                entityPos(veh ? veh : ped, pos);
                for (int i = 0; i < 3; ++i)
                    spd[i] = rdF((veh ? veh : ped) + 0x44u + 4u * i);
            }
            const uint64_t n = g_updates.load(std::memory_order_relaxed);
            return fmt("ok host_ns=%llu fps=%.2f frames=%u time_ms=%u time_nc_ms=%u step=%.4f step_nc=%.4f scale=%.3f flip_vblanks=%u "
                       "vblanks=%llu flips=%llu flips_raised=%llu lifted=%llu cap=%d pace=%s paced_fps=%.0f fixed_ms=%d host_clock=%d updates=%llu "
                       "step_avg=%.4f step_min=%.4f step_max=%.4f clock=%02u:%02u:%02u pos=%.3f,%.3f,%.3f speed=%.4f,%.4f,%.4f "
                       "even=%d even_k=%d even_ups=%llu even_downs=%llu stamp=%d latency_ms=%.2f interp=%d",
                       static_cast<unsigned long long>(hostNs()), gameFps(), rd32(addr::kFrameCounter), rd32(addr::kTimerMs), rd32(addr::kTimerTimeMsNonClipped),
                       rdF(addr::kTimerTimeStep), rdF(addr::kTimerTimeStepNonClipped), rdF(addr::kTimerTimeScale), g_ram ? g_ram[addr::kFlipVBlanks] : 0u,
                       static_cast<unsigned long long>(g_runtime ? g_runtime->memory().gs().vsyncTick.load() : 0ull),
                       static_cast<unsigned long long>(g_flips.load()), static_cast<unsigned long long>(core::rw::flip::raisedCount()),
                       static_cast<unsigned long long>(g_lifted.load()), g_cap.load(std::memory_order_relaxed),
                       hostPaced() ? "host" : "vblank", hostPaced() ? effectiveFps() : 0.0, g_fixedMs.load(), hostClockNow() ? 1 : 0,
                       static_cast<unsigned long long>(n), n ? g_stepSum.load(std::memory_order_relaxed) / n : 0.0,
                       n ? g_stepMin.load(std::memory_order_relaxed) : 0.0, g_stepMax.load(std::memory_order_relaxed),
                       rd32(addr::kClockHours) & 0xFFu, rd32(addr::kClockMinutes) & 0xFFu, rd32(addr::kClockSeconds) & 0xFFFFu, pos[0], pos[1], pos[2],
                       spd[0], spd[1], spd[2], g_evenOn.load() ? 1 : 0, g_evenK.load(), static_cast<unsigned long long>(g_evenUps.load()),
                       static_cast<unsigned long long>(g_evenDowns.load()), g_stampOn.load() ? 1 : 0, g_latencyNs / 1e6,
                       gsHwFrameInterpolation() ? 1 : 0);
        }
    }

    // A failure can set and clear the mission locals between two 10 Hz samples. Observe the
    // validated native assignment before it runs; the snapshot still contains the old flags.
    // The opt-in retained row clears when the native lesson initializes its first-ring flag.
    void schoolFailure(uint32_t script, uint32_t ip)
    {
        namespace scriptFields = addr::byfile::missionwait;
        namespace school = addr::byfile::schoolflight;
        if (!g_ram || !sa_guest::inRam(script, 0xE0u) || !sa_guest::inRam(ip, 7u))
            return;
        const uint32_t base = rd32(script + scriptFields::kScriptBase);
        if (!base || ip < base)
            return;
        const uint32_t pc = ip - base;
        const char *event = pc == school::kReverseFail ? "before_fail_reverse" :
                            pc == school::kAirFail ? "before_fail_airborne" :
                            pc == school::kBoundsFail ? "before_fail_bounds" : nullptr;
        const bool reset = pc == school::kRollReset && lastSchoolFailure().enabled();
        if ((!event && !reset) || !g_ram[script + scriptFields::kScriptIsMission] ||
            std::memcmp(g_ram + script + scriptFields::kScriptName, kFlightSchoolScriptName, sizeof(kFlightSchoolScriptName)) != 0 ||
            rd32(addr::kMissionLocals + 4u * school::kLesson) != 11u)
            return;
        // Fail closed if a mod changes the command at the supported disc's offset.
        if (!schoolflight::matchesAssignment(g_ram + ip, reset ? school::kFirstRing : school::kFailed, reset ? 0u : 1u))
            return;
        if (reset)
        {
            std::lock_guard<std::mutex> lock(g_flightMutex);
            lastSchoolFailure().reset();
            return;
        }
        SchoolSample row{hostNs(), pc,
                         static_cast<int32_t>(rd32(addr::kMissionLocals + 4u * school::kRollDone)),
                         static_cast<int32_t>(rd32(addr::kMissionLocals + 4u * school::kDone)),
                         static_cast<int32_t>(rd32(addr::kMissionLocals + 4u * school::kFailed)),
                         rdF(addr::kScriptSpace + school::kRollForward),
                         rdF(addr::kScriptSpace + school::kRollReverse), event};
        if (!std::isfinite(row.forward) || !std::isfinite(row.reverse))
            return;
        std::lock_guard<std::mutex> lock(g_flightMutex);
        g_school[g_schoolHead] = row;
        g_schoolHead = (g_schoolHead + 1) % kFlightSamples;
        g_schoolCount = std::min(g_schoolCount + 1, kFlightSamples);
        if (lastSchoolFailure().enabled())
        {
            schoolflight::Failure last{};
            last.school = row;
            last.flight.ns = row.ns;
            last.flight.ms = rd32(addr::kTimerMs);
            last.firstRing = static_cast<int32_t>(rd32(addr::kMissionLocals + 4u * school::kFirstRing));
            readFlightPad(last.flight); // valid Pad0 even if the failed aircraft is no longer available
            uint32_t ped, veh;
            playerEntities(ped, veh);
            last.aircraft = isFlightVehicle(veh) && readFlightBody(veh, last.flight);
            if (last.aircraft)
                last.model = sa_guest::load<uint16_t>(g_ram, veh + 0x22u, sa_guest::inRam(veh, 0x24u));
            lastSchoolFailure().retain(last);
        }
    }

    // [sa jrec] the game time stamp (ns) the current game frame sent with its picture (game thread, after CTimer::Update)
    int64_t lastFrameStampNs() { return g_lastPushedStampNs; }

    bool padScript(uint32_t &buttons, float &x, float &y)
    {
        if (!g_padScriptOn.load(std::memory_order_relaxed))
            return false;
        std::lock_guard<std::mutex> lock(g_traceMutex);
        if (!g_padScriptStart)
            return false;
        const uint32_t t = rd32(addr::kTimerMs) - g_padScriptStart;
        const PadStep *now = nullptr;
        for (const PadStep &s : g_padScript)
            if (t >= s.ms)
                now = &s;
        if (!now)
            return false;
        buttons = now->buttons;
        x = now->x;
        y = now->y;
        return true;
    }

    int64_t framePeriodNs() { return static_cast<int64_t>(1e9 / effectiveFps()); }
    int64_t lastPaceWaitNs() { return g_paceWaitNs; }

    double gameFps()
    {
        std::lock_guard<std::mutex> lock(g_fpsMutex);
        const uint64_t now = hostNs(); // sample after the ring is locked: noteFrame may have just appended a newer stamp
        int n = 0;
        uint64_t oldest = now;
        for (int i = 1; i <= g_fpsCount; ++i)
        {
            const uint64_t t = g_fpsTimes[(g_fpsHead - i + kFpsRing) % kFpsRing];
            if (now - t > 1000000000ull)
                break;
            oldest = t;
            ++n;
        }
        if (n < 2)
            return 0.0;
        // frames in the last second; while the window is not yet full (start), from the span the frames cover
        const double span = (now - oldest) / 1e9;
        return span >= 0.95 ? n / std::max(span, 1.0) : (n - 1) / std::max(span, 1e-3);
    }

    double longestFrameMs()
    {
        std::lock_guard<std::mutex> lock(g_fpsMutex);
        const uint64_t now = hostNs(); // sample after the ring is locked: noteFrame may have just appended a newer stamp
        uint64_t later = 0, longest = 0;
        for (int i = 1; i <= g_fpsCount; ++i)
        {
            const uint64_t t = g_fpsTimes[(g_fpsHead - i + kFpsRing) % kFpsRing];
            if (i > 1)
                longest = std::max(longest, later - t);
            later = t;
            if (now - t > 1000000000ull) // gameFps' second
                break;
        }
        return static_cast<double>(longest) / 1e6;
    }

    void setFrameCap(int fps)
    {
        fps = normalizeCap(fps);
        if (g_cap.exchange(fps, std::memory_order_relaxed) != fps)
            std::fprintf(stderr, "[timing] frame cap %s\n", fps == kCapUnlimited ? "unlimited" : std::to_string(fps).c_str());
        if (g_vblankPace && (fps > 60 || fps == kCapUnlimited))
            std::fprintf(stderr, "[timing] SA_TIMING_PACE=vblank: above 60 is not available (the flip waits for a 60 Hz VBlank)\n");
        // live: once RenderWare has set its limit, the handler reads the byte at every VBlank
        if (g_ram && g_rwSet.load(std::memory_order_relaxed))
            g_ram[addr::kFlipVBlanks] = flipLimit();
        applyPresentRate();
        gsHwFewFrames(fps != kCapUnlimited && fps <= 60);
    }

    bool setFastForward(int times)
    {
        const int next = hostPaced() ? std::max(0, times) : 0;
        if (g_ffTimes.exchange(next, std::memory_order_relaxed) != next)
            g_appliedMilli.store(-2, std::memory_order_relaxed); // pacing mode changes even if the cap is unchanged
        return next > 0;
    }

    int frameCap() { return g_cap.load(std::memory_order_relaxed); }

    void limitUnseenFrames()
    {
        if (static uint64_t shown = 0; slowDevice().show > 0.0f && shown != gsHwShownSerial())
        {
            shown = gsHwShownSerial();
            slowBy(slowDevice().show);
        }
        static const bool on = sa_env::defaultOn("SA_IDLE_CAP") && (!platform::windowHidden() || platform::windowHeld());
        if (!on || !g_ram)
            return;
        enum { Seen, Menu, Minimised };
        static int last = Seen;
        const int now = platform::windowMinimized() ? Minimised
                        : g_ram[addr::kMenuActive] && settings::value("display.vsync") != 1 ? Menu : Seen;
        if (now == last)
            return;
        last = now;
        g_idleFps.store(now == Minimised ? 60 : now == Menu ? std::max(60, static_cast<int>(std::lround(platform::displayRefreshHz()))) : 0,
                        std::memory_order_relaxed);
    }

    void install(PS2Runtime &runtime)
    {
        sceneskip::install(); // [sa] the scene skip control command

        g_runtime = &runtime;
        g_ram = runtime.memory().getRDRAM();
        if (const auto e = sa_env::equalsAny("SA_TIMING_PACE", {"vblank"}))
            g_vblankPace = *e;
        if (const auto e = sa_env::equalsAny("SA_TIMING", {"unlimited"}))
            g_cap.store(*e ? kCapUnlimited : normalizeCap(sa_env::intOr("SA_TIMING", 0)), std::memory_order_relaxed);

        if (sa_env::off("SA_STEP_SMOOTH"))
            g_stepSmooth.store(false);
        g_stampsKept = sa_env::defaultOn("SA_STAMPS_KEPT");
        if (sa_env::off("SA_TIMER_ATOMIC"))
            g_timerAtomic.store(false);
        if (const auto e = sa_env::opt("SA_TIMING_EVEN"))
            g_evenOn.store(*e);
        if (const auto e = sa_env::opt("SA_TIMING_STAMP"))
            g_stampOn.store(*e);
        if (const auto e = sa_env::opt("SA_INTERP"))
            gsHwSetFrameInterpolation(*e);
        if (const auto e = sa_env::optInt("SA_TIMING_STEP_MS"))
            g_fixedMs.store(std::max(0, *e), std::memory_order_relaxed);
        if (sa_env::isNonEmpty("SA_TIMING_CLOCK"))
            g_clockMode = sa_env::equalsAny("SA_TIMING_CLOCK", {"host"}).value_or(false) ? 2 : sa_env::equalsAny("SA_TIMING_CLOCK", {"ps2"}).value_or(false) ? 1 : 0;
        g_origTicks = runtime.lookupFunction(addr::kFnTimerTicks);
        if (g_clockMode != 1 && g_origTicks && runtime.lookupFunction(addr::kFnTicksSinceUpdate))
        {
            runtime.replaceFunction(addr::kFnTimerTicks, &timerTicks);
            runtime.replaceFunction(addr::kFnTicksSinceUpdate, &ticksSinceUpdate);
        }
        else
            g_clockMode = 1;
        g_origSetFlip = runtime.lookupFunction(addr::kFnSetFlipVBlanks);
        g_origUpdate = runtime.lookupFunction(addr::kFnTimerUpdate);
        g_origHud = runtime.lookupFunction(addr::kFnHudDraw);
        g_origStep = runtime.lookupFunction(addr::kFnTimerStep);
        g_origFlip = runtime.lookupFunction(addr::kFnFlipHandler);
        g_origQueue = runtime.lookupFunction(addr::kFnDmaQueue);
        g_origFlush = runtime.lookupFunction(addr::kFnPacketFlush);
        g_origSwim = runtime.lookupFunction(addr::kFnSwimResistance);
        const bool pacing = g_origFlip && g_origQueue && g_origFlush && g_origStep;
        if (!pacing && !g_vblankPace)
        {
            std::fprintf(stderr, "[timing] RenderWare flip / CTimer step not found: VBlank pacing only\n");
            g_vblankPace = true;
        }
        if (g_origHud)
            runtime.replaceFunction(addr::kFnHudDraw, &hudDraw);
        if (g_origSetFlip)
            runtime.replaceFunction(addr::kFnSetFlipVBlanks, &setFlipVBlanks);
        if (g_origUpdate)
            runtime.replaceFunction(addr::kFnTimerUpdate, &timerUpdate);
        // DMA polls. RenderWare's DMA kick (kFnDmaQueue) polls the hardware: VIF1_STAT / GIF_STAT until the channels are
        // idle, GIF_STAT's M3P after it put MSKPATH3 into the VIF1 FIFO, its FQC after the GIF channel kick. Each of those
        // reads fenced on the render worker, which runs the chains kicked before: the game thread waited for the
        // renderer ~15 times a frame (LS downtown: 90-130 ms a second, 9-13% of the game thread). The worker runs the
        // FIFO word, the GIF chain and the VIF1 chain in the order they were posted, so the states polled for come in
        // that order anyway: the polls read idle / masked / filled at once, and the two GIF_MODE stores (only read back
        // through GIF_STAT) are done by the worker in order. SA_DMA_POLL_FENCE=1: the waits as before.
        if (g_origQueue && !sa_env::is1("SA_DMA_POLL_FENCE"))
        {
            constexpr uint32_t kGifStat = 0x10003020u, kGifMode = 0x10003010u, kVif1Stat = 0x10003C00u;
            runtime.addIoReadAtPc(addr::kPcDmaIdleVif1Stat, kVif1Stat, 0u);
            runtime.addIoReadAtPc(addr::kPcDmaIdleGifStat, kGifStat, 0u);
            runtime.addIoReadAtPc(addr::kPcDmaM3pGifStat, kGifStat, 0x2u);
            runtime.addIoReadAtPc(addr::kPcDmaM3pGifStat2, kGifStat, 0x2u);
            runtime.addIoReadAtPc(addr::kPcDmaFqcGifStat, kGifStat, 1u << 24);
            runtime.addIoReadAtPc(addr::kPcDmaFqcGifStat2, kGifStat, 1u << 24);
            runtime.addIoReadAtPc(addr::kPcDmaEndVif1Stat, kVif1Stat, 0u);
            runtime.addIoReadAtPc(addr::kPcDmaEndGifStat, kGifStat, 0u);
            runtime.addIoStorePostedAtPc(addr::kPcDmaImtGifMode, kGifMode);
            runtime.addIoStorePostedAtPc(addr::kPcDmaEndGifMode, kGifMode);
        }
        if (pacing)
        {
            // [sa] the VIF1 chains of RenderWare's DMA queue walked beside the game (see packetFlush, timerUpdate)
            ps2chain::setAsyncDoneHook([](void *user, uint64_t serial) {
                static_cast<PS2Runtime *>(user)->postEeEvent({EeEventType::Dmac, 0u, serial});
            }, &runtime);
            ps2chain::setWalkNowPredicate(&walkChainNow);
            ps2chain::addAsyncKickPc(addr::kPcDmaKickChain);
            ps2chain::addAsyncKickPc(addr::kPcDmaKickChain2);
            ps2chain::addAsyncKickPc(addr::kPcDmaKickGif); // (PS2X_GIF_CHAIN_ASYNC)
            hookIfFound(runtime, addr::kFnRasterLock, g_rasterLock.orig, &rasterLockHook<g_rasterLock, false, false>);
            hookIfFound(runtime, addr::kFnRasterUnlock, g_rasterUnlock.orig, &rasterLockHook<g_rasterUnlock, false, true>);
            hookIfFound(runtime, addr::kFnPaletteLock, g_paletteLock.orig, &rasterLockHook<g_paletteLock, true, false>);
            hookIfFound(runtime, addr::kFnPaletteUnlock, g_paletteUnlock.orig, &rasterLockHook<g_paletteUnlock, true, true>);
            if (!g_rasterLock.orig || !g_rasterUnlock.orig || !g_paletteLock.orig || !g_paletteUnlock.orig)
                ps2chain::setGifAsync(false); // nothing says when a texture is written: at the kick
            runtime.replaceFunction(addr::kFnTimerStep, &timerStep);
            core::rw::flip::Game flip;
            flip.vblankHandler = addr::kFnFlipHandler;
            flip.dmaQueue = addr::kFnDmaQueue;
            flip.packetFlush = addr::kFnPacketFlush;
            flip.flipPending = addr::kFlipPending;
            flip.vblankOriginal = g_origFlip;
            flip.dmaQueueOriginal = g_origQueue;
            flip.packetFlushOriginal = g_origFlush;
            flip.mayRaise = &mayRaiseFlip;
            flip.csrNoFence = &flipCsrNoFence;
            flip.fenceEveryRun = false; // (the setting written only around a run without the fence)
            flip.flipped = &flipTaken;
            flip.showAtFlip = &hostPaced;
            flip.vblankFlip = &flipAtVBlank;
            flip.beforeQueue = &beforeDmaQueue;
            flip.beforeFlush = &beforePacketFlush;
            flip.afterFlush = &afterPacketFlush;
            flip.flipMuted = &pardraw::muted; // SA_PARDRAW (sa_pardraw.h): the drawing thread's handler run is not a game frame
            flip.flipElsewhere = &pardraw::flipOnSide; // ... and that thread takes its own flips
            flip.ownFlush = &sideFlush;
            flip.usedRaster = &usedRaster;
            core::rw::flip::install(runtime, flip);
            if (g_origSwim)
                runtime.replaceFunction(addr::kFnSwimResistance, &swimResistance);
        }
        if (sa_env::off("SA_TIMING_CUTOBJ"))
            g_cutObjFix = false;
        if ((g_origCutObj = sa_overlays::cutsceneFunction(addr::kFnCutsceneObjectControl)))
            ps2_overlay::wrap(g_origCutObj, &cutsceneObjectControl);
        else
            std::fprintf(stderr, "[timing] cutscene object control (CUTSCENE.NM 0x%x) not found: no fix below a step of 0.5\n",
                         addr::kFnCutsceneObjectControl);
        if (sa_env::is1("SA_TIMING_DIAG"))
        {
            g_origMoveForce = runtime.lookupFunction(addr::kFnApplyMoveForce);   // CPhysical::ApplyMoveForce(this, force*)
            g_origPointForce = runtime.lookupFunction(addr::kFnApplyForceAtPoint);  // force at a point (this, force*, point*, turn)
            if (g_origMoveForce && g_origPointForce)
            {
                runtime.replaceFunction(addr::kFnApplyMoveForce, &moveForce);
                runtime.replaceFunction(addr::kFnApplyForceAtPoint, &pointForce);
                hookIfFound(runtime, addr::kFnPowf, g_origPowDiag, &powDiag);
                hookIfFound(runtime, addr::kFnWheelForces, g_origWheel, &wheelDiag);
            }
            else
                g_origMoveForce = nullptr;
        }
        if (const char *e = sa_env::nonEmpty("SA_ANIMTRACE"); e && (g_origAnimUpd = runtime.lookupFunction(addr::kFnAnimUpdate)))
        {
            g_animTrace = std::fopen(e, "w");
            runtime.replaceFunction(addr::kFnAnimUpdate, &animUpdateDiag);
        }
        installPhysicsFixes(runtime);
        installSkyFixes(runtime);
        installIdleCamFix(runtime);
        installEngineSoundFix(runtime);
        installRadarFix(runtime);
        installBedsFix(runtime);
        installHoseFix(runtime);
        installScriptsFix(runtime);
        installRhythmFix(runtime);
        installScriptCamFix(runtime);
        installScriptClocksFix(runtime);
        installTimeCycleFix(runtime);
        g_appliedMilli.store(-2, std::memory_order_relaxed); // apply once now
        applyPresentRate();
        std::fprintf(stderr, "[timing] frame cap %d (%s), game clock %s, step floor %.3f above 100 fps (%.0f fps)\n", g_cap.load(),
                     g_vblankPace ? "VBlank pacing only" : "host pacing", g_clockMode == 2 ? "host" : g_clockMode == 1 ? "emulated TIMER1 (the PS2's, no hook)" : "auto",
                     minStep(), maxFps());

        // gifchain [on|off] -> ok <now on|off> possible=<0|1> kicks=<GIF chains> async=<walked beside the game>: PS2X_GIF_CHAIN_ASYNC
        // while the game runs, from the next kick on (ps2_chain_async.h; tools/pair_natives.py)
        ps2control::addCommand("gifchain", [](const std::string &args, ps2control::Reply reply) {
            if (!args.empty() && args != "on" && args != "off")
                return reply("error usage: gifchain [on|off]");
            if (!args.empty())
                ps2chain::setGifAsync(args == "on");
            const ps2chain::GifCounts c = ps2chain::gifCounts();
            reply(fmt("ok %s possible=%d kicks=%llu async=%llu", c.on ? "on" : "off", c.possible ? 1 : 0, static_cast<unsigned long long>(c.kicks),
                      static_cast<unsigned long long>(c.async)));
        });
        // presents [N | state | dump <file>]: the present timeline (rhi/present_log.h): intervals between the display's real
        // presents in refreshes, repeats of a game frame, GPU times, drawable waits; the last N (60) rows. `state`: summary +
        // last 120 rows (F9's state.txt). dump <file>: every row as CSV. PS2X_PRESENT_LOG=0 turns it off, PS2X_PRESENT_LOG_HZ
        // sets the refresh rate to count in (default: the window's monitor)
        ps2control::addCommand("presents", [](const std::string &args, ps2control::Reply reply) {
            double hz = platform::displayRefreshHz();
            if (const double e = sa_env::doubleOr("PS2X_PRESENT_LOG_HZ", 0.0); e > 1.0)
                hz = e;
            const double periodMs = 1000.0 / (hz > 1.0 ? hz : 60.0);
            if (args.rfind("dump ", 0) == 0)
            {
                const std::string path = args.substr(5);
                return reply(presentlog::dump(path, periodMs) ? "ok " + path : "error: cannot write " + path);
            }
            if (args == "fg" || args.rfind("fg ", 0) == 0) // [sa] frame generation: when the display showed each picture
                return reply(presentlog::displayedReport(periodMs, args.size() > 3 ? args.substr(3) : std::string()));
            int rows = 60;
            if (args == "state")
                rows = 120;
            else if (!args.empty() && std::atoi(args.c_str()) > 0)
                rows = std::min(std::atoi(args.c_str()), 600);
            reply(presentlog::report(periodMs, rows));
        });

        // timing [reset | cap N]
        ps2control::addCommand("timing", [](const std::string &args, ps2control::Reply reply) {
            if (args == "flight") // [sa] F9: recent aircraft state, no guest writes
                return reply(flightStatus());
            if (args == "reset")
            {
                g_updates.store(0);
                g_stepSum.store(0.0);
                g_stepMin.store(1e9);
                g_stepMax.store(0.0);
                return reply("ok");
            }
            if (args == "atomic" || args.rfind("atomic ", 0) == 0) // [sa] CJSPASM: CTimer::Update whole (1) or cuttable (0)
            {
                if (args.size() > 7)
                    g_timerAtomic.store(std::atoi(args.c_str() + 7) != 0);
                return reply(fmt("ok atomic=%d cut=%llu updates=%llu", g_timerAtomic.load() ? 1 : 0,
                                 static_cast<unsigned long long>(g_timerCut.load()), static_cast<unsigned long long>(g_updates.load())));
            }
            if (args == "stamps" || args.rfind("stamps ", 0) == 0) // the pictures' time stamps kept with their pictures (1) or not (0)
            {
                if (args.size() > 7)
                    g_stampsKept.store(std::atoi(args.c_str() + 7) != 0);
                return reply(fmt("ok stamps=%d own=%llu none=%llu vblank=%llu", g_stampsKept.load() ? 1 : 0, static_cast<unsigned long long>(ps2FrameStampCount(0)),
                                 static_cast<unsigned long long>(ps2FrameStampCount(1)), static_cast<unsigned long long>(ps2FrameStampCount(2))));
            }
            if (args.rfind("trace ", 0) == 0)
            {
                // trace <frames> [p:<off>|v:<off>|a:<addr>,...]
                char spec[512] = {};
                unsigned frames = 0;
                std::sscanf(args.c_str() + 6, "%u %511s", &frames, spec);
                std::vector<TraceWatch> watch;
                for (char *tok = std::strtok(spec, ","); tok; tok = std::strtok(nullptr, ","))
                    if (std::strlen(tok) > 2 && tok[1] == ':')
                        watch.push_back({tok[0], static_cast<uint32_t>(std::strtoul(tok + 2, nullptr, 16))});
                std::lock_guard<std::mutex> lock(g_traceMutex);
                g_trace.clear();
                g_trace.reserve(std::min(frames, 100000u));
                g_traceWatch = watch;
                g_traceWant = std::min(frames, 100000u);
                g_padScriptStart = 0;
                return reply(fmt("ok trace=%u watch=%zu", static_cast<unsigned>(g_traceWant.load()), watch.size()));
            }
            if (args == "script" || args.rfind("script ", 0) == 0) // not `scripts` and `scriptcam` (below)
            {
                std::vector<PadStep> steps;
                for (const char *p = args.c_str() + 6; *p;)
                {
                    PadStep s{};
                    int used = 0;
                    if (std::sscanf(p, " %u:%x:%f:%f%n", &s.ms, &s.buttons, &s.x, &s.y, &used) != 4)
                        break;
                    steps.push_back(s);
                    p += used;
                    p += *p == ',';
                }
                std::lock_guard<std::mutex> lock(g_traceMutex);
                g_padScript = steps;
                g_padScriptOn = !steps.empty();
                g_padScriptStart = g_trace.empty() ? 0u : rd32(addr::kTimerMs); // in a running trace at once: no frame without a pad
                // a driver outside the game sets the pad and sees the newest frame in one question
                return reply(fmt("ok steps=%zu", steps.size()) + (g_trace.empty() ? std::string() : " " + traceLine(g_trace.back())));
            }
            if (args.rfind("hold ", 0) == 0)
            {
                g_padScriptHold = static_cast<uint32_t>(std::max(0, std::atoi(args.c_str() + 5)));
                return reply(fmt("ok hold_ms=%u", g_padScriptHold.load()));
            }
            if (args == "sky" || args.rfind("sky ", 0) == 0)
                return reply(skyCommand(args.size() > 4 ? args.substr(4) : std::string()));
            if (args == "idlecam" || args.rfind("idlecam ", 0) == 0)
                return reply(idleCamCommand(args.size() > 8 ? args.substr(8) : std::string()));
            if (args == "engine" || args.rfind("engine ", 0) == 0)
                return reply(engineSoundCommand(args.size() > 7 ? args.substr(7) : std::string()));
            if (args == "radar" || args.rfind("radar ", 0) == 0)
                return reply(radarCommand(args.size() > 6 ? args.substr(6) : std::string()));
            if (args == "beds" || args.rfind("beds ", 0) == 0)
                return reply(bedsCommand(args.size() > 5 ? args.substr(5) : std::string()));
            if (args == "hose" || args.rfind("hose ", 0) == 0)
                return reply(hoseCommand(args.size() > 5 ? args.substr(5) : std::string()));
            if (args == "scripts" || args.rfind("scripts ", 0) == 0)
                return reply(scriptsCommand(args.size() > 8 ? args.substr(8) : std::string()));
            if (args == "rhythm" || args.rfind("rhythm ", 0) == 0)
                return reply(rhythmCommand(args.size() > 7 ? args.substr(7) : std::string()));
            if (args == "scriptcam" || args.rfind("scriptcam ", 0) == 0)
                return reply(scriptCamCommand(args.size() > 10 ? args.substr(10) : std::string()));
            if (args == "clocks" || args.rfind("clocks ", 0) == 0)
                return reply(scriptClocksCommand(args.size() > 7 ? args.substr(7) : std::string()));
            if (args == "timecyc" || args.rfind("timecyc ", 0) == 0)
                return reply(timecycCommand(args.size() > 8 ? args.substr(8) : std::string()));
            if (args == "phys" || args.rfind("phys ", 0) == 0)
                return reply(physicsCommand(args.size() > 5 ? args.substr(5) : std::string()));
            if (args.rfind("forcelog ", 0) == 0)
            {
                std::lock_guard<std::mutex> lock(g_traceMutex);
                g_force.clear();
                g_forceFrame = 0;
                g_forceFrames.store(static_cast<uint32_t>(std::atoi(args.c_str() + 9)));
                return reply(g_origMoveForce ? "ok" : "error needs SA_TIMING_DIAG=1");
            }
            if (args.rfind("forcedump ", 0) == 0)
            {
                std::lock_guard<std::mutex> lock(g_traceMutex);
                FILE *f = std::fopen(args.c_str() + 10, "w");
                if (!f)
                    return reply("error open");
                std::fprintf(f, "frame,step,ra,dv_right,dv_fwd,dv_up,x\n");
                for (const ForceRec &r : g_force)
                    std::fprintf(f, "%u,%.5f,%x,%.7g,%.7g,%.7g,%.7g\n", r.frame, r.step, r.ra, r.dv[0], r.dv[1], r.dv[2], r.dv[3]);
                std::fclose(f);
                return reply(fmt("ok records=%zu", g_force.size()));
            }
            if (args.rfind("watch ", 0) == 0)
            {
                // watch <lo>,<hi>[,<value>[,<mask>]]: the guest write watch (debug/watch.cpp), armed at the next frame
                std::lock_guard<std::mutex> lock(g_traceMutex);
                g_pendingWatch = args.substr(6);
                return reply("ok");
            }
            if (args.rfind("tracedump ", 0) == 0)
            {
                std::lock_guard<std::mutex> lock(g_traceMutex);
                FILE *f = std::fopen(args.c_str() + 10, "w");
                if (!f)
                    return reply("error open");
                std::fprintf(f, "ns,time_ms,step,in_veh,x,y,z,vx,vy,vz");
                for (size_t i = 0; i < g_traceWatch.size() && i < kTraceWatches; ++i)
                    std::fprintf(f, ",w%zu", i);
                std::fprintf(f, "\n");
                for (const TraceRec &r : g_trace)
                    std::fprintf(f, "%s\n", traceLine(r).c_str());
                std::fclose(f);
                return reply(fmt("ok frames=%zu", g_trace.size()));
            }
            if (args.rfind("jitter ", 0) == 0) // jitter <ms> <every>: 0 0 = off
            {
                int ms = 0, every = 0;
                std::sscanf(args.c_str() + 7, "%d %d", &ms, &every);
                g_jitterMs.store(std::max(0, ms), std::memory_order_relaxed);
                g_jitterEvery.store(std::max(0, every), std::memory_order_relaxed);
                return reply(fmt("ok jitter_ms=%d every=%d", g_jitterMs.load(), g_jitterEvery.load()));
            }
            if (args.rfind("packet ", 0) == 0) // tests of waitInHook: packets of this many bytes fill up, and are waited for, more often; 0: the game's own
            {
                static const uint32_t s_own = sa_guest::load<uint32_t>(g_ram, addr::kPacketHalfSize, true);
                const int n = std::atoi(args.c_str() + 7);
                const uint32_t size = n > 0 ? std::clamp(static_cast<uint32_t>(n) & ~15u, 0x4000u, s_own) : s_own;
                std::memcpy(g_ram + addr::kPacketHalfSize, &size, 4);
                return reply(sa_str::fmt("ok %u of %u bytes", size, s_own));
            }
            if (args == "waits")
                return reply(sa_str::fmt("ok %llu in hooks, %llu not ended", static_cast<unsigned long long>(core::rw::flip::heldWaits().ran),
                                         static_cast<unsigned long long>(core::rw::flip::heldWaits().left)));
            if (args.rfind("step ", 0) == 0)
            {
                g_fixedMs.store(std::max(0, std::atoi(args.c_str() + 5)), std::memory_order_relaxed);
                std::fprintf(stderr, "[timing] fixed step %d ms\n", g_fixedMs.load());
                return reply(fmt("ok step_ms=%d", g_fixedMs.load()));
            }
            if (args == "cutobj" || args.rfind("cutobj ", 0) == 0) // [sa] cutscene objects below a step of 0.5
            {
                if (args.size() > 7)
                    g_cutObjFix.store(std::atoi(args.c_str() + 7) != 0);
                return reply(fmt("ok cutobj=%d fixed=%llu", g_cutObjFix.load() ? 1 : 0,
                                 static_cast<unsigned long long>(g_cutObjFixed.load())));
            }
            if (args.rfind("even ", 0) == 0)
            {
                g_evenOn.store(std::atoi(args.c_str() + 5) != 0);
                return reply(fmt("ok even=%d", g_evenOn.load() ? 1 : 0));
            }
            if (args.rfind("stamp ", 0) == 0)
            {
                g_stampOn.store(std::atoi(args.c_str() + 6) != 0);
                return reply(fmt("ok stamp=%d", g_stampOn.load() ? 1 : 0));
            }
            if (args.rfind("interp", 0) == 0)
            {
                const std::string v = args.size() > 7 ? args.substr(7) : std::string();
                if (v == "0" || v == "1")
                    gsHwSetFrameInterpolation(v == "1");
                return reply("ok " + gsHwInterpReport(v == "reset"));
            }
            if (args.rfind("cap ", 0) == 0)
            {
                const std::string v = args.substr(4);
                setFrameCap(v == "unlimited" ? kCapUnlimited : std::atoi(v.c_str()));
                return reply(fmt("ok cap=%d", frameCap()));
            }
            reply(status());
        });
    }
}
