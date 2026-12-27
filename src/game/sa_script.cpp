// [sa] See sa_script.h. Addresses: SLUS_209.46 v1.03 (CRunningScript layout and ProcessOneCommand checked in the ELF).
#include "game/sa_script.h"
#include "game/sa_achievements_rules.h" // [sa] what counts as a cheat (luaOpcodeExempt)
#include "game/sa_guest.h" // guest RAM view (inRam / rd32 / load / store)
#include "util/strfmt.h" // sa_str::fmt
#include "game/sa_addr.h" // game addresses (SLUS_209.46)
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "game/sa_trainer.h"
#include "game/sa_wideids.h"
#include "runtime/ps2_control.h"
#include "runtime/ps2_memory.h" // [sa] PS2_RAM_SIZE

#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <thread>

namespace gtasa::script
{
    namespace
    {
        constexpr uint32_t kMaxOpcode = 0x0A49u;               // highest command the PS2 build handles (2633)

        // CRunningScript (sizeof 0xE0)
        constexpr uint32_t kScriptSize = 0xE0, kOffName = 0x08, kOffBaseIp = 0x10, kOffIp = 0x14, kOffLocals = 0x3C, kOffActive = 0xC4,
                           kOffCond = 0xC5;
        constexpr int kMaxLocals = 32;
        // inside the job scratch (0x3F0 bytes; the trainer uses the first 0x120 for its own call arguments)
        constexpr uint32_t kScratchScript = 0x120, kScratchCode = 0x200, kCodeMax = 0x1E0;

        // SCM operand data types (CRunningScript::CollectParameters)
        enum : uint8_t { kInt32 = 1, kLocal = 3, kFloat = 6, kText8 = 9, kTextSized = 14 };
        constexpr size_t kTextMax = 23; // file and texture names (an archive entry's name: 23 letters and the end)

