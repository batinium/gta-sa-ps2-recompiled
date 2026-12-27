// [sa] See sa_lua.h and docs/MODS.md "Scripts".
#include "game/sa_lua.h"
#include "game/sa_lua_builtin.h"
#include "game/sa_lua_modes.h" // [sa] 0.8: the multiplayer modes of modes/
#include "core/mods/mod_install.h" // scriptsRevoked
#include "util/str.h" // sa_util string helpers (trimChars, splitVerb)
#include "util/strfmt.h" // sa_str::fmt
#include "game/sa_modkeymap.h" // [sa] the player's changes to a mod's keys
#include "game/sa_modkeys.h"
#include "game/sa_modscript.h" // once, keysForGame (shared with the other script host)
#include "game/sa_addr.h" // game addresses (SLUS_209.46)
#include "util/env.h"
#include "util/clock.h" // sa_clock::nowMs // environment switches: the one parser (docs/HELPERS.md)
#include "game/sa_diag.h" // [sa] plugin health (docs/REPORTING.md)
#include "game/sa_guest.h" // [sa] rd8 / rd16s of the guest RAM (weather.get, vehicle.colours)
#include "game/sa_cleo_memshim.h" // [sa] pointerOf: a vehicle handle to its guest address
#include "game/sa_net.h" // [sa] 0.6: the `multiplayer` calls
#include "game/sa_net_crowd.h" // kOwnEvents
#include "game/sa_net_fight.h" // [sa] 0.7: multiplayer.fight
#include "game/sa_net_watch.h" // [sa] 0.7: multiplayer.ghost, multiplayer.watch
#include "util/bytes.h"
#include "util/crc32.h"
#include "util/seldom.h"
#include "core/input/prompt_device.h" // 0.7: pad.label
#include "game/sa_lua_hud.h" // [sa] 0.3: what scripts draw (hud.text / hud.rect / ui.menu / free text)

#include "game/sa_padchord.h" // 0.7: pad.chord
#include "platform/touch/touch.h"
#include "ui/gametext.h" // 0.7: game.language
#include "game/sa_mapmenu.h" // [sa] 0.7: map.marker
#include "game/sa_radar.h"   // 0.7: the scripts' blips and a save
#include "game/sa_roads.h"   // 0.7: map.road, map.route
#include "game/sa_modplaces.h"
#include "game/sa_modsettings_host.h" // [sa] 0.4: the `settings` API (per-mod settings page)
#include "game/sa_mods.h"
#include "game/sa_modmgr.h"
#include "game/sa_achievements.h" // [sa] a script that changes the game locks the achievements session
#include "game/sa_script.h"
#include "game/sa_trainer.h"
#include "platform/memory.h"
#include "platform/platform.h"
#include "runtime/ps2_disc_image.h"
#include "runtime/ps2_control.h"

