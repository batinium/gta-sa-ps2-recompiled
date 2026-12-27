// [sa] What the mission scripts count per frame (sa_timing_scripts.cpp), free of the runtime: tests/engine_tick
#pragma once
#include <cmath>
#include <cstdint>

namespace gtasa::timing::scripts
{
    enum Kind : uint8_t
    {
        kRate, // x += c: so much per 30 fps frame
        kKeep, // x *= c: keeps that part of itself per 30 fps frame
        kEase, // x *= c, x being the way still to go: goes that part of it per 30 fps frame
        kTick, // whole steps (int counters, floats compared with ==): only in every 30 fps frame
        kPeriod, // x = 0 once a counter of milliseconds is over a limit: what it was over the limit is lost with every frame rate anew.
                 // It goes back by the time that takes at 30 fps (Fix::ms) and starts at the rest, 0 or less
    };
    constexpr int32_t periodRest(int32_t x, int32_t ms) { return x < ms ? x - ms : 0; }

    // The constant `c` of an instruction made for 30 runs a second, for a frame of `r` such frames (r = 1: c itself)
    inline float perFrame(Kind kind, float c, float r)
    {
        switch (kind)
        {
        case kRate: return c * r;
        case kKeep: return c > 0.0f ? std::pow(c, r) : c;
        case kEase: return c > 0.0f && c < 1.0f ? 1.0f - std::pow(1.0f - c, r) : c;
        default: return c;
        }
    }

