// [sa] Tool keys (docs/UX_MENUS.md section 3, docs/CONTROLS.md "Tool keys", docs/MODS.md "Mod keys"): ONE dispatcher for the port's
// tool keys - F8 screenshot, F9 bug capture, F12 video, F10 report page, F3 debug overlay, F4 performance log - so the way a key
// is read (plain F-key, Ctrl+Shift chord, or no direct keys) is decided in one place, and so a mod script is not handed the keys
// the port keeps for itself. The decisions are in sa_toolkeys_core.h (tested alone: tools/toolkeys_check.py).
//
// controls.tool_keys (SA_TOOL_KEYS=0|1|2): 1 Chord (Ctrl+Shift + the tool's key; new installs), 2 Plain F-keys (the old
// behaviour; an sa.ini from before defaults.version 5 keeps it), 0 Off (hub only). controls.tool_chord picks the modifiers.
// The per-tool keys (controls.screenshot_key, bugshot_key, record_key, report_key, dbg_key, perf_key) keep their values and
// meaning; the mode only adds the modifier requirement. A new install has no plain F10 (the report page is F5 > Tools).
#pragma once

#include "game/sa_toolkeys_core.h"

#include <string>
#include <vector>

namespace gtasa::toolkeys
{
    // Main thread, before settings::load(): controls.tool_keys, controls.tool_chord, controls.dbg_key, controls.perf_key.
    void registerSettings();
    // Main thread, before the game runs: the performance overlay asks this dispatcher for F3 / F4 (the old hard-coded tests).
    void install();

    Mode toolMode();
    Chord chord();
    int toolKey(Tool t); // the key bound to the tool, 0 = none
    // Main thread, in the frame: the tool's key went down now and the mode allows it (a key setting waiting for its key: no).
    bool pressed(Tool t);
    // [sa] Tools tab (F5 > Tools), the pad chord: start the tool without its key. The next pressed(t) of the tool's own code returns true
    // once (any thread, any mode, even with no key bound), so the tool runs exactly as if its key had been pressed.
    void startTool(Tool t);
    // The tool has a request waiting (a test reads it; the owner's pressed() takes it).
    bool requestPending(Tool t);
    // The key as the player presses it ("Ctrl+Shift+F9", "F9", "" when it does nothing now).
    std::string toolKeyLabel(Tool t);
    // "Ctrl+Shift+F8 screenshot, Ctrl+Shift+F9 bug capture, ..." for the toasts and docs-like texts ("" in Off mode).
    std::string toolKeysText();

    // Any thread. A mod script may not see this key now: a key of the port (Esc, the settings menu key, F5, Insert; any mode) or
    // a tool's key held in a chord (Chord mode).
    bool hiddenFromMods(int key);

    // The setting is the settings menu key or one of the tools' keys (the Mod keys page lists them through reservedKeys()).
    bool isPortSetting(const std::string &settingKey);

    // The port's keys for the Mod keys page and `modkeys reserved`, built from the table: Esc, the menu key, F5 / Insert, and the
    // tool keys that are plain keys in Plain mode (in Chord mode they are Ctrl+Shift chords no mod script can bind; in Off
    // mode they are free). `control`: CJ reacts to it (Esc).
    struct Reserved
    {
        int key = 0;
        std::string what, setting; // setting: the sa.ini key, "" for a fixed key
        bool control = false;
    };
    std::vector<Reserved> reservedKeys();
}
