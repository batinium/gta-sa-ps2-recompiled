// [sa] What the mission scripts count per FRAME, at frame rates above 30 fps (SLUS_209.46 v1.03).
//
// A script loop is "WAIT 0, do something": one pass per game frame. Most scripts multiply by the frame's time or use the
// game clock, but some just add a constant per pass, made for the PS2's 30 fps. Found by walking the loops of all 151
// missions and all streamed scripts (docs/PS2RECOMP_PATCHES.md has the list). The one players met first: Supply Lines (ZERO2)
// takes 45 of 360000 units of fuel per pass while the plane moves, so a full tank is 267 s at 30 fps, but 133 s at 60
// and 67 s at 120: the mission cannot be finished.
//
// Below the 30 fps step (50/30):
// - the listed instructions (sa_timing_scripts_core.h: kFixes) count for the frame's part of a 30 fps frame; whole-number
//   ones run in every 30 fps frame only. 0x1FAF00 handles these opcodes; the instruction is done here instead.
// - the arcade games and the gym machines (kPrograms), which move everything by constants, run 30 times a game second
//   (0x1FA720 = CRunningScript::Process). The arcade games draw with script sprites, which CTheScripts::Process (0x1F9DD0)
//   clears in every frame: in the frames between, the clearing is left out, so the last picture stays. The exercise bike runs in
//   every frame while it waits for the first frame of a movement (scripts::everyFrame).
// - SLIDE_OBJECT (034E) and ROTATE_OBJECT (034D: doors, gates, lifts) move by their speed per call: the speed is scaled.
//   A turn of 90 degrees or more per call sets the object at once and stays as it is.
// - the lowrider contests hold their hopping cars in place with a push in every pass (07D5, kPulls and LOWGAME; five missions push cars so too): it is scaled. The
//   arrows' hit flash (BDISPLY, for dancing too) faded four times as fast at 120 fps: rhythm::FlashFade. SA_TIMING_RHYTHM_SCRIPTS=0: as is.
// Running all scripts 30 times a second instead was rejected: markers, coronas and texts are drawn per pass (they would
// flicker), and cameras and objects that scripts move with the frame's time would judder.
// Nothing changes at a step of 50/30 or more. SA_TIMING_SCRIPTS=0: as is. `timing scripts [0|1|rhythm 0|rhythm 1|gym 0|gym 1|reset]`: switch live / the numbers.
#include "game/sa_timing.h"
#include "game/sa_addr.h" // game addresses (SLUS_209.46)
#include "game/sa_guest.h"
#include "game/sa_timing_engine_core.h"
#include "game/sa_timing_rhythm_core.h"
#include "game/sa_timing_scripts_core.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "util/strfmt.h" // sa_str::fmt

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>
#include <unordered_map>
#include <vector>

namespace gtasa::timing
{
    namespace
    {
        using sa_guest::rd32, sa_guest::rd8, sa_guest::rdf, sa_guest::wr8, sa_guest::wrf;
        using addr::worldrender::quicksave::kScriptExternal, addr::worldrender::quicksave::kScriptMission;
        constexpr float kSnapDegrees = 90.0f;     // 034D with this much per call sets the angle at once
        // CRunningScript
        constexpr uint32_t kName = 0x08u, kBase = 0x10u, kIp = 0x14u, kLocals = 0x3Cu;
        // the opcodes of kFixes that subtract / multiply; the others add
        constexpr bool subtracts(uint32_t op) { return op == 0x0Du || op == 0x0Fu || (op >= 0x61u && op <= 0x67u && (op & 1u)); } // 61 63 65 67: floats
        constexpr bool multiplies(uint32_t op) { return op == 0x11u || op == 0x13u; }