    // The instructions: the program (FNV-1a of its first 64 bytes: a changed or other script never matches), the place in
    // it, the opcode there. Sorted by nothing: sa_timing_scripts.cpp builds its own index.
    struct Fix
    {
        uint32_t program;
        uint16_t at, op;
        Kind kind;
        uint16_t ms = 0;
    };
    constexpr Fix kFixes[] = {
        // ZERO2: Supply Lines: fuel
        {0xFE404BADu, 2942, 0x0F, kRate}, {0xFE404BADu, 7182, 0x0F, kRate},
        // PLCHUTE: steering in free fall and at the parachute
        {0xC3E55E5Cu, 996, 0x5B, kRate}, {0xC3E55E5Cu, 1022, 0x63, kRate}, {0xC3E55E5Cu, 1128, 0x5B, kRate},
        {0xC3E55E5Cu, 3238, 0x5B, kRate}, {0xC3E55E5Cu, 3264, 0x63, kRate}, {0xC3E55E5Cu, 3472, 0x5F, kRate},
        {0xC3E55E5Cu, 3785, 0x5F, kRate}, {0xC3E55E5Cu, 3944, 0x5F, kRate}, {0xC3E55E5Cu, 4092, 0x5F, kRate},
        // ... and how far his speed in the fall goes to what the stick asks (1 % a pass; the air takes speed off by game time)
        {0xC3E55E5Cu, 1499, 0x13, kEase}, {0xC3E55E5Cu, 1541, 0x13, kEase},
        // PARACH: the other people's parachute
        {0x10116D90u, 1564, 0x5D, kRate}, {0x10116D90u, 1652, 0x65, kRate}, {0x10116D90u, 1756, 0x5D, kRate},
        {0x10116D90u, 3900, 0x5D, kRate}, {0x10116D90u, 3988, 0x65, kRate},
        {0x10116D90u, 1702, 0x13, kKeep}, {0x10116D90u, 1868, 0x13, kKeep}, {0x10116D90u, 4038, 0x13, kKeep},
        {0x10116D90u, 1986, 0x11, kEase}, {0x10116D90u, 2022, 0x11, kEase}, {0x10116D90u, 4606, 0x11, kEase},
        {0x10116D90u, 4642, 0x11, kEase},
        // CRANE2: camera of the crane
        {0x146618CDu, 5415, 0x59, kRate}, {0x146618CDu, 5423, 0x59, kRate}, {0x146618CDu, 5431, 0x59, kRate},
        {0x146618CDu, 5516, 0x13, kEase}, {0x146618CDu, 5526, 0x13, kEase}, {0x146618CDu, 5536, 0x13, kEase},
        // POOL2: pool: shot, ball damping, spin
        {0x780A7628u, 17837, 0x5B, kRate}, {0x780A7628u, 17866, 0x0B, kRate},
        {0x780A7628u, 26267, 0x11, kKeep}, {0x780A7628u, 26277, 0x11, kKeep}, {0x780A7628u, 26287, 0x11, kKeep},
        {0x780A7628u, 26440, 0x13, kKeep}, {0x780A7628u, 26450, 0x13, kKeep},
        // GUNS1: noise meter
        {0xF3698686u, 17158, 0x5B, kRate},
        {0xF3698686u, 17166, 0x13, kKeep},
        // BURGJB: burglary: noise meter
        {0xE4129294u, 6713, 0x5D, kRate},
        {0xE4129294u, 6721, 0x13, kKeep},
        // CAT2
        {0x9698DBD7u, 6633, 0x0B, kRate},
        // CAT3
        {0x86F8A6B2u, 10475, 0x0B, kRate}, {0x86F8A6B2u, 10513, 0x0F, kRate},
        // WUZI2
        {0x22FCBF7Bu, 3326, 0x0D, kRate}, {0x22FCBF7Bu, 3605, 0x09, kRate},
        // STEAL1
        {0xA12BD613u, 4252, 0x09, kRate}, {0xA12BD613u, 4290, 0x0D, kRate},
        // TORENO2
        {0x6E52CBEDu, 8073, 0x0B, kRate},
        // BCESAR2
        {0xC80D0FB2u, 4252, 0x0F, kRate}, {0xC80D0FB2u, 4290, 0x0B, kRate},
        // CASINO3
        {0x74DD3B0Au, 3396, 0x0B, kRate}, {0x74DD3B0Au, 3424, 0x0B, kRate}, {0x74DD3B0Au, 3483, 0x0B, kRate},
        // CASINO6
        {0x6C093835u, 8040, 0x5B, kRate}, {0x6C093835u, 8048, 0x5B, kRate}, {0x6C093835u, 8088, 0x5B, kRate},
        {0x6C093835u, 8096, 0x5B, kRate}, {0x6C093835u, 8166, 0x0B, kRate}, {0x6C093835u, 8176, 0x0B, kRate},
        {0x6C093835u, 8186, 0x0B, kRate}, {0x6C093835u, 8732, 0x5B, kRate}, {0x6C093835u, 9131, 0x0F, kRate},
        // CASINO9
        {0x5731C3ACu, 1393, 0x0F, kRate}, {0x5731C3ACu, 2188, 0x0B, kRate}, {0x5731C3ACu, 2212, 0x0B, kRate},
        {0x5731C3ACu, 2799, 0x0B, kRate}, {0x5731C3ACu, 2881, 0x0F, kRate}, {0x5731C3ACu, 2891, 0x0F, kRate},
        {0x5731C3ACu, 3572, 0x0F, kRate}, {0x5731C3ACu, 3582, 0x0F, kRate}, {0x5731C3ACu, 3592, 0x0B, kRate},
        {0x5731C3ACu, 3602, 0x0F, kRate}, {0x5731C3ACu, 3891, 0x5B, kRate}, {0x5731C3ACu, 4226, 0x0B, kRate},
        {0x5731C3ACu, 4236, 0x0B, kRate}, {0x5731C3ACu, 4246, 0x0B, kRate}, {0x5731C3ACu, 4256, 0x0B, kRate},
        {0x5731C3ACu, 4266, 0x0B, kRate},
        // HEIST4
        {0x0FF25BB2u, 6442, 0x0F, kRate}, {0x0FF25BB2u, 6452, 0x0F, kRate},
        // MANSIO1
        {0x98EE60AFu, 576, 0x0F, kRate}, {0x98EE60AFu, 657, 0x0F, kRate}, {0x98EE60AFu, 741, 0x0F, kRate},
        {0x98EE60AFu, 18707, 0x0B, kRate}, {0x98EE60AFu, 18717, 0x0F, kRate}, {0x98EE60AFu, 18727, 0x0B, kRate},
        {0x98EE60AFu, 18737, 0x0B, kRate}, {0x98EE60AFu, 18974, 0x0B, kRate},
        // MANSON5
        {0x5C218768u, 4410, 0x0B, kRate}, {0x5C218768u, 4420, 0x0F, kRate}, {0x5C218768u, 4430, 0x0B, kRate},
        {0x5C218768u, 4440, 0x0F, kRate}, {0x5C218768u, 9079, 0x0F, kRate}, {0x5C218768u, 9288, 0x5B, kRate},
        {0x5C218768u, 9631, 0x5B, kRate}, {0x5C218768u, 9828, 0x0F, kRate}, {0x5C218768u, 10037, 0x5B, kRate},
        {0x5C218768u, 10380, 0x5B, kRate}, {0x5C218768u, 10575, 0x0B, kRate},
        // FINALEA
        {0x56FAA499u, 4949, 0x5B, kRate}, {0x56FAA499u, 4957, 0x5B, kRate}, {0x56FAA499u, 4965, 0x5B, kRate},
        {0x56FAA499u, 4999, 0x5B, kRate}, {0x56FAA499u, 5007, 0x5B, kRate}, {0x56FAA499u, 5015, 0x5B, kRate},
        // FINALEC
        {0xB153099Du, 13431, 0x0F, kTick}, {0xB153099Du, 13441, 0x63, kTick}, {0xB153099Du, 13449, 0x63, kTick},
        {0xB153099Du, 13457, 0x63, kTick},
        // BLOOD
        {0x2FE6079Du, 2946, 0x0B, kRate}, {0x2FE6079Du, 3051, 0x0B, kRate}, {0x2FE6079Du, 11885, 0x0B, kRate},
        // STUNT
        {0x1D645EA9u, 964, 0x0B, kRate},
        // DSKOOL: fade
        {0x489C0740u, 25728, 0x0A, kTick}, {0x489C0740u, 25812, 0x0E, kTick},
        // DESERT5: fade
        {0xAC1385A7u, 20550, 0x0A, kTick}, {0xAC1385A7u, 20634, 0x0E, kTick},
        // BOAT: fade
        {0x7696E684u, 25170, 0x08, kTick}, {0x7696E684u, 25254, 0x0C, kTick},
        // BSKOOL: fade
        {0x16107E54u, 12731, 0x0A, kTick}, {0x16107E54u, 12815, 0x0E, kTick},
        // ZERO1: fades
        {0x2DEFE927u, 7566, 0x0E, kTick}, {0x2DEFE927u, 7918, 0x0E, kTick}, {0x2DEFE927u, 8332, 0x0E, kTick},
        {0x2DEFE927u, 8550, 0x0E, kTick}, {0x2DEFE927u, 12379, 0x0E, kTick}, {0x2DEFE927u, 12674, 0x0E, kTick},
        {0x2DEFE927u, 12969, 0x0E, kTick}, {0x2DEFE927u, 13264, 0x0E, kTick},
        // CASINO1: steering frames
        {0x88984642u, 7704, 0x0A, kTick}, {0x88984642u, 7790, 0x08, kTick}, {0x88984642u, 7797, 0x0A, kTick},
        // --- found by tools/scm_perframe.py, 24 December 2026
        // IMPOUND: police pound: the barriers and the gate (a quarter of the time to close at 120 fps)
        {0xEBC27559u, 5899, 0x09, kRate}, {0xEBC27559u, 6096, 0x0D, kRate}, {0xEBC27559u, 6510, 0x09, kRate},
        {0xEBC27559u, 6520, 0x09, kRate}, {0xEBC27559u, 6712, 0x0D, kRate}, {0xEBC27559u, 6722, 0x0D, kRate},
        {0xEBC27559u, 7146, 0x09, kRate}, {0xEBC27559u, 7343, 0x0D, kRate}, {0xEBC27559u, 7649, 0x09, kRate},
        {0xEBC27559u, 7846, 0x0D, kRate}, {0xEBC27559u, 8338, 0x09, kRate}, {0xEBC27559u, 8504, 0x0D, kRate},
        {0xEBC27559u, 9028, 0x09, kRate}, {0xEBC27559u, 9225, 0x0D, kRate}, {0xEBC27559u, 9694, 0x09, kRate},
        {0xEBC27559u, 9860, 0x0D, kRate}, {0xEBC27559u, 10177, 0x09, kRate}, {0xEBC27559u, 10343, 0x0D, kRate},
        // CRANE2: the magnet crane at the docks: it got going twice as fast at 144 fps
        {0x146618CDu, 3228, 0x59, kRate}, {0x146618CDu, 3236, 0x59, kRate}, {0x146618CDu, 3512, 0x5F, kRate},
        {0x146618CDu, 3520, 0x5F, kRate},
        // CASINO6: The Meat Business: the hanging meat on its rail and round the bends, the sliding door
        {0x6C093835u, 21526, 0x5F, kRate}, {0x6C093835u, 21580, 0x67, kRate}, {0x6C093835u, 21622, 0x5B, kRate},
        {0x6C093835u, 21673, 0x63, kRate}, {0x6C093835u, 21932, 0x67, kRate}, {0x6C093835u, 21986, 0x67, kRate},
        {0x6C093835u, 22028, 0x63, kRate}, {0x6C093835u, 22079, 0x63, kRate}, {0x6C093835u, 22338, 0x67, kRate},
        {0x6C093835u, 22392, 0x5F, kRate}, {0x6C093835u, 22434, 0x5B, kRate}, {0x6C093835u, 22485, 0x63, kRate},
        {0x6C093835u, 22744, 0x5F, kRate}, {0x6C093835u, 22798, 0x5F, kRate}, {0x6C093835u, 22840, 0x63, kRate},
        {0x6C093835u, 22891, 0x63, kRate}, {0x6C093835u, 23581, 0x5B, kRate}, {0x6C093835u, 23620, 0x5F, kRate},
        {0x6C093835u, 24677, 0x5B, kRate}, {0x6C093835u, 24716, 0x5F, kRate},
        // WUZI2: the escort cars: speed towards 3, turn towards the way
        {0x22FCBF7Bu, 12544, 0x5B, kRate}, {0x22FCBF7Bu, 12847, 0x5D, kRate}, {0x22FCBF7Bu, 12882, 0x63, kRate},
        // ZERO4: the cars at the start: turn towards the way
        {0x6AA92875u, 25565, 0x13, kEase},
        // GF_SEX: the pace
        {0x3B4A9E5Au, 11074, 0x67, kRate}, {0x3B4A9E5Au, 11089, 0x5F, kRate}, {0x3B4A9E5Au, 12092, 0x5F, kRate},
        // POOL2: aim, spin and the place of the white ball
        {0x780A7628u, 11728, 0x59, kRate}, {0x780A7628u, 11736, 0x59, kRate}, {0x780A7628u, 11760, 0x59, kRate},
        {0x780A7628u, 11768, 0x59, kRate}, {0x780A7628u, 14371, 0x5F, kRate}, {0x780A7628u, 18398, 0x5B, kRate},
        // BASKETB: camera that follows
        {0x9BDA6B5Du, 17273, 0x11, kEase}, {0x9BDA6B5Du, 17283, 0x11, kEase}, {0x9BDA6B5Du, 17293, 0x11, kEase},
        {0x9BDA6B5Du, 17375, 0x11, kEase}, {0x9BDA6B5Du, 17385, 0x11, kEase}, {0x9BDA6B5Du, 17395, 0x11, kEase},
        // DES10: pulse of a light
        {0xCA31CCBDu, 3433, 0x5B, kRate},
        // CASINO1: buttons held for 12 frames; the fear meter: +1 for over 50 ms fast and close behind a car (two
        // frames), one more frame until the next
        {0x88984642u, 8482, 0x0A, kTick}, {0x88984642u, 8932, 0x06, kTick}, {0x88984642u, 9037, 0x08, kTick},
        {0x88984642u, 9044, 0x06, kTick}, {0x88984642u, 9058, 0x06, kTick},
        // DES3: the helicopter's 5 of health for over 50 ms near an attacker (two frames), the counter 'AIR1_12' up and down (> 100 ms: four)
        {0xD78C121Bu, 11653, 0x06, kPeriod, 67}, {0xD78C121Bu, 16071, 0x06, kPeriod, 133}, {0xD78C121Bu, 16128, 0x06, kPeriod, 133},
        // CASINO2: 300 frames without a word
        {0x89551D98u, 8542, 0x0A, kTick},
        // DOC2: 200 frames without a word
        {0x92ACFE46u, 4280, 0x0A, kTick},
        // SYND4: 100 frames in the car
        {0x298CDC3Eu, 10222, 0x0A, kTick},
        // STEAL1: colour of the mark, 255 frames
        {0xA12BD613u, 7800, 0x0A, kTick}, {0xA12BD613u, 7807, 0x0A, kTick}, {0xA12BD613u, 7833, 0x0E, kTick},
        // INTRO: fades
        {0xD8B6F800u, 10331, 0x0A, kTick}, {0xD8B6F800u, 10356, 0x0E, kTick},
    };
    // PARACH: other people's speed over the ground while their parachute opens, 1 % a pass as the player's. Not seen in play yet: only with
    // SA_TIMING_SCRIPTS_CHUTES=1
    constexpr Fix kUnseenFixes[] = {{0x10116D90u, 3344, 0x11, kEase}, {0x10116D90u, 3380, 0x11, kEase}};