        const std::vector<Command> g_table = {
            // models
            {0x0247, "REQUEST_MODEL", "i"},
            {0x0248, "HAS_MODEL_LOADED", "i"},
            {0x0249, "MARK_MODEL_AS_NO_LONGER_NEEDED", "i"},
            {0x038B, "LOAD_ALL_MODELS_NOW", ""},
            // peds
            {0x009A, "CREATE_CHAR", "iifffo"},
            {0x0129, "CREATE_CHAR_INSIDE_CAR", "viio"},
            {0x01C8, "CREATE_CHAR_AS_PASSENGER", "viiio"},
            {0x009B, "DELETE_CHAR", "c"},
            {0x01C2, "MARK_CHAR_AS_NO_LONGER_NEEDED", "c"},
            {0x00A0, "GET_CHAR_COORDINATES", "cFFF"},
            {0x00A1, "SET_CHAR_COORDINATES", "cfff"},
            {0x0172, "GET_CHAR_HEADING", "cF"},
            {0x0173, "SET_CHAR_HEADING", "cf"},
            {0x0226, "GET_CHAR_HEALTH", "co"},
            {0x0223, "SET_CHAR_HEALTH", "ci"},
            {0x01B2, "GIVE_WEAPON_TO_CHAR", "cii"},
            {0x035F, "ADD_ARMOUR_TO_CHAR", "ci"},
            {0x04C4, "GET_OFFSET_FROM_CHAR_IN_WORLD_COORDS", "cfffFFF"},
            // vehicles
            {0x00A5, "CREATE_CAR", "ifffo"},
            {0x00A6, "DELETE_CAR", "v"},
            {0x01C3, "MARK_CAR_AS_NO_LONGER_NEEDED", "v"},
            {0x00AA, "GET_CAR_COORDINATES", "vFFF"},
            {0x00AB, "SET_CAR_COORDINATES", "vfff"},
            // [sa] M3 (mod scripts)
            {0x0174, "GET_CAR_HEADING", "vF"},
            {0x0175, "SET_CAR_HEADING", "vf"},
            {0x02E3, "GET_CAR_SPEED", "vF"},
            {0x0229, "CHANGE_CAR_COLOUR", "vii"},
            {0x00DF, "IS_CHAR_IN_ANY_CAR", "c"},
            {0x03C0, "STORE_CAR_CHAR_IS_IN_NO_SAVE", "co"},
            {0x01B9, "SET_CURRENT_CHAR_WEAPON", "ci"},
            // [sa] M4 (getters for mod scripts; opcode numbers as on PC, checked in a hidden run)
            {0x0227, "GET_CAR_HEALTH", "vo"},
            {0x0224, "SET_CAR_HEALTH", "vi"},
            {0x0441, "GET_CAR_MODEL", "vo"},
            {0x0118, "IS_CHAR_DEAD", "c"},
            {0x0119, "IS_CAR_DEAD", "v"},
            // [sa] Lua 0.5 queries (opcode numbers as on PC; tools/lua_api05_live.py runs each one)
            {0x01F3, "IS_CAR_IN_AIR_PROPER", "v"},
            {0x01C1, "IS_CAR_STOPPED", "v"},
            {0x047A, "IS_CHAR_ON_ANY_BIKE", "c"},
            {0x04DD, "GET_CHAR_ARMOUR", "co"},   // [sa] was 0x0454 (on this build 0454 has three outputs, not a char armour getter)
            {0x0470, "GET_CURRENT_CHAR_WEAPON", "co"},
            {0x041A, "GET_AMMO_IN_CHAR_WEAPON", "cio"},
            {0x01C0, "STORE_WANTED_LEVEL", "io"},
            {0x0256, "IS_PLAYER_PLAYING", "i"},
            {0x0107, "CREATE_OBJECT", "ifffo"},
            {0x0108, "DELETE_OBJECT", "i"},
            // player
            {0x01F5, "GET_PLAYER_CHAR", "io"},
            {0x036A, "WARP_CHAR_INTO_CAR", "cv"},
            {0x0430, "WARP_CHAR_INTO_CAR_AS_PASSENGER", "cvi"},
            {0x0109, "ADD_SCORE", "ii"},                 // player money
            {0x010B, "GET_SCORE", "io"},
            {0x010D, "ALTER_WANTED_LEVEL", "ii"},
            {0x0110, "CLEAR_WANTED_LEVEL", "i"},
            {0x01B4, "SET_PLAYER_CONTROL", "ii"},
            // world
            {0x03CB, "LOAD_SCENE", "fff"},
            {0x02CE, "GET_GROUND_Z_FOR_3D_COORD", "fffF"},
            {0x04E4, "REQUEST_COLLISION", "ff"}, // [sa] the collision around a point is streamed in (trainer teleport)
            {0x020C, "CREATE_EXPLOSION", "fffi"},
            {0x01B6, "SET_WEATHER", "i"},
            {0x00C0, "SET_TIME_OF_DAY", "ii"},
            {0x00BF, "GET_TIME_OF_DAY", "oo"},
            {0x015D, "SET_TIME_SCALE", "f"},
            {0x01EB, "SET_CAR_DENSITY_MULTIPLIER", "f"},
            {0x03DE, "SET_PED_DENSITY_MULTIPLIER", "f"},
            // text and camera
            {0x00BC, "PRINT_NOW", "sii"},
            {0x00BA, "PRINT_BIG", "sii"},
            {0x03E5, "PRINT_HELP", "s"},
            {0x02A3, "SWITCH_WIDESCREEN", "i"},
            {0x0373, "SET_CAMERA_BEHIND_PLAYER", ""},
            // [sa] Lua 0.3 camera (opcode numbers as on PC; checked in a hidden run)
            {0x015F, "SET_FIXED_CAMERA_POSITION", "ffffff"},
            {0x0160, "POINT_CAMERA_AT_POINT", "fffi"},
            {0x015A, "RESTORE_CAMERA", ""},
            {0x02EB, "RESTORE_CAMERA_JUMPCUT", ""},
            // [sa] Lua 0.7: blips, race checkpoints, sounds, getting a car to a place (opcode numbers as on PC; tools/race_live_check.py runs them)
            {0x018A, "ADD_BLIP_FOR_COORD", "fffo"},
            {0x0164, "REMOVE_BLIP", "i"},
            {0x0165, "CHANGE_BLIP_COLOUR", "ii"},
            {0x0168, "CHANGE_BLIP_SCALE", "ii"},
            {0x018B, "CHANGE_BLIP_DISPLAY", "ii"},
            {0x06D5, "CREATE_CHECKPOINT", "ifffffffo"},
            {0x06D6, "DELETE_CHECKPOINT", "i"},
            {0x097A, "REPORT_MISSION_AUDIO_EVENT_AT_POSITION", "fffi"},
            {0x0519, "FREEZE_CAR_POSITION", "vi"},
            {0x0A30, "FIX_CAR", "v"},
            // [sa] Lua 0.9 (read in their handlers: one bit of the vehicle each, +0x430 bit 4, not while +0x435 bit 1 says broken; +0x435 bit 7)
            {0x0918, "SET_CAR_ENGINE_ON", "vi"},
            {0x0397, "SWITCH_CAR_SIREN", "vi"},
            {0x0362, "WARP_CHAR_FROM_CAR_TO_COORD", "cfff"},
            // [sa] Lua 0.7: the player's own car waits while they race in another (tools/race_live_check.py own)
            {0x00D9, "STORE_CAR_CHAR_IS_IN", "co"}, // and keeps it: the game does not take it away until MARK_CAR_AS_NO_LONGER_NEEDED
            {0x0338, "SET_CAR_VISIBLE", "vi"},
            {0x0339, "IS_AREA_OCCUPIED", "ffffffiiiii"}, // two corners; solid things, cars, people, objects, particles
            {0x096D, "GET_CURRENT_CAR_MOD", "vio"}, // what a garage has put on it: slot 0 to 16, -1: nothing
            {0x0988, "GET_CURRENT_VEHICLE_PAINTJOB", "vo"},
            {0x06E9, "REQUEST_VEHICLE_MOD", "i"},
            {0x06EA, "HAS_VEHICLE_MOD_LOADED", "i"},
            {0x06E7, "ADD_VEHICLE_MOD", "vio"},
            {0x06EB, "MARK_VEHICLE_MOD_AS_NO_LONGER_NEEDED", "i"},
            {0x06ED, "GIVE_VEHICLE_PAINTJOB", "vi"},
            {0x077E, "GET_AREA_VISIBLE", "o"},
            // [sa] Lua 0.7: what somebody carries, and lying down (the fights of multiplayer; tools/net_fight_check.py runs them)
            {0x048F, "REMOVE_ALL_CHAR_WEAPONS", "c"},
            {0x04B8, "GET_CHAR_WEAPON_IN_SLOT", "ciooo"}, // slot 1 to 13: type, ammo, model
            {0x06BD, "IS_LINE_OF_SIGHT_CLEAR", "ffffffiiiii"}, // from, to; what is in the way: solid things, cars, people, objects, particles
            {0x0605, "TASK_PLAY_ANIM", "cssfiiiii"},
            {0x0792, "CLEAR_CHAR_TASKS_IMMEDIATELY", "c"},
        };

