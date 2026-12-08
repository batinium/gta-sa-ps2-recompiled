// [sa] Game logic that depends on the frame rate (SLUS_209.46 v1.03), corrected for steps below the PS2's.
//
// SA measures each frame (CTimer's step, 1.0 = 20 ms) and most of its physics scales with it, but some code was only
// ever run at the PS2's 30 fps (step 1.667; the step floor of 0.5 kept it from going below) and does something per
// frame. With the frame cap above 30 (sa_timing.cpp) these run at smaller steps and behave differently; each fix below
// makes the code act as it does at the 30 fps reference (kRefStep) and does nothing at a step of kRefStep or more, so
// the PS2 path (cap 30) is unchanged. Measured with `timing step <ms>` / `timing trace` (internal notes, Phase F3).
//
// - Engine inertia (CTransmission's drive acceleration 0x166730): the drive force is scaled by 1 - inertia x (the
//   change of the engine's rev target since the LAST FRAME), smoothed with 0.85 per frame. At a smaller step the
//   per-frame change is smaller, so the car pulled harder: +20% acceleration in 2nd gear at 4 ms frames (Infernus,
//   10.1 -> 12.4 speed units per s). Corrected: the change is taken over the last kRefStep of game time (as a 30 fps
//   frame saw it, also for the jumps at a start or a gear change) and the smoothing runs per kRefStep
//   (0.85 ^ (step / kRefStep) a frame). SA_TIMING_PHYS_DRIVE=0: off.
// - Jump height (CTaskSimpleJump's launch 0x4C6A80 -> ApplyMoveForce at 0x4C6BA4): the launch is an impulse and the
//   flight is integrated per frame (speed first, then position), which at 30 fps lands lower than the exact curve by
//   gravity x step / 2 of launch speed (0.82 vs 0.90 at 4 ms frames: +10%). Corrected: the launch speed is lowered by
//   gravity x (kRefStep - step) / 2, which gives the 30 fps peak and air time exactly. SA_TIMING_PHYS_JUMP=0: off.
// - Boats' planing lift (CBoat::ProcessControl 0x171840, ApplyMoveForce at 0x171F14): speed^2 x the buoyancy impulse
//   (already x step) x step again, so per second it shrank with the step: at 4 ms frames a Speeder barely planed, sat
//   deeper and topped out at ~25 instead of ~48 speed units after 5 s. Corrected: x kRefStep / step, within the
//   game's own limit for it (0.008 x handling +0x14 x mass x step). SA_TIMING_PHYS_BOAT=0: off.
// - max(step, 0.5): six places divide or multiply by the step floored at 0.5 (written when the step never went below
//   it). Below 0.5 (above 100 fps) they act as at 0.5. Boats' water drag (0x1497B0 / 0x324A80: the buoyancy force /
//   (mass x max(step, 0.5)) turned into pow(1 - .., step) damping), a vehicle in water (0x2B5100, the same), a bike's
//   lean target from the sideways speed change (0x325200), a turn force in 0x171840: the value is scaled back to the
//   one with the real step at the next call (powf 0x53B368 / ApplyTurnForce 0x24C650, by return address).
//   SA_TIMING_PHYS_CLAMP=0: off. (0x478130, a ped's stuck counter in frames against 50 / (4 max(step, 0.5)): not
//   changed, 0.1 s instead of 0.25 s at 240 fps.)
// - Bikes reversing from a stop (0x166730 from 0x325200): brake held at a stop = negative gas; first gear changes down to
//   reverse below -0.01. At 30 fps the BMX reversed at its cap (9 km/h); at small steps the friction ate the push and it
//   never moved back (cars / motorbikes still did). Corrected: a bike's drive with negative gas, not rolling forward, is
//   the 30 fps frame's push (x kRefStep / step). SA_TIMING_PHYS_REVERSE=0: off.
// - Moving while aiming (the use-gun task: MP5, M4 / AK, Desert Eagle and the other weapons that walk while aiming; the
//   player and armed peds): the stick sets a move command that follows it by at most 0.07 x step a frame (0x405910), and
//   the move anims (0x406500) take a command with |x| + |y| below 0.1 as "not moving": stand anim, command set back to 0.
//   At 30 fps the first frame's 0.117 is past 0.1; below a step of 1.43 (above 35 fps) one frame never gets there and
//   the reset starts the ramp over every frame: CJ aimed but did not move (MP5 0 m/s at 60 and 120 fps; 2.8 at 30), or
//   only after a long frame happened to pass 0.1 (M4 0.75 m/s at 60). Corrected: while the stick asks for movement
//   (its target is past 0.1 and the command is still rising toward it), the reset keeps the command, so it reaches 0.1
//   after the same 29 ms of game time as at 30 fps and the walk speed is the 30 fps one. SA_TIMING_PHYS_AIMWALK=0: off.
// SA_TIMING_PHYS=0: all off.
#include "game/sa_timing.h"
#include "game/sa_addr.h" // game addresses (SLUS_209.46)
#include "game/sa_guest.h" // guest RAM readers (inRam, rd32Masked, load, store)
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ps2_memory.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>