    // 07D5 pushes a car with a force of its own, not multiplied by the frame's time: right for a single kick, four times too strong at
    // 120 fps for one repeated in every pass. The repeated ones, by the place after the command (the script has read its operands); at 0:
    // every one of the program. Left alone, as they push once: ZERO4 21197 (a thing is picked up), TORENO2 12892 (the rammed car's health
    // is set just after, which ends it), DESERT9 12793.
    struct Pull
    {
        uint32_t program;
        uint16_t after;
    };
    constexpr Pull kPulls[] = {
        {0xF8D4AC7Du, 0}, {0x91AF1435u, 0},                              // LOWR, SWEET6: the hopping cars held in their place
        {0x3EEF1CF6u, 26405}, {0x3EEF1CF6u, 26887},                      // STEAL4: two cars thrown forward for 0.3 s
        {0x6AA92875u, 19949}, {0x6AA92875u, 20391},                      // ZERO4: lift for the helicopter whose load is near the ground
        {0xD78C121Bu, 19802}, {0xD78C121Bu, 20368}, {0xD78C121Bu, 20621}, // DES3: helicopters drawn to their place, and slowed down there
        {0xD78C121Bu, 22125}, {0xD78C121Bu, 25018},
    };
    constexpr bool pullsEveryPass(uint32_t program, uint32_t after)
    {
        for (const Pull &p : kPulls)
            if (p.program == program && (p.after == 0 || p.after == after))
                return true;
        return false;
    }

