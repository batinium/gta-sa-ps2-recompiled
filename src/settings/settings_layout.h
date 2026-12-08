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

    // The fixed list of categories, most used first.
    const std::vector<std::string> &categories();
    // Where a setting is listed (always the same answer for a key).
    const Place &placeOf(const Spec &s);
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
