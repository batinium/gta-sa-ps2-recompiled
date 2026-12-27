// [sa] Idle camera at frame rates above 30 fps (SLUS_209.46 v1.03; $gp = 0x66B0F0).
//
// What the game does after the player has left the pad alone for a while (the "idle camera": the follow camera turns into
// slow shots round the player with a zoom and a hand-held shake). It lives in an object at 0x6FF2C0 (Init 0x206A30, run
// from CCam::Process_FollowPed at 0x209AE4, CCam::Process 0x201AC0 calls its reset check 0x206990):
// - delay: the object counts game FRAMES in which the pad's last-touched time (pad + 0x80, 0x700BC0) did not change
//   (0x207B90: object + 0x94 += 1, reset when the stamp changes or the camera stops running); the idle camera starts when
//   that count is above object + 0x28 / 1000 x 30 (0x207C00; 90000 ms -> 2700 frames). At 30 fps that is 90 s; with a
//   higher frame cap it started in 90 x 30 / fps seconds (45 s at 60 fps, 19 s at 144).
// - shake: every frame the camera calls 0x2281D0 (also two other cinematic cameras, 0x227408 / 0x228978) which adds
//   rand() impulses to a sway offset (struct + 0x24..0x2C) and picks new random targets (struct + 0 / 4 / 8): one step of
//   a random process per call, with no time step. At 60 fps the sway moves twice as often per second, at 144 about five
//   times; it shook a lot.
// - target choice: object + 0x54 counts the frames in which the line-of-sight test (0x206C90) failed; above object + 0x50
//   (14) the camera gives up on the target and picks another (so 14 frames = 0.47 s at 30 fps, 0.1 s at 144).
// Everything else of it (zoom, shot changes, ease-in: 0x206E00, 0x207040, 0x207440, 0x2076F0) already runs on game time
// (CTimer::m_snTimeInMilliseconds).
//
// Corrected below the 30 fps step (50/30, ms_fTimeStep at 0x66BA30): the frame counts advance by step x 0.6 (fraction of
// a PS2 frame) per frame, the shake call runs once per 1/30 s of game time (the other frames keep the sway where it is).
// Nothing changes at a step of 50/30 or more (cap 30, or a game slower than 30 fps).
// SA_TIMING_IDLECAM=0: as is. `timing idlecam [0|1|reset]`: switch live / the measured numbers.
#include "game/sa_ramview.h"
#include "core/guest/whole_call.h"
#include "game/sa_timing.h"
#include "game/sa_addr.h" // game addresses (SLUS_209.46)
#include "game/sa_controls.h" // [sa] STEADYCAM
#include "game/sa_guest.h" // [sa] bugs3: inSpan / load / store
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ps2_memory.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>

namespace gtasa::timing
{
    namespace
    {
        constexpr float kRefStep = 50.0f / 30.0f;       // the PS2's 30 fps frame (ms_fTimeStep of 1 = 20 ms)
        constexpr double kRefMs = 1000.0 / 30.0;        // game time of one PS2 frame
        constexpr uint32_t kObjDelayMs = 0x28;          // float: pad idle time before it starts
        constexpr uint32_t kObjFailCount = 0x54;        // line-of-sight failures
        constexpr uint32_t kObjIdleFrames = 0x94;       // frames with an unchanged pad stamp

        gtasa::RamPtr g_ram; // game/sa_ramview.h
        PS2Runtime::RecompiledFunction g_origFrames = nullptr, g_origSight = nullptr, g_origShake = nullptr;
        bool g_on = true;

        // [sa] bugs3: through sa_guest (null RAM / outside it: 0, nothing written); these had no bound or null check
        uint32_t rd32(uint32_t a) { return sa_guest::load<uint32_t>(g_ram, a, sa_guest::inSpan(a, 4)); }
        void wr32(uint32_t a, uint32_t v) { sa_guest::store(g_ram, a, sa_guest::inSpan(a, 4), v); }
        float rdF(uint32_t a) { return sa_guest::load<float>(g_ram, a, sa_guest::inSpan(a, 4)); }

        // the fraction of a PS2 frame this game frame is (1 at the 30 fps step or a slower game)
        double frameFraction()
        {
            const float s = rdF(addr::kTimerTimeStep);
            if (!g_on || !(s > 0.0f) || s >= kRefStep * 0.999f)
                return 1.0;
            return static_cast<double>(s) * 20.0 / kRefMs;
        }

        // measurements (`timing idlecam`)
        uint32_t g_frameCalls = 0, g_frameIncs = 0, g_sightIncs = 0, g_sightKept = 0, g_shakeCalls = 0, g_shakeRun = 0;
        double g_shakeGameMs = 0.0;
        uint32_t g_maxIdleFrames = 0;

        // 0x207B90: object + 0x94 counts frames with an unchanged pad stamp; counted in PS2 frames of game time
        double g_idleAcc = 0.0;
        uint32_t g_idleWritten = 0;

        core::hook::WholeSite g_framesSite{"idle camera frames"};
        PS2_GUEST_CC void idleFrames(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t before = rd32(addr::kIdleCamObj + kObjIdleFrames);
            if (!core::hook::callWhole(g_framesSite, g_origFrames, rdram, ctx, runtime))
                return;
            const uint32_t after = rd32(addr::kIdleCamObj + kObjIdleFrames);
            ++g_frameCalls;
            if (gtasa::controls::steadyCameraOn()) // [sa] STEADYCAM: no idle time builds up, the idle camera never starts
            {
                g_idleAcc = 0.0;
                g_idleWritten = 0;
                wr32(addr::kIdleCamObj + kObjIdleFrames, 0u);
                return;
            }
            if (before != g_idleWritten) // reset by the game (or never written): continue from its value
                g_idleAcc = static_cast<double>(before);
            if (after == before + 1u)
            {
                ++g_frameIncs;
                const double k = frameFraction();
                g_idleAcc += k;
                g_idleWritten = static_cast<uint32_t>(g_idleAcc);
                wr32(addr::kIdleCamObj + kObjIdleFrames, g_idleWritten);
            }
            else
            {
                g_idleAcc = static_cast<double>(after);
                g_idleWritten = after;
            }
            g_maxIdleFrames = std::max(g_maxIdleFrames, g_idleWritten);
        }

