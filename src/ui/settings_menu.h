// The in-game settings menu (docs/SETTINGS_MENU_WIDESCREEN.md): Dear ImGui pages generated from the settings
// registry (settings/settings.h). The menu key (controls.menu_key, F2) or the touch row's gear opens and
// closes it (a pad: hold Select, press Start for the F5 menu, then its Settings tab > All settings; game/sa_padchord.h); Escape / B closes it. While it is open the game gets no keyboard, mouse or gamepad input.
#pragma once

#include <string>

namespace ui
{
    // Opens the menu on a page (by its name), or closes it: the control channel's "menu" command, for screenshots of
    // the menu in hidden test runs (where it otherwise never opens).
    void openSettingsMenu(const std::string &page);
    void closeSettingsMenu();
    void scrollSettingsMenu(float fraction); // the page's rows scrolled to 0 (top) .. 1 (bottom)
    // [sa] the control channel's "menu click FX FY [right]" (hidden runs have no mouse): one click at that point of the
    // window (fractions 0..1); "menu state" tells where the selection is.
    void clickSettingsMenu(float fx, float fy, bool right);
    std::string settingsMenuState();
    // [uipolish2] "menu rows": the open page's rows, one per record (kind TAB label TAB value TAB help length), records
    // split by 0x1E; the pages when none is open. "menu pages" lists the pages the same way.
    std::string settingsMenuRows();

    // Main thread, once per host frame inside the Dear ImGui frame (the runtime's debug-UI draw callback).
    void drawSettingsMenu();
    bool settingsMenuOpen();
    bool settingsMenuBlocksInput(); // open, or its keys still held after closing (main.cpp blocks the game's input)
    // [sa] The one rebinding rule: binds `key` (a platform::Key: key, mouse button or wheel; 0 clears an optional setting) to the Key
    // setting `settingKey`, with the same exclusive-group handling as F2's capture (an optional setting that had the key loses it, a
    // menu key refuses). "" on success, otherwise the reason (shown to the player). The F5 Controls page (game/sa_keymap_view.h) uses it.
    std::string rebindSetting(const std::string &settingKey, int key);
    bool settingsMenuWaitingForKey(); // a key setting waits for the key to bind (the screenshot key does nothing then)
}