        // Refused commands: they yield, jump, spawn or end scripts, or start a mission; the scratch script is not a real thread.
        struct Refusal { uint16_t id; const char *why; };
        const Refusal kRefused[] = {
            {0x0001, "WAIT yields"},
            {0x0002, "jump (GOTO)"},
            {0x004C, "jump (GOTO_IF_TRUE)"},
            {0x004D, "jump (GOTO_IF_FALSE)"},
            {0x004E, "ends the script"},
            {0x004F, "starts a script thread"},
            {0x0050, "GOSUB uses the script stack"},
            {0x0051, "RETURN uses the script stack"},
            {0x00D8, "mission end"},
            {0x0417, "starts a mission"},
            {0x0459, "terminates scripts"},
        };
        uint32_t g_timeoutMs = 3000;
        bool g_installed = false;

        uint8_t *ram() { return gtasa::trainer::guestRam(); }
        using sa_guest::inRam; // game/sa_guest.h: the same bound (above 0x00100000, inside PS2_RAM_SIZE)
        // any alignment (sa_guest::rd32 / wr32 want 4-aligned addresses): sa_guest::load / store with inRam
        void w8(uint32_t a, uint8_t v) { sa_guest::store(ram(), a, inRam(a, 1), v); }
        void w16(uint32_t a, uint16_t v) { sa_guest::store(ram(), a, inRam(a, 2), v); }
        void w32(uint32_t a, uint32_t v) { sa_guest::store(ram(), a, inRam(a, 4), v); }
        uint32_t r32(uint32_t a) { return sa_guest::load<uint32_t>(ram(), a, inRam(a, 4)); }
        uint8_t r8(uint32_t a) { return sa_guest::load<uint8_t>(ram(), a, inRam(a, 1)); }

