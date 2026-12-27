#include "catalogue_view.h"

#include "../../src/util/str.h"

#include <algorithm>
#include <cstdint>

namespace launcher::catview
{
    namespace
    {
        // dup-ok: a table of letters, alike only in shape to the word lists. U+00C0 to U+017F without the accents; a letter of two is written out, '?' is no letter
        const char *const kLatin[] = {
            "a", "a", "a", "a", "a", "a", "ae", "c", "e", "e", "e", "e", "i", "i", "i", "i", "d", "n", "o", "o", "o", "o", "o", "?", "o", "u", "u", "u", "u", "y", "th", "ss", // C0
            "a", "a", "a", "a", "a", "a", "ae", "c", "e", "e", "e", "e", "i", "i", "i", "i", "d", "n", "o", "o", "o", "o", "o", "?", "o", "u", "u", "u", "u", "y", "th", "y",  // E0
            "a", "a", "a", "a", "a", "a", "c", "c", "c", "c", "c", "c", "c", "c", "d", "d", "d", "d", "e", "e", "e", "e", "e", "e", "e", "e", "e", "e", "g", "g", "g", "g",    // 100
            "g", "g", "g", "g", "h", "h", "h", "h", "i", "i", "i", "i", "i", "i", "i", "i", "i", "i", "ij", "ij", "j", "j", "k", "k", "k", "l", "l", "l", "l", "l", "l", "l",  // 120
            "l", "l", "l", "n", "n", "n", "n", "n", "n", "n", "n", "n", "o", "o", "o", "o", "o", "o", "oe", "oe", "r", "r", "r", "r", "r", "r", "s", "s", "s", "s", "s", "s",  // 140
            "s", "s", "t", "t", "t", "t", "t", "t", "u", "u", "u", "u", "u", "u", "u", "u", "u", "u", "u", "u", "w", "w", "y", "y", "y", "z", "z", "z", "z", "z", "z", "s"};  // 160
        static_assert(sizeof(kLatin) / sizeof(kLatin[0]) == 0x180 - 0xC0);

        uint32_t nextLetter(const std::string &s, size_t &i)
        {
            const unsigned char c = static_cast<unsigned char>(s[i++]);
            const int more = c < 0xC0 ? 0 : c < 0xE0 ? 1 : c < 0xF0 ? 2 : 3;
            uint32_t cp = more == 0 ? c : c & (0x3Fu >> more);
            for (int k = 0; k < more && i < s.size() && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80; ++k)
                cp = cp << 6 | (static_cast<unsigned char>(s[i++]) & 0x3F);
            return cp;
        }
    }

    std::string plainLetters(const std::string &text)
    {
        std::string out;
        bool gap = false;
        auto put = [&](const auto &letter) {
            if (gap && !out.empty())
                out += ' ';
            gap = false;
            out += letter;
        };
        for (size_t i = 0; i < text.size();)
        {
            uint32_t c = nextLetter(text, i);
            if (c >= 0x300 && c <= 0x36F)
                continue; // an accent written on its own
            if (c >= 'A' && c <= 'Z')
                c += 32;
            if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
                put(char(c));
            else if (c >= 0xC0 && c < 0x180 && *kLatin[c - 0xC0] != '?')
                put(kLatin[c - 0xC0]);
            else if (c >= 0x218 && c <= 0x21B) // Romanian S and T with a comma
                put(c < 0x21A ? 's' : 't');
            else if (c >= 0x370 && c != 0x37E && c != 0x387 && !(c >= 0x2000 && c < 0x2E80) && !(c >= 0x3000 && c < 0x3040))
            {
                if (c >= 0x410 && c <= 0x42F) // Cyrillic
                    c += 32;
                else if (c >= 0x400 && c <= 0x40F)
                    c += 80;
                else if (c >= 0x391 && c <= 0x3A9) // Greek
                    c += 32;
                if (c == 0x451 || c == 0x450)
                    c = 0x435;
                else if (c == 0x439 || c == 0x45D)
                    c = 0x438;
                else if (c == 0x457)
                    c = 0x456;
                else if (c == 0x3C2)
                    c = 0x3C3;
                std::string letter;
                sa_util::appendUtf8(letter, c);
                put(letter);
            }
            else if (c != '\'' && c != 0x2019) // "Loc's" is found as "locs"; anything else parts two words
                gap = true;
        }
        return out;
    }

    std::vector<std::string> searchWords(const std::string &typed) { return sa_util::splitWords(plainLetters(typed)); }

    bool fits(const std::string &plainText, const std::vector<std::string> &wanted)
    {
        return std::all_of(wanted.begin(), wanted.end(), [&](const std::string &w) { return sa_util::contains(plainText, w); });
    }

    Category categoryOf(const std::string &written)
    {
        Category c = Category::Other;
        return core::modmeta::parseCategory(written, c) ? c : Category::Other;
    }

    bool passesFilters(const Entry &e, unsigned f)
    {
        return e.pinned || (!((f & WorksHere) && !e.worksHere) && !((f & Installed) && !e.installed) && !((f & NotInstalled) && e.installed) &&
                            !((f & Updates) && !e.update));
    }

    View arrangeEntries(const std::vector<Entry> &entries, const std::vector<std::string> &wanted, unsigned filters, Sort sort)
    {
        View v;
        std::vector<Section> all{size_t(core::modmeta::kCategoryCount)};
        for (size_t i = 0; i < entries.size(); ++i)
        {
            const Entry &e = entries[i];
            Section &s = all[size_t(e.category)];
            ++s.total;
            if (!fits(e.text, wanted))
                continue;
            if (!passesFilters(e, filters))
            {
                ++v.hidden;
                continue;
            }
            s.rows.push_back(int(i));
            ++v.shown;
        }
        for (size_t c = 0; c < all.size(); ++c)
        {
            Section &s = all[c];
            s.category = Category(int(c));
            if (s.rows.empty())
                continue;
            if (sort != Sort::Listed)
                std::stable_sort(s.rows.begin(), s.rows.end(), [&](int a, int b) {
                    const Entry &x = entries[size_t(a)], &y = entries[size_t(b)];
                    if (sort == Sort::Size && x.sizeMb != y.sizeMb)
                        return y.sizeMb < 0 || (x.sizeMb >= 0 && x.sizeMb < y.sizeMb);
                    return x.name < y.name;
                });
            v.sections.push_back(std::move(s));
        }
        return v;
    }

    int passing(const std::vector<Entry> &entries, Filter f)
    {
        return int(std::count_if(entries.begin(), entries.end(), [&](Entry e) { return e.pinned = false, passesFilters(e, f); }));
    }

    unsigned flipped(unsigned filters, Filter f)
    {
        const unsigned out = filters ^ f;
        return !(out & f) ? out : f == Installed ? out & ~unsigned(NotInstalled) : f == NotInstalled ? out & ~unsigned(Installed) : out;
    }

    bool grouped(const std::vector<Entry> &entries)
    {
        return std::any_of(entries.begin(), entries.end(), [](const Entry &e) { return e.category != Category::Other; });
    }
}
