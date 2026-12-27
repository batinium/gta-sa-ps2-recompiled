// Mods > "Mod packs": one card per recipe (launcher/data/mod_packs, model/mod_packs.h) with three steps (get it from the author's
// page, choose the file, install), the progress of the install with real numbers (tools/mods.py --progress json) and a result with
// what to switch on or off. Any other pack or PC game folder goes through the same steps with no recipe. Internal to screens/.
#pragma once

#include "model/mod_packs.h"
#include "screens/shell.h"

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace screens::modpacks
{
    // Mods > Catalogue: single mods and mod packs in one list with a search box; the content fills r and scrolls itself
    void draw(App &app, Rect r);
    // The recipe's add-ons, with their status and notes visible before installation. Returns the y below them.
    // dry: only measured
    float addonRows(App &app, const launcher::modpacks::Recipe &recipe, Rect r, float y, bool dry = false,
                    const std::map<std::string, std::vector<std::string>> *folders = nullptr);
    // Files dropped on the window while the page is open: the choice of the first card that has no file, or the card the player
    // last touched. true: taken.
    bool dropped(const std::vector<std::filesystem::path> &files);
    // a mod pack install is running or its result is still shown (the Mods page keeps its place)
    bool installShown();
    // why an install failed, in plain words, from its code and the installer's message
    std::string whyNotInstalled(const std::string &code, const std::string &message);
    // --demo packs[:card|chosen|unknown|installed|result|error]: canned state for pictures (no tool is asked)
    void cannedState(const std::string &state);
}
