// The in-game settings menu (docs/SETTINGS.md): Dear ImGui pages generated from the settings
// registry (settings/settings.h). The menu key (controls.menu_key, F2) or the touch row's gear opens and
// closes it (a pad: hold Select, press Start for the F5 menu, then its Settings tab > All settings; game/sa_padchord.h); Escape / B closes it. While it is open the game gets no keyboard, mouse or gamepad input.
#pragma once

#include <string>
#include <vector>

namespace settings
{
    struct Spec;
}

namespace ui
{
    // Opens the menu on a page (by its name), or closes it: the control channel's "menu" command, for screenshots of
    // the menu in hidden test runs (where it otherwise never opens).
    void openSettingsMenu(const std::string &page);
    void closeSettingsMenu();
    // An overlay opened from a settings row can return to the same page or search results.
    void suspendSettingsMenu(const std::string &row);
    void resumeSettingsMenu();

    // Every row the menu can list, also of devices that are not here (for a search): the first page's (its pages as "page:NAME", what a session
    // offers, exit), then page by page. A setting with a second way in comes once more, at the end: the first one is its home.
    struct SettingsMenuRow
    {
        std::string key;
        const settings::Spec *spec; // null for a page
        std::string label, cat, sub, group; // English; group: the heading inside Advanced
        bool hiddenByDevice, advanced;
    };
    std::vector<SettingsMenuRow> settingsMenuAllRows();
    // Opens the menu with this row selected and in view: its page, its group open, for this visit also when its device is not here ("Show all
    // controls" stays as it is). False: no such row now (the menu may have opened on its first page).
    bool openSettingsMenuAt(const std::string &key);
    const std::string &showAllControlsKey(); // the "Show all controls" row; it is not in settings::all()
    void scrollSettingsMenu(float fraction); // the page's rows scrolled to 0 (top) .. 1 (bottom)
    // [sa] the control channel's "menu click FX FY [right]" (hidden runs have no mouse): one click at that point of the
    // window (fractions 0..1); "menu state" tells where the selection is.
    void clickSettingsMenu(float fx, float fy, bool right);
    std::string settingsMenuState();
    // [uipolish2] "menu rows": the open page's rows, one per record (kind TAB label TAB value TAB help length), records
    // split by 0x1E; the pages when none is open. "menu pages" lists the pages the same way.
    std::string settingsMenuRows();
    void installSettingsMenuCommand(); // `menu` of the control channel: all of the above

    // Main thread, once per host frame inside the Dear ImGui frame (the runtime's debug-UI draw callback).
    void drawSettingsMenu();
    bool settingsMenuOpen();
    bool pagesCovered(); // [shared] the settings menu or the touch layout editor is over the game's pages and its F5 menu: they wait, undrawn
    bool settingsMenuBlocksInput(); // open, or its keys still held after closing (main.cpp blocks the game's input)
    // [sa] The one rebinding rule: binds `key` (a platform::Key: key, mouse button or wheel; 0 clears an optional setting) to the Key
    // setting `settingKey`, with the same exclusive-group handling as F2's capture (an optional setting that had the key loses it, a
    // menu key refuses). "" on success, otherwise the reason (shown to the player). The F5 Controls page (game/sa_keymap_view.h) uses it.
    std::string rebindSetting(const std::string &settingKey, int key);
    bool settingsMenuWaitingForKey(); // a key setting waits for the key to bind (the screenshot key does nothing then)
}
