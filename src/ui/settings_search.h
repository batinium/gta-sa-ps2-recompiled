// [shared] The search of the settings menu (docs/SETTINGS.md "Search"), the plain C++ half: rows in, ranked results out. No Dear ImGui, no
// settings registry, no game: tests/settings_search builds it alone (tools/settings_search_check.py). What a player types and what is found:
//   - capitals and accents do not matter, the words come in any order, the beginning of a word is enough, a small typing error is forgiven;
//   - the text of the player's language and the English one are both found, and so are the names and places a row had in older versions;
//   - everyday words ("lag", "blurry") lead to the settings they mean: the table in settings_search_words.cpp.
// The order of the results: the whole label, then a word of the label (or of an old label), then an everyday word, then the page, then
// the choices and the help. A row has to match every word; when none does, the rows that match the most words are shown.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace ui::search
{
    // The English texts; `translate` below gives the player's.
    struct Row
    {
        std::string key;
        std::string label, help;
        std::vector<std::string> choices;
        std::vector<std::string> path; // the page, then what it is under: {"Controls", "Touch"}
        bool rare = false;             // Advanced or Support: behind an everyday setting that matches as well
    };
    struct Hit
    {
        size_t row = 0; // the place in the list given to build()
        int score = 0;
    };

    // Everyday words for a setting. `words`: phrases with commas between them, in the menu languages too. `keys`: settings, the one that is
    // meant most first; a '*' at the end takes every key that begins like this.
    struct Words
    {
        const char *words, *keys;
    };
    extern const Words kWords[];
    extern const size_t kWordsCount;
    // What a row was called and where it was: a player may have it from an old guide or video. "" where nothing changed.
    struct Old
    {
        const char *keys, *labels, *places; // commas between several
    };
    extern const Old kOld[];
    extern const size_t kOldCount;
    // Searches to choose from, for a player who cannot or does not want to type.
    extern const char *const kCommon[];
    extern const size_t kCommonCount;
    constexpr size_t kCommonTouch = 2; // the first ones are about the on-screen buttons

    // Lower case without accents, everything that is no letter and no digit a blank: "Größe (HUD)" -> "grosse hud".
    std::string foldText(const std::string &text);

    using Translate = std::function<std::string(const std::string &)>;

    class Index
    {
    public:
        void build(std::vector<Row> rows, const Translate &translate = {});
        std::vector<Hit> find(const std::string &text, size_t limit = 40) const; // best first; fast enough for every key press
        const std::vector<Row> &rows() const { return rows_; }
        bool empty() const { return rows_.empty(); }

    private:
        enum Field : uint8_t { Label, OldLabel, Place, OldPlace, Choice, Help, kFields };
        struct Word
        {
            uint32_t id;
            Field field;
        };
        struct Phrase
        {
            std::vector<uint32_t> words;
            int place; // how far behind the first setting of its line
        };
        struct Entry
        {
            std::vector<Word> words;
            std::vector<Phrase> phrases;
            std::vector<std::string> labels, oldLabels, headings; // folded, whole
            int labelWords = 1;
        };
        uint32_t idOf(const std::string &word);
        std::vector<uint32_t> idsOf(const std::string &folded);
        void add(Entry &e, Field field, const std::string &text, bool pairs);

        std::vector<Row> rows_;
        std::vector<Entry> entries_;
        std::vector<std::string> dictionary_;
        std::unordered_map<std::string, uint32_t> ids_;
    };
}
