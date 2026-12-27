// [sa] The scripts' clocks at frame rates above 30 fps (SLUS_209.46 v1.03).
//
// Every script has two clocks (TIMERA, TIMERB), and a mission may show one on screen. The game adds each frame's time to them as
// step / 50 * 1000 cut to whole milliseconds (0x1F9DD0, 0x292C00). At the PS2's 33.37 ms that loses 1 %; at 144 fps 6.94 becomes 6
// (14 %), at 400 fps 2.5 becomes 2 (20 %): every wait, spoken line and time limit of a mission that uses them takes that much longer.
//
// Below the 30 fps step the lost part is carried from frame to frame and added when it makes a whole millisecond: to the clocks of a
// script before it runs, to the clock on screen before the game counts it. Nothing changes at a step of 50/30 or more.
// The same cut is in the game's other counters. Those a player notices get their lost part after the game has counted (kCounters): burning
// cars, boats and bikes until they explode, gang wars (the way to the next wave, the next attack), stunt jumps, every skill, muscle and fat, car
// alarms, two timers of each ped, how long the texts of the HUD stay, wheelies and the like, the waiting of cars in traffic.
// And the timers of what a ped does: swimming, hanging, jumping and falling, lying after a fall, blows, bursts of fire, choking.
// SA_TIMING_SCRIPT_MS=0: as is. `timing clocks [0|1|reset|rows]`: switch live / the numbers / each counter's.
#include "game/sa_timing.h"
#include "core/guest/whole_call.h"
#include "game/sa_addr.h" // game addresses (SLUS_209.46)
#include "game/sa_guest.h"
#include "game/sa_timing_script_ms_core.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "util/strfmt.h" // sa_str::fmt

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <string>

namespace gtasa::timing
{
    namespace
    {
        using sa_guest::rd32, sa_guest::rd8, sa_guest::rdf, sa_guest::wr32, sa_guest::wrf, sa_guest::rd16, sa_guest::rd16s, sa_guest::wr16;
        constexpr float kRefStep = 50.0f / 30.0f; // the PS2's 30 fps frame (ms_fTimeStep of 1 = 20 ms)

        PS2Runtime::RecompiledFunction g_origScripts = nullptr, g_origScript = nullptr, g_origClock = nullptr;
        bool g_on = true;
        LostMs g_scripts, g_screen;
        int32_t g_now = 0; // what each script's clocks get in this pass
        uint32_t g_passes = 0, g_added = 0, g_screenAdded = 0, g_counterAdded = 0;

