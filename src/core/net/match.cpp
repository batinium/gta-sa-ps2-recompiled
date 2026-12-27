// [bully] See match.h.
#include "core/net/match.h"

#include "ui/gametext.h"

extern "C"
{
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
}

#include <cmath>
#include <cstdio>
#include <cstring>

namespace core::net
{
    namespace
    {
        // The texts of the rules (rules/race.lua, fight.lua, track.lua, host.lua), here for tools/i18n.py. tests/net/match_test.cpp: none is missing
        [[maybe_unused]] const char *const kTexts[] = {
            TR_NOOP("You"), TR_NOOP("Player %d"), TR_NOOP("not now"), TR_NOOP("gave up"), TR_NOOP("too late"), TR_NOOP("left"),
            TR_NOOP("%s does not join"), TR_NOOP("%s is out: %s"), TR_NOOP("%s finished: %s"),
            TR_NOOP("The race is off"), TR_NOOP("You are not in the race any more"), TR_NOOP("The race did not start"), TR_NOOP("The race began without you"),
            TR_NOOP("%s stopped the race"), TR_NOOP("Whoever made the race has left"), TR_NOOP("The connection ended: no race"), TR_NOOP("The connection ended: you go on alone"),
            TR_NOOP("Nobody else has the race mod: you drive alone"),
            TR_NOOP("no start line"), TR_NOOP("no checkpoints"), TR_NOOP("too many checkpoints"), TR_NOOP("a checkpoint is off the map"),
            TR_NOOP("the number of laps is wrong"), TR_NOOP("it is too short"), TR_NOOP("it is too close"),
            TR_NOOP("First to %d rounds"), TR_NOOP("There is nobody to fight"), TR_NOOP("Nobody joins: no fight"), TR_NOOP("The fight is off"),
            TR_NOOP("You are not in the fight any more"), TR_NOOP("The fight did not start"), TR_NOOP("The fight is over"), TR_NOOP("The fight began without you"),
            TR_NOOP("%s ended the fight"), TR_NOOP("%s leaves the fight"), TR_NOOP("%s joins the fight"), TR_NOOP("Whoever made the fight has left"),
            TR_NOOP("The connection ended: the fight is over"), TR_NOOP("The connection ended: no fight"),
        };

        void pushString(lua_State *L, const std::string &s) { lua_pushlstring(L, s.data(), s.size()); }
        double numberField(lua_State *L, const char *key, double none = 0.0)
        {
            lua_getfield(L, -1, key);
            const double v = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : none;
            return lua_pop(L, 1), v;
        }
        int whole(lua_State *L, const char *key, int none = 0) { return static_cast<int>(numberField(L, key, none)); }
        bool truth(lua_State *L, const char *key)
        {
            lua_getfield(L, -1, key);
            const bool v = lua_toboolean(L, -1) != 0;
            return lua_pop(L, 1), v;
        }
        std::string stringField(lua_State *L, const char *key)
        {
            lua_getfield(L, -1, key);
            const std::string v = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "";
            return lua_pop(L, 1), v;
        }
        Match::Point pointHere(lua_State *L) { return {static_cast<float>(numberField(L, "x")), static_cast<float>(numberField(L, "y")), static_cast<float>(numberField(L, "z"))}; }
        bool point(lua_State *L, const char *key, Match::Point &out)
        {
            lua_getfield(L, -1, key);
            const bool is = lua_istable(L, -1);
            if (is)
                out = pointHere(L);
            return lua_pop(L, 1), is;
        }
        Match::Phase phaseNamed(const std::string &name)
        {
            static const std::pair<const char *, Match::Phase> all[] = {
                {"asking", Match::Phase::Asking}, {"asked", Match::Phase::Asked}, {"joined", Match::Phase::Joined}, {"placing", Match::Phase::Placing}, {"ready", Match::Phase::Ready},
                {"countdown", Match::Phase::Countdown}, {"racing", Match::Phase::Playing}, {"fighting", Match::Phase::Playing}, {"finished", Match::Phase::Over}, {"over", Match::Phase::Over}};
            for (const auto &[n, p] : all)
                if (name == n)
                    return p;
            return Match::Phase::Free;
        }
    }

