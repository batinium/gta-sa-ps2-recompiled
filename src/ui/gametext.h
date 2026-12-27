// [sa] The in-game menus' language (F2, F5, the toasts, notices, hints, the welcome and report panels). The English text in the
// code is the key: the shared widgets look it up where they DRAW or MEASURE a label, a help, a button or a toast (ui/theme.h,
// ui/prompts.cpp, ...), so the code that makes a text keeps working with the English one (search by text, layout tables,
// `menu rows`, logs, reports). A language is one file, src/ui/lang/<code>.lang, built into the game (every platform: desktop, the
// .app, Android, iOS); a file in <data folder>/lang/ with the same code replaces it, a new code adds a language. A text the
// language lacks shows in English.
//
// The same file format and parser as the launcher's (src/util/langfile.h, tools/i18n.py extract-game | check-game). Which
// language: SA_MENU_LANG (a code, tests), else F2 > Interface > Menu language when it names one, else the launcher's choice
// (launcher.ini `language=`, "system" = the operating system's), English when there is no file for it.
//
// Texts put together with a number or a name are patterns: trf("Saved to {0}", {name}); the common ones are listed in the
// language files. Texts of mods, file names, key names, control channel answers, logs and reports are never translated.
#pragma once

#include <initializer_list>
#include <string>
#include <vector>

namespace ui::gametext
{
    // the files built into the game: generated at configure time from src/ui/lang/*.lang (CMakeLists.txt)
    struct EmbeddedLang
    {
        const char *text;
    };
    extern const EmbeddedLang kEmbedded[];
    extern const int kEmbeddedCount;

    struct Language
    {
        std::string code; // "de", "pt-BR"
        std::string name; // in its own language: "Deutsch"
    };

    // Reads the built-in languages and the ones in `extraFolder` (may be empty). Once, at start; again replaces them.
    void init(const std::string &extraFolder);
    // The game's start: init(<settings folder>/lang), the launcher's choice from <settings folder>/launcher.ini (`language=`),
    // the operating system's language `system`. Before the settings are registered (registerSettings lists the languages).
    void startFrom(const std::string &settingsFolder, const std::string &system);
    // Which sources decide: `launcher` = the launcher's `language=` ("" none, "system" the OS's), `system` = the operating
    // system's language as a code ("en-US", "pt_BR"). Call after init(), and again when either changes.
    void setSources(const std::string &launcher, const std::string &system);
    // The language the player fixed ("" or "system": as in the launcher); live, takes effect on the next frame.
    void choose(const std::string &fixed);

    const std::vector<Language> &languages(); // English first, the others by their own name
    const std::string &codeInUse();             // the code in use ("en" when the file is missing)
    std::string codeNow();                     // the same for another thread than the one that draws
    std::string codeWanted();                  // the code asked for, also one these menus have no file for ("it"; the system's may be "it-IT")
    bool english();                            // nothing to look up
    unsigned generation();                     // changes with the language: caches of measured text start again

    // ---- lookups: the English text is the key ----
    // A text the language has no line for comes back as it is: the result is valid as long as the argument and the language.
    const std::string &tr(const std::string &english);
    // A string literal (cached by its address: no hash after the first time).
    const std::string &tr(const char *literal);
    std::string tr(std::string &&temporary) = delete; // `const std::string &t = tr(a + b)` would dangle: use trs()
    // By value, for a text made on the spot.
    std::string trs(const std::string &english);
    // {0} {1} replaced by the values; the pattern is a literal and is looked up first
    std::string trf(const char *pattern, std::initializer_list<std::string> values);
    // one / other by n ("{0} mod" / "{0} mods"), {0} is n
    std::string trn(const char *one, const char *other, long n);

    // A text for a toast or notice that carries values: the English form (plainText(): logs, reports, tests) and the player's
    // language (what tr() makes of it on the screen) from one string, so the code that logs and beeps keeps the English.
    // Pass it only to what ends in tr() (notify, showToast, the shared widgets). A longer text may hold several of them between
    // other pieces (a help text of a few lines), and a value may be a tagged text itself; never cut one, plainText() it before
    // it is compared or sent as an answer.
    std::string tagged(const char *pattern, std::initializer_list<std::string> values);
    std::string plainText(const std::string &maybeTagged); // the English text; a plain string comes back as it is

    // ---- search ----
    // True when `needle` (lower case) is in `english` or in its translation (case-insensitive, ASCII and UTF-8 bytes as they
    // are): a search finds both the word the player sees and the English one.
    bool matchesText(const std::string &english, const std::string &needle);

    // ---- tests, tools ----
    // Collects the texts tr() found no translation for (the control command `i18n misses`); off by default.
    void traceMisses(bool on);
    std::vector<std::string> misses();
    size_t textCount(); // the lines of the language in use

    // ---- the F2 setting ----
    // The setting's value for a language code (0: as in the launcher) and back; stable, so adding a language shifts nothing.
    int valueForCode(const std::string &code);
    std::string codeForValue(int value); // "" for 0 and for a value no language has
    // F2 > Interface > Menu language (page "Interface", section "Menus"): registered once, after init().
    void registerSettings();
}

// marks a text that is translated later (an array of titles, a table): the extractor finds it, tr() is applied where it is shown
#define TR_NOOP(text) text