    // STEAL4's two pushes last for 0.3 s: ten whole ones at 30 fps, the first at once. The first of a row stays whole, so that the sum is the
    // same.
    constexpr uint32_t kPushWindow = 0x3EEF1CF6u, kPushPauseMs = 100u;
    constexpr bool firstOfWindow(uint32_t program, uint32_t nowMs, uint32_t lastMs) { return program == kPushWindow && nowMs - lastMs > kPushPauseMs; }

    // Programs that move everything they have by constants, once per pass: they run 30 times a game second as a whole.
    struct Program
    {
        uint32_t program;
        bool draws;    // it draws its picture with script sprites in every pass: the last picture stays in between
        int stage = 0; // while the gym's stage ($1830) is this one it runs in every frame (kBikeSits)
    };
    // The exercise bike starts CJ's pedalling and then waits (GYMBIKE 2383, stage 4) until it sees that movement at exactly 0.0, which only
    // the very next frame shows. 30 passes a second came too late for it above 30 fps: CJ sat there for ever, without the controls, and no
    // button led away. Nothing is counted in that stage. SA_TIMING_GYM_START=0: as before.
    constexpr uint32_t kGymStage = 1830u * 4u; // byte offset in the script space
    constexpr int kBikeSits = 4;
    constexpr bool everyFrame(const Program &p, int gymStage) { return p.stage != 0 && p.stage == gymStage; }
    constexpr Program kPrograms[] = {
        {0x986A4404u, true}, {0x2B8AC856u, true}, {0xA0A4CB94u, true}, {0x99F311B1u, true},     // the four arcade games
        {0xE54020F9u, false}, {0x73C1C647u, false, kBikeSits}, {0xF1109679u, false}, {0x9C3E216Au, false}, // gym: bench, bike, dumbbells, treadmill
    };
}
