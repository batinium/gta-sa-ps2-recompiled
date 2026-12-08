// [sa] See sa_lua.h and docs/MODS.md "Scripts".
#include "game/sa_lua.h"
#include "util/str.h" // sa_util string helpers (trimChars, splitVerb)
#include "util/strfmt.h" // sa_str::fmt
#include "game/sa_modscript.h" // once, keysForGame (shared with the other script host)
#include "game/sa_addr.h" // game addresses (SLUS_209.46)
#include "util/env.h"
#include "util/clock.h" // sa_clock::nowMs // environment switches: the one parser (docs/HELPERS.md)
#include "game/sa_diag.h" // [sa] plugin health (docs/REPORTING.md)
#include "game/sa_guest.h" // [sa] rd8 / rd16s of the guest RAM (weather.get, vehicle.colours)
#include "game/sa_cleo_memshim.h" // [sa] pointerOf: a vehicle handle to its guest address
#include "game/sa_lua_hud.h" // [sa] 0.3: what scripts draw (hud.text / hud.rect / ui.menu / free text)

#include "game/sa_modplaces.h"
#include "game/sa_modsettings_host.h" // [sa] 0.4: the `settings` API (per-mod settings page)
#include "game/sa_mods.h"
#include "game/sa_modmgr.h"
#include "game/sa_script.h"
#include "game/sa_trainer.h"
#include "platform/platform.h"
#include "runtime/ps2_control.h"

extern "C"
{
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
}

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
#include <vector>

namespace fs = std::filesystem;

namespace gtasa::lua
{
    namespace
    {
        using Clock = std::chrono::steady_clock;

        // limits (SA_LUA_WATCHDOG_MS, SA_LUA_MEM_MB)
        uint32_t g_watchdogMs = 250;      // one resume of a script thread, without yielding
        size_t g_memLimit = 64u << 20;    // per mod
        constexpr int kStepsPerFrame = 512; // resumes per mod per frame (natives that finish in the same frame resume at once)
        constexpr size_t kMaxFileBytes = 1u << 20;
        constexpr int kReloadCheckFrames = 30;

        using sa_str::fmt; // printf into a std::string (util/strfmt.h); fmt<512>: this file's old buffer, longer text is cut as before
        using sa_util::lower, sa_util::upper; // util/str.h
        uint64_t nowMs()
        {
            static const Clock::time_point t0 = Clock::now();
            return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count());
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
            std::string label;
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
            std::vector<std::pair<char, int32_t>> tracked; // entities it created (released at unload)
        };

        std::vector<std::shared_ptr<Mod>> g_mods; // game thread only
        std::atomic<int> g_runningCount{0};       // [sa] mods whose script runs (updated each game frame)
        uint32_t g_frame = 0;
        bool g_started = false;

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
                    if (std::string(platform::keyName(k)) != "?")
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
                    m[lower(platform::keyName(k))] = k;
                m["shift"] = platform::KEY_LEFT_SHIFT;
                m["ctrl"] = platform::KEY_LEFT_CONTROL;
                m["alt"] = platform::KEY_LEFT_ALT;
                m["return"] = platform::KEY_ENTER;
                m["esc"] = platform::KEY_ESCAPE;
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
            if (ec || size > kMaxFileBytes)
                return false;
            std::ifstream in(p, std::ios::binary);
            if (!in)
                return false;
            out.assign(static_cast<size_t>(size), '\0');
            return static_cast<bool>(in.read(out.data(), static_cast<std::streamsize>(size)));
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
                if (lower(p.extension().string()) != ".lua")
                    continue;
                const std::string rel = p.lexically_relative(dir).generic_string();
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

