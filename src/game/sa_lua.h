// [sa] Lua scripts in mods (docs/MODS.md "Scripts"): `<mods>/<mod>/scripts/main.lua` runs in a sandboxed Lua 5.4 state of
// its own, on the game thread, once per game frame (the trainer's frame hook). Script commands go through the native bridge
// (sa_script.h): a script that calls one yields, the command runs as a guest job in the same frame, the script resumes with
// the results. `wait(ms)` yields to later frames. A curated API (player, world, hud, events, keys ...) is a Lua prelude on
// top of `game.native`. Scripts reload when a .lua file of the mod changes; a script that runs too long without yielding
// is stopped (watchdog); each mod has a memory cap. No io / os / package / debug libraries; file access only inside the mod
// folder (read) and its save/ folder (write).
// Control commands: `lua list`, `lua reload [MOD]`, `lua log [MOD]`, `lua exec MOD CODE`. SA_LUA=0 turns it all off.
#pragma once

namespace gtasa::lua
{
    // After the trainer's hook is installed (it provides the frame callback and the guest job queue).
    void install();
    // Any thread: mods whose Lua script is running now (the F3 Info page).
    int runningCount();
    // Dear ImGui thread, once per frame: what the scripts drew with hud.text / hud.rect / ui.menu and the free-text messages (sa_lua_hud.cpp).
    void drawScriptHud();
}