namespace gtasa::timing
{
    namespace
    {
        constexpr float kRefStep = 50.0f / 30.0f;          // the PS2's 30 fps frame
        constexpr float kGravity = 0.008f;                 // CPhysical gravity per step^2 (0x24E2E0)

        constexpr uint32_t kTransInertia = 0x54u;          // tTransmissionData: engine inertia

        constexpr uint32_t kPhysMass = 0x8Cu;

        // max(step, 0.5) sites: at steps below 0.5 these used 0.5 (SA_TIMING_PHYS_CLAMP=0: as they are)
        constexpr float kFloor = 0.5f;

        uint8_t *g_ram = nullptr;
        PS2Runtime::RecompiledFunction g_origDrive = nullptr, g_origMoveForce = nullptr, g_origPowf = nullptr, g_origTurnForce = nullptr;
        PS2Runtime::RecompiledFunction g_origGunMoveCmd = nullptr, g_origGunMoveAnim = nullptr;
        bool g_drive = true, g_jump = true, g_clamp = true, g_boat = true, g_reverse = true, g_aimWalk = true;
        uint32_t g_reverseCount = 0; // frames reverseFromStop scaled (diagnostics: `timing phys`)
        uint32_t g_aimWalkKept = 0;  // move commands aimWalkAnim kept (diagnostics: `timing phys`)

        // [sa] bugs3: sa_guest::inRam (was `a >= kGuestRamLow && a + 4 <= PS2_RAM_SIZE`, which wraps for a >= 0xFFFFFFFC)
        float rdF(uint32_t a) { return sa_guest::load<float>(g_ram, a, sa_guest::inRam(a, 4)); }
        void wrF(uint32_t a, float f) { sa_guest::store(g_ram, a, sa_guest::inRam(a, 4), f); }
        float step() { return rdF(addr::kTimerTimeStep); }

        // 0x166730 (a0 transmission, a1 gas pedal*, a2 gear*, a3 gear change*, t0 speed*, t1 rev*, t2 inertia*, t3 all
        // wheels on the ground, stack: handling cheat). On the ground it ends with: d = (rev target - *t1) x cheat factor;
        // f = clamp(1 - d x inertia, 0.1, 1); *t2 = 0.85 *t2 + 0.15 f; result *= *t2; *t1 = rev target; later factors
        // (rev limit) only multiply. Corrected: d is the change of the rev target over the last kRefStep of game time
        // (each vehicle's targets kept for that long), as a 30 fps frame saw it, and the smoothing runs per kRefStep;
        // from *t1 / *t2 before and after the call the result is rescaled to that.
        struct RevHistory
        {
            static constexpr int kN = 64;
            float t[kN], rev[kN];
            int head = 0, count = 0;
            uint32_t lastFrame = 0;
        };
        std::unordered_map<uint32_t, RevHistory> g_revHistory; // by rev* (the vehicle's +0x864), game thread only
        uint32_t g_clockFrame = 0;
        double g_stepClock = 0.0; // game time in steps, advanced once per frame on the first call

        float revAgo(RevHistory &h, float now, float rev, float step)
        {
            // the target kRefStep ago (interpolated); history shorter than that: extrapolated from the oldest
            const float want = now - kRefStep;
            float tNewer = now, revNewer = rev;
            for (int i = 1; i <= h.count; ++i)
            {
                const int k = (h.head - i + RevHistory::kN) % RevHistory::kN;
                if (h.t[k] <= want)
                {
                    const float span = tNewer - h.t[k];
                    const float a = span > 0.0f ? (want - h.t[k]) / span : 0.0f;
                    return h.rev[k] + (revNewer - h.rev[k]) * a;
                }
                tNewer = h.t[k];
                revNewer = h.rev[k];
            }
            const float age = now - tNewer;
            return age > 0.0f ? rev - (rev - revNewer) * (kRefStep / age) : rev - (rev - revNewer) * (kRefStep / step);
        }

