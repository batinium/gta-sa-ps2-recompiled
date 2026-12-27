// [sa] Script guard: see sa_scriptguard.h.
//
// How such an object comes about: 00D9 / 03C0 (the car a person is in) make a handle of "no vehicle", a number far outside the
// pool (0xFFEA1100 here), and the pools' GetAt does not look at the pool's size: it gives back a pointer to the first pages of
// memory, which is not null. Three steps:
// 1. GetAt of the ped, vehicle and object pools answers "nothing there" (null) for a slot the pool does not have. Every command
//    (and every other caller) that copes with an object that is gone copes with this too: IS_CAR_DEAD says yes, and so on.
// 2. A command that takes such a handle, does not look (CommandInfo::nullSafe, read from the game's own code) and is no question is
//    skipped before it runs: half done it would leave the missing object in the person's task or the audio engine.
// 3. What still calls through a missing object: ProcessOneCommand(script) 0x1FA870 reads a command's id and calls the handler of
//    its group; 0 = go on with the next command. The hook notes the registers at its start. When the runtime is about to jump to
//    an address without a function while that command is still running (same stack, the frame with its return address is there),
//    the registers go back to what they were, the script goes on behind the command. Nothing else is caught: a missing target
//    outside a script command ends the thread and is reported as before.
// 4. All missions are read into the same block of memory. 0417 (start a mission) while another mission's thread still lives puts the
//    new mission's code under the old thread, which goes on at its old place in the middle of other commands; sooner or later it
//    reads a command number the game has no group for and jumps to a wild address (__ptmf_scall, 0x55667C). The main script
//    looks at ONMISSION first; a test or a mod's script may not. Such a 0417 waits until the other mission's thread has ended,
//    30 s of game time at most; then it is skipped. Of the three ways out that one does least harm: letting it through is the wild
//    jump, ending the other thread throws away a mission the player may be in and leaves its people and cars behind. Skipped, the
//    running mission goes on, ONMISSION stays set and is cleared by that mission's own end. A thread with the mission flag whose
//    code lies outside the block is in nobody's way and does not count. SA_MISSION_GUARD=0: off.
// 5. CREATE_OBJECT (0107) / CREATE_OBJECT_NO_OFFSET (029B) with a model this game does not have (a PC-only map object, a DYOM
//    mission made on the PC): the object would be half made (its model is looked at only after it is in the pool) and later
//    code calls through its missing model (CObject::CanBeUsedToTakeCoverBehind, the game ends). The command is skipped and its
//    handle variable set to -1 (no object). SA_OBJECT_MODEL_GUARD=0: off.
#include "game/sa_scriptguard.h"
#include "game/sa_addr.h" // game addresses (SLUS_209.46)
#include "game/sa_cleo.h" // commandBytes
#include "game/sa_diag.h" // plugin health (docs/REPORTING.md)
#include "game/sa_guest.h" // guest RAM view (rd32 / inRam)
#include "core/guest/hook.h" // core::hook::replace
#include "game/sa_timing.h" // bounded school failure observer
#include "game/sa_missionwait.h" // a scene that stands still is named in the log
#include "game/sa_trainer.h" // heldOnMission
#include "game/sa_wideids.h" // the model-info table (where it lives, how many ids)
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "util/strfmt.h" // sa_str::fmt

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ps2_control.h"
#include "runtime/ps2_missing_target.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <map>
#include <string>
#include <vector>

namespace gtasa::scriptguard
{
    namespace
    {
        using ::gtasa::addr::kFnProcessOneCommand, ::gtasa::addr::kScriptSpace;
        using sa_guest::rd32, sa_guest::rd8, sa_guest::inRam;
        constexpr uint32_t kFrame = 0x220u, kFrameRa = 0x90u; // ProcessOneCommand's stack frame and where its return address is
        constexpr uint32_t kMostStack = 0x8000u;              // a command's own calls stay well within this
        constexpr uint32_t kName = 0x08u, kBase = 0x10u, kIp = 0x14u, kLocals = 0x3Cu, kIsMission = 0xDCu; // CRunningScript (sa_cleo.cpp)
        constexpr int kKeptGpr[] = {16, 17, 18, 19, 20, 21, 22, 23, 28, 29, 30, 31}; // $s0-$s7, $gp, $sp, $fp, $ra
        constexpr int kFirstKeptFpr = 20;                                            // $f20-$f31

        PS2Runtime::RecompiledFunction g_orig = nullptr;
        std::atomic<uint32_t> g_skipped{0}, g_lastId{0}, g_lastSource{0}, g_noSlot{0}, g_overlaps{0}, g_gaveUp{0};
        bool g_overlapGuard = false; // set once by install(), before the game runs

