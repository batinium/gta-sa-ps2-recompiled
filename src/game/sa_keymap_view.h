// [sa] The keyboard map page (sa_keymap.h): a keyboard picture with every key tinted by its owner, a legend, the selected key's
// details, and on a narrow screen (or by the List button) the same keys as a list grouped by owner. Opened by F2 > Keyboard & mouse >
// Keyboard map (Show), or the control channel's `keymap open`. It is an overlay screen like the report page (ui/overlay_exit.h):
// Esc, B / Circle and Start close it, the header's X too; arrows, the D-pad and the left stick move from key to key, Tab / Square
// switch picture and list, a click or tap selects a key.
#pragma once

#include <string>

namespace gtasa::keymap::view
{
    // Before settings::load (main.cpp): the "Keyboard map" row of F2 > Keyboard & mouse.
    void registerSettings();
    // Main thread, once per host frame inside the Dear ImGui frame (settings_menu.cpp drawSettingsMenu).
    void draw();
    // The page has the keyboard, the pad and the mouse (the game gets no input).
    bool pageIsOpen();
    void showPage(bool fromSettingsMenu);
    void closePage();
    // [sa] CONTROLS PAGE: opened from the F5 menu's Settings or Tools tab; closing opens that tab again.
    void openFromTrainer(const std::string &tab);
    // The control channel: open, close, state, view picture|list, select <key>. Any thread.
    std::string command(const std::string &verb, const std::string &rest);
}