        using sa_str::fmt; // printf into a std::string (util/strfmt.h); fmt<256>: this file's old buffer, longer text is cut as before

        // A handle is (pool slot << 8) | flags byte. A stale one makes the game's handler dereference null, so it is checked
        // against the pool first (liveHandle, sa_script.h).
        std::string badHandle(const Command *c, const std::vector<Arg> &args)
        {
            if (!c)
                return {};
            size_t ai = 0;
            for (char ch : std::string(c->sig))
            {
                if (ch == 'o' || ch == 'F')
                    continue;
                while (ai < args.size() && args[ai].kind == Arg::Out)
                    ++ai;
                if (ai >= args.size())
                    break;
                const uint32_t h = static_cast<uint32_t>(args[ai++].i);
                if ((ch == 'c' && !liveHandle(addr::kPedPoolPtr, h)) || (ch == 'v' && !liveHandle(addr::kVehPoolPtr, h)))
                    return fmt<256>("%s: %s handle 0x%X is not a live %s", c->name, ch == 'c' ? "char" : "vehicle", h, ch == 'c' ? "ped" : "vehicle");
            }
            return {};
        }

        // A person or vehicle made while its model is not in memory has no shape: the game goes on and reads its bones from address 0. Whoever
        // asked "is it loaded" did so in an earlier job, and what ran in between can have thrown it out again. SA_SCRIPT_MODEL_CHECK=0: not asked
        std::string missingModel(uint16_t id, const std::vector<Arg> &args)
        {
            static const bool on = sa_env::defaultOn("SA_SCRIPT_MODEL_CHECK");
            const size_t at = id == 0x00A5 ? 0 : id == 0x009A ? 1 : id == 0x0129 || id == 0x01C8 ? 2 : ~size_t{0};
            if (!on || at >= args.size() || args[at].kind != Arg::Int)
                return {};
            const uint32_t model = static_cast<uint32_t>(args[at].i);
            if (model < wideids::kModelSlots && (r8(wideids::kStreamingInfo + 12u * model + 6u) & 7u) == 1u) // loaded
                return {};
            return fmt<256>("%s: model %d is not in memory", find(id)->name, args[at].i);
        }

        // checks and normalises the arguments against the table entry; returns an error text (empty: fine)
        std::string validate(const Command *c, std::vector<Arg> &args)
        {
            if (!c)
                return {};
            const std::string sig = c->sig;
            size_t nIn = 0;
            for (char ch : sig)
                nIn += (ch != 'o' && ch != 'F');
            size_t haveIn = 0;
            for (const Arg &a : args)
                haveIn += (a.kind != Arg::Out);
            if (haveIn != nIn)
                return fmt<256>("%s takes %zu input operand(s) (%s), got %zu", c->name, nIn, c->sig, haveIn);
            std::vector<Arg> fixed;
            size_t ai = 0;
            for (char ch : sig)
            {
                if (ch == 'o' || ch == 'F')
                {
                    fixed.push_back(Arg::out()); // outputs are implicit: any `$` the caller gave is replaced
                    while (ai < args.size() && args[ai].kind == Arg::Out)
                        ++ai;
                    continue;
                }
                while (ai < args.size() && args[ai].kind == Arg::Out)
                    ++ai;
                Arg a = args[ai++];
                if ((ch == 'i' || ch == 'c' || ch == 'v') && a.kind != Arg::Int)
                    return fmt<256>("%s: operand %zu must be an integer", c->name, fixed.size() + 1);
                if (ch == 'f' && a.kind == Arg::Int)
                    a = Arg::real(static_cast<float>(a.i));
                if (ch == 'f' && a.kind != Arg::Float)
                    return fmt<256>("%s: operand %zu must be a float", c->name, fixed.size() + 1);
                if (ch == 's' && a.kind != Arg::Text)
                    return fmt<256>("%s: operand %zu must be a text label", c->name, fixed.size() + 1);
                fixed.push_back(a);
            }
            args = std::move(fixed);
            return {};
        }

