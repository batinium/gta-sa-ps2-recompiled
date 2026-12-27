// What Mods > Catalogue shows: the search, the filters, the sections and their order, without a pixel (screens/mod_packs.cpp draws it).
// Standard C++; tests/catalogue_view, tools/catalogue_view_check.py.
#pragma once

#include "../../src/core/mods/mod_meta.h" // Category: the one set of categories (My mods, the game's Mods menu, mod.ini's category=)

#include <string>
#include <vector>

namespace launcher::catview
{
    using Category = core::modmeta::Category;

    // A text as the search compares it: small letters without accents (Latin, Cyrillic, Greek), both Turkish i as i, everything that
    // is no letter or digit as one space. "Jéssica IŞIK-ılı" -> "jessica isik ili"
    std::string plainLetters(const std::string &text);
    // the words of what was typed, plain; none: nothing is searched for
    std::vector<std::string> searchWords(const std::string &typed);
    // every word is somewhere in `plainText`, in any order
    bool fits(const std::string &plainText, const std::vector<std::string> &words);

    // an entry's "category"; missing or not known here: Other
    Category categoryOf(const std::string &written);

    enum Filter : unsigned
    {
        WorksHere = 1,
        Installed = 2,
        NotInstalled = 4,
        Updates = 8,
    };
    constexpr Filter kFilters[] = {WorksHere, Installed, NotInstalled, Updates};

    enum class Sort
    {
        Listed, // as they come
        Name,
        Size,   // the smallest download first, the unknown ones last
    };

    struct Entry
    {
        std::string name, text; // plainLetters(): to sort by, and all that is searched
        Category category = Category::Other;
        long sizeMb = -1;       // of the download; -1: not known
        bool worksHere = false, installed = false, update = false;
        bool pinned = false;    // its card is open: a filter does not take it away under the player's hand
    };

    struct Section
    {
        Category category = Category::Other;
        std::vector<int> rows; // indices into the entries
        int total = 0;         // entries of the category, whatever is searched or filtered
    };
    struct View
    {
        std::vector<Section> sections; // only those with rows, in the order of Category (Other last)
        int shown = 0;
        int hidden = 0;                // fit the search, but not the filters
    };

    bool passesFilters(const Entry &e, unsigned filters);
    View arrangeEntries(const std::vector<Entry> &entries, const std::vector<std::string> &words, unsigned filters, Sort sort);

    // A filter is offered when it would change something: some entries pass it and some do not.
    int passing(const std::vector<Entry> &entries, Filter f);
    // Installed and Not installed take each other's place, the others add up.
    unsigned flipped(unsigned filters, Filter f);

    // the list has categories (any but Other): sections and filters. Without them the page is one plain list
    bool grouped(const std::vector<Entry> &entries);
}
