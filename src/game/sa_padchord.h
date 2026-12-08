// [sa] Opening the menus with a pad (docs/CONTROLS.md "Opening the menus with a pad", docs/UX_MENUS.md section 3): hold Select (View,
// Create, Minus), press Start (Menu, Options, Plus) = the F5 menu on the tab list; Select + R3 = Capture now. The decisions are in
// sa_padchord_core.h (tested alone: tools/padchord_check.py); this file reads the setting, hands the requests to the menu and the tool
// dispatcher, and tells a pad player the chord once per run. controls.pad_menu_chord (SA_PAD_CHORD=0: off): the pad has no way to open
// a menu then, as before. Control command: `padchord [state | hold <hex report bits> | none]` (hidden runs have no physical pad).
#pragma once

#include "game/sa_padchord_core.h"

#include <cstdint>
#include <string>

namespace gtasa::padchord
{
    // Main thread, before settings::load(): controls.pad_menu_chord (F2 > Controllers).
    void registerSettings();
    // Main thread, before the control channel starts: the `padchord` command.
    void install();
    Mode chordMode();
    // Game thread, each pad poll, first thing in the pad mapping: `btns` is the report (active low). While a menu has the pad the layer
    // is off and the pad goes through as it is.
    void apply(uint16_t &btns);
    // "hold View, press Menu" with the names of the pad in use ("" with the chord off).
    std::string chordText();
    // The F5 menu was opened by this chord and not yet closed: it owns the whole pad (the game sees a neutral pad).
    bool openedByChord();
    void clearOpenedByChord();
}