    // what host.lua calls; the Match is the upvalue
    struct Match::Hooks
    {
        static Match &of(lua_State *L) { return *static_cast<Match *>(lua_touserdata(L, lua_upvalueindex(1))); }
        static int file(lua_State *L)
        {
            const char *name = luaL_checkstring(L, 1);
            for (const RuleFile *f = kRuleFiles; f->name; ++f)
                if (!std::strcmp(f->name, name))
                    return lua_pushstring(L, f->text), 1;
            return 0;
        }
        static int ms(lua_State *L) { return lua_pushinteger(L, of(L).m_heard ? of(L).m_heard : of(L).m_host.ms()), 1; }
        static int own(lua_State *L)
        {
            const int n = of(L).m_host.own();
            return n > 0 ? (lua_pushinteger(L, n), 1) : 0;
        }
        static int name(lua_State *L)
        {
            const std::string s = of(L).m_host.name(static_cast<int>(luaL_checkinteger(L, 1)));
            return s.empty() ? 0 : (pushString(L, s), 1);
        }
        static int place(lua_State *L)
        {
            float x = 0.0f, y = 0.0f;
            if (!of(L).m_host.place(static_cast<int>(luaL_checkinteger(L, 1)), x, y))
                return 0;
            return lua_pushnumber(L, x), lua_pushnumber(L, y), 2;
        }
        static int say(lua_State *L) { return of(L).m_host.say(luaL_checkstring(L, 1)), 0; }
        static int tr(lua_State *L) { return pushString(L, of(L).m_host.text(luaL_checkstring(L, 1))), 1; }
        static int log(lua_State *L) { return std::fprintf(stderr, "[net] match: %s\n", luaL_checkstring(L, 1)), 0; }
        static int busy(lua_State *L) { return lua_pushboolean(L, of(L).m_host.busy()), 1; }
        // _send(channel, to, what, ...)
        static int send(lua_State *L)
        {
            Match &m = of(L);
            const lua_Integer channel = luaL_checkinteger(L, 1), to = luaL_checkinteger(L, 2);
            const int count = lua_gettop(L) - 2; // `what` is the first value
            if (channel < 1 || channel > kChannels || to < 0 || to > sa_net::kMaxPlayers || count < 1 || count > sa_net::kMaxEventValues)
                return luaL_error(L, "a message that cannot be sent");
            sa_net::ModEvent e;
            e.id = m.m_host.firstEvent + static_cast<uint32_t>(channel - 1);
            e.to = to ? static_cast<uint8_t>(to - 1) : sa_net::kToAll;
            e.count = static_cast<uint8_t>(count);
            for (int i = 0; i < count; ++i)
            {
                if (lua_isinteger(L, i + 3))
                {
                    e.whole = static_cast<uint16_t>(e.whole | 1u << i);
                    e.value[i] = static_cast<uint32_t>(static_cast<int32_t>(lua_tointeger(L, i + 3)));
                    continue;
                }
                const float f = static_cast<float>(luaL_checknumber(L, i + 3));
                if (!std::isfinite(f))
                    return luaL_error(L, "a number that is not finite");
                std::memcpy(&e.value[i], &f, sizeof(f));
            }
            return lua_pushboolean(L, m.m_host.send(e)), 1;
        }
    };

    Match::Match(Host host, const Setup &setup) : m_host(std::move(host))
    {
        lua_State *L = m_lua = luaL_newstate();
        const std::pair<const char *, lua_CFunction> libraries[] = {{LUA_GNAME, luaopen_base}, {LUA_TABLIBNAME, luaopen_table}, {LUA_STRLIBNAME, luaopen_string}, {LUA_MATHLIBNAME, luaopen_math}};
        for (const auto &[name, open] : libraries)
            luaL_requiref(L, name, open, 1), lua_pop(L, 1);
        const std::pair<const char *, lua_CFunction> hooks[] = {{"_file", Hooks::file}, {"_ms", Hooks::ms}, {"_own", Hooks::own}, {"_name", Hooks::name}, {"_at", Hooks::place},
                                                              {"_say", Hooks::say}, {"_tr", Hooks::tr}, {"_log", Hooks::log}, {"_busy", Hooks::busy}, {"_send", Hooks::send}};
        for (const auto &[name, fn] : hooks)
            lua_pushlightuserdata(L, this), lua_pushcclosure(L, fn, 1), lua_setglobal(L, name);
        const char *main = "";
        for (const RuleFile *f = kRuleFiles; f->name; ++f)
            if (!std::strcmp(f->name, "host"))
                main = f->text;
        if (luaL_loadbufferx(L, main, std::strlen(main), "@host.lua", "t") != LUA_OK || lua_pcall(L, 0, 1, 0) != LUA_OK || !lua_istable(L, -1))
        {
            m_error = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "the rules are missing";
            std::fprintf(stderr, "[net] match: %s\n", m_error.c_str());
            lua_close(L), m_lua = nullptr;
            return;
        }
        m_rules = luaL_ref(L, LUA_REGISTRYINDEX);
        for (const Vehicle &v : setup.vehicles)
            push("vehicle"), lua_pushinteger(L, v.model), lua_pushstring(L, v.name), call("vehicle", 2, 0);
        for (const auto &[code, model] : setup.fixed)
            push("fixed"), lua_pushinteger(L, code), lua_pushinteger(L, model), call("fixed", 2, 0);
        push("spacing"), lua_pushnumber(L, setup.side), lua_pushnumber(L, setup.row), call("spacing", 2, 0);
        push("goals");
        for (int n : setup.goals)
            lua_pushinteger(L, n);
        call("goals", static_cast<int>(setup.goals.size()), 0);
        push("arms");
        for (const char *name : setup.arms)
            lua_pushstring(L, name);
        call("arms", static_cast<int>(setup.arms.size()), 0);
    }
    Match::~Match()
    {
        if (m_lua)
            lua_close(m_lua);
    }