        // writes the bytecode at `code`, returns its length (0 on error)
        uint32_t encode(uint32_t code, uint16_t opcode, const std::vector<Arg> &args, std::string &err)
        {
            uint32_t p = code;
            auto need = [&](uint32_t n) {
                if (p + n - code > kCodeMax)
                {
                    err = "operands too long";
                    return false;
                }
                return true;
            };
            if (!need(2))
                return 0;
            w16(p, opcode);
            p += 2;
            int locals = 0;
            for (const Arg &a : args)
            {
                switch (a.kind)
                {
                case Arg::Int:
                    if (!need(5)) return 0;
                    w8(p++, kInt32);
                    w32(p, static_cast<uint32_t>(a.i));
                    p += 4;
                    break;
                case Arg::Float:
                    if (!need(5)) return 0;
                    w8(p++, kFloat);
                    uint32_t bits;
                    std::memcpy(&bits, &a.f, 4);
                    w32(p, bits);
                    p += 4;
                    break;
                case Arg::Text:
                    if (a.s.size() > kTextMax) { err = "text longer than 23 characters"; return 0; }
                    if (a.s.size() > 7) // an 8-letter label has no end mark, the game reads on behind it: with its length, as the game's scripts do
                    {
                        if (!need(2 + static_cast<int>(a.s.size()))) return 0;
                        w8(p++, kTextSized);
                        w8(p++, static_cast<uint8_t>(a.s.size()));
                        for (const char ch : a.s)
                            w8(p++, static_cast<uint8_t>(ch));
                        break;
                    }
                    if (!need(9)) return 0;
                    w8(p++, kText8);
                    for (int k = 0; k < 8; ++k)
                        w8(p + k, k < static_cast<int>(a.s.size()) ? static_cast<uint8_t>(a.s[k]) : 0);
                    p += 8;
                    break;
                case Arg::Out:
                    if (locals >= kMaxLocals) { err = "too many output operands (max 32)"; return 0; }
                    if (!need(3)) return 0;
                    w8(p++, kLocal);
                    w16(p, static_cast<uint16_t>(locals++));
                    p += 2;
                    break;
                }
            }
            return p - code;
        }
    } // namespace

    bool liveHandle(uint32_t poolPtr, uint32_t h)
    {
        const uint32_t pool = r32(poolPtr), flags = r32(pool + 4), size = r32(pool + 8), slot = h >> 8;
        if (!pool || !flags || slot >= size || size > 0x10000u)
            return false;
        const uint8_t f = r8(flags + slot);
        return f == (h & 0xFF) && !(f & 0x80);
    }

    float Value::asFloat() const
    {
        float f;
        std::memcpy(&f, &raw, 4);
        return f;
    }

    const Command *find(uint16_t opcode)
    {
        for (const Command &c : g_table)
            if (c.id == (opcode & 0x7FFF))
                return &c;
        return nullptr;
    }
    const std::vector<Command> &table() { return g_table; }

    namespace
    {
        // the commands that do not change the game (see changesGame); sorted by id
        constexpr uint16_t kHarmless[] = {
            0x00A0, 0x00AA, 0x00BA, 0x00BC, 0x00BF, 0x00DF, 0x0118, 0x0119, 0x015A, 0x015F, 0x0160, 0x0164, 0x0165, 0x0168, 0x0172, 0x0174, 0x018A, 0x018B, 0x01C0, 0x01C1, 0x01C2,
            0x01C3, 0x01F3, 0x01F5, 0x0226, 0x0227, 0x0247, 0x0248, 0x0249, 0x0256, 0x02A3, 0x02CE, 0x02E3, 0x02EB, 0x038B, 0x03C0,
            0x03CB, 0x03E5, 0x0373, 0x041A, 0x0441, 0x0470, 0x047A, 0x04C4, 0x04DD, 0x04E4,
            0x06D5, 0x06D6, 0x077E, 0x097A,
            // SET_PLAYER_CONTROL (0x01B4) and CHANGE_CAR_COLOUR (0x0229) are in the achievements rules table (sa_achievements_rules.h)
        };
    }
    bool changesGame(uint16_t opcode)
    {
        const uint16_t id = opcode & 0x7FFF;
        if (gtasa::ach::rules::luaOpcodeExempt(id)) // the rules table: one place for what counts
            return false;
        for (const uint16_t h : kHarmless)
            if (h == id)
                return false;
        return true;
    }

