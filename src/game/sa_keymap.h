// [sa] Keyboard map (F2 > Keyboard & mouse > Keyboard map; docs/UX_MENUS.md section 3, docs/CONTROLS.md "Keyboard map"): a picture of
// the keyboard with every key tinted by its owner - a game control, a menu key of the port, a tool key of the port (the chord keys
// Ctrl+Shift+F8 / F9 / F12 with the Tool keys mode), a mod key (the Mod keys scan), or free - and a list of the same on a phone.
//
// The owner of every key comes from ONE function, owners() below (the rules are in sa_keymap_core.*, which the headless check
// tests): it reads the live registries - the controls.k_* bindings and the port's key settings (settings/settings.h), the Tool keys
// mode (controls.tool_keys, controls.tool_chord) and the Mod keys scan (sa_modkeys.h). The page (sa_keymap_view.*) and the control
// command read the same list. SA_KEYMAP_PAGE=0: no page, no command (the Mods tab's "The game's own keys" list stays).
// Control command: `keymap [list | key <name> | open | close | state | view picture|list|actions|pad | select <name|setting> | bind <setting> <key|none>]`.
#pragma once

#include "game/sa_keymap_core.h"

#include <string>
#include <vector>

namespace settings
{
    struct Spec;
}

namespace gtasa::keymap
{
    bool pageOn(); // SA_KEYMAP_PAGE (default on)
    // [sa] CONTROLS PAGE: the page can rebind keys and the pad (F5 > Settings > Controls); SA_CONTROLS_PAGE=0 keeps it read only (the map only)
    bool controlsPageOn();
    // The key a Key setting really uses now (the PS2 layout ignores the bindings and has its own keys); 0 unbound.
    int bindingNow(const settings::Spec &s);
    // What the registries say now (main or control thread). scanNow: wait for the Mod keys file scan (a test command).
    Inputs gatherInputs(bool scanNow = false);
    // THE one function: the owner of every key that has one, from the live registries (and the inputs it was made from).
    struct Snapshot
    {
        Inputs in;
        std::vector<KeyInfo> keys;
    };
    Snapshot currentOwners(bool scanNow = false);
    std::vector<KeyInfo> owners(bool scanNow = false);
    // A key's name as the page spells it ("F9", "Left Shift").
    std::string keyLabel(int key);
    // Main thread, before the control channel starts: the `keymap` command.
    void install();
}