    void Match::push(const char *function)
    {
        if (!m_lua)
            return;
        luaL_checkstack(m_lua, 200, nullptr); // a course is up to 60 points
        lua_rawgeti(m_lua, LUA_REGISTRYINDEX, m_rules);
        lua_getfield(m_lua, -1, function);
        lua_remove(m_lua, -2);
    }
    // a mistake (or a message with nonsense in it) ends the call and nothing else
    bool Match::call(const char *function, int arguments, int results)
    {
        if (!m_lua)
            return false;
        if (lua_pcall(m_lua, arguments, results, 0) == LUA_OK)
            return true;
        const char *why = lua_tostring(m_lua, -1);
        m_error = std::string(function) + ": " + (why ? why : "?");
        std::fprintf(stderr, "[net] match: %s\n", m_error.c_str());
        lua_pop(m_lua, 1);
        return false;
    }

// a call without an answer: nothing at all when the rules could not be loaded
#define MATCH_CALL(name, count, ...)                                                                                                                 \
    do                                                                                                                                               \
    {                                                                                                                                                \
        lua_State *const L = m_lua;                                                                                                                  \
        if (!L)                                                                                                                                      \
            break;                                                                                                                                   \
        push(name);                                                                                                                                  \
        __VA_ARGS__;                                                                                                                                 \
        call(name, count, 0);                                                                                                                        \
    } while (0)

    void Match::connected() { MATCH_CALL("connected", 1, lua_pushinteger(L, m_host.own())); }
    void Match::joined() { MATCH_CALL("hello", 0, (void)0); }
    void Match::left(int player) { MATCH_CALL("left", 1, lua_pushinteger(L, player)); }
    void Match::disconnected(int own) { MATCH_CALL("disconnected", 1, lua_pushinteger(L, own)); }
    void Match::tick() { MATCH_CALL("tick", 0, (void)0); }
    void Match::answer(bool yes) { MATCH_CALL("answer", 1, lua_pushboolean(L, yes)); }
    void Match::startNow() { MATCH_CALL("start_now", 0, (void)0); }
    void Match::giveUp() { MATCH_CALL("give_up", 0, (void)0); }
    void Match::leave() { MATCH_CALL("leave", 0, (void)0); }
    void Match::inPlace() { MATCH_CALL("in_place", 0, (void)0); }
    void Match::down(int by) { MATCH_CALL("down", 1, lua_pushinteger(L, by)); }
    void Match::chooseVehicle(int model) { MATCH_CALL("choose", 1, lua_pushinteger(L, model)); }
#undef MATCH_CALL

    void Match::receive(const sa_net::ModEvent &e)
    {
        if (!m_lua || e.id < m_host.firstEvent || e.id >= m_host.firstEvent + kChannels || e.count < 1 || !(e.whole & 1) || !sa_net::validEvent(e))
            return;
        push("receive");
        lua_pushinteger(m_lua, static_cast<lua_Integer>(e.id - m_host.firstEvent) + 1);
        lua_pushinteger(m_lua, static_cast<int32_t>(e.value[0]));
        lua_pushinteger(m_lua, e.from + 1);
        for (int i = 1; i < e.count; ++i)
            e.whole >> i & 1 ? lua_pushinteger(m_lua, static_cast<int32_t>(e.value[i])) : lua_pushnumber(m_lua, static_cast<double>(e.real(i)));
        m_heard = static_cast<int64_t>(e.came);
        call("receive", 2 + e.count, 0);
        m_heard = 0;
    }