        // ---- 1. the pools' GetAt (0x1FFBB0 ped, 0x1FFB70 vehicle, 0x1FFB30 object), with the size looked at ----
        template <uint32_t Size>
        PS2_GUEST_CC void getAtHook(uint8_t *, R5900Context *ctx, PS2Runtime *)
        {
            const uint32_t pool = GPR_U32(ctx, 4), handle = GPR_U32(ctx, 5), slot = handle >> 8;
            uint32_t found = 0;
            if (slot < rd32(pool + 8))
                found = rd8(rd32(pool + 4) + slot) == (handle & 0xFFu) ? rd32(pool) + slot * Size : 0u;
            else if (handle != 0xFFFFFFFFu)
                g_noSlot.fetch_add(1, std::memory_order_relaxed);
            SET_GPR_U32(ctx, 2, found);
            ctx->pc = GPR_U32(ctx, 31);
        }

        // ---- 2. a handle no pool can have, in a command that would not look ----
        std::array<const char *, 0x0A4Au> g_blind{};
        bool g_blindReady = false;
        // the command at `ip` has one; only plain operands are read (numbers and variables, no array elements)
        bool deadHandle(const uint8_t *rdram, uint32_t script, uint32_t ip, const char *kinds)
        {
            uint32_t p = ip + 2;
            auto raw = [&](uint32_t n) {
                uint32_t v = 0; // an array's or a text's 6 or 8 bytes are only passed over
                if (n <= sizeof v && inRam(p, 4u))
                    std::memcpy(&v, rdram + p, n);
                p += n;
                return v;
            };
            for (; *kinds; ++kinds)
            {
                const uint32_t type = raw(1);
                uint32_t v = 0xFFFFFFFFu;
                switch (type)
                {
                case 1: v = raw(4); break;
                case 2: v = rd32(kScriptSpace + raw(2)); break;
                case 3: v = raw(2); v = rd32((rd8(script + kIsMission) ? addr::kMissionLocals : script + kLocals) + 4u * v); break;
                case 4: raw(1); break; // too small for a handle
                case 5: raw(2); break;
                case 6: raw(4); break;
                case 7: case 8: raw(6); break;
                case 9: raw(8); break;
                default: return false;
                }
                const uint32_t pool = *kinds == 'c' ? addr::kPedPoolPtr : *kinds == 'v' ? addr::kVehPoolPtr : *kinds == 'j' ? addr::kObjPoolPtr : 0u;
                if (pool && v != 0xFFFFFFFFu && (v >> 8) >= rd32(rd32(pool) + 8))
                    return true;
            }
            return false;
        }

