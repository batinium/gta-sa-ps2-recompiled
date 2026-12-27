// See settings_search.h.
#include "ui/settings_search.h"

#include "util/str.h"

#include <algorithm>
#include <cstdlib>

namespace ui::search
{
    namespace
    {
        // How a typed word fits a word of a row.
        enum Fit : uint8_t { None, Typo, Inside, Start, Whole };
        // points of a word by where it was found (Field) and how it fits; 0: not counted there
        constexpr int kPoints[6][5] = {
            {0, 800, 900, 1000, 1100}, // label
            {0, 760, 770, 850, 890},   // an old label
            {0, 300, 320, 360, 400},   // page and group
            {0, 0, 0, 310, 330},       // an old place
            {0, 0, 0, 230, 260},       // a choice
            {0, 0, 0, 170, 200},       // help
        };
        constexpr int kPhrasePoints[5] = {0, 610, 0, 680, 720}; // an everyday word
        constexpr int kWholeLabel = 4000, kWholeOldLabel = 1120, kWholePhrase = 1400, kWholeHeading = 1000;

        // The base letter of an accented one (Latin-1 and Latin Extended-A, which hold every menu language written in Latin letters);
        // "" for a combining accent, nullptr: the character stays as it is.
        const char *plainLetter(uint32_t c)
        {
            static const char latin1[] = "aaaaaaaceeeeiiiidnooooo ouuuuyty";
            static const char extendedA[] = "aaaaaaccccccccddddeeeeeeeeeegggggggghhhhiiiiiiiiiiiijjkkkllllllllllnnnnnnnnnoooooooorrrrrrssssssssttttttuuuuuuuuuuuuwwyyyzzzzzzs";
            static char one[2] = {};
            if (c == 0xC6 || c == 0xE6)
                return "ae";
            if (c == 0xDE || c == 0xFE)
                return "th";
            if (c == 0xDF)
                return "ss";
            if (c >= 0xC0 && c <= 0xFF)
            {
                one[0] = latin1[(c - 0xC0) & 31];
                return one;
            }
            if (c == 0x152 || c == 0x153)
                return "oe";
            if (c >= 0x100 && c <= 0x17F)
            {
                one[0] = extendedA[c - 0x100];
                return one;
            }
            return c >= 0x300 && c <= 0x36F ? "" : nullptr;
        }

        // One UTF-8 character from `at`, which moves behind it; a broken byte comes back as a blank.
        uint32_t nextCharacter(const std::string &s, size_t &at)
        {
            const unsigned char c = static_cast<unsigned char>(s[at++]);
            const int more = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
            if (more <= 0)
                return more ? ' ' : c;
            uint32_t cp = c & (0x3Fu >> more);
            for (int i = 0; i < more; ++i, ++at)
            {
                if (at >= s.size() || (static_cast<unsigned char>(s[at]) & 0xC0) != 0x80)
                    return ' ';
                cp = cp << 6 | (static_cast<unsigned char>(s[at]) & 0x3Fu);
            }
            return cp;
        }

        std::vector<std::string> pieces(const std::string &s, char by)
        {
            std::vector<std::string> out = sa_util::split(s, by);
            out.erase(std::remove(out.begin(), out.end(), std::string()), out.end());
            return out;
        }

        // How many wrong, missing, additional or swapped letters lie between `typed` and `word`, or the beginning of `word` (it is still being
        // typed); more than `most`: most + 1.
        int errors(const std::string &typed, const std::string &word, int most)
        {
            const size_t n = typed.size(), m = std::min(word.size(), n + static_cast<size_t>(most));
            if (n > 40 || m + static_cast<size_t>(most) < n)
                return most + 1;
            int rows[3][44];
            for (size_t j = 0; j <= m; ++j)
                rows[0][j] = static_cast<int>(j);
            for (size_t i = 1; i <= n; ++i)
            {
                int *now = rows[i % 3], *before = rows[(i + 2) % 3], *twice = rows[(i + 1) % 3];
                now[0] = static_cast<int>(i);
                int least = now[0];
                for (size_t j = 1; j <= m; ++j)
                {
                    now[j] = std::min({before[j] + 1, now[j - 1] + 1, before[j - 1] + (typed[i - 1] != word[j - 1])});
                    if (i > 1 && j > 1 && typed[i - 1] == word[j - 2] && typed[i - 2] == word[j - 1])
                        now[j] = std::min(now[j], twice[j - 2] + 1);
                    least = std::min(least, now[j]);
                }
                if (least > most)
                    return most + 1;
            }
            const int *last = rows[n % 3];
            return *std::min_element(last, last + m + 1);
        }