        // Bikes reversing (0x325200 -> 0x166730 at 0x326CFC, a1 = bike +0x4A4 gas, t0 = forward speed): the control code
        // turns the brake held at a stop into negative gas; first gear changes down to reverse below its change-down speed
        // (-0.01 for the BMX), reverse is capped at the transmission's own reverse limit (-0.05). The wheel friction takes
        // back most of each frame's reverse drive, so what is left depends on the step: at 30 fps the BMX reached the cap
        // (9 km/h) in about a second; at 4-10 ms frames it settled at -0.0007 (first gear, did not move back), and with
        // the push corrected only up to |0.01| it crept at 1-2 km/h. Corrected: a bike's (types 9, 10) drive with negative
        // gas, not rolling forward (speed < 0.01), is scaled by kRefStep / step (the 30 fps frame's push); the cap is the
        // game's. SA_TIMING_PHYS_REVERSE=0: off.
        constexpr uint32_t kVehGas = 0x4A4u, kVehType = 0x5D0u;
        constexpr float kStopSpeed = 0.01f;
        bool reverseFromStop(R5900Context *ctx, float s)
        {
            const uint32_t gasPtr = GPR_U32(ctx, 5) & PS2_RAM_MASK, speedPtr = GPR_U32(ctx, 8) & PS2_RAM_MASK;
            if (!g_reverse || !(s > 0.0f) || s >= kRefStep * 0.999f || gasPtr < addr::kGuestRamLow + kVehGas || gasPtr + 0x200u >= PS2_RAM_SIZE)
                return false;
            const uint8_t type = g_ram[gasPtr - kVehGas + kVehType];
            return (type == 9u || type == 10u) && rdF(gasPtr) < 0.0f && rdF(speedPtr) < kStopSpeed;
        }

        PS2_GUEST_CC void driveAccel(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const float s = step();
            if (reverseFromStop(ctx, s))
            {
                g_origDrive(rdram, ctx, runtime);
                ctx->f[0] *= kRefStep / s;
                wrF(addr::kDriveResult, ctx->f[0]);
                ++g_reverseCount;
                return;
            }
            const uint32_t trans = GPR_U32(ctx, 4) & PS2_RAM_MASK, revPtr = GPR_U32(ctx, 9) & PS2_RAM_MASK,
                           smoothPtr = GPR_U32(ctx, 10) & PS2_RAM_MASK;
            const bool onGround = (GPR_U32(ctx, 11) & 0xFFu) != 0u;
            const bool fix = g_drive && s > 0.0f && s < kRefStep * 0.999f && revPtr >= addr::kGuestRamLow && smoothPtr >= addr::kGuestRamLow && onGround;
            const float rev0 = fix ? rdF(revPtr) : 0.0f, smooth0 = fix ? rdF(smoothPtr) : 0.0f;
            const uint8_t cheat = fix ? rdram[GPR_U32(ctx, 29) & PS2_RAM_MASK] : 0u;
            g_origDrive(rdram, ctx, runtime);
            if (!fix)
                return;
            const float result = ctx->f[0];
            const float rev1 = rdF(revPtr), smooth1 = rdF(smoothPtr);
            const float c = rdF(addr::kDriveInertiaSmooth), k = rdF(trans + kTransInertia);
            const float mul = cheat == 1u ? rdF(addr::kDriveCheatMul1) : cheat == 2u ? rdF(addr::kDriveCheatMul2) : 1.0f;
            const auto factor = [&](float d) { return std::max(std::min(1.0f, 1.0f - d * mul * k), 0.1f); };
            const float origSmooth = c * smooth0 + (1.0f - c) * factor(rev1 - rev0);
            // not the path above (early return, in the air, the recursive gear-change call): leave it
            if (!(origSmooth > 0.0f) || std::fabs(origSmooth - smooth1) > 1e-4f * std::max(1.0f, std::fabs(smooth1)))
                return;
            uint32_t frame;
            std::memcpy(&frame, rdram + addr::kFrameCounter, 4);
            if (frame != g_clockFrame)
            {
                g_stepClock += s;
                g_clockFrame = frame;
                if (g_revHistory.size() > 256u)
                    g_revHistory.clear();
            }
            const float now = static_cast<float>(std::fmod(g_stepClock, 100000.0));
            RevHistory &h = g_revHistory[revPtr];
            if (h.lastFrame + 1u != frame && h.lastFrame != frame)
                h.count = 0; // not driven last frame: start over
            const float d = rev1 - revAgo(h, now, rev1, s);
            if (h.lastFrame != frame)
            {
                h.t[h.head] = now;
                h.rev[h.head] = rev1;
                h.head = (h.head + 1) % RevHistory::kN;
                h.count = std::min(h.count + 1, RevHistory::kN);
                h.lastFrame = frame;
            }
            const float cEff = std::pow(c, s / kRefStep);
            const float smooth = cEff * smooth0 + (1.0f - cEff) * factor(d);
            const float fixed = result * smooth / origSmooth;
            wrF(smoothPtr, smooth);
            ctx->f[0] = fixed;
            wrF(addr::kDriveResult, fixed);
        }

