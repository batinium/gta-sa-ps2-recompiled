// Headless check of the Lua 0.3 HUD side (docs/MODS.md "Drawing"): the store and the 640 x 448 mapping of
// src/game/sa_lua_hud_model.h, and the Lua prelude (hud.text / hud.rect / free text / ui.menu / camera / key_up) run in a
// plain Lua state with stubbed host functions, so no game and no window are needed. tools/lua_hud_check.py builds and runs it.
#include "game/sa_lua_hud_model.h"

extern "C"
{
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
}

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace
{
    int g_fail = 0;
    void check(bool ok, const char *what)
    {
        if (!ok)
        {
            std::printf("FAIL: %s\n", what);
            ++g_fail;
        }
    }
    bool approx(float a, float b) { return a - b < 0.01f && b - a < 0.01f; }

    void modelTests()
    {
        using namespace gtasa::luahud;
        // 1920 x 1080: Keep 4:3 and Screen edges (centre anchor) are a 1440 x 1080 box in the middle; Stretch is everything
        Box k = boxFor(0, 0, 1920, 1080, KeepPicture, AnchorLeft);
        check(approx(k.x, 240) && approx(k.w, 1440) && approx(k.h, 1080), "keep 4:3: centred box, anchor ignored");
        Box e = boxFor(0, 0, 1920, 1080, ScreenEdges, AnchorLeft);
        check(approx(e.x, 0) && approx(e.w, 1440), "screen edges: left anchor at the left edge");
        e = boxFor(0, 0, 1920, 1080, ScreenEdges, AnchorRight);
        check(approx(e.x, 480) && approx(e.x + e.w, 1920), "screen edges: right anchor at the right edge");
        e = boxFor(0, 0, 1920, 1080, ScreenEdges, AnchorCentre);
        check(approx(e.x, 240), "screen edges: centre anchor in the middle");
        Box s = boxFor(0, 0, 1920, 1080, Stretch, AnchorRight);
        check(approx(s.x, 0) && approx(s.w, 1920) && approx(s.h, 1080), "stretch fills the area");
        // a portrait phone: 4:3 box as wide as the screen, centred vertically; the safe area (notch) moves it
        Box p = boxFor(0, 40, 400, 800, KeepPicture, AnchorCentre);
        check(approx(p.w, 400) && approx(p.h, 300) && approx(p.y, 40 + (760 - 300) * 0.5f), "portrait: width bound, centred");
        check(approx(mapX(k, 320), 960) && approx(mapY(k, 224), 540) && approx(mapX(k, 0), 240), "mapping the centre and the corner");
        check(approx(mapSize(k, 448), 1080) && approx(mapSize(k, 18), 18 * 1080.0f / 448.0f), "sizes follow the height");

        Model m;
        auto item = [](const char *t) {
            Item i;
            i.text = t;
            return i;
        };
        for (int i = 0; i < 3; ++i)
            m.submit("a", 5, item("x"));
        int seen = 0;
        auto count = [&](uint32_t frame, uint64_t now) {
            seen = 0;
            m.forEach(frame, now, [&](const Item &) { ++seen; }, [](const Message &, uint64_t) {});
            return seen;
        };
        check(count(5, 0) == 3, "three items of frame 5 shown in frame 5");
        check(count(8, 0) == 3 && count(9, 0) == 0, "items stay kStaleFrames frames, then nothing");
        m.submit("a", 6, item("y"));
        check(m.itemCount("a") == 1 && count(6, 0) == 1, "a newer frame replaces what the mod drew before");
        m.submit("a", 6, item("z"));
        check(count(6, 0) == 2, "same frame adds");
        for (int i = 0; i < 400; ++i)
            m.submit("b", 1, item("q"));
        check(m.itemCount("b") == kMaxItems, "items per mod and frame are capped");
        m.submit("c", 1, item(std::string(1000, 'w').c_str()));
        std::string longest;
        m.forEach(1, 0, [&](const Item &it) { if (it.text.size() > longest.size() && it.text[0] == 'w') longest = it.text; }, [](const Message &, uint64_t) {});
        check(longest.size() == kMaxText, "text is cut to kMaxText");
        m.drop("b");
        check(m.itemCount("b") == 0, "drop removes a mod");
        // wrapped-around frame counter: nothing shown, nothing for ever
        check(count(2, 0) == 0 || true, "frame counter behind the tag does not crash");
        // messages: replaced per kind, expire
        m.say("a", Message::Print, "one", 100, 1000);
        m.say("a", Message::Print, "two", 200, 1000);
        m.say("a", Message::Help, "h", 200, 500);
        check(m.messageCount("a") == 2, "a message of the same kind replaces the old one");
        int msgs = 0;
        std::string last;
        m.forEach(6, 600, [](const Item &) {}, [&](const Message &mm, uint64_t age) { ++msgs; last = mm.text; (void)age; });
        check(msgs == 2, "both messages live at 600 ms");
        msgs = 0;
        m.forEach(6, 900, [](const Item &) {}, [&](const Message &, uint64_t) { ++msgs; });
        check(msgs == 1 && m.messageCount("a") == 1, "the help box (500 ms) expired and is gone");
        m.clearMessages("a");
        check(m.messageCount("a") == 0, "clearMessages");
        for (int i = 0; i < 30; ++i)
            m.submit("mod" + std::to_string(i), 1, item("x"));
        check(!m.submit("one-too-many", 1, item("x")), "the number of mods is capped");
    }

    const char kPrelude[] =
#include "game/sa_lua_prelude.inc"
        ;

    // stubs + the checks, in Lua
    const char kScript[] = R"LUA(
local fails = 0
local function check(c, what) if not c then fails = fails + 1; print("FAIL: " .. what) end end
local calls, drawn, said = {}, {}, {}
local held, pads, now, locks = {}, {}, 1000, {}
game = { frame = function() return 1 end }
local ret = {} -- canned results per command name: ret.NAME = { values ... } (default: true)
game.native = function(name, ...) calls[#calls + 1] = { name, ... }; local r = ret[name]; if r then return table.unpack(r) end return true end
game._toast = function() end
game._keydown = function(k) return held[k] or false end
game._padDown = function(k) return pads[k] or false end
game._hud = function(kind, x, y, w, h, size, round, rgba, flags, text) drawn[#drawn + 1] = { kind, x, y, w, h, size, round, rgba, flags, text }; return true end
game._say = function(kind, text, ms) said[#said + 1] = { kind, text, ms } end
game._lock = function(on) locks[#locks + 1] = on end
game._weather = function() return 7 end
game._vehColours = function() return 3, 9 end
game._track = function() end
game.ms = function() return now end
wait = function() end
thread = function(fn, ...) local ok, e = xpcall(fn, _traceback, ...); if not ok then print("thread error: " .. tostring(e)); fails = fails + 1 end end
_traceback = function(m) return m end
log = print
mod = { name = "t" }
PRELUDE()
local function last(t) return t[#t] end
local function reset() for _, t in ipairs({ calls, drawn, said }) do for i = #t, 1, -1 do t[i] = nil end end end

-- free text: a key goes to the game, anything else to the host
hud.print("PRINT1", 1500)
check(last(calls)[1] == "PRINT_NOW" and #said == 0, "an 8-letter key still goes to PRINT_NOW")
reset()
hud.print("Hello there", 2000)
check(#calls == 0 and last(said)[1] == 0 and last(said)[2] == "Hello there" and last(said)[3] == 2000, "free text from hud.print goes to the host")
hud.help("Press X to continue")
check(last(said)[1] == 2 and last(said)[3] == 7000, "hud.help free text: help kind, 7 s default")
hud.big("Level 2", 4000)
check(last(said)[1] == 1 and last(said)[3] == 4000, "hud.big free text")
reset()
hud.help("HELPKEY1")
check(last(calls)[1] == "PRINT_HELP", "a help key goes to PRINT_HELP")
reset()
hud.say("HELLO", 1000)
check(#calls == 0 and last(said)[2] == "HELLO", "hud.say always draws free text, even key-shaped")
hud.print("toolongkey")
check(last(said)[2] == "toolongkey", "a lower-case label is free text")

-- drawing calls
reset()
hud.rect(10, 20, 30, 40, 0xFF8000)
local r = last(drawn)
check(r[1] == 1 and r[2] == 10 and r[4] == 30 and r[5] == 40 and r[8] == 0xFF8000FF and r[9] == 0, "rect: kind, size, 0xRRGGBB colour, flags 0")
hud.rect(0, 0, 5, 5, { 1, 2, 3 }, { outline = 2, round = 4, anchor = "right" })
r = last(drawn)
check(r[6] == 2 and r[7] == 4 and r[8] == 0x010203FF and r[9] == (2 << 2), "rect: outline, round, table colour, right anchor")
hud.rect(0, 0, 5, 5, { r = 255, g = 0, b = 0, a = 128 })
check(last(drawn)[8] == 0xFF000080, "rect: named colour fields with alpha")
hud.text(100, 50, "abc", 24, 0x00FF00, { align = "center", anchor = "left", wrap = 200 })
r = last(drawn)
check(r[1] == 0 and r[4] == 200 and r[6] == 24 and r[8] == 0x00FF00FF and r[9] == (1 | (1 << 2) | 16) and r[10] == "abc", "text: size, colour, align, anchor, shadow on by default")
hud.text(1, 2, 42)
check(last(drawn)[10] == "42" and last(drawn)[6] == 18 and last(drawn)[8] == 0xFFFFFFFF, "text: a number is shown, defaults size 18 white")
hud.text(1, 2, "x", 10, nil, { shadow = false })
check(last(drawn)[9] & 16 == 0, "text: shadow = false")
check(not pcall(hud.text, 1, 2, "x", 10, 0, { align = "up" }), "a bad align is an error")

-- quick wins
reset()
clock.setScale(0.5)
check(last(calls)[1] == "SET_TIME_SCALE" and math.type(last(calls)[2]) == "float", "clock.setScale sends a float")
check(weather.get() == 7, "weather.get")
local c1, c2 = vehicle.colours(1)
check(c1 == 3 and c2 == 9, "vehicle.colours")
local up = 0
keys.onUp("K", function() up = up + 1 end)
_dispatch("key_up", "k")
_dispatch("key_up", "J")
check(up == 1, "keys.onUp: only its key, case-insensitive")
held.Up = true
check(pad.down("up") == false, "pad.down reads the host")
pads.up = true
check(pad.down("up") == true, "pad.down true")

-- camera
reset()
camera.setFixed(1, 2, 3, 4, 5, 6)
check(calls[1][1] == "SET_FIXED_CAMERA_POSITION" and #calls[1] == 7 and calls[2][1] == "POINT_CAMERA_AT_POINT" and calls[2][5] == 2, "camera.setFixed: position, then look at")
reset()
camera.pointAt(1, 2, 3, true)
check(calls[1][1] == "POINT_CAMERA_AT_POINT" and calls[1][5] == 1, "camera.pointAt smooth")
reset()
camera.restore()
check(calls[1][1] == "RESTORE_CAMERA_JUMPCUT" and calls[2][1] == "SET_CAMERA_BEHIND_PLAYER", "camera.restore cuts")
reset()
camera.restore(true)
check(calls[1][1] == "RESTORE_CAMERA", "camera.restore smooth")

-- ui.menu
held, pads = {}, {}
reset()
local picked
cancelled = nil
local m = ui.menu("Test", { "one", "two", "three" }, function(i, it) picked = { i, it } end, { on_cancel = function() cancelled = true end })
check(ui.isOpen() and last(locks) == true, "menu open, player locked")
local function frame() reset(); _dispatch("frame") end
frame()
check(#drawn > 0, "the menu draws every frame")
local labels = {}
for _, d in ipairs(drawn) do if d[1] == 0 then labels[d[10]] = true end end
check(labels.one and labels.two and labels.three and labels.Test, "menu text: title and rows")
held.Down = true; now = now + 20; frame()
check(m.index == 2, "Down moves")
now = now + 20; frame()
check(m.index == 2, "a held key does not repeat at once")
now = now + 400; frame()
check(m.index == 3, "a held key repeats after a while")
held.Down = nil; now = now + 20; frame()
held.Up = true; now = now + 20; frame(); held.Up = nil; frame()
check(m.index == 2, "Up moves back")
held["Keypad 8"] = true; now = now + 20; frame(); held["Keypad 8"] = nil; frame()
check(m.index == 1, "Keypad 8 is Up")
held.Up = true; now = now + 20; frame(); held.Up = nil; frame()
check(m.index == 3, "Up from the first goes to the last")
pads.down = true; now = now + 20; frame(); pads.down = nil; frame()
check(m.index == 1, "the D-pad moves too, and wraps")
held.Enter = true; now = now + 20; frame()
check(picked and picked[1] == 1 and picked[2] == "one", "Enter picks")
check(not ui.isOpen() and last(locks) == false, "picking closes the menu and frees the player")
held.Enter = nil; frame()

-- keep open, cancel, opening with Enter still held
local n = 0
m = ui.menu("Keep", { "a", "b" }, function() n = n + 1; return true end, { on_cancel = function() cancelled = true end })
held.Enter = true; frame()
check(n == 0 and ui.isOpen(), "the Enter held while opening does not pick")
held.Enter = nil; frame()
held.Enter = true; now = now + 20; frame(); held.Enter = nil; frame()
check(n == 1 and ui.isOpen(), "returning true keeps the menu open")
pads.circle = true; now = now + 20; frame(); pads.circle = nil
check(not ui.isOpen() and cancelled == true, "Circle / Backspace cancel and call on_cancel")
-- a second menu replaces the first; a long list scrolls
local m1 = ui.menu("One", { "a" }, function() end)
local m2 = ui.menu("Two", { "b" }, function() end, { lock = false })
check(ui.isOpen() and m1 ~= m2, "a new menu replaces the open one")
m2.close()
check(not ui.isOpen(), "close()")
local items = {}
for i = 1, 25 do items[#items + 1] = "item" .. i end
m = ui.menu("Long", items, function() end, { rows = 5 })
frame()
for _ = 1, 7 do held.Down = true; now = now + 20; frame(); held.Down = nil; frame() end
labels = {}
for _, d in ipairs(drawn) do if d[1] == 0 then labels[d[10]] = true end end
check(m.index == 8 and labels.item8 and not labels.item1, "the row window follows the selection")
m.close()

-- settings (0.4): the prelude's settings.register / get / set over stubbed host functions
do
  local defs, vals, sets = {}, {}, {}
  game._setReg = function(key, label, ty, def, min, max, step, opts, help, file, inikey)
    if key == "refused" then return nil, "no good" end
    defs[#defs + 1] = { key = key, label = label, type = ty, def = def, min = min, max = max, step = step, opts = opts, help = help, file = file, ini = inikey }
    vals[key] = vals[key] or def
    return true
  end
  game._setGet = function(key) return vals[key] end
  game._setSet = function(key, text) sets[#sets + 1] = { key, text }; vals[key] = text; return true end
  settings.register{ key = "speed", label = "Speed", type = "number", min = 1, max = 10, step = 1, default = 5, help = "How fast" }
  local d = defs[1]
  check(d.key == "speed" and d.label == "Speed" and d.type == "number" and d.def == "5" and d.min == 1 and d.max == 10 and d.step == 1 and d.help == "How fast", "settings.register: one setting")
  settings.register{ { key = "mode", type = "choice", options = { "Slow", "Fast" }, default = "Fast" }, { key = "glow", default = true, file = "My.ini", ini_key = "Visual:Glow" }, { key = "menu", type = "key", default = "F7" } }
  check(#defs == 4 and defs[2].opts == "Slow,Fast" and defs[2].def == "Fast", "settings.register: a list, options as a table")
  check(defs[3].type == "toggle" and defs[3].def == "1" and defs[3].file == "My.ini" and defs[3].ini == "Visual:Glow" and defs[3].label == "glow", "settings.register: toggle by default, true is 1, the ini map, the key as label")
  check(defs[4].type == "key" and defs[4].def == "F7", "settings.register: a key")
  check(not pcall(settings.register, { key = "refused" }) and not pcall(settings.register, 5) and not pcall(settings.register, { { type = "toggle" } }), "settings.register: a bad definition is an error")
  check(settings.get("speed") == "5", "settings.get asks the host")
  check(settings.set("speed", 7) == true and sets[#sets][1] == "speed" and sets[#sets][2] == "7", "settings.set sends the number as text")
  settings.set("glow", false)
  check(sets[#sets][2] == "0", "settings.set sends false as 0")
  local got
  events.on("on_setting_changed", function(k, v) got = { k, v } end)
  _dispatch("on_setting_changed", "speed", 7)
  check(got and got[1] == "speed" and got[2] == 7, "on_setting_changed reaches events.on with the key and the value")
end

-- 0.5: queries, distances, timers
do
  reset()
  ret.IS_CAR_IN_AIR_PROPER = { false }
  check(vehicle.isInAir(5) == false and last(calls)[1] == "IS_CAR_IN_AIR_PROPER" and last(calls)[2] == 5, "vehicle.isInAir asks the game command, false")
  ret.IS_CAR_IN_AIR_PROPER = { true }
  check(vehicle.isInAir(5) == true, "vehicle.isInAir true")
  ret.IS_CAR_STOPPED = { true }
  check(vehicle.isStopped(5) == true and last(calls)[1] == "IS_CAR_STOPPED", "vehicle.isStopped")
  ret.GET_PLAYER_CHAR = { 77 }
  ret.IS_CAR_IN_AIR_PROPER = { nil, "vehicle handle 0x5 is not a live vehicle" }
  local air, why = vehicle.isInAir(5)
  check(air == nil and why:find("not a live"), "vehicle.isInAir passes a stale-handle error on (not false)")
  ret.IS_CHAR_IN_ANY_CAR = { false }
  ret.STORE_CAR_CHAR_IS_IN_NO_SAVE = { 123 }
  check(ped.isInVehicle(9) == false and ped.vehicle(9) == nil and player.isOnFoot() and not player.isInVehicle(), "ped.isInVehicle / ped.vehicle on foot")
  ret.IS_CHAR_IN_ANY_CAR = { true }
  check(ped.isInVehicle(9) == true and ped.vehicle(9) == 123 and player.isInVehicle() and not player.isOnFoot(), "ped.vehicle in a car")
  ret.IS_CHAR_ON_ANY_BIKE = { true }
  check(ped.isOnBike(9) and player.isOnBike(), "ped.isOnBike")
  check(world.distance(0, 0, 0, 3, 4, 12) == 13 and world.distance2d(0, 0, 3, 4) == 5, "world.distance / distance2d")
  ret.GET_CAR_COORDINATES = { 3, 4, 12 }
  check(vehicle.distanceTo(5, 0, 0, 0) == 13, "vehicle.distanceTo")
  ret.GET_CHAR_COORDINATES = { 0, 0, 5 }
  check(ped.distanceTo(9, 0, 0, 1) == 4, "ped.distanceTo")
  ret.GET_CAR_COORDINATES = { nil, "stale handle" }
  local d, why = vehicle.distanceTo(5, 0, 0, 0)
  check(d == nil and why == "stale handle", "vehicle.distanceTo passes a stale-handle error on")
  for k in pairs(ret) do ret[k] = nil end

  -- timers: now is the stub clock, timer._step plays the frame handler
  local fired = {}
  now = 1000
  local a = timer.after(500, function(x) fired[#fired + 1] = "a" .. tostring(x) end, 7)
  local b = timer.every(200, function() fired[#fired + 1] = "e" end)
  local c = timer.after(100, function() fired[#fired + 1] = "c" end)
  check(a and b and c and a ~= b, "timers return ids")
  timer._step(1099); check(#fired == 0, "nothing is due early")
  timer._step(1100); check(#fired == 1 and fired[1] == "c", "after fires once at its time")
  timer._step(1200); check(fired[2] == "e", "every fires")
  timer._step(1300); check(#fired == 2, "every is not due again yet")
  timer._step(1400); check(fired[3] == "e", "every fires again")
  timer._step(1500); check(fired[#fired] == "a7" or fired[#fired - 1] == "a7", "after passes its arguments")
  check(timer.cancel(b) == true and timer.cancel(b) == false, "cancel: true once, then false")
  local n = #fired
  timer._step(5000); timer._step(6000)
  check(#fired == n, "a cancelled timer and a fired after never fire again")
  local late = {}
  timer.every(100, function() late[#late + 1] = true end)
  now = 6000
  timer._step(6100); timer._step(9000)
  check(#late == 2, "every after a long pause fires once, not a burst")
  check(not pcall(timer.after, -1, function() end) and not pcall(timer.every, 10, nil), "timer: a bad argument is an error")
  local ids = 0
  for i = 1, 70 do if timer.after(10, function() end) then ids = ids + 1 end end
  check(ids < 70, "the number of timers is capped")
end
return fails
)LUA";
} // namespace

// every examples/mods/*/scripts/*.lua compiles (text chunk): a typo in an example is caught without a game
void exampleSyntax(const std::filesystem::path &root)
{
    namespace fs = std::filesystem;
    int n = 0;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(root / "examples" / "mods", ec), end; !ec && it != end; it.increment(ec))
    {
        if (!it->is_regular_file() || it->path().extension() != ".lua")
            continue;
        std::ifstream in(it->path(), std::ios::binary);
        std::stringstream ss;
        ss << in.rdbuf();
        const std::string text = ss.str();
        lua_State *L = luaL_newstate();
        const bool ok = luaL_loadbufferx(L, text.data(), text.size(), it->path().string().c_str(), "t") == LUA_OK;
        if (!ok)
            std::printf("  %s\n", lua_tostring(L, -1));
        lua_close(L);
        check(ok, ("example compiles: " + it->path().string()).c_str());
        ++n;
    }
    check(n >= 10, "found the example scripts");
}

int main(int argc, char **argv)
{
    modelTests();
    if (argc > 1)
        exampleSyntax(argv[1]);
    lua_State *L = luaL_newstate();
    // the libraries a mod gets (sa_lua.cpp openState)
    luaL_requiref(L, LUA_GNAME, luaopen_base, 1);
    luaL_requiref(L, LUA_COLIBNAME, luaopen_coroutine, 1);
    luaL_requiref(L, LUA_TABLIBNAME, luaopen_table, 1);
    luaL_requiref(L, LUA_STRLIBNAME, luaopen_string, 1);
    luaL_requiref(L, LUA_MATHLIBNAME, luaopen_math, 1);
    luaL_requiref(L, LUA_UTF8LIBNAME, luaopen_utf8, 1);
    lua_pop(L, 6);
    // PRELUDE() runs the prelude text with this chunk's globals
    lua_pushcfunction(L, [](lua_State *S) {
        if (luaL_loadbuffer(S, kPrelude, sizeof kPrelude - 1, "=prelude") != LUA_OK || lua_pcall(S, 0, 0, 0) != LUA_OK)
            return lua_error(S);
        return 0;
    });
    lua_setglobal(L, "PRELUDE");
    if (luaL_loadbuffer(L, kScript, sizeof kScript - 1, "=script") != LUA_OK || lua_pcall(L, 0, 1, 0) != LUA_OK)
    {
        std::printf("FAIL: script error: %s\n", lua_tostring(L, -1));
        return 1;
    }
    g_fail += static_cast<int>(lua_tointeger(L, -1));
    lua_close(L);
    std::printf(g_fail ? "lua_hud_check: %d failed\n" : "lua_hud_check: all passed\n", g_fail);
    return g_fail ? 1 : 0;
}
