// [sa] What each of our menus tells the player about its buttons (plain C++: no Dear ImGui, so tools/ui_prompts_check.py can
// run every list on every device and fail when a touch screen or a pad is told about a PC key). The menus draw these with
// prompts.h; a new menu adds its list here, so the wording stays in one place.
#pragma once

#include "ui/prompts_core.h"

namespace ui::prompts
{
    // F2 settings footer: `level` -1 is the page list, 0.. a page; `capturing` a key binding waits for a key; `anyRestart` a
    // setting applies at the next start.
    std::vector<Hint> settingsFooter(int level, bool capturing, bool anyRestart, bool search = false); // search: a key and a button open it
    // The search of F2 (ui/settings_search_view.h): the list of results; on a pad Triangle goes to the letters.
    std::vector<Hint> settingsSearchFooter();
    // F5 trainer footer: `pick` is a list of entries (spawn, teleport) rather than rows.
    std::vector<Hint> trainerFooter(bool pick);
    // F5 unified menu, Mods tab (first page): the Mod Bay card page's wording for the switch and the category chips.
    std::vector<Hint> modsTabFooter();
    // F5 unified menu's description panel: two lines, split by a Text hint with the label "\n".
    std::vector<Hint> trainerKeys(const std::string &closeKey = "F5");
    // F10 report page header: `menuKey` the report key's name ("F10").
    std::vector<Hint> reportHeader(const std::string &menuKey);
    // The layout editor's hint line (keys are only offered with a keyboard or pad; a finger has the panel's buttons).
    std::vector<Hint> editorHints();
    // Mod Bay card page hint line under the action chips. `single` is the one-pane (phone) layout, `detail` a mod's own page there;
    // `canAllow` the selected mod wants script access (the A key). A finger gets none (cards, chips and the header's X say it).
    std::vector<Hint> modBayHints(bool single, bool detail, bool canAllow);
    // The Mod Bay's "more actions" list on a pad (R3), and the pad's letter picker for search / a path / Edit info.
    std::vector<Hint> modBayMoreHints();
    std::vector<Hint> padTypeHints(bool pathPrompt);
    // The Mod Bay's action chips ("E  Edit info"): the key in front only on a keyboard.
    std::string chipLabel(Device d, const std::string &key, const std::string &label);
    // A key's name inside a sentence ("press I to install"): the key on a keyboard, else the wording for a finger / a pad.
    std::string keyOrWord(Device d, const std::string &key, const std::string &touchWord, const std::string &padWord);
    // Where to find the report page, for the toasts: "F10" on a keyboard, "the menu's Tools tab" on a pad or touch screen.
    std::string reportPageWhere(Device d, const std::string &menuKey);

    // Where the mod manager is, in a sentence on a keyboard: "F5 > Mods"; with the trainer menu switched off
    // (ui.trainer_menu) its pages are not in the game: "the launcher".
    std::string modsKeyName();

    // [sa] ui.trainer_menu: the player can open the trainer menu (F5, Insert, the pad chord, the touch button). The setting's
    // onChange sets it (also once at start); the texts that point at F5 ask it, so nothing tells the player to press a dead key.
    bool trainerMenuOn();
    void setTrainerMenuOn(bool on);

    // Every list above, named, for the tests and `ui prompts`.
    struct Named
    {
        std::string name;
        std::vector<Hint> hints;
    };
    std::vector<Named> everything();
}