        void resume(Mod &m, Co &c);
        void issue(const std::shared_ptr<Mod> &m, Co &c);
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
                    return luaL_error(L, "%s", fmt<512>("game.native: command %04X is not in the table; the mod needs permissions=native_any in mod.ini",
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
            co->st = Co::Ready;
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
            lua_pushboolean(L, keysForGame(k) && ps2control::keyDown(k));
            return 1;
        }

        // game._padDown(name): a pad button of the first pad, "up" "down" "left" "right" "cross" "circle" "square" "triangle" "l1" "r1" "start" "select"
        int l_padDown(lua_State *L)
        {
            static const std::unordered_map<std::string, platform::GamepadButton> byName = {
                {"up", platform::GAMEPAD_DPAD_UP},       {"down", platform::GAMEPAD_DPAD_DOWN},       {"left", platform::GAMEPAD_DPAD_LEFT},
                {"right", platform::GAMEPAD_DPAD_RIGHT}, {"cross", platform::GAMEPAD_SOUTH},          {"circle", platform::GAMEPAD_EAST},
                {"square", platform::GAMEPAD_WEST},      {"triangle", platform::GAMEPAD_NORTH},       {"l1", platform::GAMEPAD_LEFT_SHOULDER},
                {"r1", platform::GAMEPAD_RIGHT_SHOULDER}, {"start", platform::GAMEPAD_START},         {"select", platform::GAMEPAD_BACK}};
            const auto it = byName.find(lower(luaL_checkstring(L, 1)));
            if (it == byName.end())
                return luaL_error(L, "pad.down: unknown button '%s'", lua_tostring(L, 1));
            lua_pushboolean(L, keysForGame(0) && platform::gamepadButton(it->second));
            return 1;
        }

        // game._hud(kind, x, y, w, h, size, round, rgba, flags, text): one thing on the HUD this frame (kind 0 text, 1 rect;
        // flags: align | anchor << 2 | shadow << 4). Units: the 640 x 448 space (sa_lua_hud_model.h).
        int l_hud(lua_State *L)
        {
            using namespace luahud;
            Item it;
            it.kind = luaL_checkinteger(L, 1) == 1 ? Item::Rect : Item::Text;
            auto num = [&](int i, float lo, float hi) { return std::clamp(static_cast<float>(luaL_checknumber(L, i)), lo, hi); };
            it.x = num(2, -4000.0f, 4000.0f), it.y = num(3, -4000.0f, 4000.0f), it.w = num(4, 0.0f, 4000.0f), it.h = num(5, 0.0f, 4000.0f);
            it.size = num(6, 0.0f, 400.0f), it.round = num(7, 0.0f, 400.0f);
            const lua_Integer rgba = luaL_checkinteger(L, 8), flags = luaL_checkinteger(L, 9);
            it.r = static_cast<uint8_t>(rgba >> 24), it.g = static_cast<uint8_t>(rgba >> 16), it.b = static_cast<uint8_t>(rgba >> 8), it.a = static_cast<uint8_t>(rgba);
            it.align = static_cast<uint8_t>(std::min<lua_Integer>(2, flags & 3)), it.anchor = static_cast<uint8_t>(std::min<lua_Integer>(2, (flags >> 2) & 3));
            it.shadow = (flags >> 4) & 1;
            if (it.kind == Item::Text)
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

        int l_track(lua_State *L)
        {
            Mod *m = modOf(L);
            const char *kind = luaL_checkstring(L, 1);
            if (m->tracked.size() < 4096)
                m->tracked.emplace_back(kind[0], static_cast<int32_t>(luaL_checkinteger(L, 2)));
            return 0;
        }

        int l_frame(lua_State *L) { return lua_pushinteger(L, g_frame), 1; }
        int l_ms(lua_State *L) { return lua_pushinteger(L, static_cast<lua_Integer>(nowMs())), 1; }
        int l_clock(lua_State *L) { return lua_pushnumber(L, static_cast<lua_Number>(nowMs()) / 1000.0), 1; }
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
            const fs::path p = m->dir / "scripts" / fs::u8path(name + ".lua");
            if (!readFile(p, text))
                return luaL_error(L, "require: scripts/%s.lua not found", name.c_str());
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
        // fs.list([dir]): the names in a folder of the mod (sorted; a folder's name ends with "/"; up to 500)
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
            for (fs::directory_iterator it(m->dir / fs::u8path(rel), ec), end; !ec && it != end && names.size() < 500; it.increment(ec))
                names.push_back(it->path().filename().string() + (it->is_directory(ec) ? "/" : ""));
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
            if (len > kMaxFileBytes)
                return luaL_error(L, "fs.write: over 1 MB");
            const fs::path p = m->dir / fs::u8path(rel);
            std::error_code ec;
            fs::create_directories(p.parent_path(), ec);
            size_t files = 0;
            for (fs::recursive_directory_iterator it(m->dir / "save", ec), end; !ec && it != end; it.increment(ec))
                files += it->is_regular_file(ec);
            if (files >= 64 && !fs::exists(p, ec))
                return luaL_error(L, "fs.write: save/ holds 64 files already");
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
            setFns(L, "game", {{"native", l_native}, {"frame", l_frame}, {"ms", l_ms}, {"_toast", l_toast}, {"_keydown", l_keydown}, {"_padDown", l_padDown}, {"_hud", l_hud}, {"_say", l_say}, {"_weather", l_weather},
                          {"_vehColours", l_vehColours}, {"_lock", l_lock}, {"_track", l_track}, {"_setReg", l_setReg}, {"_setGet", l_setGet}, {"_setSet", l_setSet}});
            lua_getglobal(L, "game");
            lua_pushlightuserdata(L, &g_frame); // any unique pointer: game.OUT marks an output operand
            lua_setfield(L, -2, "OUT");
            lua_pushstring(L, "0.5");
            lua_setfield(L, -2, "api");
            lua_pop(L, 1);
            lua_newtable(L);
            lua_pushstring(L, m.name.c_str());
            lua_setfield(L, -2, "name");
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
                logLine(m.name, "error in " + c.label + ": " + text);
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
                const int st = lua_resume(c.th, m.L, nargs, &nres);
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
                const auto *cmd = commandByName(kind == 'v' ? "MARK_CAR_AS_NO_LONGER_NEEDED" : "MARK_CHAR_AS_NO_LONGER_NEEDED");
                if (cmd)
                    script::call(cmd->id, {script::Arg::integer(h)}, [](const script::Result &) {});
            }
            m->tracked.clear();
            if (m->controlLocked)
                script::call(0x01B4, {script::Arg::integer(0), script::Arg::integer(1)}, [](const script::Result &) {}); // SET_PLAYER_CONTROL on
            m->controlLocked = false;
            m->stopped = true;
            luahud::scriptHudModel().drop(m->name);
        }