        PS2Runtime::RecompiledFunction g_origCommand = nullptr, g_origScript = nullptr, g_origAll = nullptr, g_origObject = nullptr,
                                        g_origCar = nullptr;
        bool g_on = true, g_rhythm = true, g_gymStart = true;
        bool g_drawn = false; // a program that draws its own picture ran in the last pass over the scripts
        Ps2FrameTick g_tick;
        std::unordered_multimap<uint32_t, const scripts::Fix *> g_fixes; // by place and opcode
        bool g_listGuard = true;
        uint32_t g_listsEmptied = 0;
        uint32_t g_scaled = 0, g_ticks = 0, g_kept = 0, g_runs = 0, g_rests = 0, g_moves = 0, g_pulls = 0, g_fades = 0, g_starts = 0;
        std::unordered_map<uint32_t, uint32_t> g_pushedAt; // the place after a repeated push -> game time (ms) of its last one
        rhythm::FlashFade g_flash;
        // [sa] CLEO scripts run in the frame hook, before CTheScripts::Process, which clears the script sprites and rectangles
        // before the picture is drawn: what a CLEO script drew (DRAW_SPRITE, DRAW_RECT: Cold Water's frost picture) was never seen.
        // The entries added since the last pass (between its end and this one's start: only the CLEO layer adds there) are put back
        // after the clearing. SA_CLEO_SPRITES=0: as before.
        const bool g_carry = sa_env::defaultOn("SA_CLEO_SPRITES");
        uint32_t g_rectsAfter = 0; // entries at the end of the last pass
        uint32_t g_carried = 0;    // entries put back

        uint32_t fixKey(uint32_t at, uint32_t op) { return at << 16 | op; }

        // how much of a 30 fps frame this frame is (1: nothing to correct)
        float fraction() { return g_on ? ps2FramePart(rdf(addr::kTimerTimeStep)) : 1.0f; }

        bool ps2FrameDue() { return g_tick.due(rd32(addr::kFrameCounter), fraction()); }

        // which program a script is
        uint32_t programOf(uint32_t script)
        {
            const uint32_t base = rd32(script + kBase);
            uint32_t h = 2166136261u;
            for (uint32_t i = 0; i < 64u; ++i)
                h = (h ^ static_cast<uint8_t>(rd8(base + i))) * 16777619u;
            return h;
        }

        // a 16 / 32-bit value of the script's bytes (any alignment)
        uint32_t code16(uint32_t a) { return static_cast<uint32_t>(rd8(a)) | static_cast<uint32_t>(rd8(a + 1u)) << 8; }
        uint32_t code32(uint32_t a) { return code16(a) | code16(a + 2u) << 16; }

        uint32_t localVar(uint32_t script, uint32_t index)
        {
            return (rd8(script + kScriptMission) ? addr::kMissionLocals : script + kLocals) + index * 4u;
        }

        // The operand at `ip` (moved past it): the address of a variable, or 0 and the value of a constant. False: a kind
        // that none of the listed instructions has.
        bool operand(uint32_t script, uint32_t &ip, uint32_t &var, float &value)
        {
            const int type = rd8(ip++);
            var = 0;
            switch (type)
            {
            case 2: // global variable
            case 3: // local variable
                var = type == 2 ? addr::kScriptSpace + code16(ip) : localVar(script, code16(ip));
                ip += 2u;
                return true;
            case 8: // local array: first element, index variable, element count and kind (bit 15: the index is a global)
            {
                const uint32_t index = code16(ip + 2u);
                const uint32_t i = rd32(code16(ip + 4u) & 0x8000u ? addr::kScriptSpace + index : localVar(script, index));
                var = localVar(script, code16(ip) + i);
                ip += 6u;
                return true;
            }
            case 4: // whole numbers: 1 / 2 bytes (only counted, kTick)
                ip += 1u;
                return true;
            case 5:
                ip += 2u;
                return true;
            case 6: // float
                value = sa_guest::asFloat(code32(ip));
                ip += 4u;
                return true;
            default:
                return false;
            }
        }

        // one listed instruction for `r` of a 30 fps frame; false: not possible, the game does it
        bool runFix(uint32_t script, const scripts::Fix &fix, float r)
        {
            uint32_t ip = rd32(script + kIp), dst = 0, src = 0;
            float unused = 0.0f, c = 0.0f;
            if (!operand(script, ip, dst, unused) || !dst || !operand(script, ip, src, c))
                return false;
            if (fix.kind == scripts::kTick)
            {
                if (ps2FrameDue())
                {
                    ++g_ticks;
                    return false;
                }
                ++g_kept;
            }
            else if (fix.kind == scripts::kPeriod)
            {
                sa_guest::wr32(dst, static_cast<uint32_t>(scripts::periodRest(static_cast<int32_t>(rd32(dst)), fix.ms)));
                ++g_ticks;
            }
            else
            {
                const float by = scripts::perFrame(fix.kind, src ? rdf(src) : c, r), x = rdf(dst);
                wrf(dst, multiplies(fix.op) ? x * by : subtracts(fix.op) ? x - by : x + by);
                ++g_scaled;
            }
            sa_guest::wr32(script + kIp, ip);
            return true;
        }

