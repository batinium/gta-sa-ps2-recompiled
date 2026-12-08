// The Mods page's profiles and the player's own names (docs/MOD_PROFILES.md stage 2): the profile bar (pick, save the mods
// that are on, new, rename, delete, switch with a snapshot and Undo, export / import), the category filter, a mod's display
// name / category chip / note, and the sheet that edits them. The data is launcher/model/mod_meta.h (C++, the same file and
// rules as tools/mod_profiles.py); mods.cpp calls these at a few places. Internal to screens/.
#pragma once

#include "screens/shell.h"

#include <string>

namespace screens::modprof
{
    // once a frame at the top of the Mods page: follows the mods folder, re-reads mods_meta.json when it or the list changed
    void syncPage(App &app);

    // the mod's display name (the player's, else mod.ini / the mod index / the folder); "" when the page has no data for it
    std::string title(const std::string &folder);
    // the row's text under the title: the player's note first, then the mod's description
    std::string withNote(const std::string &folder, const std::string &description);
    // the category chip's text (translated), "" when none
    std::string categoryChip(const std::string &folder);
    // false when the category filter hides the mod
    bool shown(const std::string &folder);

    // the category filter's buttons from y (desktop); the y under them
    float categoryBar(float x, float w, float y);
    // the profile bar in r from r.y; the y under it
    float profileBar(App &app, Rect r);
    // in a mod's details: its category, tags and note, and (with `editable`) the button that opens the edit sheet; the y under them
    float detailRows(App &app, Rect r, float y, const std::string &folder, bool editable);
    // the edit sheet over the page, when open (call after everything else on the page)
    void drawEditSheet(App &app, Rect window);
}