        std::shared_ptr<Mod> load(const std::string &name, const fs::path &dir)
        {
            auto m = std::make_shared<Mod>();
            m->name = name;
            m->dir = dir;
            m->sig = signature(dir);
            for (const std::string &line : [&] {
                     std::vector<std::string> v;
                     std::ifstream in(dir / "mod.ini");
                     std::string l;
                     while (std::getline(in, l))
                         v.push_back(lower(l));
                     return v;
                 }())
                if (line.rfind("permissions", 0) == 0 && line.find("native_any") != std::string::npos)
                    m->anyNative = true;
            std::string text, why;
            const fs::path main = dir / "scripts" / "main.lua";
            if (!readFile(main, text))
            {
                m->stopped = true;
                m->why = "no scripts/main.lua";
                return m;
            }
            if (!openState(*m, why))
            {
                stopMod(*m, why);
                return m;
            }
            if (luaL_loadbufferx(m->L, text.data(), text.size(), ("@" + name + "/scripts/main.lua").c_str(), "t") != LUA_OK)
            {
                stopMod(*m, lua_tostring(m->L, -1));
                return m;
            }
            const int fn = lua_gettop(m->L);
            newThread(*m, m->L, fn, 0, "main");
            lua_settop(m->L, 0);
            logLine(name, "loaded" + std::string(m->anyNative ? " (native_any)" : ""));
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
            for (auto &p : g_mods)
                if (std::none_of(next.begin(), next.end(), [&](const auto &q) { return q == p; }) && p->L)
                    unload(p);
            g_mods = std::move(next);
        }

        void checkHotReload()
        {
            for (auto &m : g_mods)
            {
                const std::string sig = signature(m->dir);
                if (sig == m->sig)
                    continue;
                const std::string name = m->name;
                const fs::path dir = m->dir;
                unload(m);
                m = load(name, dir);
                logLine(name, "reloaded (a script file changed)");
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
                logLine(m.name, std::string("dispatch ") + event + ": " + lua_tostring(L, -1));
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

        std::vector<uint8_t> g_keyPrev; // previous key state by code

        // ---- once per game frame (game thread) ----
        void tick()
        {
            ++g_frame;
            luahud::setFrame(g_frame);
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
            if (g_frame % kReloadCheckFrames == 0)
                checkHotReload();
            {
                int running = 0; // [sa] F3 Info page (sa_dbgoverlay.cpp)
                for (auto &m : g_mods)
                {
                    m->steps = 0;
                    running += (!m->stopped && m->L) ? 1 : 0;
                }
                g_runningCount.store(running, std::memory_order_relaxed);
            }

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

            const std::vector<mset::host::Change> setChanges = mset::host::takeChanges(); // from the Settings page and settings.set
            for (auto &m : g_mods)
            {
                if (m->stopped || !m->L)
                    continue;
                for (const mset::host::Change &c : setChanges)
                    if (c.mod == m->name)
                        dispatchSetting(*m, c);
                for (int k : pressed)
                    dispatch(*m, "key", platform::keyName(k));
                for (int k : released)
                    dispatch(*m, "key_up", platform::keyName(k));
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
        }

        using modscript::once; // answer once, from the game thread or the timer (sa_modscript.h)
    } // namespace

    int runningCount() { return g_runningCount.load(std::memory_order_relaxed); }

    void install()
    {
        diag::health::add("lua", "Lua mod scripts (SA_LUA=0: off)", sa_env::defaultOn("SA_LUA"));
        if (sa_env::off("SA_LUA"))
            return;
        if (!trainer::guestAvailable() || !mods::current())
            return;
        if (sa_env::isSet("SA_LUA_WATCHDOG_MS"))
            g_watchdogMs = static_cast<uint32_t>(std::max(10, sa_env::intOr("SA_LUA_WATCHDOG_MS", 0)));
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
            r("error usage: lua list | reload [MOD] | log [MOD] | exec MOD CODE");
        });
    }
}
