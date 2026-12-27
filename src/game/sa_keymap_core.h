// [sa] Keyboard map, the plain C++ half (no SDL, no Dear ImGui: tests/keymap, tools/keymap_check.py): WHO OWNS EACH KEY.
//
// One function (resolveOwners) turns what the game registers into one list per key: the game controls (controls.k_*), the port's
// menu keys (F2, F5 / Insert, Esc), the port's tool keys (screenshot, bug capture, recording, report, F3 / F4) with the Tool
// keys mode (off / chord / plain F-keys), and the keys the enabled mods' scripts react to. The page (sa_keymap_view.*) and
// the `keymap` command (sa_keymap.cpp) both read this list, so what a player sees and what a test checks cannot differ.
// sa_keymap.cpp fills the inputs from the live registries (settings, the Mod keys scan); this file knows no registry.
//
// Also here: the keyboard picture's layout (function row, main block, navigation block, numpad, mouse buttons) and the step
// from a key to its neighbour, for the arrow keys / D-pad / stick of the page.
#pragma once

#include "core/input/tool_keys_core.h"

#include <functional>
#include <string>
#include <vector>

namespace gtasa::keymap
{
    enum class Owner
    {
        Free, // nothing reacts to the key
        Game, // a game control (CJ reacts): controls.k_*, the arrows, Enter, I J K L ...
        Menu, // a menu key of the port: F2, F5 / Insert, Esc
        Tool, // a tool key of the port: screenshot, bug capture, recording, report page, debug overlay, performance log
        Mod,  // a key the enabled mods' scripts react to (Mod keys scan: CLEO bytes, Lua names, ini settings; exact when seen)
    };
    // controls.tool_keys: how the tool keys are pressed (Off / Chord / Plain). THE enum is the dispatcher's (core/input/tool_keys_core.h): the
    // page and the dispatcher cannot disagree about what a mode is.
    using ToolMode = core::toolkeys::Mode;

    // What the registries say (filled by sa_keymap.cpp, or by a test).
    struct Binding
    {
        int key = 0;                // a platform::Key (0: unbound, left out)
        Owner owner = Owner::Game;  // Game / Menu / Tool
        std::string what;           // "Fire / attack"
        std::string setting;        // the sa.ini key ("controls.k_fire"), "" for a fixed key
        bool followsMode = false;   // a Tool that the Tool keys mode applies to (every tool key of the dispatcher, F3 / F4 too)
    };
    struct ModUse
    {
        int key = 0;
        std::string mod, file;
        bool exact = false; // seen while the game ran (else: found by the file scan, a guess for CLEO bytes / ini)
    };
    struct Inputs
    {
        std::vector<Binding> bindings;
        std::vector<ModUse> mods;
        ToolMode mode = ToolMode::Plain;
        std::string chord = "Ctrl+Shift"; // the modifiers of Chord mode, as shown
        std::vector<int> chordKeys;       // the modifier keys of the chord (both sides): they get a "held for the tool keys" use
    };

    struct Use
    {
        Owner owner = Owner::Game;
        std::string what, setting;
        std::string mod, file; // a Mod use
        bool chord = false;    // a Tool pressed with the chord (Ctrl+Shift + this key), not alone
        bool modifier = false; // the chord's own modifier key
        bool exact = true;     // Mod: seen at run time
    };
    struct KeyInfo
    {
        int key = 0;
        std::vector<Use> uses;
        Owner tint = Owner::Free; // what the picture colours the key by (see tintOf)
        bool clash = false;       // a mod AND a menu / plain tool key of the port react to a plain press
        bool shared = false;      // two mods
        bool game = false;        // also a game control (CJ reacts to it as well as to the mod)
    };

    // THE function: one entry per key that has at least one use, sorted by key code.
    std::vector<KeyInfo> resolveOwners(const Inputs &in);
    // The colour owner of a key: the port's menu key > a plain tool key > a game control > a mod > a chord tool > free.
    Owner tintOf(const std::vector<Use> &uses);
    const char *ownerName(Owner o);  // "free", "game", "menu", "tool", "mod": the `keymap` command's words
    const char *ownerTitle(Owner o); // "Free", "Game control", "Port menu key", "Port tool key", "Mod key": the page's words
    const char *toolModeName(ToolMode m); // "off", "chord", "plain"

    using NameFn = std::function<std::string(int)>; // a key's name (platform::keyName; a test passes its own)
    // One use as a sentence for the detail panel: "Bug capture: Ctrl+Shift+F9 (controls.bugshot_key)".
    std::string useText(const Use &u, int key, const std::string &chord, const NameFn &name);
    // The detail text of one key: its name, what it is, what it does, who else uses it (several lines).
    std::string detailText(const KeyInfo &k, const Inputs &in, const NameFn &name);
    // One line per key for the `keymap` command / the tests: "F9;tool;chord;Bug capture".
    std::string keyLine(const KeyInfo &k, const NameFn &name);

    // A zero aircraft override inherits the normal action and a free stock keyboard alias.
    constexpr bool aircraftWeapon(bool aircraft, bool overrideSet, bool overrideHeld, bool inheritedHeld, bool freeAliasHeld)
    {
        return aircraft && overrideSet ? overrideHeld : inheritedHeld || (aircraft && freeAliasHeld);
    }

    // ---- the picture ----
    struct Cell
    {
        int key = 0;
        const char *label = "";
        float x = 0, y = 0, w = 1, h = 1; // in key units
    };
    const std::vector<Cell> &pictureLayout(); // every key of the picture
    float layoutWidth();               // in key units
    float layoutHeight();
    enum class Dir
    {
        Left,
        Right,
        Up,
        Down
    };
    // The key next to `key` in a direction (the nearest centre, the straight line first); `key` itself when there is none.
    int neighbour(int key, Dir d);
    const Cell *cellOf(int key);

    // ---- the Controls page's views (sa_keymap_view.cpp; docs/UX_MENUS.md "Controls page") ----
    // Picture and List are the read-only keyboard map (a click or Enter on a key rebinds what it does); Actions is the list of every
    // key setting and the mouse rows, Pad the pad's button remap rows: the same registry rows as F2 > Controls, nothing of their own.
    enum class View
    {
        Picture,
        List,
        Actions,
        Pad
    };
    const char *viewName(View v);                  // "picture", "list", "actions", "pad"
    bool viewFromName(const std::string &name, View &out);
    // The next view in a direction (+1 / -1, wrapping) for the Tab key, Square and L1 / R1: the picture is skipped when its keys would be
    // too small (a phone upright), Actions and Pad when the rebinding is off (remap false: the map alone). A view that is not
    // offered (a window that became narrow) steps to the first one that is.
    View stepView(View cur, int dir, bool pictureFits, bool remap);
    // The view actually shown: the picture falls back to the list when it does not fit, Actions and Pad to the picture / list when
    // the rebinding is off.
    View effectiveView(View want, bool pictureFits, bool remap);
    // A value of `count` steps (a Choice's list) one step left / right, wrapping: the pad remap rows' Left / Right / Enter.
    int stepIndex(int cur, int dir, int count);
}