        // a script of main.scm: its name (main.scm itself can be a mod's, the place of a script in it says nothing)
        bool scriptIs(uint32_t script, const char *name)
        {
            for (uint32_t i = 0; i < 8u; ++i)
            {
                if ((rd8(script + kName + i) & ~0x20) != name[i])
                    return false;
                if (!name[i])
                    break;
            }
            return true;
        }

        // BDISPLY: SUB_INT_LVAR_FROM_INT_LVAR @24, @1 = the brightness of the hit flash, less peak (@26) / ms of the frame * 4
        bool fadeFlash(uint32_t script, float r)
        {
            static constexpr uint8_t kOperands[6] = {3, 24, 0, 3, 1, 0};
            const uint32_t ip = rd32(script + kIp);
            for (uint32_t i = 0; i < 6u; ++i)
                if (rd8(ip + i) != kOperands[i])
                    return false;
            if (!scriptIs(script, "BDISPLY"))
                return false;
            const uint32_t light = script + kLocals + 24u * 4u;
            const int32_t peak = static_cast<int32_t>(rd32(script + kLocals + 26u * 4u));
            sa_guest::wr32(light, static_cast<uint32_t>(static_cast<int32_t>(rd32(light)) - g_flash.step(peak, r)));
            sa_guest::wr32(script + kIp, ip + 6u);
            ++g_fades;
            return true;
        }

        void leave(R5900Context *ctx) // return 0 (go on with the next instruction / script) without running the game's function
        {
            setReturnU32(ctx, 0u);
            ctx->pc = GPR_U32(ctx, 31);
        }

        // 0x1FAF00 (script, id): the commands 0 - 99; the script's ip is past the opcode
        PS2_GUEST_CC void command(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t op = GPR_U32(ctx, 5);
            if (op >= 0x06u && op <= 0x67u && (op <= 0x13u || op >= 0x59u))
            {
                const float r = fraction();
                const uint32_t script = GPR_U32(ctx, 4) & PS2_RAM_MASK;
                if (r < 1.0f && (rd8(script + kScriptMission) || rd8(script + kScriptExternal)))
                {
                    const uint32_t at = rd32(script + kIp) - 2u - rd32(script + kBase);
                    if (at < 0x10000u)
                        for (auto [it, end] = g_fixes.equal_range(fixKey(at, op)); it != end; ++it)
                            if (it->second->program == programOf(script) && runFix(script, *it->second, r))
                                return leave(ctx);
                }
                else if (r < 1.0f && op == 0x62u && g_rhythm && fadeFlash(script, r))
                    return leave(ctx);
            }
            g_origCommand(rdram, ctx, runtime);
        }

        // 0x1FA720 CRunningScript::Process(script)
        PS2_GUEST_CC void oneScript(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t script = GPR_U32(ctx, 4) & PS2_RAM_MASK;
            if (g_on && (rd8(script + kScriptMission) || rd8(script + kScriptExternal)))
            {
                const uint32_t program = programOf(script);
                for (const scripts::Program &p : scripts::kPrograms)
                    if (p.program == program)
                    {
                        g_drawn |= p.draws;
                        // a mission that is being ended (the player died, the trainer's "fail") is dealt with in this very frame
                        if (!ps2FrameDue() && !rd8(addr::kFailMission))
                        {
                            const int stage = static_cast<int>(rd32(addr::kScriptSpace + scripts::kGymStage));
                            if (!g_gymStart || !scripts::everyFrame(p, stage)) // the exercise bike waits for the first frame of a movement
                            {
                                ++g_rests;
                                return leave(ctx);
                            }
                            ++g_starts;
                        }
                        ++g_runs;
                        break;
                    }
            }
            g_origScript(rdram, ctx, runtime);
        }