    const char *refusal(uint16_t opcode)
    {
        const uint16_t id = opcode & 0x7FFF;
        if (id > kMaxOpcode)
            return "no such command on this build (highest is 0A49)";
        for (const Refusal &r : kRefused)
            if (r.id == id)
                return r.why;
        return nullptr;
    }

    bool call(uint16_t opcode, std::vector<Arg> args, Done done, bool allowRefused)
    {
        if (!gtasa::trainer::guestAvailable())
            return false;
        auto fail = [&](std::string e) {
            Result r;
            r.error = std::move(e);
            done(r);
            return true;
        };
        if (const char *why = allowRefused ? nullptr : refusal(opcode))
            return fail(fmt<256>("refused: %04X %s", opcode & 0x7FFF, why));
        // implicit outputs: a table command given only its inputs
        const Command *cmd = find(opcode);
        if (const std::string e = validate(cmd, args); !e.empty())
            return fail(e);

        struct State { std::vector<Arg> args; uint32_t len = 0; uint32_t script = 0, code = 0; };
        auto st = std::make_shared<State>();
        st->args = std::move(args);
        return gtasa::trainer::postGuest([=](uint32_t scratch, uint32_t v0, int stage) {
            gtasa::trainer::GuestStep gs;
            if (stage == 0)
            {
                const uint32_t script = scratch + kScratchScript, code = scratch + kScratchCode;
                std::memset(ram() + script, 0, kScriptSize);
                std::memset(ram() + code, 0, kCodeMax); // operands past the end read as END (type 0)
                std::string bad = badHandle(cmd, st->args);
                if (bad.empty())
                    bad = missingModel(opcode, st->args);
                if (!bad.empty())
                {
                    Result r;
                    r.error = bad;
                    done(r);
                    return gs;
                }
                std::string err;
                st->len = encode(code, opcode, st->args, err);
                if (!st->len)
                {
                    Result r;
                    r.error = err;
                    done(r);
                    return gs; // done
                }
                std::memcpy(ram() + script + kOffName, "NATIVE\0", 8);
                w32(script + kOffBaseIp, code);
                w32(script + kOffIp, code);
                w8(script + kOffActive, 1);
                w8(script + kOffCond, 2); // "not set": UpdateCompareFlag writes 0 / 1 (LogicalOp 0 = the plain result)
                st->script = script;
                st->code = code;
                gs.done = false;
                gs.addr = addr::kFnProcessOneCommand;
                gs.a[0] = script;
                return gs;
            }
            Result r;
            const int ret = static_cast<int8_t>(v0 & 0xFF);
            const uint32_t ip = r32(st->script + kOffIp), end = st->code + st->len;
            if (ret == -1)
                r.error = "command not handled by the game";
            else if (ret != 0)
                r.error = fmt<256>("command yielded (returned %d); not supported", ret);
            else
            {
                r.ok = true;
                const uint8_t c = r8(st->script + kOffCond);
                r.cond = c == 2 ? -1 : c;
                for (const Arg &a : st->args)
                    if (a.kind == Arg::Out)
                        r.out.push_back({r32(st->script + kOffLocals + 4u * static_cast<uint32_t>(r.out.size()))});
                if (ip != end)
                    r.warning = fmt<256>("the handler consumed %d operand byte(s) %s than were written (operand count mismatch)",
                                    std::abs(static_cast<int>(ip) - static_cast<int>(end)), ip > end ? "more" : "fewer");
            }
            done(r);
            return gs;
        });
    }

    namespace
    {
        // control syntax: token -> Arg. `$` output, 'TEXT' label, 1.5f / 1.5 float, 12 / 0x1F int
        bool parseArg(const std::string &t, Arg &a)
        {
            if (t == "$")
                return a = Arg::out(), true;
            if (t.size() >= 2 && (t[0] == '\'' || t[0] == '"') && t.back() == t[0])
                return a = Arg::text(t.substr(1, t.size() - 2)), true;
            if (t.empty())
                return false;
            char *end = nullptr;
            if (t.find('.') != std::string::npos || t.back() == 'f')
            {
                const float f = std::strtof(t.c_str(), &end);
                if (end && (*end == 0 || (*end == 'f' && end[1] == 0)))
                    return a = Arg::real(f), true;
                return false;
            }
            const long v = std::strtol(t.c_str(), &end, 0);
            if (end && *end == 0)
                return a = Arg::integer(static_cast<int32_t>(v)), true;
            if (t.size() <= kTextMax && (std::isalpha(static_cast<unsigned char>(t[0])) || t[0] == '_')) // a bare label (the shell eats quotes)
                return a = Arg::text(t), true;
            return false;
        }
    } // namespace