        // 0x171E14..0x171F14: lift = |speed|^2 x handling +0x10 x 0.5 x step x (the buoyancy impulse's z, itself
        // already x step), at most 0.008 x handling +0x14 x mass x step, along the boat's up axis
        void boatLift(R5900Context *ctx, float s)
        {
            const uint32_t boat = GPR_U32(ctx, 4) & PS2_RAM_MASK, force = GPR_U32(ctx, 5) & PS2_RAM_MASK,
                           handling = GPR_U32(ctx, 19) & PS2_RAM_MASK; // $s3
            float f[3], len2 = 0.0f;
            for (int i = 0; i < 3; ++i)
            {
                f[i] = rdF(force + 4u * i);
                len2 += f[i] * f[i];
            }
            const float len = std::sqrt(len2);
            const float limit = rdF(addr::kBoatLiftLimitK) * rdF(handling + 0x14u) * rdF(boat + kPhysMass) * s;
            if (!(len > 0.0f) || !(limit > 0.0f))
                return;
            const float k = std::min(kRefStep / s, std::max(1.0f, limit / len));
            for (int i = 0; i < 3; ++i)
                wrF(force + 4u * i, f[i] * k);
        }

        // 0x24C580, ApplyMoveForce: the jump launch's impulse and a boat's planing lift (see the top of the file)
        PS2_GUEST_CC void moveForce(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const float s = step();
            if (g_boat && GPR_U32(ctx, 31) == addr::kBoatLiftRa && s > 0.0f && s < kRefStep * 0.999f)
            {
                const uint32_t force = GPR_U32(ctx, 5) & PS2_RAM_MASK;
                float f[3];
                for (int i = 0; i < 3; ++i)
                    f[i] = rdF(force + 4u * i);
                boatLift(ctx, s);
                g_origMoveForce(rdram, ctx, runtime);
                for (int i = 0; i < 3; ++i)
                    wrF(force + 4u * i, f[i]);
                return;
            }
            if (!g_jump || GPR_U32(ctx, 31) != addr::kJumpLaunchRa || !(s > 0.0f) || s >= kRefStep)
                return g_origMoveForce(rdram, ctx, runtime);
            const uint32_t ent = GPR_U32(ctx, 4) & PS2_RAM_MASK, force = GPR_U32(ctx, 5) & PS2_RAM_MASK;
            const float mass = rdF(ent + kPhysMass), fz = rdF(force + 8u);
            if (mass > 0.0f && fz > 0.0f)
                wrF(force + 8u, fz - mass * kGravity * (kRefStep - s) * 0.5f);
            g_origMoveForce(rdram, ctx, runtime);
            wrF(force + 8u, fz);
        }
        // powf: the max(step, 0.5) sites that end in a pow (see the constants): the clamped value scaled back to the
        // one computed with the step itself
        PS2_GUEST_CC void powf(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const float s = step();
            if (g_clamp && s > 0.0f && s < kFloor)
            {
                const float r = kFloor / s; // > 1
                switch (GPR_U32(ctx, 31))
                {
                case addr::kBoatWaterRa:
                    ctx->f[21] *= r;
                    ctx->f[12] = std::max(0.5f, 1.0f - 0.05f * ctx->f[21]);
                    break;
                case addr::kBoatWater2Ra:
                    ctx->f[20] *= r;
                    ctx->f[12] = std::max(0.5f, 1.0f - 0.05f * ctx->f[20]);
                    break;
                case addr::kCarWaterRa:
                    ctx->f[12] = 1.0f - (1.0f - ctx->f[12]) * r;
                    break;
                case addr::kBikeLeanRa:
                {
                    // 0x328710..0x3287A0: limit = handling +0x14 (x 0.4 when the bike's byte +0x698 is 1)
                    const uint32_t bike = GPR_U32(ctx, 20) & PS2_RAM_MASK;
                    uint32_t handling = 0;
                    if (bike >= addr::kGuestRamLow && bike + 0x700u <= PS2_RAM_SIZE)
                        std::memcpy(&handling, rdram + bike + 0x678u, 4);
                    handling &= PS2_RAM_MASK;
                    if (handling >= addr::kGuestRamLow)
                    {
                        float limit = rdF(handling + 0x14u);
                        if (rdram[bike + 0x698u] == 1u)
                            limit *= 0.4f;
                        ctx->f[20] = std::clamp(ctx->f[20] * r, -std::fabs(limit), std::fabs(limit));
                    }
                    break;
                }
                default:
                    break;
                }
            }
            g_origPowf(rdram, ctx, runtime);
        }