        enum class Kind : uint8_t
        {
            Float, // the milliseconds or a part of them
            Whole, // s32: the milliseconds, `times` of them
            Short, // the same in 16 bits
            Rated, // the same in 16 bits, times the 16-bit number behind it
            Skill, // s32: 1.5 or 0.5 of the milliseconds (fast, slow)
            Tenths // s32: a tenth of the milliseconds times the function's first argument
        };
        // a function of the game and the counters it moves: behind its first argument, or a global. The rows of a function stand together
        struct Counter
        {
            uint32_t fn, at;
            bool ofObject;
            Kind kind;
            int32_t times = 1;
            int32_t edge = 0; // the function acts once, in the frame that counts past this
        };
        constexpr Counter kCounters[] = {
            {addr::kFnCarFire, addr::kCarFireMs, true, Kind::Float},
            {addr::kFnBoatControl, addr::kBoatFireMs, true, Kind::Float},
            {addr::kFnBikeControl, addr::kBikeFireMs, true, Kind::Float},
            {addr::kFnGangWars, addr::kGangWarNextMs, false, Kind::Float},
            {addr::kFnGangWars, addr::kGangWarAttackMs, false, Kind::Whole},
            {addr::kFnStuntJumps, addr::kStuntJumpMs, false, Kind::Whole, 1, addr::kStuntJumpShown},
            {addr::kFnCyclingSkill, addr::kCyclingMs, false, Kind::Whole},
            {addr::kFnCyclingSkill, addr::kCyclingMs + 4u, false, Kind::Whole},
            {addr::kFnSwimmingSkill, addr::kSwimmingMs, false, Kind::Whole},
            {addr::kFnSwimmingSkill, addr::kSwimmingMs + 4u, false, Kind::Whole},
            {addr::kFnStaminaRun, addr::kStaminaRunMs, false, Kind::Whole},
            {addr::kFnStaminaOther, addr::kStaminaOtherMs, false, Kind::Whole},
            {addr::kFnDrivingSkill, addr::kDrivingMs, false, Kind::Skill},
            {addr::kFnFlyingSkill, addr::kFlyingMs, false, Kind::Skill},
            {addr::kFnBikeSkill, addr::kBikeSkillMs, false, Kind::Skill},
            {addr::kFnFatMuscle, addr::kFatMuscleMs, false, Kind::Tenths},
            {addr::kFnFatMuscle, addr::kFatStaminaMs, false, Kind::Whole},
            {addr::kFnCarAlarm, addr::kCarAlarmMs, true, Kind::Short},
            {addr::kFnPedControl, addr::kPedCountA, true, Kind::Rated},
            {addr::kFnPedControl, addr::kPedCountB, true, Kind::Rated},
            {addr::kFnPlayerInfo, addr::kTrickMs, true, Kind::Whole},
            {addr::kFnPlayerInfo, addr::kTrickMs + 0x08u, true, Kind::Whole},
            {addr::kFnPlayerInfo, addr::kTrickMs + 0x0Cu, true, Kind::Whole},
            {addr::kFnPlayerInfo, addr::kTrickMs + 0x14u, true, Kind::Whole},
            {addr::kFnCarAi, addr::kCarAiMs, true, Kind::Short},
            {addr::kFnAreaName, addr::kAreaNameMs, false, Kind::Whole},
            {addr::kFnAreaName, addr::kAreaNameMs + 4u, false, Kind::Whole},
            {addr::kFnVehicleName, addr::kVehicleNameMs, false, Kind::Whole},
            {addr::kFnVehicleName, addr::kVehicleNameMs + 4u, false, Kind::Whole},
            {addr::kFnHelpText, addr::kHelpTextMs, false, Kind::Whole},
            {addr::kFnHelpText, addr::kHelpTextMs + 4u, false, Kind::Whole, 2},
            {addr::kFnOddJobText, addr::kOddJobTextMs, false, Kind::Short},
            {addr::kFnTaskSwim, addr::kTaskSwimMs, true, Kind::Whole},
            {addr::kFnTaskClimb, addr::kTaskClimbMs, true, Kind::Short},
            {addr::kFnTaskInAir, addr::kTaskInAirMs, true, Kind::Whole},
            {addr::kFnTaskFall, addr::kTaskFallMs, true, Kind::Whole},
            {addr::kFnTaskPlayerFight, addr::kTaskPlayerFightMs, true, Kind::Whole},
            {addr::kFnTaskFight, addr::kTaskFightMs, true, Kind::Short},
            {addr::kFnTaskFightControl, addr::kTaskFightControlMs, true, Kind::Whole},
            {addr::kFnTaskGunControl, addr::kTaskGunControlMs, true, Kind::Whole},
            {addr::kFnTaskDriveBy, addr::kTaskDriveByMs, true, Kind::Short},
            {addr::kFnTaskChoking, addr::kTaskChokingMs, true, Kind::Whole},
            {addr::kFnParachuteLoad, addr::kParachuteLoadMs, true, Kind::Whole},
            {addr::kFnPadUpdate, addr::kPadShakeMs, true, Kind::Short},
        };
        constexpr size_t kCounterCount = std::size(kCounters);
        LostMs g_parts[kCounterCount]; // Skill and Tenths: what each has lost
        uint32_t g_rowMoved[kCounterCount] = {}, g_rowGiven[kCounterCount] = {}; // `timing clocks rows`: by the game, by us
        PS2Runtime::RecompiledFunction g_origCounter[kCounterCount] = {}; // by the first row of its function

        int32_t wholeMsOfStep(float step) { return static_cast<int32_t>(FPU_CVT_W_S(FPU_MUL_S(1000.0f, FPU_DIV_S(step, 50.0f)))); } // as the game does it