        // 0x1F9DD0 CTheScripts::Process()
        // the CLEO layer's entries of the sprite / rectangle table, kept over CTheScripts::Process's clearing (g_carry)
        struct Carry
        {
            uint8_t *ram;
            uint32_t from = 0, to = 0;
            std::vector<uint8_t> saved;
            explicit Carry(uint8_t *r) : ram(r)
            {
                const uint32_t n = sa_guest::rd16(addr::kScriptRectCount);
                if (!g_carry || n > addr::kScriptSpriteCount || g_rectsAfter >= n)
                    return;
                from = g_rectsAfter, to = n;
                const uint8_t *at = ram + addr::kScriptSprites + from * addr::kScriptSpriteSize;
                saved.assign(at, at + (to - from) * addr::kScriptSpriteSize);
            }
            ~Carry() // on every way out of the pass
            {
                uint32_t n = sa_guest::rd16(addr::kScriptRectCount);
                if (!saved.empty() && n < to && n <= addr::kScriptSpriteCount) // cleared: put them after what the game's scripts drew
                {
                    const uint32_t room = std::min<uint32_t>(to - from, addr::kScriptSpriteCount - n);
                    std::memcpy(ram + addr::kScriptSprites + n * addr::kScriptSpriteSize, saved.data(), room * addr::kScriptSpriteSize);
                    n += room;
                    sa_guest::wr16(addr::kScriptRectCount, static_cast<uint16_t>(n));
                    g_carried += room;
                }
                g_rectsAfter = n;
            }
        };

        PS2_GUEST_CC void allScripts(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            Carry carry(rdram);
            const bool ps2Frame = ps2FrameDue(); // asked in every frame: it counts only the frames it is asked in, and a script may not come
                                                 // by a kTick instruction for a while (a wait between two of them ran slow)
            const int texts = rd8(addr::kScriptTexts);
            // the lists are only emptied while a script draws. When another script says that nobody does (03F0 0: a second contest's end,
            // a mod), the lines of one that still draws pile up, run past the end into the table of the commands, and the game ends
            if (!texts && g_listGuard)
                for (const auto &[count, half] : {std::pair{addr::kScriptTextCount, 48u}, std::pair{addr::kScriptRectCount, addr::kScriptSpriteCount / 2u}})
                    if (sa_guest::rd16(count) >= half) // the other half is for what one pass adds
                    {
                        sa_guest::wr16(count, 0u);
                        if (!g_listsEmptied++)
                            std::fprintf(stderr, "[sa-timing] a script draws while the lists for it are switched off (03F0): emptied before they are full\n");
                    }
            const bool keep = g_drawn && texts && !ps2Frame && !rd8(addr::kFailMission);
            g_drawn = false;
            if (!keep)
                return g_origAll(rdram, ctx, runtime);
            // 0 = no script draws: the sprites and texts of the last pass are not cleared. Put back on every way out (a
            // dispatcher transfer is an exception), unless a script has set it meanwhile
            struct Restore
            {
                int texts;
                ~Restore()
                {
                    if (!rd8(addr::kScriptTexts))
                        wr8(addr::kScriptTexts, static_cast<uint8_t>(texts));
                }
            } restore{texts};
            wr8(addr::kScriptTexts, 0u);
            g_origAll(rdram, ctx, runtime);
        }

        // 0x1FFB30 the object of a handle; 034E and 034D ask for theirs before they read their speeds
        PS2_GUEST_CC void objectOf(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t ra = GPR_U32(ctx, 31);
            if (ra == addr::kSlideObjectRa || ra == addr::kRotateObjectRa)
                if (const float r = fraction(); r < 1.0f)
                {
                    const bool slide = ra == addr::kSlideObjectRa;
                    for (uint32_t p = slide ? 4u : 2u; p <= (slide ? 6u : 2u); ++p)
                    {
                        const uint32_t at = addr::byfile::cleo_arity::kParams + p * 4u;
                        if (const float v = rdf(at); slide || std::fabs(v) < kSnapDegrees)
                            wrf(at, v * r);
                    }
                    ++g_moves;
                }
            g_origObject(rdram, ctx, runtime);
        }