        // ApplyTurnForce: 0x171840's force scaled with max(step, 0.5)
        PS2_GUEST_CC void turnForce(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const float s = step();
            if (!g_clamp || GPR_U32(ctx, 31) != addr::kTurnForceRa || !(s > 0.0f) || s >= kFloor)
                return g_origTurnForce(rdram, ctx, runtime);
            const uint32_t force = GPR_U32(ctx, 5) & PS2_RAM_MASK;
            float v[3];
            for (int i = 0; i < 3; ++i)
            {
                v[i] = rdF(force + 4u * i);
                wrF(force + 4u * i, v[i] * s / kFloor);
            }
            g_origTurnForce(rdram, ctx, runtime);
            for (int i = 0; i < 3; ++i)
                wrF(force + 4u * i, v[i]);
        }

        // Moving while aiming (see the top of the file). The use-gun task: +0x0A move command set this frame (byte),
        // +0x10 last gun command (int8), +0x14 / +0x18 the move command, +0x30 its weapon info (flags +0x18). The ped:
        // +0x4A7 bit 2 crouching (0x406584).
        constexpr uint32_t kGunMoveSet = 0x0Au, kGunLastCmd = 0x10u, kGunMoveX = 0x14u, kGunMoveY = 0x18u, kGunWeaponInfo = 0x30u;
        constexpr uint32_t kWeaponInfoFlags = 0x18u, kPedDuckByte = 0x4A7u;
        struct GunTarget
        {
            uint32_t frame;
            float sum; // |x| + |y| of the stick's target
        };
        std::unordered_map<uint32_t, GunTarget> g_gunTargets; // by task, game thread only

        uint32_t frameCounter()
        {
            uint32_t f = 0;
            std::memcpy(&f, g_ram + addr::kFrameCounter, 4);
            return f;
        }

        // 0x405910 (task, CVector2D *target): note the target of this frame's move command
        PS2_GUEST_CC void gunMoveCommand(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t task = GPR_U32(ctx, 4) & PS2_RAM_MASK, target = GPR_U32(ctx, 5) & PS2_RAM_MASK;
            if (g_aimWalk && sa_guest::inRam(task, 0x40u) && sa_guest::inRam(target, 8u))
            {
                if (g_gunTargets.size() > 256u)
                    g_gunTargets.clear();
                g_gunTargets[task] = {frameCounter(), std::fabs(rdF(target)) + std::fabs(rdF(target + 4u))};
            }
            g_origGunMoveCmd(rdram, ctx, runtime);
        }

        // 0x406500 (task, ped): a command still rising toward a target past the threshold is kept through the reset
        PS2_GUEST_CC void aimWalkAnim(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t task = GPR_U32(ctx, 4) & PS2_RAM_MASK, ped = GPR_U32(ctx, 5) & PS2_RAM_MASK;
            const float s = step();
            if (!g_aimWalk || !(s > 0.0f) || s >= kRefStep * 0.999f || !sa_guest::inRam(task, 0x40u) ||
                !sa_guest::inRam(ped, 0x600u) || !rdram[task + kGunMoveSet] || (rdram[ped + kPedDuckByte] & 4u))
                return g_origGunMoveAnim(rdram, ctx, runtime);
            const float x = rdF(task + kGunMoveX), y = rdF(task + kGunMoveY), sum = std::fabs(x) + std::fabs(y);
            const float threshold = rdF(addr::kGunMoveThreshold);
            const auto it = g_gunTargets.find(task);
            // the game's own "not moving" cases stay as they are: no command, the last gun command 2 without weapon flag
            // 0x20 (0x406608), a released or small stick, a command coming down
            const uint32_t info = sa_guest::rd32Masked(rdram, task + kGunWeaponInfo) & PS2_RAM_MASK;
            const bool cmd2Stops = static_cast<int8_t>(rdram[task + kGunLastCmd]) == 2 &&
                                   !(sa_guest::rd32Masked(rdram, info + kWeaponInfoFlags) & 0x20u);
            const bool rising = it != g_gunTargets.end() && it->second.frame == frameCounter() && it->second.sum >= threshold &&
                                sum > 0.0f && sum < threshold && sum < it->second.sum;
            g_origGunMoveAnim(rdram, ctx, runtime);
            if (!rising || cmd2Stops || rdF(task + kGunMoveX) != 0.0f || rdF(task + kGunMoveY) != 0.0f)
                return;
            wrF(task + kGunMoveX, x); // the stand anim and the flag reset stay; the next frame's command adds to this
            wrF(task + kGunMoveY, y);
            ++g_aimWalkKept;
        }
    }

