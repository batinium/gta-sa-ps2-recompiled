// [sa] The Mod keys page's file scan (sa_modkeys.h): which keys a mod's CLEO scripts, Lua scripts and ini files name. Plain C++
// on bytes and text, nothing from the game, nothing executed (tests/modkeys/ runs it headless, tools/modkeys_check.py).
//
// What is exact and what is a guess (docs/MODS.md "Mod keys"):
//   CLEO (.cs .csa .cs3 .cs4 .csi .cm): BEST-EFFORT. The bytes are searched for the key test 0AB0 IS_KEY_PRESSED (also negated,
//     8AB0) followed by a number operand: that number is the key (a Windows virtual-key code). The file is not decoded command by
//     command (that needs every command's operand list, read from the game at run time), so a match inside data is possible: a
//     match only counts when the number is a key this port knows. A variable operand gives one "key from a variable" entry (the
//     key is set at run time; the run-time log names it once the script tests it). Also: 00E1 IS_BUTTON_PRESSED on pad 3 with
//     button 1-9 (CLEO for Android touch zones, read here as the digit keys) and 0ADC TEST_CHEAT with its text (typed codes).
//   Lua (.lua): keys.on("X" / keys.down("X" with a literal name are exact for that text (a name built at run time is not seen);
//     events.on("key" is "any key" (the handler filters in code).
//   ini: BEST-EFFORT. `name = value` lines whose name says key (HotKey, ActivationKey, key_menu ...) and whose value reads as a key
//     (0x4B / 75 virtual-key code, F7, K, VK_F7). The caller uses them only for mods that also ship a script: an ini next to a PC
//     plug-in (.asi) belongs to code that does not run here.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace gtasa::modkeys
{
    enum class How
    {
        ScriptKey, // CLEO 0AB0 with a literal key
        PadDigit,  // CLEO 00E1 pad 3 button 1-9: the digit key
        Cheat,     // CLEO 0ADC: the text typed
        Dynamic,   // CLEO 0AB0 with a variable: the key is chosen at run time
        LuaKey,    // keys.on / keys.down with a literal name
        LuaAny,    // events.on("key", ...)
        Ini,       // an ini setting that names a key
        Setting,   // a key bound on the mod's own Settings page (sa_modsettings.h): exact, nothing to guess
        Declared,  // a key the mod's mod.ini claims (keys = F7:Open the garage menu, F8): exact, the mod says so itself
    };
    const char *howName(How h); // "cleo", "pad3", "cheat", "dynamic", "lua", "lua-any", "ini", "setting", "declared"

    struct Hit
    {
        How how = How::ScriptKey;
        int key = 0;      // platform::Key; 0: none (cheat, dynamic, any, an unknown name)
        uint32_t vk = 0;  // the virtual-key code (CLEO, ini numbers)
        std::string text; // the cheat text, the Lua key name, the ini setting's name
    };

    // A key name (platform::keyName spelling, any case) to a platform::Key, 0 when unknown. The game passes one built on
    // platform::keyName; the headless check its own.
    using NameToKey = int (*)(const std::string &name);

    // One CLEO script file's bytes. Literal keys once per key, one Dynamic at most, cheats once per text.
    std::vector<Hit> scanCleo(const std::string &bytes);
    // A Lua script's text.
    std::vector<Hit> scanLua(const std::string &text, NameToKey byName);
    // An ini file's text.
    std::vector<Hit> scanIni(const std::string &text, NameToKey byName);
    // A mod.ini's `keys =` line: the keys the mod claims, `NAME` or `NAME:what it does`, separated by commas ("F7:Open the garage menu, K").
    // Exact (the mod says so); the text of a hit is the label. A name this port does not know gives a hit with key 0 and the name as text.
    std::vector<Hit> scanDeclared(const std::string &modIni, NameToKey byName);
    // An ini value as a key: "0x4B" / "75" (virtual-key codes), "VK_F7", "F7", "K"; 0 when it is not one.
    int iniValueKey(const std::string &value, NameToKey byName, uint32_t *vkOut = nullptr);
    // An ini setting's name names a key ("HotKey", "ActivationKey", "key_menu"; not "keyboard", "monkey").
    bool iniNameIsKey(const std::string &name);
}