        Fit fitOf(const std::string &typed, const std::string &word)
        {
            if (word.compare(0, typed.size(), typed) == 0)
                return word.size() == typed.size() || (typed.size() >= 3 && word.size() == typed.size() + 1 && word.back() == 's') ? Whole : Start; // "save" and "saves" are one word
            return typed.size() >= 3 && word.find(typed) != std::string::npos ? Inside : None;
        }

        // Words that say nothing about the setting ("how do I change the ...")
        bool isFiller(const std::string &word)
        {
            static const std::string list = " a an and are can change do does for how i in is it my of on or set the there to want what where with ";
            return list.find(" " + word + " ") != std::string::npos;
        }

        bool keyMatches(const std::string &pattern, const std::string &key)
        {
            const size_t star = pattern.find('*'), tail = star == std::string::npos ? 0 : pattern.size() - star - 1;
            if (star == std::string::npos)
                return pattern == key;
            return key.size() >= star + tail && key.compare(0, star, pattern, 0, star) == 0 && key.compare(key.size() - tail, tail, pattern, star + 1, tail) == 0;
        }
    }

    std::string foldText(const std::string &text)
    {
        std::string out;
        for (size_t at = 0; at < text.size();)
        {
            const uint32_t c = nextCharacter(text, at);
            if (c < 0x80)
            {
                const char l = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
                if ((l >= 'a' && l <= 'z') || (l >= '0' && l <= '9'))
                    out += l;
                else if (l != '\'' && !out.empty() && out.back() != ' ') // "game's" is one word
                    out += ' ';
            }
            else if (const char *plain = plainLetter(c))
                out += plain;
            else if (c == 0x2019) // the typographic apostrophe
                continue;
            else if (c < 0xC0 || (c >= 0x2000 && c <= 0x2BFF)) // signs, arrows, dashes
                out += out.empty() || out.back() == ' ' ? "" : " ";
            else if ((c >= 0x410 && c <= 0x42F) || (c >= 0x391 && c <= 0x3A9)) // Cyrillic and Greek capitals (a language file of the player's own)
                sa_util::appendUtf8(out, c + 0x20);
            else
                sa_util::appendUtf8(out, c);
        }
        while (!out.empty() && out.back() == ' ')
            out.pop_back();
        return out;
    }

    uint32_t Index::idOf(const std::string &word)
    {
        const auto [it, fresh] = ids_.try_emplace(word, static_cast<uint32_t>(dictionary_.size()));
        if (fresh)
            dictionary_.push_back(word);
        return it->second;
    }

    std::vector<uint32_t> Index::idsOf(const std::string &folded)
    {
        std::vector<uint32_t> out;
        const std::vector<std::string> words = pieces(folded, ' ');
        const bool all = std::all_of(words.begin(), words.end(), isFiller);
        for (const std::string &w : words)
            if (all || !isFiller(w)) // find() leaves them out as well
                out.push_back(idOf(w));
        return out;
    }

    // `pairs`: two neighbours count as one word too ("frame rate" is found with "framerate")
    void Index::add(Entry &e, Field field, const std::string &text, bool pairs)
    {
        const std::vector<std::string> words = pieces(foldText(text), ' ');
        const auto put = [&](const std::string &w) {
            const uint32_t id = idOf(w);
            if (std::none_of(e.words.begin(), e.words.end(), [&](const Word &x) { return x.id == id && x.field == field; }))
                e.words.push_back({id, field});
        };
        for (size_t i = 0; i < words.size(); ++i)
        {
            put(words[i]);
            if (pairs && i + 1 < words.size() && words[i].size() > 1)
                put(words[i] + words[i + 1]);
        }
    }