        // 0x1FFB70 the car of a handle; 07D5 asks for its car before it reads the force (parameters 1 - 3; the script in $20)
        PS2_GUEST_CC void pulledCar(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            bool pulls = false, repeated = false;
            if (GPR_U32(ctx, 31) == addr::kApplyForceRa && g_rhythm)
                if (const float r = fraction(); r < 1.0f)
                {
                    const uint32_t script = GPR_U32(ctx, 20) & PS2_RAM_MASK;
                    if (rd8(script + kScriptMission))
                    {
                        const uint32_t program = programOf(script), after = rd32(script + kIp) - rd32(script + kBase), now = rd32(addr::kTimerMs);
                        repeated = pulls = scripts::pullsEveryPass(program, after);
                        if (pulls)
                        {
                            uint32_t &last = g_pushedAt[after];
                            pulls = !scripts::firstOfWindow(program, now, last);
                            last = now;
                        }
                    }
                    else
                        pulls = scriptIs(script, "LOWGAME");
                    for (uint32_t p = 1; pulls && p <= 3u; ++p)
                    {
                        const uint32_t at = addr::byfile::cleo_arity::kParams + p * 4u;
                        wrf(at, rdf(at) * r);
                    }
                    g_pulls += pulls ? 1u : 0u;
                }
            g_origCar(rdram, ctx, runtime);
            // An empty car that has been quiet for 11 frames is held: its speed is set to 0 until a frame moves it far enough (0x14A960). A
            // 30 fps frame's push does, a small part of it never would (500 fps: STEAL4's car stayed in its container).
            constexpr uint32_t kQuiet = 0xB8u;
            if (const uint32_t car = GPR_U32(ctx, 2) & PS2_RAM_MASK; repeated && car != 0u)
                wr8(car + kQuiet, 0u);
        }
    }

    std::string scriptsCommand(const std::string &args)
    {
        if (args == "0" || args == "1")
            g_on = args == "1";
        if (args == "rhythm 0" || args == "rhythm 1")
            g_rhythm = args == "rhythm 1";
        if (args == "gym 0" || args == "gym 1")
            g_gymStart = args == "gym 1";
        const std::string r = sa_str::fmt("ok scripts=%d hooked=%d%d%d%d scaled=%u ticks=%u kept=%u runs=%u rests=%u moves=%u cleo_sprites=%u rhythm=%d pulls=%u fades=%u gym=%d starts=%u", g_on ? 1 : 0,
                                          g_origCommand ? 1 : 0, g_origScript ? 1 : 0, g_origAll ? 1 : 0, g_origObject ? 1 : 0, g_scaled,
                                          g_ticks, g_kept, g_runs, g_rests, g_moves, g_carried, g_rhythm && g_origCar ? 1 : 0, g_pulls, g_fades, g_gymStart ? 1 : 0, g_starts);
        if (args == "reset")
            g_scaled = g_ticks = g_kept = g_runs = g_rests = g_moves = g_pulls = g_fades = g_starts = 0;
        return r;
    }

    void installScriptsFix(PS2Runtime &runtime)
    {
        g_on = sa_env::defaultOn("SA_TIMING_SCRIPTS");
        g_rhythm = sa_env::defaultOn("SA_TIMING_RHYTHM_SCRIPTS");
        g_gymStart = sa_env::defaultOn("SA_TIMING_GYM_START");
        g_listGuard = sa_env::defaultOn("SA_SCRIPT_LIST_GUARD");
        for (const scripts::Fix &f : scripts::kFixes)
            g_fixes.emplace(fixKey(f.at, f.op), &f);
        if (sa_env::is1("SA_TIMING_SCRIPTS_CHUTES"))
            for (const scripts::Fix &f : scripts::kUnseenFixes)
                g_fixes.emplace(fixKey(f.at, f.op), &f);
        const bool ok = hookIfFound(runtime, addr::kFnScriptCmdGroup0, g_origCommand, &command) &
                        hookIfFound(runtime, addr::kFnScriptProcess, g_origScript, &oneScript) &
                        hookIfFound(runtime, addr::kFnScriptsProcess, g_origAll, &allScripts) &
                        hookIfFound(runtime, addr::byfile::cleo_arity::kObj, g_origObject, &objectOf) &
                        hookIfFound(runtime, addr::byfile::cleo_arity::kVeh, g_origCar, &pulledCar);
        std::fprintf(stderr, "[timing] script counters below the 30 fps step: %s\n", g_on && ok ? "on" : "off (SA_TIMING_SCRIPTS=0 or not found)");
    }
}