        // ---- 5. an object of a model the game does not have ----
        bool g_modelGuard = false; // set once by install()
        // operand at `p`: its value, and where a variable keeps it (0: not a plain variable)
        bool readOperandAt(const uint8_t *rdram, uint32_t script, uint32_t &p, uint32_t &v, uint32_t &at)
        {
            if (!inRam(p, 9u))
                return false;
            const uint8_t type = rdram[p++];
            at = 0;
            auto raw = [&](uint32_t n) {
                uint32_t x = 0;
                std::memcpy(&x, rdram + p, n);
                p += n;
                return x;
            };
            switch (type)
            {
            case 1: case 6: v = raw(4); return true;
            case 2: at = kScriptSpace + raw(2); break;
            case 3: at = (rd8(script + kIsMission) ? addr::kMissionLocals : script + kLocals) + 4u * raw(2); break;
            case 7: case 8: // array element: base, index variable, size, flags (0x80: the index is a global variable)
            {
                const uint32_t base = raw(2), idxVar = raw(2), size = raw(1), flags = raw(1);
                const uint32_t locals = rd8(script + kIsMission) ? addr::kMissionLocals : script + kLocals;
                const uint32_t idxAt = (flags & 0x80u) ? kScriptSpace + idxVar : locals + 4u * idxVar;
                if (!inRam(idxAt, 4u))
                    return false;
                const uint32_t idx = rd32(idxAt);
                if (size && idx >= size)
                    return false;
                at = (type == 7 ? kScriptSpace + base : locals + 4u * base) + 4u * idx;
                break;
            }
            case 4: v = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(raw(1)))); return true;
            case 5: v = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(raw(2)))); return true;
            default: return false; // texts: not looked at
            }
            if (!inRam(at, 4u))
                return false;
            v = rd32(at);
            return true;
        }
        // the command at `ip` makes an object of a model this game does not have: its handle variable is set to -1
        bool missingObjectModel(const uint8_t *rdram, uint32_t script, uint32_t ip, uint32_t id)
        {
            if (!g_modelGuard || (id != 0x0107u && id != 0x029Bu))
                return false;
            uint32_t p = ip + 2, model = 0, at = 0, v = 0;
            if (!readOperandAt(rdram, script, p, model, at))
                return false;
            int32_t m = static_cast<int32_t>(model);
            if (m < 0) // an object the script names (main.scm's own list)
            {
                const uint32_t i = static_cast<uint32_t>(-m);
                if (i >= rd32(addr::kNumberOfUsedObjects))
                    return false;
                m = static_cast<int32_t>(rd32(addr::kUsedObjectArray + i * 28u + 24u));
            }
            if (m >= 0 && static_cast<uint32_t>(m) < wideids::kModelSlots && rd32(wideids::kModelInfoPtrs + 4u * static_cast<uint32_t>(m)))
                return false;
            for (int k = 0; k < 3; ++k) // x, y, z
                if (!readOperandAt(rdram, script, p, v, at))
                    return false;
            if (!readOperandAt(rdram, script, p, v, at) || !at)
                return false;
            sa_guest::wr32(at, 0xFFFFFFFFu);
            char name[9] = {};
            std::memcpy(name, rdram + script + kName, 8);
            if (g_skipped.fetch_add(1) < 16)
                std::fprintf(stderr, "[sa-scriptguard] script \"%s\" at %u: command %04X makes an object of model %d, which this game does not have: skipped\n", name, ip - kScriptSpace, id,
                             static_cast<int>(model));
            gtasa::diag::health::note("scriptguard", sa_str::fmt<128>("an object of model %d (not in this game), skipped", static_cast<int>(model)));
            g_lastId = id;
            g_lastSource = 0;
            sa_guest::wr32(script + kIp, p);
            return true;
        }

        struct Command // the one running now (game thread)
        {
            bool running = false;
            uint32_t script = 0, ip = 0, sp = 0, ra = 0;
            __m128i gpr[std::size(kKeptGpr)]{};
            float fpr[32 - kFirstKeptFpr] = {};
        } g_now;

        // the script goes on behind the command (also when its handler had not read all operands yet); one line in the log.
        // false: there is no known command at `ip` (a script that runs through garbage is not helped by going on)
        bool skipped(const uint8_t *rdram, uint32_t script, uint32_t ip, uint32_t target, uint32_t source, const std::string &callers)
        {
            uint16_t id = 0;
            uint32_t len = 0;
            if (inRam(ip, 0x100u))
            {
                const std::vector<uint8_t> code(rdram + ip, rdram + ip + 0x100u);
                std::memcpy(&id, code.data(), 2);
                id &= 0x7FFFu;
                len = cleo::commandBytes(code);
            }
            if (!len)
            {
                // the game ends here: the report says which script it was, where, and what it read
                char name[9] = {}, bytes[2 * 24 + 1] = {};
                std::memcpy(name, rdram + script + kName, 8);
                for (uint32_t i = 0; i < 24 && inRam(ip - 8u, 24u); ++i) // 8 bytes before the place, 16 from it on
                    std::snprintf(bytes + 2 * i, 3, "%02x", rdram[ip - 8u + i]);
                std::fprintf(stderr, "[sa-scriptguard] script \"%s\" (mission %u, base 0x%x) found no command at %d; from 8 bytes before it: %s\n", name, rd8(script + kIsMission),
                             rd32(script + kBase), static_cast<int>(ip - kScriptSpace), bytes);
                gtasa::diag::health::note("scriptguard", sa_str::fmt<96>("script \"%s\" found no command at %d", name, static_cast<int>(ip - kScriptSpace)));
                return false;
            }
            sa_guest::wr32(script + kIp, ip + len);
            g_lastId = id;
            g_lastSource = source;
            if (g_skipped.fetch_add(1) >= 16)
                return true;
            char name[9] = {};
            std::memcpy(name, rdram + script + kName, 8);
            std::fprintf(stderr, "[sa-scriptguard] script \"%s\" at %u: command %04X uses an object that does not exist%s: skipped\n", name, ip - kScriptSpace, id,
                         source ? sa_str::fmt<256>(" (call to 0x%x at 0x%x, callers%s)", target, source, callers.c_str()).c_str() : "");
            gtasa::diag::health::note("scriptguard", sa_str::fmt<128>("command %04X on an object that does not exist, skipped", id));
            return true;
        }

        // ---- 4. a mission started over another one ----
        constexpr uint16_t kStartMission = 0x0417u;
        // what the game reads of main.scm, then the one block every mission is read into (the sizes sa_mods.cpp checks a mod's against)
        constexpr uint32_t kMissionBlock = kScriptSpace + 200000u, kMissionBlockSize = 69000u;
        constexpr uint32_t kMostWaitMs = 30000u, kNewWaitMs = 1000u; // game time
        // the thread of a mission other than `self` that the next mission would overwrite, 0: none. The mission flag alone is not
        // enough: a mod can set it on a thread whose code lies elsewhere, and that one is in nobody's way
        uint32_t otherMission(uint32_t self)
        {
            const auto inBlock = [](uint32_t at) { return at - kMissionBlock < kMissionBlockSize; };
            uint32_t s = rd32(addr::kActiveScripts);
            for (int i = 0; i < 100 && inRam(s, 0xE0u); ++i, s = rd32(s))
                if (s != self && rd8(s + kIsMission) && (inBlock(rd32(s + kBase)) || inBlock(rd32(s + kIp))))
                    return s;
            return 0;
        }
        struct Wait
        {
            uint32_t since, last; // game time
        };
        std::map<uint32_t, Wait> g_waits; // by the script whose 0417 waits (game thread)
        enum class Start { Now, Wait, Never };
        Start missionStart(const uint8_t *rdram, uint32_t script, uint32_t ip)
        {
            const uint32_t other = otherMission(script), now = rd32(addr::kTimerMs);
            auto w = g_waits.find(script);
            if (w != g_waits.end() && now - w->second.last > kNewWaitMs) // left from before a save was loaded
                w = (g_waits.erase(w), g_waits.end());
            if (!other)
            {
                if (w == g_waits.end())
                    return Start::Now;
                g_waits.erase(w); // the mission before it has cleared ONMISSION meanwhile; the starter had set it
                if (const uint32_t at = kScriptSpace + rd32(addr::kOnMissionOfsVar); inRam(at, 4u))
                    sa_guest::wr32(at, 1u);
                return Start::Now;
            }
            const auto say = [&](const char *what) {
                char by[9] = {}, name[9] = {};
                std::memcpy(by, rdram + script + kName, 8);
                std::memcpy(name, rdram + other + kName, 8);
                std::fprintf(stderr, "[sa-scriptguard] script \"%s\" at %u starts a mission while mission \"%s\" still runs: %s\n", by, ip - kScriptSpace, name, what);
                gtasa::diag::health::note("scriptguard", sa_str::fmt<128>("a mission start while mission \"%s\" still runs: %s", name, what));
            };
            if (w == g_waits.end())
            {
                g_waits[script] = {now, now};
                if (g_overlaps.fetch_add(1) < 16)
                    say("it waits for that one's end");
                return Start::Wait;
            }
            w->second.last = now;
            if (now - w->second.since < kMostWaitMs)
                return Start::Wait;
            g_waits.erase(w);
            if (g_gaveUp.fetch_add(1) < 16)
                say("not started after 30 s");
            return Start::Never;
        }

        PS2_GUEST_CC void commandHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc != kFnProcessOneCommand) // the scheduler comes back to the middle of it after a checkpoint
                return g_orig(rdram, ctx, runtime);
            if (const uint32_t onMission = gtasa::trainer::heldOnMission())
                sa_guest::wr32(onMission, 1u); // a trainer mission is being taken back: no other one starts
            Command &c = g_now;
            c.script = GPR_U32(ctx, 4);
            c.ip = rd32(c.script + kIp);
            c.sp = GPR_U32(ctx, 29);
            c.ra = GPR_U32(ctx, 31);
            if (!g_blindReady && cleo::commandsKnown())
            {
                g_blindReady = true;
                for (size_t id = 0; id < g_blind.size(); ++id)
                    g_blind[id] = cleo::blindObjectKinds(static_cast<uint16_t>(id));
            }
            if (inRam(c.ip, 0x100u))
            {
                const uint32_t id = (rdram[c.ip] | rdram[c.ip + 1] << 8) & 0x7FFFu;
                if (id == 0x0006u) // SET_LVAR_INT
                    timing::schoolFailure(c.script, c.ip);
                if (id == 0x0001u) // WAIT
                    missionwait::atWait(c.script, c.ip);
                if ((id < g_blind.size() && g_blind[id] && deadHandle(rdram, c.script, c.ip, g_blind[id]) &&
                     skipped(rdram, c.script, c.ip, 0u, 0u, "")) ||
                    missingObjectModel(rdram, c.script, c.ip, id))
                {
                    c.running = false;
                    SET_GPR_U32(ctx, 2, 0u); // the next command
                    ctx->pc = c.ra;
                    return;
                }
            }
            if (g_overlapGuard && inRam(c.ip, 0x100u) && (rdram[c.ip] | rdram[c.ip + 1] << 8) == kStartMission)
                if (const Start start = missionStart(rdram, c.script, c.ip); start != Start::Now)
                {
                    if (start == Start::Never)
                        sa_guest::wr32(c.script + kIp, c.ip + cleo::commandBytes(std::vector<uint8_t>(rdram + c.ip, rdram + c.ip + 0x100u)));
                    c.running = false;
                    SET_GPR_U32(ctx, 2, start == Start::Wait ? 1u : 0u); // 1: enough for this frame, the same command again in the next
                    ctx->pc = c.ra;
                    return;
                }
            for (size_t i = 0; i < std::size(kKeptGpr); ++i)
                c.gpr[i] = ctx->r[kKeptGpr[i]];
            std::copy(ctx->f + kFirstKeptFpr, ctx->f + 32, c.fpr);
            c.running = true;
            const uint32_t ra = c.ra;
            g_orig(rdram, ctx, runtime);
            if (ctx->pc == ra)
                c.running = false;
        }

        bool missingTarget(uint8_t *rdram, R5900Context *ctx, uint32_t target, uint32_t source)
        {
            Command &c = g_now;
            const uint32_t sp = GPR_U32(ctx, 29);
            if (!c.running || sp > c.sp - kFrame || c.sp - sp > kMostStack || rd32(c.sp - kFrame + kFrameRa) != c.ra || !inRam(c.script, 0xE0u))
                return false;
            c.running = false;
            std::string callers; // the first words on the stack that point into code
            for (uint32_t a = sp, n = 0; a < c.sp - kFrame && n < 6; a += 8u)
                if (const uint32_t w = rd32(a); w > g_ps2RecompiledFunctionTableBase && w < g_ps2RecompiledFunctionTableEnd && !(w & 3u))
                    callers += sa_str::fmt<16>(" %x", w), ++n;
            if (!skipped(rdram, c.script, c.ip, target, source, callers))
                return false;
            for (size_t i = 0; i < std::size(kKeptGpr); ++i)
                ctx->r[kKeptGpr[i]] = c.gpr[i];
            std::copy(std::begin(c.fpr), std::end(c.fpr), ctx->f + kFirstKeptFpr);
            SET_GPR_U32(ctx, 2, 0u); // the next command
            ctx->pc = c.ra;
            return true;
        }
    }

    void install(PS2Runtime &runtime)
    {
        const bool on = sa_env::defaultOn("SA_SCRIPT_GUARD");
        gtasa::diag::health::add("scriptguard", "script commands on an object that does not exist are skipped (SA_SCRIPT_GUARD=0: off)", on);
        const bool hooked = on && core::hook::replace(runtime, kFnProcessOneCommand, &commandHook, g_orig, "scriptguard", "scriptguard");
        g_overlapGuard = hooked && sa_env::defaultOn("SA_MISSION_GUARD");
        g_modelGuard = hooked && sa_env::defaultOn("SA_OBJECT_MODEL_GUARD");
        if (hooked)
        {
            namespace at = gtasa::addr::byfile::cleo_arity;
            ps2x::setMissingTargetHook(&missingTarget);
            static PS2Runtime::RecompiledFunction own[3]; // never called: the hooks are the whole function
            core::hook::replace(runtime, at::kPed, &getAtHook<0x810u>, own[0], "scriptguard", "scriptguard");
            core::hook::replace(runtime, at::kVeh, &getAtHook<0xA80u>, own[1], "scriptguard", "scriptguard");
            core::hook::replace(runtime, at::kObj, &getAtHook<0x19Cu>, own[2], "scriptguard", "scriptguard");
        }
        // scriptguard -> counters
        ps2control::addCommand("scriptguard", [hooked](const std::string &, ps2control::Reply reply) {
            reply(sa_str::fmt<160>("ok on=%d skipped=%u last_command=%04X last_source=0x%x no_slot=%u overlaps=%u gave_up=%u", hooked ? 1 : 0, g_skipped.load(), g_lastId.load(), g_lastSource.load(), g_noSlot.load(), g_overlaps.load(), g_gaveUp.load()));
        });
    }
}