    void install()
    {
        if (sa_env::off("SA_SCRIPT"))
            return;
        if (sa_env::isSet("SA_SCRIPT_TIMEOUT_MS"))
            g_timeoutMs = static_cast<uint32_t>(sa_env::intOr("SA_SCRIPT_TIMEOUT_MS", 0));
        g_installed = true;
        ps2control::addCommand("native", [](const std::string &args, ps2control::Reply reply) {
            // tokenise (quotes keep spaces)
            std::vector<std::string> tok;
            for (size_t i = 0; i < args.size();)
            {
                while (i < args.size() && args[i] == ' ')
                    ++i;
                if (i >= args.size())
                    break;
                size_t j = i;
                if (args[i] == '\'' || args[i] == '"')
                {
                    const char q = args[i];
                    j = args.find(q, i + 1);
                    j = j == std::string::npos ? args.size() : j + 1;
                }
                else
                    while (j < args.size() && args[j] != ' ')
                        ++j;
                tok.push_back(args.substr(i, j - i));
                i = j;
            }
            if (tok.empty())
                return reply("error usage: native [!]OPCODE_HEX ARG...  (int, float 1.5f, 'LABEL', $ = output) | native list");
            if (tok[0] == "list")
            {
                std::string out = "ok";
                for (const Command &c : g_table)
                    out += fmt<256>(" %04X:%s(%s)", c.id, c.name, c.sig);
                return reply(out);
            }
            bool neg = tok[0][0] == '!';
            char *end = nullptr;
            const unsigned long op = std::strtoul(tok[0].c_str() + (neg ? 1 : 0), &end, 16);
            if (!end || *end || op > 0x7FFF)
                return reply("error bad opcode (hex)");
            std::vector<Arg> a;
            for (size_t i = 1; i < tok.size(); ++i)
            {
                Arg x;
                if (!parseArg(tok[i], x))
                    return reply("error bad operand: " + tok[i]);
                a.push_back(x);
            }
            const uint16_t opcode = static_cast<uint16_t>(op | (neg ? 0x8000u : 0u));
            const Command *cmd = find(opcode);
            std::string sigOut;
            if (cmd)
                for (char ch : std::string(cmd->sig))
                    if (ch == 'o' || ch == 'F')
                        sigOut += ch;
            // answer once: from the game thread, or from the watchdog when that thread never gets to it
            auto answered = std::make_shared<std::atomic<bool>>(false);
            auto once = [answered, reply](const std::string &m) {
                if (!answered->exchange(true))
                    reply(m);
            };
            const bool queued = call(opcode, std::move(a), [once, sigOut](const Result &r) {
                if (!r.ok)
                    return once("error " + r.error);
                std::string m = "ok";
                if (r.cond >= 0)
                    m += fmt<256>(" cond=%d", r.cond);
                for (size_t k = 0; k < r.out.size(); ++k)
                    m += (k < sigOut.size() && sigOut[k] == 'F') ? fmt<256>(" %g", r.out[k].asFloat())
                                                                 : k < sigOut.size() ? fmt<256>(" %d(0x%X)", r.out[k].asInt(), r.out[k].raw)
                                                                                     : fmt<256>(" %d(0x%X, float %g)", r.out[k].asInt(), r.out[k].raw, r.out[k].asFloat());
                if (!r.warning.empty())
                    m += " warning: " + r.warning;
                once(m);
            });
            if (!queued)
                return once("error script layer unavailable (trainer off) or queue full");
            std::thread([once] {
                std::this_thread::sleep_for(std::chrono::milliseconds(g_timeoutMs));
                once("error timeout: the game thread did not run the command (paused, or the handler does not return)");
            }).detach();
        });
    }
}
