// [sa] F2 layout: which category and sub-category each setting is listed under in the settings menu, in what order, and the
// label the menu shows. Menu placement only: keys, sa.ini names, defaults and the registry (settings.h) are not touched.
// docs/UX_MENUS.md "Settings menu (F2): categories".
#pragma once

#include "settings/settings.h"

#include <string>
#include <vector>

namespace settings::layout
{
    struct Place
    {
        std::string cat;   // the category (a page of the menu)
        std::string sub;   // the sub-category inside it; "Advanced" is closed by default
        std::string group; // a heading inside Advanced (only there)
        std::string label; // the row's label in the menu; empty: the registered one
        int rank = 0;      // the order inside the category (table order)
        bool mapped = false; // false: the key is not in the table (it falls back to its registered page and section)
    };

    // What a group of rows is about. The menu lists only the groups that fit the devices at hand (ui/settings_menu.cpp); the settings dump, the
    // launcher and the search have them all.
    enum class Device
    {
        Any,
        Touch, // the on-screen buttons
        Keys,  // keyboard and mouse
        Pad,
    };

    // Another game's own settings: where they are listed, in this order, before the ones of the table. Once, before anything asks placeOf().
    struct GameRow
    {
        std::string key, cat, sub;
        std::string group = ""; // with sub "Advanced": the heading inside it
        std::string label = ""; // the row's label in the menu; empty: the registered one
        bool also = false;      // a second way in (as ALSO in the table): the key has a line of its own before this one
    };
    void setGameRows(const std::vector<GameRow> &rows);

    // The fixed list of categories, most used first.
    const std::vector<std::string> &categories();
    // Where a setting is listed (always the same answer for a key).
    const Place &placeOf(const Spec &s);
    // Everywhere the menu lists it: placeOf() first, then the second ways in (the same row on another page).
    std::vector<Place> settingPlaces(const Spec &s);
    Device deviceOf(const Place &p);
    const char *deviceTag(Device d); // "touch", "keys", "pad"; "" for Any
    // The category / sub-category the menu uses.
    std::string pageOf(const Spec &s);
    std::string sectionOf(const Spec &s);
    // The row's label in the menu.
    std::string labelOf(const Spec &s);
    // The category an old page name opens (the control channel's `menu Display`, tools); "" when it is none; sub: the
    // sub-category to open with it.
    std::string categoryForPage(const std::string &name, std::string &sub);
    // Keys the table has no entry for (a new setting somebody registered): tools/f2_layout_check.py fails on them.
    std::vector<std::string> unmapped();
    // How many settings sit in a different category than their old page (the audit's "rows moved").
    int movedCount();
}