        // 0x206C90 (line of sight to the target): object + 0x54 counts its failures; below the 30 fps step a failure
        // counts for its fraction of a frame
        double g_sightAcc = 0.0;

        core::hook::WholeSite g_sightSite{"idle camera line of sight", core::hook::WholeSite::Kind::Watch};
        PS2_GUEST_CC void lineOfSight(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t before = rd32(addr::kIdleCamObj + kObjFailCount);
            core::hook::callWhole(g_sightSite, g_origSight, rdram, ctx, runtime);
            const uint32_t after = rd32(addr::kIdleCamObj + kObjFailCount);
            if (after == before + 1u)
            {
                ++g_sightIncs;
                g_sightAcc += frameFraction();
                if (g_sightAcc >= 1.0 - 1e-9)
                    g_sightAcc -= 1.0;
                else
                {
                    wr32(addr::kIdleCamObj + kObjFailCount, before);
                    ++g_sightKept;
                }
            }
            else if (after == 0u)
                g_sightAcc = 0.0;
        }

        // 0x2281D0 (the sway): one call per PS2 frame of game time
        struct ShakeState
        {
            double acc = 0.0;
            uint32_t frame = 0xFFFFFFFFu;
            bool run = true;
        };
        std::map<uint32_t, ShakeState> g_shake;

        PS2_GUEST_CC void shake(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t self = GPR_U32(ctx, 4);
            ShakeState &st = g_shake[self];
            const uint32_t frame = rd32(addr::kFrameCounter);
            const float s = rdF(addr::kTimerTimeStep);
            ++g_shakeCalls;
            if (frame != st.frame)
            {
                const bool fix = g_on && s > 0.0f && s < kRefStep * 0.999f;
                if (!fix || frame - st.frame > 1u) // no fix, or the camera was not running last frame: run at once
                {
                    st.acc = 0.0;
                    st.run = true;
                }
                else
                {
                    st.acc += static_cast<double>(s) * 20.0;
                    st.run = st.acc >= kRefMs - 0.5;
                    if (st.run)
                        st.acc = std::max(0.0, st.acc - kRefMs);
                }
                st.frame = frame;
                g_shakeGameMs += static_cast<double>(s) * 20.0;
            }
            if (st.run)
            {
                ++g_shakeRun;
                g_origShake(rdram, ctx, runtime);
                return;
            }
            ctx->pc = GPR_U32(ctx, 31);
        }
    }

    std::string idleCamCommand(const std::string &args)
    {
        if (args == "0" || args == "1")
        {
            g_on = args == "1";
            g_idleWritten = 0;
            g_idleAcc = 0.0;
            g_sightAcc = 0.0;
            g_shake.clear();
        }
        char buf[512];
        const float delay = g_ram ? rdF(addr::kIdleCamObj + kObjDelayMs) : 0.0f;
        std::snprintf(buf, sizeof buf,
                      "ok idlecam=%d hooked=%d%d%d idle_frames=%u max_idle_frames=%u start_at_frames=%.0f fail_count=%u active=%d frame_calls=%u frame_incs=%u "
                      "sight_incs=%u sight_kept=%u shake_calls=%u shake_run=%u shake_game_s=%.2f shake_runs_per_game_s=%.1f",
                      g_on ? 1 : 0, g_origFrames ? 1 : 0, g_origSight ? 1 : 0, g_origShake ? 1 : 0,
                      g_ram ? rd32(addr::kIdleCamObj + kObjIdleFrames) : 0u, g_maxIdleFrames, delay / 1000.0f * 30.0f,
                      g_ram ? rd32(addr::kIdleCamObj + kObjFailCount) : 0u, g_ram ? (rd32(addr::kIdleCamActiveWord) & 1u) : 0, g_frameCalls, g_frameIncs, g_sightIncs,
                      g_sightKept, g_shakeCalls, g_shakeRun, g_shakeGameMs / 1000.0,
                      g_shakeGameMs > 0.0 ? g_shakeRun / (g_shakeGameMs / 1000.0) : 0.0);
        if (args == "reset")
        {
            g_frameCalls = g_frameIncs = g_sightIncs = g_sightKept = g_shakeCalls = g_shakeRun = 0;
            g_shakeGameMs = 0.0;
            g_maxIdleFrames = 0;
        }
        return buf;
    }

    void installIdleCamFix(PS2Runtime &runtime)
    {
        g_ram = runtime.memory().getRDRAM();
        if (sa_env::off("SA_TIMING_IDLECAM"))
            g_on = false;
        // hooked in both cases so `timing idlecam 1` / the measurements work; off = the game's own counting
        hookIfFound(runtime, addr::kFnIdleCamFrames, g_origFrames, &idleFrames);
        hookIfFound(runtime, addr::kFnIdleCamLineOfSight, g_origSight, &lineOfSight);
        hookIfFound(runtime, addr::kFnCamShake, g_origShake, &shake);
        std::fprintf(stderr, "[timing] idle camera below the 30 fps step (start delay, sway, target retries): %s\n",
                     g_on && g_origFrames && g_origSight && g_origShake ? "on" : "off (SA_TIMING_IDLECAM=0)");
    }
}