extern "C"
{
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
}
#include "util/u8path.h" // u8 / pathOf: a path as UTF-8 text and back

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace gtasa::lua
{
    namespace
    {
        using Clock = std::chrono::steady_clock;

        // limits (SA_LUA_WATCHDOG_MS, SA_LUA_MEM_MB)
        uint32_t g_watchdogMs = 250;      // one resume of a script thread, without yielding
        size_t g_memLimit = 64u << 20;    // per mod; init: a quarter of the computer's memory, a sixteenth of a phone's
        constexpr int kStepsPerFrame = 512; // resumes per mod per frame (natives that finish in the same frame resume at once)
        constexpr int kReloadCheckFrames = 30;

        using sa_str::fmt; // printf into a std::string (util/strfmt.h); fmt<512>: this file's old buffer, longer text is cut as before
        using sa_util::lower, sa_util::upper; // util/str.h
        uint64_t nowMs()
        {
            static const Clock::time_point t0 = Clock::now();
            return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count());
        }
        // For scripts, while they are given a player's message: when it came. A race's "go" may have been said while this game stood in its pause menu
        uint64_t g_heardAgo = 0;
        uint64_t scriptMs()
        {
            const uint64_t now = nowMs();
            return now - std::min(now, g_heardAgo);
        }

        // ---- per mod state ----
        struct Co
        {
            int id = 0;
            int ref = LUA_NOREF; // registry ref keeping the thread alive
            lua_State *th = nullptr;
            enum State { Ready, Sleeping, InNative, Done } st = Ready;
            uint64_t wakeMs = 0;
            uint32_t wakeFrame = 0;
            int startArgs = -1;  // >= 0: not started yet, the function + this many arguments are on th's stack
            uint64_t heard = 0;  // started by a player's late message: when that came. The clock of its first step (scriptMs)
            std::string label;
            int8_t from = -1; // the player whose message started it (0..7), or the thread that did; -1: nobody's
            // the native call it waits for
            bool pending = false; // queued (or to be queued again when the job queue was full)
            uint16_t op = 0;
            std::vector<script::Arg> args;
            std::string outSig; // 'o' int / 'F' float per output
            bool hasResult = false;
            script::Result res;
            std::function<void(bool ok, const std::string &text)> onFinish;
        };

        struct Mod
        {
            std::string name;
            fs::path dir;
            lua_State *L = nullptr;
            size_t mem = 0;
            std::map<int, std::unique_ptr<Co>> cos;
            int nextCo = 1;
            Co *current = nullptr;
            bool running = false, killed = false, stopped = false, anyNative = false;
            bool controlLocked = false; // [sa] 0.3: ui.menu froze the player; given back when the mod unloads
            Clock::time_point runStart;
            std::string why; // stopped: why
            std::string sig; // .lua files (paths, sizes, times) at load: hot reload when it changes
            int steps = 0;   // resumes this frame
            uint64_t natives = 0, errors = 0;
            std::vector<std::pair<char, int32_t>> tracked; // entities it created (released at unload; 0.7: 'b' blips, 'p' checkpoints are taken away, 'h' the player's own car comes back)
            modkeymap::Cache keymap; // [sa] the player's key changes for this mod (sa_modkeymap.h)
            bool fights = false; // the races with the fights in them (scripts/fight.lua)
            bool builtin = false, close = false; // the game's own races or modes, not a mod of the player / it is done: unload it
            std::unique_ptr<const Mode> mode; // 0.8: a multiplayer mode (sa_lua_modes.h): one of the game's, or a mod with players= in its mod.ini
            // a mode that was loaded because somebody asks for it: what it has to hear waits until its main code has run
            bool fresh = false, askedFor = false; // askedFor: its menu
            uint32_t born = 0;
            std::vector<net::News> early;
            int8_t hears = -1;                                    // whose message is being handed over (dispatchNews)
            std::unordered_map<std::string, sa_util::Seldom> said; // errors that were written: by player, or by their text
        };

        std::vector<std::shared_ptr<Mod>> g_mods; // game thread only
        std::atomic<int> g_runningCount{0};       // [sa] mods whose script runs (updated each game frame)
        std::mutex g_stateMutex;
        std::vector<ModState> g_states; // [sa] modStates(), guarded by g_stateMutex
        std::atomic<uint64_t> g_stateRev{0};
        uint32_t g_frame = 0;
        bool g_started = false;
        std::atomic<bool> g_racesHere{false}, g_raceMenu{false}, g_fightsHere{false}, g_fightMenu{false}; // the races run / their menu was asked for (the Multiplayer page)
        fs::path g_racesDir; // the built-in races keep their tracks, best times and settings here
        constexpr const char *kRaces = "multiplayer-race";
        // 0.8: the modes. A built-in one is loaded when somebody asks for it: here on the Multiplayer page, or another player with an invitation
        std::atomic<int64_t> g_modeAsked{INT64_MIN}; // the id of the one whose menu was asked for
        std::mutex g_modesMutex;
        std::vector<ModeRow> g_modeRows; // modes(), guarded by g_modesMutex
        std::string g_gameOf;            // the mod whose game goes on (multiplayer.begin): one at a time
        std::string g_coloured;          // the mod that gave the players other colours (multiplayer.setColour)
        int32_t g_ownCar = 0;            // the car this player drove last, as the races noticed it: for a mode that was not loaded yet
        void releaseShared(const std::string &mod) // it ended: the others may have what it held
        {
            net::watch::letGo(mod);
            if (g_gameOf == mod)
                g_gameOf.clear();
            if (g_coloured != mod)
                return;
            g_coloured.clear();
            for (int p = 0; p < sa_net::kMaxPlayers; ++p)
                net::setNameColour(p, -1);
        }

        std::mutex g_logMutex;
        std::unordered_map<std::string, std::deque<std::string>> g_logs; // mod -> last lines
        void logLine(const std::string &mod, const std::string &text)
        {
            std::fprintf(stderr, "[sa-lua] %s: %s\n", mod.c_str(), text.c_str());
            std::lock_guard<std::mutex> lock(g_logMutex);
            auto &q = g_logs[mod];
            q.push_back(text);
            while (q.size() > 60)
                q.pop_front();
        }

        // An error of a script. Another player's messages can cause one as often as they like, and one in a frame handler comes back with every
        // picture: one line a minute for each player, and for each text that is nobody's. True: it was written, a toast may say it too
        bool errorLine(Mod &m, int from, const std::string &text)
        {
            if (m.said.size() > 200)
                m.said.clear();
            std::string more;
            if (!m.said[from >= 0 ? "player " + std::to_string(from) : text].say(sa_clock::nowMsF(), more))
                return false;
            return logLine(m.name, text + more), true;
        }

        // control commands are run on the game thread (drained by the frame tick)
        std::mutex g_ctlMutex;
        std::deque<std::function<void()>> g_ctl;
        void onGame(std::function<void()> fn)
        {
            std::lock_guard<std::mutex> lock(g_ctlMutex);
            g_ctl.push_back(std::move(fn));
        }

        Mod *modOf(lua_State *L) { return *static_cast<Mod **>(lua_getextraspace(L)); }

        // ---- memory cap ----
        void *alloc(void *ud, void *ptr, size_t osize, size_t nsize)
        {
            Mod *m = static_cast<Mod *>(ud);
            const size_t old = ptr ? osize : 0;
            if (nsize == 0)
            {
                std::free(ptr);
                m->mem -= old;
                return nullptr;
            }
            if (nsize > old && m->mem - old + nsize > g_memLimit)
                return nullptr; // Lua raises "not enough memory" in the script
            void *p = std::realloc(ptr, nsize);
            if (p)
                m->mem = m->mem - old + nsize;
            return p;
        }

        // ---- watchdog: a count hook checks how long the current resume runs ----
        void hook(lua_State *L, lua_Debug *)
        {
            Mod *m = modOf(L);
            if (!m->killed && m->running && Clock::now() - m->runStart > std::chrono::milliseconds(g_watchdogMs))
                m->killed = true;
            if (m->killed)
            {
                // from now on every instruction of this thread fails, so a pcall that catches the error cannot loop on
                lua_sethook(L, hook, LUA_MASKCOUNT, 1);
                luaL_error(L, "watchdog: ran %d ms without wait()", static_cast<int>(g_watchdogMs));
            }
        }

        // ---- keys ----
        const std::vector<int> &keyCodes()
        {
            static const std::vector<int> codes = [] {
                std::vector<int> v;
                for (int k = 1; k < platform::KEY_MOUSE_LEFT; ++k)
                    if (std::string(platform::keyId(k)) != "?")
                        v.push_back(k);
                return v;
            }();
            return codes;
        }
        int keyByName(const std::string &name)
        {
            static const std::unordered_map<std::string, int> byName = [] {
                std::unordered_map<std::string, int> m;
                for (int k : keyCodes())
                    m[lower(platform::keyId(k))] = k; // the fixed names: a mod's "a" is the same key on every keyboard
                m["shift"] = platform::KEY_LEFT_SHIFT;
                m["ctrl"] = platform::KEY_LEFT_CONTROL;
                m["alt"] = platform::KEY_LEFT_ALT;
                m["return"] = platform::KEY_ENTER;
                m["esc"] = platform::KEY_ESCAPE;
                m["left click"] = platform::KEY_MOUSE_LEFT; // 0.7: keys.down only, there is no "key" event for it
                return m;
            }();
            auto it = byName.find(lower(name));
            return it == byName.end() ? 0 : it->second;
        }
        using modscript::keysForGame; // sa_modscript.h

        // ---- files inside the mod folder ----
        bool safeRel(const std::string &rel)
        {
            if (rel.empty() || rel.size() > 200 || rel[0] == '/' || rel[0] == '\\' || rel.find(':') != std::string::npos)
                return false;
            for (char c : rel)
                if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.' || c == '/' || c == ' '))
                    return false;
            for (const auto &part : fs::path(rel))
                if (part == "..")
                    return false;
            return true;
        }
        bool readFile(const fs::path &p, std::string &out)
        {
            std::error_code ec;
            const auto size = fs::file_size(p, ec);
            if (ec)
                return false;
            std::ifstream in(p, std::ios::binary);
            if (!in)
                return false;
            out.assign(static_cast<size_t>(size), '\0');
            return static_cast<bool>(in.read(out.data(), static_cast<std::streamsize>(size)));
        }
        // scripts/<name> of a mod, or the built-in one's
        bool readScript(const Mod &m, const std::string &name, std::string &out)
        {
            if (!m.builtin)
                return readFile(m.dir / "scripts" / fs::u8path(name), out);
            if (m.mode)
            {
                for (auto &[file, text] : filesOf(m.name))
                    if (file == name)
                        return out = std::move(text), true;
                return false;
            }
            for (const BuiltinFile *f = kRaceFiles; f->name; ++f)
                if (name == f->name)
                    return out = f->text, true;
            return false;
        }
        std::string signature(const fs::path &dir)
        {
            std::string sig;
            std::error_code ec;
            std::vector<std::string> parts;
            for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
            {
                if (!it->is_regular_file(ec))
                    continue;
                const fs::path &p = it->path();
                if (lower(sa_util::u8(p.extension())) != ".lua")
                    continue;
                const std::string rel = sa_util::u8Generic(p.lexically_relative(dir));
                if (rel.rfind("save/", 0) == 0)
                    continue;
                const auto t = fs::last_write_time(p, ec).time_since_epoch().count();
                parts.push_back(rel + ":" + std::to_string(fs::file_size(p, ec)) + ":" + std::to_string(static_cast<long long>(t)));
            }
            std::sort(parts.begin(), parts.end());
            for (const std::string &s : parts)
                sig += s + ";";
            return sig;
        }

        // a copy of examples/mods/multiplayer-race, whatever its folder is called
        bool isRaces(const std::string &name, const fs::path &dir)
        {
            std::error_code ec;
            return lower(name) == kRaces || (fs::is_regular_file(dir / "scripts" / "race.lua", ec) && fs::is_regular_file(dir / "scripts" / "tracks.lua", ec));
        }

        void resume(Mod &m, Co &c);
        void issue(const std::shared_ptr<Mod> &m, Co &c);
        // dup-ok: a Lua mod's shared pointer; core/net/play's shared() is the multiplayer state
        std::shared_ptr<Mod> shared(Mod *m)
        {
            for (auto &p : g_mods)
                if (p.get() == m)
                    return p;
            return nullptr;
        }

        // ---- the Lua side: host functions ----
        Co *ownThread(lua_State *L, const char *what)
        {
            Mod *m = modOf(L);
            Co *c = m->current;
            if (!c || c->th != L || !lua_isyieldable(L))
                luaL_error(L, "%s: only inside the script's own threads (main code, event handlers, thread()), not in coroutine.* "
                              "coroutines or unload handlers", what);
            return c;
        }

        const script::Command *commandByName(const std::string &name)
        {
            const std::string want = upper(name);
            for (const script::Command &c : script::table())
                if (want == c.name)
                    return &c;
            return nullptr;
        }

        // game.native(NAME | opcode, args...) -> outputs..., [condition]   |   nil, error
        int l_native(lua_State *L)
        {
            Mod *m = modOf(L);
            Co *c = ownThread(L, "game.native");
            const script::Command *cmd = nullptr;
            uint16_t op = 0;
            if (lua_type(L, 1) == LUA_TSTRING)
            {
                cmd = commandByName(lua_tostring(L, 1));
                if (!cmd)
                    return luaL_error(L, "game.native: unknown command '%s' (see docs/MODS.md for the list)", lua_tostring(L, 1));
                op = cmd->id;
            }
            else
            {
                const lua_Integer v = luaL_checkinteger(L, 1);
                if (v < 0 || v > 0xFFFF)
                    return luaL_error(L, "game.native: bad opcode");
                op = static_cast<uint16_t>(v);
                cmd = script::find(op);
                if (!cmd && !m->anyNative)
                    return luaL_error(L, "%s", fmt<512>("game.native: command %04X is not in the table, and script access is off for this mod (revoked)",
                                                   static_cast<int>(op & 0x7FFF)).c_str());
            }
            // the input operand kinds the table expects, to turn integral floats into ints and the other way round
            std::string inSig, outSig;
            if (cmd)
                for (const char *p = cmd->sig; *p; ++p)
                    (*p == 'o' || *p == 'F' ? outSig : inSig) += *p;
            std::vector<script::Arg> args;
            const int n = lua_gettop(L);
            for (int i = 2; i <= n; ++i)
            {
                const size_t k = static_cast<size_t>(i - 2);
                const char want = k < inSig.size() ? inSig[k] : 0;
                switch (lua_type(L, i))
                {
                case LUA_TNUMBER:
                    if (lua_isinteger(L, i) && want != 'f')
                        args.push_back(script::Arg::integer(static_cast<int32_t>(lua_tointeger(L, i))));
                    else if (want == 'i' || want == 'c' || want == 'v')
                    {
                        lua_Integer iv;
                        if (!lua_numbertointeger(lua_tonumber(L, i), &iv))
                            return luaL_error(L, "game.native: operand %d must be an integer", i - 1);
                        args.push_back(script::Arg::integer(static_cast<int32_t>(iv)));
                    }
                    else
                        args.push_back(script::Arg::real(static_cast<float>(lua_tonumber(L, i))));
                    break;
                case LUA_TBOOLEAN:
                    args.push_back(script::Arg::integer(lua_toboolean(L, i) ? 1 : 0));
                    break;
                case LUA_TSTRING:
                    args.push_back(script::Arg::text(lua_tostring(L, i)));
                    break;
                case LUA_TLIGHTUSERDATA: // game.OUT: an output operand of a command outside the table
                    args.push_back(script::Arg::out());
                    if (!cmd)
                        outSig += 'o';
                    break;
                default:
                    return luaL_error(L, "game.native: operand %d: number, string, boolean or game.OUT expected", i - 1);
                }
            }
            c->op = op;
            c->args = std::move(args);
            c->outSig = outSig;
            c->hasResult = false;
            c->pending = true;
            c->st = Co::InNative;
            ++m->natives;
            issue(shared(m), *c);
            return lua_yield(L, 0); // resumed with the results (resume() pushes them)
        }

        // wait([ms]): 0 / none = the next frame
        int l_wait(lua_State *L)
        {
            Co *c = ownThread(L, "wait");
            const lua_Integer ms = luaL_optinteger(L, 1, 0);
            c->st = Co::Sleeping;
            c->wakeMs = ms > 0 ? nowMs() + static_cast<uint64_t>(ms) : 0;
            c->wakeFrame = g_frame + 1;
            return lua_yield(L, 0);
        }

        Co &newThread(Mod &m, lua_State *from, int fnIndex, int nargs, std::string label)
        {
            auto co = std::make_unique<Co>();
            co->id = m.nextCo++;
            co->th = lua_newthread(from);
            co->ref = luaL_ref(from, LUA_REGISTRYINDEX); // pops the thread
            lua_pushvalue(from, fnIndex);
            lua_xmove(from, co->th, 1);
            for (int i = 0; i < nargs; ++i)
            {
                lua_pushvalue(from, fnIndex + 1 + i);
                lua_xmove(from, co->th, 1);
            }
            co->startArgs = nargs;
            co->label = std::move(label);
            co->from = m.current ? m.current->from : m.hears;
            co->st = Co::Ready;
            co->heard = g_heardAgo ? scriptMs() : 0; // multiplayer.on's functions are threads of their own, and run later in this frame
            Co &ref = *co;
            m.cos[co->id] = std::move(co);
            return ref;
        }

        // thread(fn, ...): a new script thread (starts this frame or the next)
        int l_thread(lua_State *L)
        {
            luaL_checktype(L, 1, LUA_TFUNCTION);
            Mod *m = modOf(L);
            if (m->cos.size() > 2000)
                return luaL_error(L, "thread: too many threads (2000)");
            const Co &c = newThread(*m, L, 1, lua_gettop(L) - 1, "thread");
            lua_pushinteger(L, c.id);
            return 1;
        }

        int l_log(lua_State *L)
        {
            std::string s;
            const int n = lua_gettop(L);
            for (int i = 1; i <= n; ++i)
            {
                size_t len;
                const char *t = luaL_tolstring(L, i, &len);
                s += (i > 1 ? "\t" : "") + std::string(t, len);
                lua_pop(L, 1);
            }
            logLine(modOf(L)->name, s.substr(0, 1000));
            return 0;
        }

        int l_toast(lua_State *L)
        {
            std::string t = luaL_checkstring(L, 1);
            if (t.size() > 200)
                t.resize(200);
            trainer::showToast(t);
            return 0;
        }

        // ---- settings (0.4): game._setReg / _setGet / _setSet under the prelude's settings.register / get / set ----
        namespace mset = modsettings;
        // game._setReg(key, label, type, default, min, max, step, options, help, file, ini_key) -> true | nil, why
        int l_setReg(lua_State *L)
        {
            Mod &m = *modOf(L);
            mset::Def d;
            d.key = luaL_checkstring(L, 1);
            d.label = luaL_checkstring(L, 2);
            d.min = luaL_checknumber(L, 5);
            d.max = luaL_checknumber(L, 6);
            d.step = luaL_checknumber(L, 7);
            d.help = luaL_checkstring(L, 9);
            d.file = luaL_checkstring(L, 10);
            d.iniKey = luaL_checkstring(L, 11);
            std::string why;
            if (!mset::makeDef(d, luaL_checkstring(L, 3), luaL_checkstring(L, 4), luaL_checkstring(L, 8), mset::host::canonKey, why) || !mset::host::registerLua(m.name, m.dir, d, why))
            {
                lua_pushnil(L);
                lua_pushstring(L, why.c_str());
                return 2;
            }
            lua_pushboolean(L, 1);
            return 1;
        }
        // a stored value as Lua sees it: a toggle is a boolean, a number a number (an integer when its step is whole), the rest text
        void pushSetting(lua_State *L, const mset::Def &d, const std::string &text)
        {
            switch (d.type)
            {
            case mset::Type::Toggle: lua_pushboolean(L, text == "1"); break;
            case mset::Type::Number:
            {
                const double v = std::atof(text.c_str());
                if (std::fabs(d.step - std::round(d.step)) < 1e-9 && std::fabs(d.min - std::round(d.min)) < 1e-9)
                    lua_pushinteger(L, static_cast<lua_Integer>(std::llround(v)));
                else
                    lua_pushnumber(L, v);
                break;
            }
            default: lua_pushstring(L, text.c_str()); break;
            }
        }
        int l_setGet(lua_State *L)
        {
            mset::Def d;
            if (!mset::host::def(modOf(L)->name, luaL_checkstring(L, 1), d))
            {
                lua_pushnil(L);
                return 1;
            }
            pushSetting(L, d, mset::host::valueOf(modOf(L)->name, d.key));
            return 1;
        }
        // game._setSet(key, text) -> true | nil, why
        int l_setSet(lua_State *L)
        {
            std::string why;
            if (!mset::host::setValue(modOf(L)->name, luaL_checkstring(L, 1), luaL_checkstring(L, 2), why))
            {
                lua_pushnil(L);
                lua_pushstring(L, why.c_str());
                return 2;
            }
            lua_pushboolean(L, 1);
            return 1;
        }

        int l_keydown(lua_State *L)
        {
            const int k = keyByName(luaL_checkstring(L, 1));
            if (!k)
                return luaL_error(L, "keys.down: unknown key '%s'", lua_tostring(L, 1));
            if (modkeymap::anyChange()) // [sa] the player's key for this ask (one atomic read when nothing is changed)
            {
                bool down = false;
                if (modkeymap::askKey(modOf(L)->keymap, modOf(L)->name, std::string(), true, k, down))
                {
                    modkeys::noteLuaKey(modOf(L)->name, k);
                    lua_pushboolean(L, down);
                    return 1;
                }
            }
            if (!modOf(L)->builtin) // the game's own: no "this mod uses R"
                modkeys::noteLuaKey(modOf(L)->name, k);
            lua_pushboolean(L, keysForGame(k) && ps2control::keyDown(k));
            return 1;
        }

        // game._noteKey(name): keys.on("F7", ...) names a key (the Mod keys page and the first-use notice; nothing else)
        int l_noteKey(lua_State *L)
        {
            if (const int k = keyByName(luaL_checkstring(L, 1)))
                modkeys::noteLuaKey(modOf(L)->name, k);
            return 0;
        }

        // game._padDown(name): a pad button of the first pad, "up" "down" "left" "right" "cross" "circle" "square" "triangle" "l1" "r1" "l2" "r2"
        // "l3" "r3" "start" "select". The triggers are axes (touch controls: 0 or 1); held is where the game's own pad report puts it (sa_controls.cpp)
        int l_padDown(lua_State *L)
        {
            static const std::unordered_map<std::string, platform::GamepadButton> byName = {
                {"up", platform::GAMEPAD_DPAD_UP},       {"down", platform::GAMEPAD_DPAD_DOWN},       {"left", platform::GAMEPAD_DPAD_LEFT},
                {"right", platform::GAMEPAD_DPAD_RIGHT}, {"cross", platform::GAMEPAD_SOUTH},          {"circle", platform::GAMEPAD_EAST},
                {"square", platform::GAMEPAD_WEST},      {"triangle", platform::GAMEPAD_NORTH},       {"l1", platform::GAMEPAD_LEFT_SHOULDER},
                {"r1", platform::GAMEPAD_RIGHT_SHOULDER}, {"start", platform::GAMEPAD_START},         {"select", platform::GAMEPAD_BACK},
                {"l3", platform::GAMEPAD_LEFT_STICK},    {"r3", platform::GAMEPAD_RIGHT_STICK}};
            const std::string name = lower(luaL_checkstring(L, 1));
            if (name == "l2" || name == "r2")
                return lua_pushboolean(L, keysForGame(0) && platform::gamepadAxis(name == "l2" ? platform::AXIS_LEFT_TRIGGER : platform::AXIS_RIGHT_TRIGGER) > 0.3f), 1;
            const auto it = byName.find(name);
            if (it == byName.end())
                return luaL_error(L, "pad.down: unknown button '%s'", lua_tostring(L, 1));
            lua_pushboolean(L, keysForGame(0) && platform::gamepadButton(it->second));
            return 1;
        }

        // game.language(): the code of the language the in-game menus use now ("en", "de", "pt-BR"). game._tr(text): a text of the prelude's own in it
        int l_language(lua_State *L) { return lua_pushstring(L, ui::gametext::codeNow().c_str()), 1; }
        int l_tr(lua_State *L) { return lua_pushstring(L, ui::gametext::trs(luaL_checkstring(L, 1)).c_str()), 1; }

        // pad.device(): "touch" while the on-screen controls are there, else what was used last: "pad" or "keyboard"
        int l_padDevice(lua_State *L)
        {
            const core::prompts::Device d = core::prompts::active();
            return lua_pushstring(L, touch::active() || d == core::prompts::Device::Touch ? "touch" : d == core::prompts::Device::Keyboard ? "keyboard" : "pad"), 1;
        }
        // pad.chord("up"): that D-pad button while the first button of the menu chord (Select) is held; the game does not get either
        int l_padChord(lua_State *L)
        {
            static const std::unordered_map<std::string, uint16_t> byName = {{"up", 0x10}, {"right", 0x20}, {"down", 0x40}, {"left", 0x80}}; // the report's bits
            const auto it = byName.find(lower(luaL_checkstring(L, 1)));
            if (it == byName.end())
                return luaL_error(L, "pad.chord: up, down, left or right, not '%s'", lua_tostring(L, 1));
            return lua_pushboolean(L, (padchord::heldWithDpad() & it->second) != 0 && keysForGame(0)), 1;
        }
        // pad.label("l1"): what that button is called on the controller in use ("L1", "LB", "D-pad up"); "chord": the one to hold for pad.chord
        int l_padLabel(lua_State *L)
        {
            using B = core::prompts::Button;
            static const std::unordered_map<std::string, B> byName = {{"up", B::Up}, {"down", B::Down}, {"left", B::Left}, {"right", B::Right}, {"cross", B::Cross}, {"circle", B::Circle},
                                                                      {"square", B::Square}, {"triangle", B::Triangle}, {"l1", B::L1}, {"r1", B::R1}, {"l2", B::L2}, {"r2", B::R2}, {"l3", B::L3}, {"r3", B::R3}, {"start", B::Start}, {"select", B::Select}};
            const std::string name = lower(luaL_checkstring(L, 1));
            if (name == "chord")
                return lua_pushstring(L, padchord::holdLabel().c_str()), 1;
            const auto it = byName.find(name);
            if (it == byName.end())
                return luaL_error(L, "pad.label: unknown button '%s'", lua_tostring(L, 1));
            const core::prompts::Device d = core::prompts::active();
            return lua_pushstring(L, core::prompts::name(it->second, d == core::prompts::Device::Keyboard ? core::prompts::Device::PlayStation : d).c_str()), 1;
        }
        // game._mission(): a mission or a side job runs. While connected the game's switch for it is also ours (no new missions): not meant
        int l_mission(lua_State *L) { return lua_pushboolean(L, sa_guest::onMission() && !net::missionsHeld()), 1; }

        // game._finger(): what a finger needs, and where the touch controls' top row ends, in the HUD's units (0, 0 without a touch screen)
        int l_finger(lua_State *L) { return lua_pushnumber(L, luahud::fingerSize()), lua_pushnumber(L, luahud::topRowEnd()), 2; }
        // game._covered(x, y, w, h, anchor): does a touch control lie there
        int l_covered(lua_State *L)
        {
            auto num = [&](int i) { return static_cast<float>(luaL_checknumber(L, i)); };
            return lua_pushboolean(L, luahud::underControls(num(1), num(2), num(3), num(4), static_cast<int>(luaL_optinteger(L, 5, 0)))), 1;
        }

        // hud.textSize(text, size, wrap): width, height of that hud.text in the HUD's units; nil, why before the first picture
        int l_textSize(lua_State *L)
        {
            size_t len;
            const char *t = luaL_checklstring(L, 1, &len);
            auto num = [&](int i, float lo, float hi) { return std::clamp(static_cast<float>(luaL_checknumber(L, i)), lo, hi); };
            const float size = num(2, 4.0f, 400.0f), wrap = num(3, 0.0f, 4000.0f); // the limits of l_hud
            float w = 0, h = 0;
            if (!luahud::textSize(std::string(t, std::min(len, luahud::kMaxText)), size, wrap, w, h))
                return lua_pushnil(L), lua_pushstring(L, "nothing was drawn yet"), 2;
            return lua_pushnumber(L, w), lua_pushnumber(L, h), 2;
        }

        // game._hud(kind, x, y, w, h, size, round, rgba, flags, text): one thing on the HUD this frame (kind 0 text, 1 rect, 2 a button's place: text = its name;
        // flags: align | anchor << 2 | shadow << 4 | whole << 5: the whole picture, wherever it is). Units: the 640 x 448 space (sa_lua_hud_model.h).
        int l_hud(lua_State *L)
        {
            using namespace luahud;
            Item it;
            const lua_Integer kind = luaL_checkinteger(L, 1);
            it.kind = kind == 1 ? Item::Rect : kind == 2 ? Item::Tap : kind == 4 ? Item::Panel : kind == 5 ? Item::Selected : kind == 6 ? Item::Title : Item::Text;
            auto num = [&](int i, float lo, float hi) { return std::clamp(static_cast<float>(luaL_checknumber(L, i)), lo, hi); };
            it.x = num(2, -4000.0f, 4000.0f), it.y = num(3, -4000.0f, 4000.0f), it.w = num(4, 0.0f, 4000.0f), it.h = num(5, 0.0f, 4000.0f);
            it.size = num(6, 0.0f, 400.0f), it.round = num(7, 0.0f, 400.0f);
            const lua_Integer rgba = luaL_checkinteger(L, 8), flags = luaL_checkinteger(L, 9);
            it.r = static_cast<uint8_t>(rgba >> 24), it.g = static_cast<uint8_t>(rgba >> 16), it.b = static_cast<uint8_t>(rgba >> 8), it.a = static_cast<uint8_t>(rgba);
            it.align = static_cast<uint8_t>(std::min<lua_Integer>(2, flags & 3)), it.anchor = static_cast<uint8_t>(std::min<lua_Integer>(2, (flags >> 2) & 3));
            it.shadow = (flags >> 4) & 1, it.whole = (flags >> 5) & 1;
            if (it.kind == Item::Text || it.kind == Item::Tap || it.kind == Item::Title)
            {
                size_t len;
                const char *t = luaL_checklstring(L, 10, &len);
                it.text.assign(t, std::min(len, kMaxText));
                it.size = std::max(it.size, 4.0f);
            }
            lua_pushboolean(L, scriptHudModel().submit(modOf(L)->name, g_frame, std::move(it)));
            return 1;
        }
        // game._say(kind, text, ms): free text in the game's message places (kind 0 print, 1 big, 2 help)
        int l_say(lua_State *L)
        {
            using namespace luahud;
            const lua_Integer kind = luaL_checkinteger(L, 1);
            size_t len;
            const char *t = luaL_checklstring(L, 2, &len);
            const lua_Integer ms = std::clamp<lua_Integer>(luaL_optinteger(L, 3, 3000), 0, 600000);
            if (kind < 0 || kind > 2)
                return luaL_error(L, "hud.say: bad kind");
            if (!len || !ms)
                scriptHudModel().clearMessages(modOf(L)->name);
            else
                scriptHudModel().say(modOf(L)->name, static_cast<Message::Kind>(kind), std::string(t, len), static_cast<uint64_t>(sa_clock::nowMs()), static_cast<uint64_t>(ms));
            return 0;
        }

        // weather.get(): the weather type in effect (the forced one while a script or the trainer holds it, else the cycle's new one)
        int l_weather(lua_State *L)
        {
            const int forced = sa_guest::rd16s(addr::kForcedWeather), now = sa_guest::rd16s(addr::kNewWeather);
            lua_pushinteger(L, forced >= 0 ? forced : now);
            return 1;
        }
        // vehicle.colours(h): primary, secondary colour index (or nil: not a live vehicle)
        int l_vehColours(lua_State *L)
        {
            const uint32_t h = static_cast<uint32_t>(luaL_checkinteger(L, 1));
            const uint32_t p = cleo::memshim::pointerOf({trainer::guestRam(), PS2_RAM_SIZE}, 'v', h);
            if (!p)
                return lua_pushnil(L), lua_pushstring(L, "not a live vehicle"), 2;
            lua_pushinteger(L, sa_guest::rd8(p + addr::kVehColours));
            lua_pushinteger(L, sa_guest::rd8(p + addr::kVehColours + 1));
            return 2;
        }

        // game._lock(on): the script froze the player's control (ui.menu); the host gives it back when the mod is unloaded or stops
        int l_lock(lua_State *L)
        {
            modOf(L)->controlLocked = lua_toboolean(L, 1) != 0;
            return 0;
        }

        // game._track(kind, handle [, false: it is gone])
        int l_track(lua_State *L)
        {
            Mod *m = modOf(L);
            const char *kind = luaL_checkstring(L, 1);
            if (lua_isboolean(L, 3) && !lua_toboolean(L, 3))
            {
                const auto it = std::find(m->tracked.begin(), m->tracked.end(), std::make_pair(kind[0], static_cast<int32_t>(luaL_checkinteger(L, 2))));
                if (it != m->tracked.end())
                    m->tracked.erase(it);
                return 0;
            }
            if (m->tracked.size() < 4096)
                m->tracked.emplace_back(kind[0], static_cast<int32_t>(luaL_checkinteger(L, 2)));
            return 0;
        }

        // ---- 0.7: the map ----
        // map.marker(): x, y of the marker the player put on the pause menu's map, or nil
        int l_marker(lua_State *L)
        {
            float x = 0, y = 0;
            if (!mapmenu::waypoint(trainer::guestRam(), x, y))
                return lua_pushnil(L), 1;
            return lua_pushnumber(L, x), lua_pushnumber(L, y), 2;
        }
        // without the mods folder (SA_MODS=0): where the files of the disc's MODELS/GTA3.IMG are: name -> the place on the disc, bytes
        std::unordered_map<std::string, std::pair<uint64_t, size_t>> plainArchive()
        {
            std::unordered_map<std::string, std::pair<uint64_t, size_t>> files;
            constexpr uint64_t kSector = 2048;
            const IPS2DiscImage *disc = mods::current() ? nullptr : ps2_disc::image();
            uint32_t lsn = 0, size = 0;
            bool folder = false;
            uint8_t head[8] = {};
            if (!disc || !disc->findFile("MODELS/GTA3.IMG", lsn, size, folder) || folder || !disc->readBytes(lsn * kSector, sizeof head, head) || std::memcmp(head, "VER2", 4) != 0)
                return files;
            std::vector<uint8_t> list(32 * size_t(std::min(sa_util::le32(head + 4), 100000u)));
            if (!disc->readBytes(lsn * kSector + sizeof head, list.size(), list.data()))
                return files;
            for (size_t at = 0; at < list.size(); at += 32) // sector, sectors, 24 letters of the name
            {
                const char *name = reinterpret_cast<const char *>(&list[at + 8]);
                files[lower(std::string(name, strnlen(name, 24)))] = {(lsn + uint64_t(sa_util::le32(&list[at]))) * kSector, sa_util::le16(&list[at + 4]) * size_t(kSector)};
            }
            return files;
        }
        const roads::Network &roadNetwork()
        {
            static const roads::Network net = [] {
                roads::Network r;
                const uint64_t t0 = nowMs();
                r.load([plain = plainArchive()](int area, std::vector<uint8_t> &out) {
                    const std::string name = "nodes" + std::to_string(area) + ".dat";
                    if (auto *disc = mods::current())
                        return disc->discImgEntry(name, out);
                    const auto it = plain.find(name);
                    if (it == plain.end())
                        return false;
                    out.resize(it->second.second);
                    return ps2_disc::image()->readBytes(it->second.first, out.size(), out.data());
                });
                std::fprintf(stderr, "[sa-lua] the disc's road network: %s, %llu ms\n", r.empty() ? "not found" : "read", static_cast<unsigned long long>(nowMs() - t0));
                return r;
            }();
            return net;
        }
        // a coordinate of a script: finite and not far off the map
        float mapNumber(lua_State *L, int i)
        {
            const double v = luaL_checknumber(L, i);
            luaL_argcheck(L, std::isfinite(v) && std::fabs(v) < 10000.0, i, "not a place on the map");
            return static_cast<float>(v);
        }
        // map.road(x, y [, z]): the nearest point on a street: x, y, z, heading; or nil
        int l_road(lua_State *L)
        {
            const float x = mapNumber(L, 1), y = mapNumber(L, 2), z = lua_isnoneornil(L, 3) ? 0.0f : mapNumber(L, 3);
            roads::Point p;
            float heading = 0;
            if (!roadNetwork().nearest(x, y, lua_isnoneornil(L, 3) ? nullptr : &z, p, heading))
                return lua_pushnil(L), 1;
            return lua_pushnumber(L, p.x), lua_pushnumber(L, p.y), lua_pushnumber(L, p.z), lua_pushnumber(L, heading), 4;
        }
        // map.route(x1, y1, z1 | nil, x2, y2 [, z2]): a list of { x =, y =, z = } along the streets; or nil and why
        int l_route(lua_State *L)
        {
            const bool az = !lua_isnil(L, 3), bz = !lua_isnoneornil(L, 6);
            const float x1 = mapNumber(L, 1), y1 = mapNumber(L, 2), z1 = az ? mapNumber(L, 3) : 0.0f;
            const float x2 = mapNumber(L, 4), y2 = mapNumber(L, 5), z2 = bz ? mapNumber(L, 6) : 0.0f;
            std::vector<roads::Point> way;
            if (const std::string why = roadNetwork().route(x1, y1, az ? &z1 : nullptr, x2, y2, bz ? &z2 : nullptr, way); !why.empty())
                return lua_pushnil(L), lua_pushstring(L, why.c_str()), 2;
            lua_createtable(L, static_cast<int>(way.size()), 0);
            for (size_t i = 0; i < way.size(); ++i)
            {
                lua_createtable(L, 0, 3);
                lua_pushnumber(L, way[i].x), lua_setfield(L, -2, "x");
                lua_pushnumber(L, way[i].y), lua_setfield(L, -2, "y");
                lua_pushnumber(L, way[i].z), lua_setfield(L, -2, "z");
                lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
            }
            return 1;
        }

        // game._map(x, y, w, h, round, rgba, flags, points): a drawn map of the way through `points` on the HUD this frame (hud.map)
        int l_map(lua_State *L)
        {
            using namespace luahud;
            constexpr lua_Integer kMostPoints = 4000;
            luaL_checktype(L, 8, LUA_TTABLE);
            const lua_Integer n = std::min<lua_Integer>(kMostPoints, luaL_len(L, 8));
            std::vector<float> way;
            for (lua_Integer i = 1; i <= n; ++i)
            {
                lua_geti(L, 8, i);
                luaL_argcheck(L, lua_istable(L, -1), 8, "a list of { x =, y = }");
                lua_getfield(L, -1, "x"), lua_getfield(L, -2, "y");
                way.push_back(mapNumber(L, -2)), way.push_back(mapNumber(L, -1));
                lua_pop(L, 3);
            }
            if (way.size() < 4)
                return lua_pushboolean(L, 0), 1;
            static std::shared_ptr<const MapPicture> last; // the same one is asked for in every frame
            if (!last || last->way != way)
            {
                auto p = std::make_shared<MapPicture>();
                p->x0 = p->x1 = way[0], p->y0 = p->y1 = way[1];
                for (size_t i = 0; i < way.size(); i += 2)
                    p->x0 = std::min(p->x0, way[i]), p->x1 = std::max(p->x1, way[i]), p->y0 = std::min(p->y0, way[i + 1]), p->y1 = std::max(p->y1, way[i + 1]);
                const float around = std::max({200.0f, p->x1 - p->x0, p->y1 - p->y0}); // the picture may be wider than the way
                p->streets = roadNetwork().streets(p->x0 - around, p->y0 - around, p->x1 + around, p->y1 + around);
                p->way = std::move(way), last = std::move(p);
            }
            Item it;
            it.kind = Item::Map, it.map = last;
            auto num = [&](int i, float lo, float hi) { return std::clamp(static_cast<float>(luaL_checknumber(L, i)), lo, hi); };
            it.x = num(1, -4000.0f, 4000.0f), it.y = num(2, -4000.0f, 4000.0f), it.w = num(3, 0.0f, 4000.0f), it.h = num(4, 0.0f, 4000.0f), it.round = num(5, 0.0f, 400.0f);
            const lua_Integer rgba = luaL_checkinteger(L, 6);
            it.r = static_cast<uint8_t>(rgba >> 24), it.g = static_cast<uint8_t>(rgba >> 16), it.b = static_cast<uint8_t>(rgba >> 8), it.a = static_cast<uint8_t>(rgba);
            it.anchor = static_cast<uint8_t>(std::min<lua_Integer>(2, (luaL_checkinteger(L, 7) >> 2) & 3));
            return lua_pushboolean(L, scriptHudModel().submit(modOf(L)->name, g_frame, std::move(it))), 1;
        }

        int l_frame(lua_State *L) { return lua_pushinteger(L, g_frame), 1; }
        int l_ms(lua_State *L) { return lua_pushinteger(L, static_cast<lua_Integer>(scriptMs())), 1; }
        int l_clock(lua_State *L) { return lua_pushnumber(L, static_cast<lua_Number>(scriptMs()) / 1000.0), 1; }
        int l_time(lua_State *L)
        {
            lua_pushinteger(L, static_cast<lua_Integer>(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count()));
            return 1;
        }

        int l_traceback(lua_State *L)
        {
            const char *msg = lua_tostring(L, 1);
            luaL_traceback(L, L, msg ? msg : "(error object is not a string)", 1);
            return 1;
        }

        // load(text [, name [, mode [, env]]]): text chunks only (no bytecode)
        int l_load(lua_State *L)
        {
            size_t len;
            const char *s = luaL_checklstring(L, 1, &len);
            const char *name = luaL_optstring(L, 2, "=(load)");
            const int env = !lua_isnone(L, 4) ? 4 : 0;
            if (luaL_loadbufferx(L, s, len, name, "t") != LUA_OK)
            {
                lua_pushnil(L);
                lua_insert(L, -2);
                return 2;
            }
            if (env)
            {
                lua_pushvalue(L, env);
                if (!lua_setupvalue(L, -2, 1))
                    lua_pop(L, 1);
            }
            return 1;
        }

        // require(name): scripts/<name>.lua of this mod (dots are folders), once
        int l_require(lua_State *L)
        {
            Mod *m = modOf(L);
            std::string name = luaL_checkstring(L, 1);
            for (char &ch : name)
                if (ch == '.')
                    ch = '/';
            if (!safeRel(name))
                return luaL_error(L, "require: bad module name");
            lua_getfield(L, LUA_REGISTRYINDEX, "sa.loaded");
            lua_getfield(L, -1, name.c_str());
            if (!lua_isnil(L, -1))
                return 1;
            lua_pop(L, 1);
            std::string text;
            if (!readScript(*m, name + ".lua", text)) // "lib/...": the game's own for multiplayer modes (modes/lib), unless the mod has that file
            {
                const char *lib = libFile(name + ".lua");
                if (!lib)
                    return luaL_error(L, "require: scripts/%s.lua not found", name.c_str());
                text = lib;
            }
            if (luaL_loadbufferx(L, text.data(), text.size(), ("@" + m->name + "/scripts/" + name + ".lua").c_str(), "t") != LUA_OK)
                return lua_error(L);
            lua_call(L, 0, 1);
            if (lua_isnil(L, -1))
            {
                lua_pop(L, 1);
                lua_pushboolean(L, 1);
            }
            lua_pushvalue(L, -1);
            lua_setfield(L, -3, name.c_str());
            return 1;
        }

        // fs.read(path) inside the mod folder; fs.write(path, text) inside <mod>/save; fs.exists(path)
        int l_fsread(lua_State *L)
        {
            Mod *m = modOf(L);
            const std::string rel = luaL_checkstring(L, 1);
            if (!safeRel(rel))
                return luaL_error(L, "fs.read: path must stay inside the mod folder");
            std::string text;
            if (!readFile(m->dir / fs::u8path(rel), text))
            {
                lua_pushnil(L);
                lua_pushstring(L, "cannot read (missing or over 1 MB)");
                return 2;
            }
            lua_pushlstring(L, text.data(), text.size());
            return 1;
        }
        int l_fsexists(lua_State *L)
        {
            Mod *m = modOf(L);
            const std::string rel = luaL_checkstring(L, 1);
            std::error_code ec;
            lua_pushboolean(L, safeRel(rel) && fs::exists(m->dir / fs::u8path(rel), ec));
            return 1;
        }
        // fs.list([dir]): the names in a folder of the mod (sorted; a folder's name ends with "/")
        int l_fslist(lua_State *L)
        {
            Mod *m = modOf(L);
            std::string rel = luaL_optstring(L, 1, "");
            while (!rel.empty() && (rel.back() == '/' || rel == "."))
                rel = rel == "." ? "" : rel.substr(0, rel.size() - 1);
            if (!rel.empty() && !safeRel(rel))
                return luaL_error(L, "fs.list: path must stay inside the mod folder");
            std::vector<std::string> names;
            std::error_code ec;
            for (fs::directory_iterator it(m->dir / fs::u8path(rel), ec), end; !ec && it != end; it.increment(ec))
                names.push_back(sa_util::u8(it->path().filename()) + (it->is_directory(ec) ? "/" : ""));
            if (ec && names.empty() && !fs::is_directory(m->dir / fs::u8path(rel), ec))
                return lua_pushnil(L), lua_pushstring(L, "not a folder"), 2;
            std::sort(names.begin(), names.end());
            lua_createtable(L, static_cast<int>(names.size()), 0);
            for (size_t i = 0; i < names.size(); ++i)
                lua_pushlstring(L, names[i].data(), names[i].size()), lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
            return 1;
        }
        int l_fswrite(lua_State *L)
        {
            Mod *m = modOf(L);
            const std::string rel = luaL_checkstring(L, 1);
            size_t len;
            const char *data = luaL_checklstring(L, 2, &len);
            if (!safeRel(rel) || rel.rfind("save/", 0) != 0)
                return luaL_error(L, "fs.write: only below save/ in the mod folder");
            const fs::path p = m->dir / fs::u8path(rel);
            std::error_code ec;
            fs::create_directories(p.parent_path(), ec);
            if (const std::string full = core::modinstall::spaceProblem(len, p); !full.empty())
                return lua_pushnil(L), lua_pushstring(L, full.c_str()), 2;
            std::ofstream out(p, std::ios::binary | std::ios::trunc);
            if (!out || !out.write(data, static_cast<std::streamsize>(len)))
            {
                lua_pushnil(L);
                lua_pushstring(L, "write failed");
                return 2;
            }
            lua_pushboolean(L, 1);
            return 1;
        }

        void setFns(lua_State *L, const char *table, std::initializer_list<std::pair<const char *, lua_CFunction>> fns)
        {
            lua_getglobal(L, table);
            if (lua_isnil(L, -1))
            {
                lua_pop(L, 1);
                lua_newtable(L);
                lua_pushvalue(L, -1);
                lua_setglobal(L, table);
            }
            for (const auto &[n, f] : fns)
            {
                lua_pushcfunction(L, f);
                lua_setfield(L, -2, n);
            }
            lua_pop(L, 1);
        }

        const char kPrelude[] =
#include "game/sa_lua_prelude.inc"
            ;

        // ---- 0.6: multiplayer (game/sa_net.h). Players are 1..8 in a script, 0..7 in the session ----
        static_assert(sa_net::kMaxPlayers == 8, "sa_lua_prelude.inc counts to 8: multiplayer.players() and sendTo()");
        // game._mpId(): this player's number (nil: not connected)
        int l_mpId(lua_State *L)
        {
            const int id = net::ownId();
            return id < 0 ? lua_pushnil(L) : lua_pushinteger(L, id + 1), 1;
        }
        // game._mpPlayer(n): a table, or nil for nobody
        int l_mpPlayer(lua_State *L)
        {
            using State = sa_net::PlayerState;
            const lua_Integer n = luaL_checkinteger(L, 1);
            const net::PlayerView &v = net::playerView(n >= 1 && n <= sa_net::kMaxPlayers ? static_cast<int>(n) - 1 : -1);
            if (!v.here)
                return lua_pushnil(L), 1;
            lua_newtable(L);
            auto num = [&](const char *key, double x) { lua_pushnumber(L, x), lua_setfield(L, -2, key); };
            auto whole = [&](const char *key, lua_Integer x) { lua_pushinteger(L, x), lua_setfield(L, -2, key); };
            auto flag = [&](const char *key, bool x) { lua_pushboolean(L, x), lua_setfield(L, -2, key); };
            whole("colour", net::playerColour(static_cast<int>(n) - 1));
            whole("id", n), flag("me", v.self), flag("host", n == 1);
            lua_pushstring(L, v.name.c_str()), lua_setfield(L, -2, "name");
            if (v.ped)
                whole("ped", v.ped);
            if (v.vehicle)
                whole("vehicle", v.vehicle);
            if (!v.known)
                return 1;
            const State &s = v.state;
            num("x", s.pos[0]), num("y", s.pos[1]), num("z", s.pos[2]), num("heading", s.heading * (180.0 / 3.14159265358979));
            whole("health", s.health), whole("armour", s.armour), whole("weapon", s.weapon), whole("interior", s.area);
            flag("ghost", s.flags & State::Through), flag("watching", s.flags & State::Watching);
            flag("dead", s.flags & State::Dead), flag("inVehicle", s.flags & State::InVehicle), flag("shooting", s.flags & State::Firing);
            if (s.flags & State::InVehicle)
                whole("model", s.model), whole("seat", s.seat);
            return 1;
        }
        // game._mpEventId(channel, name): the number both sides know the event by; never one of the game's own
        int l_mpEventId(lua_State *L)
        {
            const std::string text = lower(luaL_checkstring(L, 1)) + ":" + luaL_checkstring(L, 2);
            const uint32_t id = sa_util::crc32(reinterpret_cast<const uint8_t *>(text.data()), text.size());
            return lua_pushinteger(L, id < net::crowd::kOwnEvents ? id + net::crowd::kOwnEvents : id), 1;
        }
        // game._mpSend(to, id, value, ...): to = 0: everybody else. Numbers and booleans only. true, or nil and why
        int l_mpSend(lua_State *L)
        {
            const lua_Integer to = luaL_checkinteger(L, 1), id = luaL_checkinteger(L, 2);
            const int count = lua_gettop(L) - 2;
            auto no = [&](const std::string &why) { return lua_pushnil(L), lua_pushstring(L, why.c_str()), 2; };
            if (to < 0 || to > sa_net::kMaxPlayers || id < net::crowd::kOwnEvents || id > 0xFFFFFFFFll)
                return no("no such player");
            if (count > sa_net::kMaxEventValues)
                return no(fmt<64>("too many values: %d at most", sa_net::kMaxEventValues));
            sa_net::ModEvent e;
            e.to = to ? static_cast<uint8_t>(to - 1) : sa_net::kToAll;
            e.id = static_cast<uint32_t>(id), e.count = static_cast<uint8_t>(count);
            for (int i = 0; i < count; ++i)
            {
                const int at = i + 3;
                if (lua_isboolean(L, at) || (lua_isinteger(L, at) && lua_tointeger(L, at) >= INT32_MIN && lua_tointeger(L, at) <= INT32_MAX))
                {
                    e.whole = static_cast<uint16_t>(e.whole | 1u << i);
                    e.value[i] = static_cast<uint32_t>(lua_isboolean(L, at) ? lua_toboolean(L, at) : lua_tointeger(L, at));
                    continue;
                }
                if (lua_type(L, at) != LUA_TNUMBER)
                    return no("only numbers and booleans can be sent");
                const float f = static_cast<float>(lua_tonumber(L, at));
                if (!std::isfinite(f))
                    return no("a number that is not finite cannot be sent");
                std::memcpy(&e.value[i], &f, 4);
            }
            std::string why;
            if (!net::sendModEvent(e, why))
                return no(why);
            return lua_pushboolean(L, true), 1;
        }

        // game._mpGhost(on): nothing between this player and the others; game._mpStreets(empty): no traffic and no people in this game
        template <void (*Switch)(const std::string &, bool)>
        int l_mpSwitch(lua_State *L)
        {
            const bool on = lua_toboolean(L, 1);
            if (on && !net::connected())
                return lua_pushnil(L), lua_pushstring(L, "not connected"), 2;
            return Switch(modOf(L)->name, on), lua_pushboolean(L, true), 1;
        }
        // game._mpWatch(n or nil): the view goes to player n, or back. true, or nil and why
        int l_mpWatch(lua_State *L)
        {
            if (lua_isnoneornil(L, 1))
                return net::watch::look(modOf(L)->name, -1), lua_pushboolean(L, true), 1;
            const lua_Integer n = luaL_checkinteger(L, 1);
            const net::PlayerView &v = net::playerView(n >= 1 && n <= sa_net::kMaxPlayers ? static_cast<int>(n) - 1 : -1);
            if (!v.here || v.self || !v.known || v.state.flags & sa_net::PlayerState::Watching)
                return lua_pushnil(L), lua_pushstring(L, "that player cannot be watched"), 2;
            return net::watch::look(modOf(L)->name, static_cast<int>(n) - 1), lua_pushboolean(L, true), 1;
        }
        int pushNumber(lua_State *L, int player) { return player < -1 ? lua_pushnil(L) : lua_pushinteger(L, player + 1), 1; } // -1: 0, less: nil
        // game._mpWatching(): the player watched, 0 on the way back, nil: nobody
        int l_mpWatching(lua_State *L) { return pushNumber(L, net::watch::watched()); }

        // game._mpGetOut(): whether the button that gets in and out of cars is held, also while a ghost's game does not get it; its name on the keyboard
        int l_mpGetOut(lua_State *L)
        {
            lua_pushboolean(L, net::watch::getOutDown());
            return lua_pushstring(L, core::prompts::name(core::prompts::Button::Triangle, core::prompts::Device::Keyboard).c_str()), 2;
        }

        // game._mpFight(mask or nil [, protected]): 0.7: a fight with the players of these bits (sa_net_fight.h), or its end. true, or nil and why
        int l_mpFight(lua_State *L)
        {
            if (lua_isnoneornil(L, 1))
                return net::fight::end(), lua_pushboolean(L, true), 1;
            const lua_Integer with = luaL_checkinteger(L, 1);
            if (!net::fight::fighting() && !net::connected())
                return lua_pushnil(L), lua_pushstring(L, "not connected"), 2;
            if (!net::fight::fightWith(modOf(L)->name, static_cast<uint8_t>(with & 0xFF), static_cast<uint8_t>(luaL_optinteger(L, 2, 0) & 0xFF)))
                return lua_pushnil(L), lua_pushstring(L, "the player is not in the world"), 2;
            return lua_pushboolean(L, true), 1;
        }
        int l_mpFighting(lua_State *L) { return lua_pushboolean(L, net::fight::fighting()), 1; }
        // game._mpFallen(): nil, or who did it, 0: nobody known
        int l_mpFallen(lua_State *L) { return pushNumber(L, net::fight::fallen()); }
        int l_mpProtected(lua_State *L) { return lua_pushnumber(L, net::fight::guardLeft()), 1; }
        int l_mpRevive(lua_State *L) { return net::fight::revive(luaL_optnumber(L, 1, 0)), 0; }

        // 0.8: one game of several players at a time. game._mpBegin(): true, or nil and whose goes on; _mpDone(); _mpCurrent()
        int l_mpBegin(lua_State *L)
        {
            if (g_gameOf.empty())
                g_gameOf = modOf(L)->name;
            if (g_gameOf == modOf(L)->name)
                return lua_pushboolean(L, true), 1;
            return lua_pushnil(L), lua_pushstring(L, g_gameOf.c_str()), 2;
        }
        int l_mpDone(lua_State *L)
        {
            if (g_gameOf == modOf(L)->name)
                g_gameOf.clear();
            return 0;
        }
        int l_mpCurrent(lua_State *L) { return g_gameOf.empty() ? lua_pushnil(L) : (void)lua_pushstring(L, g_gameOf.c_str()), 1; }
        // game._mpColour(player, 0xRRGGBB or -1)
        int l_mpColour(lua_State *L)
        {
            g_coloured = modOf(L)->name;
            return net::setNameColour(static_cast<int>(luaL_checkinteger(L, 1)) - 1, static_cast<int32_t>(luaL_checkinteger(L, 2))), 0;
        }
        // game._mpKey("menu" | "yes" | "no"): the key the player chose for the races
        int l_mpKey(lua_State *L)
        {
            static const std::map<std::string, std::string> keys = {{"menu", "R"}, {"yes", "Y"}, {"no", "N"}}; // as in examples/mods/multiplayer-race/mod.ini
            const auto k = keys.find(luaL_checkstring(L, 1));
            if (k == keys.end())
                return luaL_error(L, "multiplayer.key: menu, yes or no");
            for (const auto &m : g_mods)
                if (mset::Def d; isRaces(m->name, m->dir) && mset::host::def(m->name, k->first, d))
                    return lua_pushstring(L, mset::host::valueOf(m->name, k->first).c_str()), 1;
            return lua_pushstring(L, k->second.c_str()), 1;
        }
        // game._ownCar(): the car the player drove last, nil: none; game._ownCar(handle or nil): it is this one
        int l_ownCar(lua_State *L)
        {
            if (lua_gettop(L) > 0)
                return g_ownCar = static_cast<int32_t>(luaL_optinteger(L, 1, 0)), 0;
            return g_ownCar ? lua_pushinteger(L, g_ownCar) : lua_pushnil(L), 1;
        }
        // game._sign(x, y, z, text, rgba, flag): hud.mark
        int l_sign(lua_State *L)
        {
            luahud::Item it;
            it.kind = luahud::Item::Mark;
            it.x = static_cast<float>(luaL_checknumber(L, 1)), it.y = static_cast<float>(luaL_checknumber(L, 2)), it.w = static_cast<float>(luaL_checknumber(L, 3));
            it.text = luaL_checkstring(L, 4);
            const lua_Integer rgba = luaL_checkinteger(L, 5);
            it.r = static_cast<uint8_t>(rgba >> 24), it.g = static_cast<uint8_t>(rgba >> 16), it.b = static_cast<uint8_t>(rgba >> 8), it.a = static_cast<uint8_t>(rgba);
            it.round = luaL_checkinteger(L, 6) ? 1.0f : 0.0f;
            return lua_pushboolean(L, luahud::scriptHudModel().submit(modOf(L)->name, g_frame, std::move(it))), 1;
        }

        // mod.close(): the built-in script is done (the connection ended and no race goes on)
        int l_close(lua_State *L) { return modOf(L)->close = true, 0; }

        // a fresh sandboxed state with the API; false + why on failure
        bool openState(Mod &m, std::string &why)
        {
            mset::host::clearLua(m.name); // the script registers its settings again as it runs
            (void)mset::host::of(m.name, m.dir); // mod.ini / settings.json declarations: settings.get works from the first line
            lua_State *L = lua_newstate(alloc, &m);
            if (!L)
                return why = "out of memory", false;
            m.L = L;
            *static_cast<Mod **>(lua_getextraspace(L)) = &m;
            lua_sethook(L, hook, LUA_MASKCOUNT, 1000);
            luaL_requiref(L, LUA_GNAME, luaopen_base, 1);
            luaL_requiref(L, LUA_COLIBNAME, luaopen_coroutine, 1);
            luaL_requiref(L, LUA_TABLIBNAME, luaopen_table, 1);
            luaL_requiref(L, LUA_STRLIBNAME, luaopen_string, 1);
            luaL_requiref(L, LUA_MATHLIBNAME, luaopen_math, 1);
            luaL_requiref(L, LUA_UTF8LIBNAME, luaopen_utf8, 1);
            lua_pop(L, 6);
            for (const char *g : {"dofile", "loadfile"})
            {
                lua_pushnil(L);
                lua_setglobal(L, g);
            }
            lua_newtable(L);
            lua_setfield(L, LUA_REGISTRYINDEX, "sa.loaded");
            lua_register(L, "load", l_load);
            lua_register(L, "require", l_require);
            lua_register(L, "print", l_log);
            lua_register(L, "log", l_log);
            lua_register(L, "wait", l_wait);
            lua_register(L, "thread", l_thread);
            lua_register(L, "_traceback", l_traceback);
            setFns(L, "os", {{"clock", l_clock}, {"time", l_time}});
            setFns(L, "fs", {{"read", l_fsread}, {"write", l_fswrite}, {"exists", l_fsexists}, {"list", l_fslist}});
            setFns(L, "game", {{"native", l_native}, {"frame", l_frame}, {"ms", l_ms}, {"_toast", l_toast}, {"_keydown", l_keydown}, {"_noteKey", l_noteKey}, {"_padDown", l_padDown}, {"language", l_language}, {"_tr", l_tr}, {"_hud", l_hud}, {"_textSize", l_textSize}, {"_map", l_map}, {"_say", l_say}, {"_weather", l_weather},
                          {"_vehColours", l_vehColours}, {"_lock", l_lock}, {"_track", l_track}, {"_setReg", l_setReg}, {"_setGet", l_setGet}, {"_setSet", l_setSet},
                          {"_mpId", l_mpId}, {"_mpPlayer", l_mpPlayer}, {"_mpEventId", l_mpEventId}, {"_mpSend", l_mpSend}, {"_mpGhost", l_mpSwitch<&net::watch::ghost>}, {"_mpStreets", l_mpSwitch<&net::watch::streets>}, {"_mpWatch", l_mpWatch}, {"_mpWatching", l_mpWatching}, {"_mpGetOut", l_mpGetOut}, {"_mpFight", l_mpFight}, {"_mpFighting", l_mpFighting}, {"_mpFallen", l_mpFallen}, {"_mpRevive", l_mpRevive}, {"_mpProtected", l_mpProtected},
                          {"_mpBegin", l_mpBegin}, {"_mpDone", l_mpDone}, {"_mpCurrent", l_mpCurrent}, {"_mpColour", l_mpColour}, {"_mpKey", l_mpKey}, {"_ownCar", l_ownCar}, {"_sign", l_sign},
                          {"_mission", l_mission}, {"_padDevice", l_padDevice}, {"_padChord", l_padChord}, {"_finger", l_finger}, {"_covered", l_covered}, {"_padLabel", l_padLabel}});
            setFns(L, "map", {{"marker", l_marker}, {"road", l_road}, {"route", l_route}});
            lua_getglobal(L, "game");
            lua_pushlightuserdata(L, &g_frame); // any unique pointer: game.OUT marks an output operand
            lua_setfield(L, -2, "OUT");
            lua_pushstring(L, "0.9");
            lua_setfield(L, -2, "api");
            lua_pop(L, 1);
            lua_newtable(L);
            lua_pushstring(L, m.name.c_str());
            lua_setfield(L, -2, "name");
            if (m.builtin) // mod.close: only the built-in script has it
                lua_pushcfunction(L, l_close), lua_setfield(L, -2, "close");
            if (m.mode)
            {
                lua_newtable(L);
                for (const auto &[key, value] : {std::pair<const char *, int32_t>{"id", m.mode->id}, {"sum", m.mode->sum}, {"min", m.mode->least}, {"max", m.mode->most}})
                    lua_pushinteger(L, value), lua_setfield(L, -2, key);
                lua_setfield(L, -2, "mode");
            }
            lua_setglobal(L, "mod");
            m.running = true;
            m.runStart = Clock::now();
            const int st = luaL_loadbufferx(L, kPrelude, sizeof kPrelude - 1, "=prelude", "t");
            const int st2 = st == LUA_OK ? lua_pcall(L, 0, 0, 0) : st;
            m.running = false;
            if (st2 != LUA_OK)
            {
                why = std::string("prelude: ") + lua_tostring(L, -1);
                return false;
            }
            return true;
        }

        void stopMod(Mod &m, const std::string &why)
        {
            if (m.stopped)
                return;
            m.stopped = true;
            m.why = why;
            luahud::scriptHudModel().drop(m.name);
            releaseShared(m.name);
            if (m.controlLocked)
                script::call(0x01B4, {script::Arg::integer(0), script::Arg::integer(1)}, [](const script::Result &) {}); // SET_PLAYER_CONTROL on
            m.controlLocked = false;
            logLine(m.name, "stopped: " + why);
            trainer::showToast("Mod " + m.name + " stopped: " + why.substr(0, 80));
        }

        void finish(Mod &m, Co &c, bool ok, const std::string &text)
        {
            c.st = Co::Done;
            if (c.onFinish)
                c.onFinish(ok, text);
            if (!ok)
            {
                ++m.errors;
                if (errorLine(m, c.from, "error in " + c.label + ": " + text))
                    trainer::showToast("Mod " + m.name + ": " + text.substr(0, text.find('\n')).substr(0, 100));
                if (m.killed)
                    stopMod(m, "watchdog (a script ran too long without wait())");
            }
        }

        void pushResult(lua_State *th, Co &c, int &n)
        {
            const script::Result &r = c.res;
            n = 0;
            if (!r.ok)
            {
                lua_pushnil(th);
                lua_pushstring(th, r.error.c_str());
                n = 2;
                return;
            }
            for (size_t k = 0; k < r.out.size(); ++k)
            {
                if (k < c.outSig.size() && c.outSig[k] == 'F')
                    lua_pushnumber(th, r.out[k].asFloat());
                else
                    lua_pushinteger(th, r.out[k].asInt());
                ++n;
            }
            if (r.cond >= 0)
            {
                lua_pushboolean(th, r.cond != 0);
                ++n;
            }
            if (n == 0)
            {
                lua_pushboolean(th, 1);
                n = 1;
            }
        }

        // runs the thread until it yields to a later frame / a native that is not done / ends
        void resume(Mod &m, Co &c)
        {
            while (!m.stopped && c.st == Co::Ready && m.steps < kStepsPerFrame)
            {
                ++m.steps;
                int nargs = 0;
                if (c.startArgs >= 0)
                {
                    nargs = c.startArgs;
                    c.startArgs = -1;
                }
                else if (c.hasResult)
                {
                    c.hasResult = false;
                    pushResult(c.th, c, nargs);
                }
                Co *prevCur = m.current;
                const bool prevRun = m.running;
                m.current = &c;
                m.running = true;
                m.runStart = Clock::now();
                int nres = 0;
                const uint64_t heardAgo = std::exchange(g_heardAgo, c.heard ? nowMs() - c.heard : 0);
                c.heard = 0;
                const int st = lua_resume(c.th, m.L, nargs, &nres);
                g_heardAgo = heardAgo;
                m.current = prevCur;
                m.running = prevRun;
                if (st == LUA_YIELD)
                {
                    lua_pop(c.th, nres);
                    if (c.st == Co::Ready) // a plain coroutine.yield at the top of a script thread: next frame
                    {
                        c.st = Co::Sleeping;
                        c.wakeMs = 0;
                        c.wakeFrame = g_frame + 1;
                    }
                    continue;
                }
                if (st == LUA_OK)
                {
                    std::string text;
                    for (int i = 1; i <= nres; ++i)
                    {
                        size_t len;
                        const char *s = luaL_tolstring(c.th, i, &len);
                        text += (i > 1 ? " " : "") + std::string(s, len);
                        lua_pop(c.th, 1);
                    }
                    lua_pop(c.th, nres);
                    finish(m, c, true, text);
                }
                else
                {
                    const char *e = lua_tostring(c.th, -1);
                    finish(m, c, false, e ? e : "(error object is not a string)");
                }
            }
        }

        void issue(const std::shared_ptr<Mod> &mp, Co &c)
        {
            if (!mp)
                return;
            std::weak_ptr<Mod> w = mp;
            const int id = c.id;
            // [sa] achievements: the moment a mod's script calls a command that changes the game (not at load, not for the queries,
            // the camera, the text it prints or the models it streams: script::changesGame). Once per call, any later call is a no-op.
            if (script::changesGame(c.op) && !script::refusal(c.op))
                gtasa::achievements::ruleHit("lua-change");
            const bool queued = script::call(c.op, c.args, [w, id](const script::Result &r) {
                auto m = w.lock();
                if (!m || m->stopped)
                    return;
                auto it = m->cos.find(id);
                if (it == m->cos.end() || it->second->st != Co::InNative)
                    return;
                Co &co = *it->second;
                co.res = r;
                co.hasResult = true;
                co.st = Co::Ready;
                if (!m->running) // not called from inside this mod's own resume (an argument error answers at once)
                    resume(*m, co);
            });
            c.pending = !queued; // job queue full or no game thread: issued again next frame
            if (queued && (c.op == 0x009A || c.op == 0x00A5 || c.op == 0x0107) && c.args.size() >= (c.op == 0x009A ? 5u : 4u)) // [sa] Mod places (sa_modplaces.h)
            {
                const size_t m = c.op == 0x009A ? 1 : 0;
                auto num = [&](size_t i) { return c.args[i].kind == script::Arg::Float ? c.args[i].f : static_cast<float>(c.args[i].i); };
                modplaces::recordSpawn("lua/" + mp->name, c.op == 0x009A ? 'c' : c.op == 0x00A5 ? 'v' : 'j', c.args[m].i, num(m + 1), num(m + 2), num(m + 3));
            }
        }

        // ---- lifecycle ----
        void bringCar(int32_t car)
        {
            using script::Arg;
            const auto done = [](const script::Result &) {};
            script::call(0x01F5, {Arg::integer(0), Arg::out()}, [car, done](const script::Result &me) { // GET_PLAYER_CHAR
                if (!me.ok || me.out.empty())
                    return;
                script::call(0x04C4, {Arg::integer(me.out[0].asInt()), Arg::real(4.0f), Arg::real(0.0f), Arg::real(0.5f), Arg::out(), Arg::out(), Arg::out()}, [car, done](const script::Result &at) { // GET_OFFSET_FROM_CHAR_IN_WORLD_COORDS
                    if (!at.ok || at.out.size() < 3)
                        return;
                    script::call(0x00AB, {Arg::integer(car), Arg::real(at.out[0].asFloat()), Arg::real(at.out[1].asFloat()), Arg::real(at.out[2].asFloat())}, done); // SET_CAR_COORDINATES
                    script::call(0x0519, {Arg::integer(car), Arg::integer(0)}, done); // FREEZE_CAR_POSITION
                    script::call(0x0338, {Arg::integer(car), Arg::integer(1)}, done); // SET_CAR_VISIBLE
                    script::call(0x01C3, {Arg::integer(car)}, done); // MARK_CAR_AS_NO_LONGER_NEEDED
                });
            });
        }
        void unload(const std::shared_ptr<Mod> &m)
        {
            if (m->L)
            {
                m->running = true;
                m->runStart = Clock::now();
                m->killed = false;
                lua_getglobal(m->L, "_dispatch_now");
                lua_pushstring(m->L, "unload");
                if (lua_pcall(m->L, 1, 0, 0) != LUA_OK)
                    lua_pop(m->L, 1);
                m->running = false;
                for (auto &[id, c] : m->cos)
                    if (c->onFinish && c->st != Co::Done)
                        c->onFinish(false, "the mod was unloaded");
                m->cos.clear();
                lua_close(m->L);
                m->L = nullptr;
            }
            // entities it created are handed back to the game (not deleted): stale handles are refused by the bridge
            for (const auto &[kind, h] : m->tracked)
            {
                if (kind == 'h') // the player's own car, put away for a race (examples/mods/multiplayer-race/scripts/stage.lua): down to the player
                {
                    bringCar(h);
                    continue;
                }
                const auto *cmd = commandByName(kind == 'v' ? "MARK_CAR_AS_NO_LONGER_NEEDED" : kind == 'b' ? "REMOVE_BLIP" : kind == 'p' ? "DELETE_CHECKPOINT" : "MARK_CHAR_AS_NO_LONGER_NEEDED");
                if (cmd)
                    script::call(cmd->id, {script::Arg::integer(h)}, [](const script::Result &) {});
            }
            m->tracked.clear();
            if (m->controlLocked)
                script::call(0x01B4, {script::Arg::integer(0), script::Arg::integer(1)}, [](const script::Result &) {}); // SET_PLAYER_CONTROL on
            m->controlLocked = false;
            m->stopped = true;
            luahud::scriptHudModel().drop(m->name);
            releaseShared(m->name);
        }

        // what a mod's own folder says about a mode, nullptr: it is none
        std::unique_ptr<const Mode> modeIn(const std::string &name, const fs::path &dir)
        {
            std::string ini;
            if (!readFile(dir / "mod.ini", ini) || ini.find("players") == std::string::npos)
                return nullptr;
            Files scripts;
            std::error_code ec;
            for (fs::recursive_directory_iterator it(dir / "scripts", ec), end; !ec && it != end; it.increment(ec))
                if (std::string text; it->is_regular_file(ec) && it->path().extension() == ".lua" && readFile(it->path(), text))
                    scripts.emplace_back(sa_util::u8Generic(it->path().lexically_relative(dir / "scripts")), std::move(text));
            auto m = std::make_unique<Mode>();
            return readMode(name, ini, scripts, *m) ? std::move(m) : nullptr;
        }

        std::shared_ptr<Mod> load(const std::string &name, const fs::path &dir, bool builtin = false, const Mode *mode = nullptr)
        {
            auto m = std::make_shared<Mod>();
            m->name = name;
            m->dir = dir;
            m->builtin = builtin;
            m->born = g_frame;
            m->mode = mode ? std::make_unique<const Mode>(*mode) : builtin ? nullptr : modeIn(name, dir);
            m->sig = builtin ? std::string() : signature(dir);
            m->anyNative = !builtin && !core::modinstall::scriptsRevoked(dir);
            std::string text, why;
            if (!readScript(*m, "main.lua", text))
            {
                m->stopped = true;
                m->why = "no scripts/main.lua";
                return m;
            }
            if (std::string own; readScript(*m, "fight.lua", own))
                m->fights = true;
            if (!openState(*m, why))
            {
                stopMod(*m, why);
                return m;
            }
            if (std::string ini; builtin && readScript(*m, "mod.ini", ini))
                for (const mset::Def &d : mset::fromIniText(ini, mset::host::canonKey).defs)
                    (void)mset::host::registerLua(name, dir, d, why);
            if (luaL_loadbufferx(m->L, text.data(), text.size(), ("@" + name + "/scripts/main.lua").c_str(), "t") != LUA_OK)
            {
                stopMod(*m, lua_tostring(m->L, -1));
                return m;
            }
            const int fn = lua_gettop(m->L);
            newThread(*m, m->L, fn, 0, "main");
            lua_settop(m->L, 0);
            logLine(name, "loaded" + std::string(m->anyNative || builtin ? "" : " (script access is off)"));
            return m;
        }

        // the mods that have scripts, in load order
        std::vector<std::pair<std::string, fs::path>> scriptMods()
        {
            std::vector<std::pair<std::string, fs::path>> out;
            auto *md = mods::current();
            if (!md)
                return out;
            std::error_code ec;
            for (const auto &e : md->enabledMods())
                if (fs::is_regular_file(e.dir / "scripts" / "main.lua", ec))
                    out.emplace_back(e.name, e.dir);
            return out;
        }

        // The races start with the connection and end with it, or a little later when somebody drives on alone (mod.close). Every frame: one
        // question while nothing is connected, no Lua state, no file.
        void tickRaces()
        {
            const auto it = std::find_if(g_mods.begin(), g_mods.end(), [](const auto &m) { return m->builtin && !m->mode; });
            const bool connected = net::connected();
            if (it != g_mods.end())
            {
                if ((*it)->close || (!connected && (*it)->stopped))
                    unload(*it), g_mods.erase(it);
                return;
            }
            static bool looked = false; // once a connection: does the player have a copy
            if (!connected || looked)
            {
                looked = connected;
                return;
            }
            looked = true;
            if (std::none_of(g_mods.begin(), g_mods.end(), [](const auto &m) { return isRaces(m->name, m->dir); }))
                g_mods.push_back(load(kRaces, g_racesDir, true));
        }

        // ---- the modes that are part of the game (modes/) ----
        // The mod that is this mode: the player's, or the built-in one, which is loaded for it. nullptr: this game does not have it (or it has stopped)
        Mod *modeFor(int32_t id)
        {
            for (const auto &m : g_mods)
                if (m->mode && m->mode->id == id && (!m->builtin || !m->stopped))
                    return m->stopped ? nullptr : m.get();
            for (const Mode &mode : builtinModes())
                if (mode.id == id)
                {
                    g_mods.erase(std::remove_if(g_mods.begin(), g_mods.end(), [&](const auto &m) { return m->builtin && m->mode && m->mode->id == id; }), g_mods.end()); // it had stopped
                    g_mods.push_back(load(mode.folder, g_racesDir.parent_path() / "modes" / fs::u8path(mode.folder), true, &mode));
                    g_mods.back()->fresh = true;
                    return g_mods.back()->stopped ? nullptr : g_mods.back().get();
                }
            return nullptr;
        }
        // The names of all modes for the Multiplayer page, in the language of the menus
        void listModes()
        {
            std::string code = ui::gametext::codeNow();
            std::replace(code.begin(), code.end(), '-', '_');
            std::vector<ModeRow> rows;
            const auto add = [&](const Mode &m, const std::string &words) { rows.push_back({m.id, inWords(words, m.name), inWords(words, m.about), m.author, m.least, m.most}); };
            for (const Mode &m : builtinModes())
            {
                if (std::any_of(g_mods.begin(), g_mods.end(), [&](const auto &p) { return !p->builtin && p->mode && p->mode->id == m.id; }))
                    continue; // the player's own copy stands for it
                std::string words;
                for (auto &[name, text] : filesOf(m.folder))
                    if (name == "words_" + code + ".lua")
                        words = std::move(text);
                add(m, words);
            }
            for (const auto &p : g_mods)
                if (!p->builtin && p->mode && !p->stopped)
                {
                    std::string words;
                    (void)readFile(p->dir / "scripts" / ("words_" + code + ".lua"), words);
                    add(*p->mode, words);
                }
            std::lock_guard<std::mutex> lock(g_modesMutex);
            g_modeRows = std::move(rows);
        }
        // Once a frame. Nothing is loaded and nothing is done while nobody asks for a mode: one question to the news and one to the page.
        void tickModes(const std::vector<net::News> &news)
        {
            const bool connected = net::connected();
            for (auto it = g_mods.begin(); it != g_mods.end();)
                if ((*it)->builtin && (*it)->mode && ((*it)->close || (!connected && (*it)->stopped)))
                    unload(*it), it = g_mods.erase(it);
                else
                    ++it;
            static bool was = false;
            if (connected && (!was || g_frame % 120 == 0))
                listModes();
            if (was && !connected)
                g_ownCar = 0;
            was = connected;
            const int64_t asked = g_modeAsked.exchange(INT64_MIN);
            if (connected && asked != INT64_MIN)
                if (Mod *m = modeFor(static_cast<int32_t>(asked)))
                    m->askedFor = true;
            // an invitation ("call" in modes/lib/round.lua: the mode's id first, the kind fifth) wakes the mode it is for
            static const uint32_t call = [] {
                const std::string text = "modes:call";
                const uint32_t id = sa_util::crc32(reinterpret_cast<const uint8_t *>(text.data()), text.size());
                return id < net::crowd::kOwnEvents ? id + net::crowd::kOwnEvents : id;
            }();
            for (const net::News &n : news)
                if (n.kind == net::News::Event && n.event.id == call && n.event.count >= 5 && (n.event.whole & 1) && connected && !modeFor(static_cast<int32_t>(n.event.value[0])))
                {
                    static uint64_t told = 0;
                    if (n.event.value[4] != 0 || (told && nowMs() - told < 20000)) // only an invitation to a new game, and not again and again
                        continue;
                    told = nowMs();
                    std::string text = ui::gametext::trs(TR_NOOP("{0} starts a game that is not in your version. Update to join in."));
                    if (const size_t at = text.find("{0}"); at != std::string::npos)
                        text.replace(at, 3, net::playerView(n.event.from).name);
                    trainer::showToast(text, 6.0f);
                }
        }

        void reloadAll(const std::string &only, std::string *report)
        {
            const auto want = scriptMods();
            std::vector<std::shared_ptr<Mod>> next;
            for (const auto &[name, dir] : want)
            {
                auto old = std::find_if(g_mods.begin(), g_mods.end(), [&](const auto &p) { return p->name == name; });
                const bool keep = old != g_mods.end() && !only.empty() && lower(only) != lower(name);
                if (keep)
                {
                    next.push_back(*old);
                    continue;
                }
                if (old != g_mods.end())
                    unload(*old);
                next.push_back(load(name, dir));
                if (report)
                    *report += " " + name;
            }
            for (auto &p : g_mods) // the built-in races and modes go on, unless the player has the same folder: then that one runs
                if (p->builtin && p->L && std::none_of(want.begin(), want.end(), [&](const auto &w) { return p->mode ? modeId(w.first) == p->mode->id : isRaces(w.first, w.second); }))
                    next.push_back(p);
            for (auto &p : g_mods)
                if (std::none_of(next.begin(), next.end(), [&](const auto &q) { return q == p; }) && p->L)
                    unload(p);
            g_mods = std::move(next);
        }

        void checkHotReload()
        {
            for (auto &m : g_mods)
            {
                if (m->builtin)
                    continue;
                const std::string sig = signature(m->dir);
                const bool sameAccess = m->anyNative == !core::modinstall::scriptsRevoked(m->dir); // the player revoked it or gave it back
                if (sig == m->sig && sameAccess)
                    continue;
                const std::string name = m->name;
                const fs::path dir = m->dir;
                unload(m);
                m = load(name, dir);
                logLine(name, sameAccess ? "reloaded (a script file changed)" : "reloaded (script access changed)");
                trainer::showToast("Mod reloaded: " + name);
            }
        }

        void dispatch(Mod &m, const char *event, const char *arg)
        {
            if (m.stopped || !m.L)
                return;
            lua_State *L = m.L;
            m.running = true;
            m.runStart = Clock::now();
            lua_getglobal(L, "_dispatch");
            lua_pushstring(L, event);
            int n = 1;
            if (arg)
            {
                lua_pushstring(L, arg);
                ++n;
            }
            if (lua_pcall(L, n, 0, 0) != LUA_OK)
            {
                errorLine(m, -1, std::string("dispatch ") + event + ": " + lua_tostring(L, -1));
                lua_pop(L, 1);
                if (m.killed)
                    stopMod(m, "watchdog");
            }
            m.running = false;
        }

        // 0.4: events.on("on_setting_changed", function(key, value)): the value as settings.get returns it
        void dispatchSetting(Mod &m, const mset::host::Change &c)
        {
            mset::Def d;
            if (m.stopped || !m.L || !mset::host::def(m.name, c.key, d))
                return;
            lua_State *L = m.L;
            m.running = true;
            m.runStart = Clock::now();
            lua_getglobal(L, "_dispatch");
            lua_pushstring(L, "on_setting_changed");
            lua_pushstring(L, c.key.c_str());
            pushSetting(L, d, c.value);
            if (lua_pcall(L, 3, 0, 0) != LUA_OK)
            {
                logLine(m.name, std::string("dispatch on_setting_changed: ") + lua_tostring(L, -1));
                lua_pop(L, 1);
                if (m.killed)
                    stopMod(m, "watchdog");
            }
            m.running = false;
        }

        // 0.6: somebody came or left, or a mod's message arrived (the prelude's _mpNews hands it to the handlers)
        void dispatchNews(Mod &m, const net::News &n)
        {
            static const char *const kNames[] = {"multiplayer_started", "multiplayer_ended", "player_joined", "player_left", nullptr};
            if (m.stopped || !m.L)
                return;
            lua_State *L = m.L;
            m.running = true;
            m.runStart = Clock::now();
            int args = 2;
            if (const char *name = kNames[n.kind])
            {
                lua_getglobal(L, "_dispatch");
                lua_pushstring(L, name);
                n.player >= 0 ? lua_pushinteger(L, n.player + 1) : lua_pushnil(L);
            }
            else
            {
                lua_getglobal(L, "_mpNews");
                lua_pushinteger(L, n.event.id);
                lua_pushinteger(L, n.event.from + 1);
                for (int i = 0; i < n.event.count; ++i, ++args)
                    n.event.whole >> i & 1 ? lua_pushinteger(L, static_cast<int32_t>(n.event.value[i])) : lua_pushnumber(L, n.event.real(i));
            }
            if (n.kind == net::News::Event)
                if (const double at = sa_clock::nowMsF(), ago = at - n.event.cameOr(at); ago > 250.0) // less is an ordinary frame
                    g_heardAgo = static_cast<uint64_t>(ago);
            m.hears = n.kind == net::News::Event ? static_cast<int8_t>(n.event.from) : int8_t{-1};
            const int bad = lua_pcall(L, args, 0, 0);
            const int from = std::exchange(m.hears, int8_t{-1});
            g_heardAgo = 0;
            if (bad != LUA_OK)
            {
                errorLine(m, from, std::string("dispatch multiplayer: ") + lua_tostring(L, -1));
                lua_pop(L, 1);
                if (m.killed)
                    stopMod(m, "watchdog");
            }
            m.running = false;
        }

        bool g_blipsHidden = false; // a save was written: the mods' blips were taken out of it
        void showBlips(bool on)
        {
            for (const auto &m : g_mods)
                for (const auto &[kind, h] : m->tracked)
                    if (const uint32_t t = kind == 'b' ? radar::traceByHandle(h) : 0)
                        radar::showTrace(t, on);
            g_blipsHidden = !on;
        }

        std::vector<uint8_t> g_keyPrev; // previous key state by code

        // ---- once per game frame (game thread) ----
        void tick()
        {
            ++g_frame;
            luahud::setFrame(g_frame);
            if (g_blipsHidden)
                showBlips(true);
            {
                std::deque<std::function<void()>> ctl;
                {
                    std::lock_guard<std::mutex> lock(g_ctlMutex);
                    ctl.swap(g_ctl);
                }
                for (auto &f : ctl)
                    f();
            }
            if (!g_started)
            {
                // scripts start once the player ped exists and the game's own scripts run (CTheScripts active list 0x66B508
                // non-null; in a new game it holds the "intro" script)
                uint32_t scripts = 0;
                if (uint8_t *ram = trainer::guestRam())
                    std::memcpy(&scripts, ram + addr::kActiveScripts, 4);
                if (!trainer::playerReady() || !scripts)
                    return;
                g_started = true;
                reloadAll({}, nullptr);
            }
            tickRaces();
            if (g_frame % kReloadCheckFrames == 0)
                checkHotReload();
            {
                int running = 0; // [sa] F3 Info page (sa_dbgoverlay.cpp)
                for (auto &m : g_mods)
                {
                    m->steps = 0;
                    running += (!m->stopped && m->L && !m->builtin) ? 1 : 0;
                }
                g_runningCount.store(running, std::memory_order_relaxed);
                if (g_frame % 30 == 0)
                {
                    std::vector<ModState> now;
                    for (const auto &m : g_mods)
                        if (!m->builtin && m->why != "no scripts/main.lua") // nothing was started: the mod has helper files only
                            now.push_back({m->name, m->stopped, m->stopped ? m->why.substr(0, m->why.find('\n')) : std::string()});
                    std::lock_guard<std::mutex> lock(g_stateMutex);
                    if (!(now == g_states))
                        g_states = std::move(now), ++g_stateRev;
                }
            }

            const std::vector<net::News> news = net::takeNews();
            tickModes(news);
            if (g_mods.empty())
                return; // nobody listens
            // key presses (edges since the last frame)
            std::vector<int> pressed, released; // [sa] 0.3: released = the "key_up" event
            const auto &codes = keyCodes();
            if (g_keyPrev.size() < static_cast<size_t>(platform::KEY_COUNT))
                g_keyPrev.assign(platform::KEY_COUNT, 0);
            for (int k : codes)
            {
                const bool down = ps2control::keyDown(k);
                if (down && !g_keyPrev[k] && keysForGame(k))
                    pressed.push_back(k);
                else if (!down && g_keyPrev[k] && keysForGame(k))
                    released.push_back(k);
                g_keyPrev[k] = down;
            }

            const bool remap = modkeymap::anyChange(); // [sa] a rule or a press exists: each mod's key events are translated below
            const std::vector<mset::host::Change> setChanges = mset::host::takeChanges(); // from the Settings page and settings.set
            const bool raceMenu = g_raceMenu.exchange(false);
            const bool fightMenu = g_fightMenu.exchange(false);
            bool races = false, fights = false;
            for (auto &m : g_mods)
            {
                if (m->stopped || !m->L)
                    continue;
                if (m->fresh) // its main code runs in its first frame, below
                    m->early.insert(m->early.end(), news.begin(), news.end());
                if (const bool first = m->fresh && g_frame > m->born; first || !m->fresh)
                {
                    m->fresh = false;
                    for (const net::News &n : first ? std::exchange(m->early, {}) : news)
                        dispatchNews(*m, n);
                    if (std::exchange(m->askedFor, false))
                        dispatch(*m, "mode_menu", nullptr);
                }
                if (net::connected() && isRaces(m->name, m->dir))
                {
                    races = true;
                    if (raceMenu)
                        dispatch(*m, "race_menu", nullptr);
                    fights = fights || m->fights;
                    if (fightMenu && m->fights)
                        dispatch(*m, "fight_menu", nullptr);
                }
                for (const mset::host::Change &c : setChanges)
                    if (c.mod == m->name)
                        dispatchSetting(*m, c);
                std::vector<int> mine, mineUp; // [sa] what this mod's handlers get: its own keys, as the player changed them
                const std::vector<int> *pk = &pressed, *rk = &released;
                if (remap)
                {
                    mine = pressed, mineUp = released;
                    modkeymap::luaEvents(m->keymap, m->name, mine, mineUp);
                    pk = &mine, rk = &mineUp;
                }
                for (int k : *pk)
                    dispatch(*m, "key", platform::keyId(k));
                for (int k : *rk)
                    dispatch(*m, "key_up", platform::keyId(k));
                for (const std::string &button : luahud::scriptButtons().take(m->name))
                    dispatch(*m, "hud_button", button.c_str());
                dispatch(*m, "frame", nullptr);
                // run every thread that can run (natives that complete in this frame resume them inside the job queue)
                std::vector<Co *> run;
                for (auto &[id, c] : m->cos)
                {
                    if (c->st == Co::Sleeping && (c->wakeMs ? nowMs() >= c->wakeMs : g_frame >= c->wakeFrame))
                        c->st = Co::Ready;
                    if (c->st == Co::InNative && c->pending)
                        issue(m, *c);
                    if (c->st == Co::Ready)
                        run.push_back(c.get());
                }
                for (Co *c : run)
                    resume(*m, *c);
                // drop finished threads
                for (auto it = m->cos.begin(); it != m->cos.end();)
                {
                    if (it->second->st == Co::Done)
                    {
                        luaL_unref(m->L, LUA_REGISTRYINDEX, it->second->ref);
                        it = m->cos.erase(it);
                    }
                    else
                        ++it;
                }
            }
            g_racesHere = races, g_fightsHere = fights;
        }

        using modscript::once; // answer once, from the game thread or the timer (sa_modscript.h)
    } // namespace

    void hideBlipsForSave()
    {
        if (!g_blipsHidden)
            showBlips(false);
    }
    bool racesHere() { return g_racesHere.load(std::memory_order_relaxed); }
    void openRaceMenu() { g_raceMenu = true; }
    bool fightsHere() { return g_fightsHere.load(std::memory_order_relaxed); }
    void openFightMenu() { g_fightMenu = true; }
    std::vector<ModeRow> modes()
    {
        std::lock_guard<std::mutex> lock(g_modesMutex);
        return g_modeRows;
    }
    void openModeMenu(int32_t id) { g_modeAsked = id; }
    void setRacesFolder(const fs::path &dir) { g_racesDir = dir; }
    int runningCount() { return g_runningCount.load(std::memory_order_relaxed); }
    std::vector<ModState> modStates()
    {
        std::lock_guard<std::mutex> lock(g_stateMutex);
        return g_states;
    }
    uint64_t luaStatesRevision() { return g_stateRev.load(); }

    void install()
    {
        diag::health::add("lua", "Lua mod scripts (SA_LUA=0: off)", sa_env::defaultOn("SA_LUA"));
        if (sa_env::off("SA_LUA"))
            return;
        if (!trainer::guestAvailable()) // (without the mods folder, SA_MODS=0, the races are still there)
            return;
        if (sa_env::isSet("SA_LUA_WATCHDOG_MS"))
            g_watchdogMs = static_cast<uint32_t>(std::max(10, sa_env::intOr("SA_LUA_WATCHDOG_MS", 0)));
        const platform::MemoryInfo memory = platform::memoryInfo();
        g_memLimit = std::max<size_t>(g_memLimit, static_cast<size_t>(memory.totalBytes / (memory.phone ? 16 : 4)));
        if (sa_env::isSet("SA_LUA_MEM_MB"))
            g_memLimit = static_cast<size_t>(std::max(1, sa_env::intOr("SA_LUA_MEM_MB", 0))) << 20;
        trainer::addFrameCallback(tick);
        ps2control::addCommand("lua", [](const std::string &args, ps2control::Reply reply) {
            std::string verb, rest;
            sa_util::splitVerb(args, verb, rest);
            if (verb == "log")
            {
                std::lock_guard<std::mutex> lock(g_logMutex);
                std::string out = "ok";
                for (const auto &[mod, lines] : g_logs)
                    if (rest.empty() || lower(rest) == lower(mod))
                        for (const std::string &l : lines)
                            out += " ;; " + mod + ": " + l;
                return reply(out);
            }
            if (verb == "button") // the middle of a script's button (hud.button, by its id), as `touch down` takes it, and for how many ms it is there
            {
                float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
                uint64_t since = 0;
                touch::screenSize(w, h);
                return reply(w > 0.0f && h > 0.0f && luahud::scriptButtons().middle(rest, x, y, &since)
                                 ? fmt<96>("ok %.5f %.5f %llu", x / w, y / h, static_cast<unsigned long long>(static_cast<uint64_t>(sa_clock::nowMs()) - since))
                                 : "error no such button");
            }
            auto r = once(reply, 8000);
            if (verb == "list")
                return onGame([r] {
                    std::string out = "ok started=" + std::to_string(g_started) + " frame=" + std::to_string(g_frame);
                    for (const auto &m : g_mods)
                        out += fmt<512>(" ;; %s %s threads=%zu natives=%llu errors=%llu mem=%zuKB%s%s", m->name.c_str(), m->stopped ? "stopped" : "running",
                                   m->cos.size(), static_cast<unsigned long long>(m->natives), static_cast<unsigned long long>(m->errors), m->mem >> 10,
                                   m->why.empty() ? "" : " why=", m->why.c_str());
                    r(out);
                });
            if (verb == "reload")
                return onGame([r, rest] {
                    std::string rep;
                    g_started = true;
                    reloadAll(rest, &rep);
                    r("ok reloaded" + (rep.empty() ? std::string(" nothing") : rep));
                });
            if (verb == "exec")
            {
                const size_t sp = rest.find(' ');
                if (sp == std::string::npos)
                    return r("error usage: lua exec MOD CODE");
                const std::string name = rest.substr(0, sp), code = rest.substr(sp + 1);
                return onGame([r, name, code] {
                    auto it = std::find_if(g_mods.begin(), g_mods.end(), [&](const auto &p) { return lower(p->name) == lower(name); });
                    if (it == g_mods.end() || (*it)->stopped || !(*it)->L)
                        return r("error no running mod " + name);
                    Mod &m = **it;
                    if (luaL_loadbufferx(m.L, code.data(), code.size(), "=exec", "t") != LUA_OK)
                    {
                        const std::string e = lua_tostring(m.L, -1);
                        lua_pop(m.L, 1);
                        return r("error " + e);
                    }
                    Co &c = newThread(m, m.L, lua_gettop(m.L), 0, "exec");
                    lua_pop(m.L, 1);
                    c.onFinish = [r](bool ok, const std::string &text) { r((ok ? "ok " : "error ") + text); };
                    resume(m, c);
                });
            }
            r("error usage: lua list | reload [MOD] | log [MOD] | button ID | exec MOD CODE");
        });
    }
}