    void Index::build(std::vector<Row> rows, const Translate &translate)
    {
        rows_ = std::move(rows);
        entries_.assign(rows_.size(), {});
        dictionary_.clear();
        ids_.clear();
        const auto both = [&](const std::string &english, const std::function<void(const std::string &)> &take) {
            if (english.empty())
                return;
            take(english);
            if (translate)
                if (const std::string t = translate(english); t != english)
                    take(t);
        };
        const auto listed = [](const char *list, const std::function<void(const std::string &)> &take) {
            for (const std::string &one : pieces(list, ','))
                take(sa_util::trim(one));
        };
        for (size_t i = 0; i < rows_.size(); ++i)
        {
            const Row &r = rows_[i];
            Entry &e = entries_[i];
            both(r.label, [&](const std::string &t) { add(e, Label, t, true), e.labels.push_back(foldText(t)); });
            e.labelWords = std::max(1, static_cast<int>(pieces(e.labels.empty() ? "" : e.labels.back(), ' ').size()));
            for (const std::string &p : r.path)
                both(p, [&](const std::string &t) { add(e, Place, t, false), e.headings.push_back(foldText(t)); });
            for (const std::string &c : r.choices)
                both(c, [&](const std::string &t) { add(e, Choice, t, false); });
            both(r.help, [&](const std::string &t) { add(e, Help, t, false); });
            for (size_t k = 0; k < kOldCount; ++k)
                if (const std::vector<std::string> keys = pieces(kOld[k].keys, ' '); std::any_of(keys.begin(), keys.end(), [&](const std::string &one) { return keyMatches(one, r.key); }))
                {
                    listed(kOld[k].labels, [&](const std::string &one) { both(one, [&](const std::string &t) { add(e, OldLabel, t, true), e.oldLabels.push_back(foldText(t)); }); });
                    listed(kOld[k].places, [&](const std::string &one) { both(one, [&](const std::string &t) { add(e, OldPlace, t, false); }); });
                }
            for (size_t k = 0; k < kWordsCount; ++k)
            {
                int place = 0;
                bool meant = false;
                for (const std::string &pattern : pieces(kWords[k].keys, ' '))
                {
                    if ((meant = keyMatches(pattern, r.key)))
                        break;
                    ++place;
                }
                if (meant)
                    both(kWords[k].words, [&](const std::string &t) {
                        listed(t.c_str(), [&](const std::string &one) {
                            const std::string words = foldText(one);
                            e.phrases.push_back({idsOf(words), place});
                            if (std::count(words.begin(), words.end(), ' ') == 1) // "fullscreen" for "full screen"
                                e.phrases.push_back({{idOf(sa_util::join(pieces(words, ' '), ""))}, place});
                        });
                    });
            }
        }
    }