    std::string physicsCommand(const std::string &args)
    {
        char name[32] = {};
        int on = -1;
        if (std::sscanf(args.c_str(), "%31s %d", name, &on) == 2)
        {
            if (!std::strcmp(name, "drive"))
                g_drive = on != 0;
            else if (!std::strcmp(name, "jump"))
                g_jump = on != 0;
            else if (!std::strcmp(name, "clamp"))
                g_clamp = on != 0;
            else if (!std::strcmp(name, "boat"))
                g_boat = on != 0;
            else if (!std::strcmp(name, "reverse"))
                g_reverse = on != 0;
            else if (!std::strcmp(name, "aimwalk"))
                g_aimWalk = on != 0;
            else if (!std::strcmp(name, "all"))
                g_drive = g_jump = g_clamp = g_boat = g_reverse = g_aimWalk = on != 0;
        }
        char buf[200];
        std::snprintf(buf, sizeof buf, "ok drive=%d jump=%d clamp=%d boat=%d reverse=%d reversed=%u aimwalk=%d kept=%u", g_drive ? 1 : 0,
                      g_jump ? 1 : 0, g_clamp ? 1 : 0, g_boat ? 1 : 0, g_reverse ? 1 : 0, g_reverseCount, g_aimWalk ? 1 : 0, g_aimWalkKept);
        return buf;
    }

    void installPhysicsFixes(PS2Runtime &runtime)
    {
        g_ram = runtime.memory().getRDRAM();
        if (sa_env::off("SA_TIMING_PHYS"))
        {
            std::fprintf(stderr, "[timing] frame-rate physics fixes off (SA_TIMING_PHYS=0)\n");
            return;
        }
        g_drive = !sa_env::off("SA_TIMING_PHYS_DRIVE");
        g_jump = !sa_env::off("SA_TIMING_PHYS_JUMP");
        g_clamp = !sa_env::off("SA_TIMING_PHYS_CLAMP");
        g_boat = !sa_env::off("SA_TIMING_PHYS_BOAT");
        g_reverse = !sa_env::off("SA_TIMING_PHYS_REVERSE");
        g_aimWalk = sa_env::defaultOn("SA_TIMING_PHYS_AIMWALK");
        hookIfFound(runtime, addr::kFnPowf, g_origPowf, &powf);
        hookIfFound(runtime, addr::kFnApplyTurnForce, g_origTurnForce, &turnForce);
        hookIfFound(runtime, addr::kFnDriveAccel, g_origDrive, &driveAccel);
        hookIfFound(runtime, addr::kFnApplyMoveForce, g_origMoveForce, &moveForce);
        hookIfFound(runtime, addr::kFnGunMoveCommand, g_origGunMoveCmd, &gunMoveCommand);
        if (g_origGunMoveCmd)
            hookIfFound(runtime, addr::kFnGunSetMoveAnim, g_origGunMoveAnim, &aimWalkAnim);
        if (!g_origGunMoveAnim)
            g_aimWalk = false;
        std::fprintf(stderr, "[timing] frame-rate physics fixes below the 30 fps step: drive inertia %s, jump %s, step clamps %s, boat lift %s, bike reverse %s, aim-walk start %s\n",
                     g_drive && g_origDrive ? "on" : "off", g_jump && g_origMoveForce ? "on" : "off",
                     g_clamp && g_origPowf && g_origTurnForce ? "on" : "off", g_boat && g_origMoveForce ? "on" : "off",
                     g_reverse && g_origDrive ? "on" : "off", g_aimWalk ? "on" : "off");
    }
}