        // what the frame of the step at `at` owes the clocks of `lost`
        int32_t owed(LostMs &lost, uint32_t at)
        {
            const float step = rdf(at);
            if (!g_on || !(step > 0.0f) || step >= kRefStep * 0.999f)
            {
                lost.clear();
                return 0;
            }
            return lost.owed(rd32(addr::kFrameCounter), step * 20.0, wholeMsOfStep(step));
        }
        void addTo(uint32_t clocks)
        {
            for (uint32_t at = clocks; at <= clocks + 4u; at += 4u)
                wr32(at, rd32(at) + static_cast<uint32_t>(g_now));
        }

        // 0x1F9DD0 CTheScripts::Process()
        PS2_GUEST_CC void passStarts(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc == addr::kFnScriptsProcess)
            {
                g_now = owed(g_scripts, addr::kTimerTimeStepNonClipped);
                ++g_passes;
                g_added += static_cast<uint32_t>(g_now);
                if (g_now)
                    addTo(addr::kMissionLocals + addr::kScriptClocks);
            }
            g_origScripts(rdram, ctx, runtime);
        }

        // 0x1FA720 CRunningScript::Process(script): its clocks have just got the frame's milliseconds
        PS2_GUEST_CC void scriptStarts(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (const uint32_t script = GPR_U32(ctx, 4) & PS2_RAM_MASK; g_now && ctx->pc == addr::kFnScriptProcess && sa_guest::inRam(script, 0xE0u))
                addTo(script + addr::kScriptLocals + addr::kScriptClocks);
            g_origScript(rdram, ctx, runtime);
        }

        // 0x292C00 COnscreenTimerEntry::Process(entry)
        PS2_GUEST_CC void screenClock(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t entry = GPR_U32(ctx, 4) & PS2_RAM_MASK;
            if (const uint32_t var = rd32(entry); ctx->pc == addr::kFnScreenClock && var)
                if (const int32_t n = owed(g_screen, addr::kTimerTimeStep))
                {
                    const uint32_t at = addr::kScriptSpace + var;
                    wr32(at, rd32(at) + static_cast<uint32_t>(rd8(entry + addr::kScreenClockDown) ? -n : n));
                    g_screenAdded += static_cast<uint32_t>(n);
                }
            g_origClock(rdram, ctx, runtime);
        }

        constexpr bool isShort(Kind k) { return k == Kind::Short || k == Kind::Rated; }
        int32_t rdCounter(const Counter &c, uint32_t at) { return !isShort(c.kind) ? static_cast<int32_t>(rd32(at)) : c.kind == Kind::Rated ? rd16s(at) : static_cast<int32_t>(rd16(at)); }

        // the counter of row `i` went from `was` to what it is now
        void giveLost(size_t i, uint32_t at, int32_t was, int32_t cut, int32_t n, double exact, uint32_t arg)
        {
            const Counter &c = kCounters[i];
            const int32_t now = rdCounter(c, at);
            if (c.kind == Kind::Float)
            {
                const float f = rdf(at), more = static_cast<float>(LostMs::share(std::bit_cast<float>(was), f, cut, n));
                if (more != 0.0f)
                    wrf(at, f + more), g_counterAdded += static_cast<uint32_t>(n);
                return;
            }
            static constexpr double kSkill[2] = {1.5, 0.5};
            const double tenths = arg / 10.0;
            int32_t more = 0;
            if (c.kind == Kind::Skill)
                more = g_parts[i].partOwed(rd32(addr::kFrameCounter), was, now, cut, exact, kSkill, 2);
            else if (c.kind == Kind::Tenths)
                more = arg < 10000u ? g_parts[i].partOwed(rd32(addr::kFrameCounter), was, now, cut, exact, &tenths, 1, true) : 0;
            else
                more = LostMs::wholeShare(was, now, cut, n, c.kind == Kind::Rated ? rd16s(at + 2u) : c.times, c.edge);
            if (const int32_t moved = std::abs(now - was); moved <= 4 * cut) // more is a counter set anew
                g_rowMoved[i] += static_cast<uint32_t>(moved);
            if (!more)
                return;
            g_rowGiven[i] += static_cast<uint32_t>(std::abs(more));
            if (isShort(c.kind))
                wr16(at, static_cast<uint16_t>(now + more));
            else
                wr32(at, static_cast<uint32_t>(now + more));
            g_counterAdded += static_cast<uint32_t>(more < 0 ? -more : more);
        }