    std::vector<Hit> Index::find(const std::string &text, size_t limit) const
    {
        const std::string whole = foldText(text);
        std::vector<std::string> words = pieces(whole, ' ');
        if (words.empty())
            return {};
        if (std::any_of(words.begin(), words.end(), [](const std::string &w) { return !isFiller(w); }))
            words.erase(std::remove_if(words.begin(), words.end(), isFiller), words.end());
        if (words.size() > 8)
            words.resize(8);
        const size_t count = words.size();
        for (size_t i = 0; i + 1 < count; ++i) // "full screen" finds "Fullscreen"
            words.push_back(words[i] + words[i + 1]);

        // how each typed word fits each word there is; a typing error counts only for a word that fits nothing
        std::vector<std::vector<uint8_t>> fits(words.size(), std::vector<uint8_t>(dictionary_.size(), None));
        for (size_t w = 0; w < words.size(); ++w)
        {
            bool any = false;
            for (size_t d = 0; d < dictionary_.size(); ++d)
            {
                fits[w][d] = fitOf(words[w], dictionary_[d]);
                any = any || fits[w][d] >= Start;
            }
            if (w >= count) // a pair: only what begins like it
                for (uint8_t &f : fits[w])
                    f = f >= Start ? f : static_cast<uint8_t>(None);
            else if (const int most = words[w].size() >= 8 ? 2 : words[w].size() >= 4 ? 1 : 0; !any && most)
                for (size_t d = 0; d < dictionary_.size(); ++d)
                    if (fits[w][d] == None && dictionary_[d].size() >= 4 && errors(words[w], dictionary_[d], most) <= most)
                        fits[w][d] = Typo;
        }

        std::vector<Hit> hits;
        std::vector<size_t> matched(entries_.size(), 0);
        size_t most = 0;
        std::vector<int> points(words.size()), meant(words.size()); // meant: the everyday words name this row as well
        for (size_t i = 0; i < entries_.size(); ++i)
        {
            const Entry &e = entries_[i];
            std::fill(points.begin(), points.end(), 0);
            std::fill(meant.begin(), meant.end(), 0);
            int phrase = 0; // exactly an everyday word of this row: before a label that only has the word in it
            for (size_t w = 0; w < words.size(); ++w)
                for (const Word &x : e.words)
                    if (x.field != Help || words[w].size() >= 3)
                        points[w] = std::max(points[w], kPoints[x.field][fits[w][x.id]]);
            for (const Phrase &p : e.phrases)
            {
                // the phrase counts when all of it was typed, or when all that was typed belongs to it (the rest may still come)
                size_t typed = 0, met = 0;
                int own[16] = {};
                for (size_t w = 0; w < count; ++w)
                {
                    for (uint32_t id : p.words)
                        own[w] = std::max(own[w], kPhrasePoints[fits[w][id]]);
                    typed += own[w] > 0;
                }
                for (uint32_t id : p.words)
                    met += std::any_of(fits.begin(), fits.begin() + static_cast<std::ptrdiff_t>(count), [&](const std::vector<uint8_t> &f) { return kPhrasePoints[f[id]] > 0; });
                if (!typed || (typed < count && met < p.words.size()))
                    continue;
                const int behind = std::min(p.place, 6) * 8; // the setting meant most comes first, among those with the word in the label too
                if (typed == count && met == p.words.size() && std::all_of(own, own + std::min<size_t>(count, 16), [](int o) { return o >= kPhrasePoints[Whole]; }))
                    phrase = std::max(phrase, kWholePhrase - behind * 5);
                const int extra = (met == p.words.size() ? 60 : 0) - behind;
                for (size_t w = 0; w < count; ++w)
                    if (own[w])
                        meant[w] = std::max(meant[w], 60 - behind), points[w] = std::max(points[w], own[w] + extra);
            }
            for (size_t w = count; w < words.size(); ++w)
                if (points[w])
                    points[w - count] = std::max(points[w - count], points[w]), points[w - count + 1] = std::max(points[w - count + 1], points[w]);

            int sum = 0;
            for (size_t w = 0; w < count; ++w)
                sum += points[w] + (points[w] >= kPoints[Label][Inside] ? meant[w] : 0), matched[i] += points[w] > 0;
            if (!matched[i])
                continue;
            most = std::max(most, matched[i]);
            int score = sum / static_cast<int>(count);
            if (std::find(e.labels.begin(), e.labels.end(), whole) != e.labels.end())
                score = kWholeLabel;
            else if (std::find(e.oldLabels.begin(), e.oldLabels.end(), whole) != e.oldLabels.end())
                score = kWholeOldLabel;
            else if (std::find(e.headings.begin(), e.headings.end(), whole) != e.headings.end())
                score = std::max(score, kWholeHeading); // the group's own rows before others with a word of it
            score = std::max(score, phrase);
            score += std::max(0, 20 - 4 * std::abs(e.labelWords - static_cast<int>(count))) - (rows_[i].rare ? 25 : 0); // the label that says little else first
            hits.push_back({i, score});
        }
        hits.erase(std::remove_if(hits.begin(), hits.end(), [&](const Hit &h) { return matched[h.row] < most; }), hits.end());
        std::stable_sort(hits.begin(), hits.end(), [](const Hit &a, const Hit &b) { return a.score > b.score; });
        std::vector<Hit> out;
        for (const Hit &h : hits) // a setting that is listed in two places: once, where it matches best
            if (out.size() < limit && std::none_of(out.begin(), out.end(), [&](const Hit &o) { return rows_[o.row].key == rows_[h.row].key; }))
                out.push_back(h);
        return out;
    }
}