    bool Match::passed()
    {
        if (push("passed"); !call("passed", 0, 1))
            return false;
        const bool finish = lua_toboolean(m_lua, -1) != 0;
        return lua_pop(m_lua, 1), finish;
    }
    std::string Match::race(const Course &c)
    {
        if (!m_lua || c.points.size() > 60)
            return m_host.text("too many checkpoints");
        push("race");
        lua_pushinteger(m_lua, c.code), lua_pushinteger(m_lua, c.laps);
        const auto point = [&](const Point &p) { lua_pushnumber(m_lua, p.x), lua_pushnumber(m_lua, p.y), lua_pushnumber(m_lua, p.z); };
        point(c.start), lua_pushnumber(m_lua, c.heading);
        for (const Point &p : c.points)
            point(p);
        if (!call("race", 6 + 3 * static_cast<int>(c.points.size()), 1))
            return m_error;
        const std::string why = lua_type(m_lua, -1) == LUA_TSTRING ? lua_tostring(m_lua, -1) : "";
        return lua_pop(m_lua, 1), why;
    }
    std::string Match::fight(int goal, int arms, const Point &middle)
    {
        if (!m_lua)
            return m_error;
        push("fight");
        lua_pushinteger(m_lua, goal), lua_pushinteger(m_lua, arms), lua_pushnumber(m_lua, middle.x), lua_pushnumber(m_lua, middle.y), lua_pushnumber(m_lua, middle.z);
        if (!call("fight", 5, 1))
            return m_error;
        const std::string why = lua_type(m_lua, -1) == LUA_TSTRING ? lua_tostring(m_lua, -1) : "";
        return lua_pop(m_lua, 1), why;
    }

    const Match::View &Match::view()
    {
        m_view = {};
        lua_State *L = m_lua;
        if (push("look"); !call("look", 0, 1))
            return m_view;
        if (!lua_istable(L, -1))
            return lua_pop(L, 1), m_view;
        View &v = m_view;
        v.phase = phaseNamed(stringField(L, "phase"));
        v.race = truth(L, "race"), v.mine = truth(L, "mine"), v.over = truth(L, "over"), v.bound = truth(L, "bound"), v.draw = truth(L, "draw");
        v.owner = whole(L, "owner"), v.me = whole(L, "me"), v.id = whole(L, "id");
        v.now = static_cast<int64_t>(numberField(L, "now")), v.goAt = static_cast<int64_t>(numberField(L, "go_at", -1)), v.left = static_cast<int64_t>(numberField(L, "left"));
        v.lastCall = static_cast<int64_t>(numberField(L, "last_call", -1));
        v.place = pointHere(L), v.heading = static_cast<float>(numberField(L, "h"));
        v.code = whole(L, "code"), v.laps = whole(L, "laps", 1), v.vehicle = whole(L, "vehicle"), v.total = whole(L, "total"), v.length = static_cast<float>(numberField(L, "length"));
        v.hasNext = point(L, "next", v.next), v.hasBehind = point(L, "behind", v.behind), v.hasAfter = point(L, "after", v.after);
        v.goal = whole(L, "goal"), v.rounds = whole(L, "rounds"), v.arms = whole(L, "arms");
        lua_getfield(L, -1, "people");
        for (lua_Integer i = 1; lua_istable(L, -1) && i <= sa_net::kMaxPlayers; ++i)
        {
            lua_geti(L, -1, i);
            const bool is = lua_istable(L, -1);
            if (is)
            {
                Person p;
                p.id = whole(L, "id"), p.slot = whole(L, "slot"), p.passed = whole(L, "passed"), p.kills = whole(L, "kills"), p.deaths = whole(L, "deaths");
                p.time = numberField(L, "time", -1.0), p.ready = truth(L, "ready"), p.waiting = truth(L, "waiting");
                p.name = stringField(L, "name"), p.out = stringField(L, "out");
                v.people.push_back(std::move(p));
            }
            lua_pop(L, 1);
            if (!is)
                break;
        }
        return lua_pop(L, 2), m_view;
    }
}