        constexpr size_t counterRows(size_t first)
        {
            size_t n = 1;
            while (first + n < kCounterCount && kCounters[first + n].fn == kCounters[first].fn)
                ++n;
            return n;
        }
        // the function of row First and the rows after it
        template <size_t First>
        PS2_GUEST_CC void counters(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            constexpr size_t kRows = counterRows(First);
            const float step = rdf(addr::kTimerTimeStep);
            const int32_t n = ctx->pc == kCounters[First].fn ? owed(g_screen, addr::kTimerTimeStep) : 0;
            if (ctx->pc != kCounters[First].fn || !g_on || !(step > 0.0f) || step >= kRefStep * 0.999f)
                return g_origCounter[First](rdram, ctx, runtime);
            const uint32_t arg = GPR_U32(ctx, 4), object = arg & PS2_RAM_MASK;
            uint32_t at[kRows] = {};
            int32_t was[kRows] = {};
            for (size_t i = 0; i < kRows; ++i)
            {
                const Counter &c = kCounters[First + i];
                at[i] = c.ofObject ? (sa_guest::inRam(object, c.at + 4u) ? object + c.at : 0u) : c.at;
                was[i] = at[i] ? rdCounter(c, at[i]) : 0;
            }
            const int32_t cut = wholeMsOfStep(step);
            static core::hook::WholeSite site{"counter in milliseconds", core::hook::WholeSite::Kind::Watch};
            core::hook::callWhole(site, g_origCounter[First], rdram, ctx, runtime);
            for (size_t i = 0; i < kRows; ++i)
                if (at[i])
                    giveLost(First + i, at[i], was[i], cut, n, step * 20.0, arg);
        }
        template <size_t First = 0>
        int hookCounters(PS2Runtime &runtime)
        {
            if constexpr (First < kCounterCount)
            {
                int hooked = 0;
                if constexpr (First == 0 || kCounters[First].fn != kCounters[First - (First ? 1 : 0)].fn)
                    hooked = hookIfFound(runtime, kCounters[First].fn, g_origCounter[First], &counters<First>) ? 1 : 0;
                return hooked + hookCounters<First + 1>(runtime);
            }
            return 0;
        }
        int g_counterHooks = 0;
    }

    std::string scriptClocksCommand(const std::string &args)
    {
        if (args == "rows") // each counter that moved since the last reset: its function, its place, ms the game counted, ms given back
        {
            std::string r = "ok";
            for (size_t i = 0; i < kCounterCount; ++i)
                if (g_rowMoved[i])
                    r += sa_str::fmt(" %x+%x:%u+%u", kCounters[i].fn, kCounters[i].at, g_rowMoved[i], g_rowGiven[i]);
            return r;
        }
        if (args == "0" || args == "1")
            g_on = args == "1";
        const std::string r = sa_str::fmt("ok clocks=%d hooked=%d%d%d passes=%u added_ms=%u screen_ms=%u counters=%d counter_ms=%u", g_on ? 1 : 0, g_origScripts ? 1 : 0,
                                          g_origScript ? 1 : 0, g_origClock ? 1 : 0, g_passes, g_added, g_screenAdded, g_counterHooks, g_counterAdded);
        if (args == "reset")
        {
            g_passes = g_added = g_screenAdded = g_counterAdded = 0;
            std::fill_n(g_rowMoved, kCounterCount, 0u);
            std::fill_n(g_rowGiven, kCounterCount, 0u);
        }
        return r;
    }

    void installScriptClocksFix(PS2Runtime &runtime)
    {
        g_on = sa_env::defaultOn("SA_TIMING_SCRIPT_MS");
        const bool ok = hookIfFound(runtime, addr::kFnScriptsProcess, g_origScripts, &passStarts) &
                        hookIfFound(runtime, addr::kFnScriptProcess, g_origScript, &scriptStarts) &
                        hookIfFound(runtime, addr::kFnScreenClock, g_origClock, &screenClock);
        g_counterHooks = hookCounters(runtime);
        std::fprintf(stderr, "[timing] script clocks below the 30 fps step: %s\n", g_on && ok ? "on" : "off (SA_TIMING_SCRIPT_MS=0 or not found)");
    }
}
