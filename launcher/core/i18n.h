// Translations. The English text in the code is the key: tr("Play") gives the player's language, or the English when the
// language has no line for it. Languages are text files in launcher/lang/*.lang, built into the launcher; a file in
// <build>/lang/ with the same code replaces the built-in one (translators try a file without rebuilding).
//
// A .lang file: "# comment" lines, "@code es", "@name Espanol" (the language's own name), then one line per text:
//     English text<TAB>Translation          (\n, \t and \\ are escapes; {0} {1} stand for values the code puts in)
// tools/i18n.py extracts the texts from the code (en.lang is the template) and checks every language against it.
#pragma once

#include <initializer_list>
#include <string>
#include <vector>

namespace i18n
{
    struct EmbeddedLang
    {
        const char *text;
    };
    extern const EmbeddedLang kEmbedded[]; // generated at configure time from lang/*.lang (CMakeLists.txt)
    extern const int kEmbeddedCount;

    struct Language
    {
        std::string code; // "es", "pt-BR"
        std::string name; // in its own language: "Espanol"
    };

    // reads the built-in languages and the ones in `extraFolder` (may be empty); picks `wanted`
    // ("system" = the operating system's language, else the code; unknown = English)
    void init(const std::string &wanted, const std::string &extraFolder, const std::string &systemLanguage);
    void select(const std::string &wanted, const std::string &systemLanguage);
    const std::vector<Language> &languages(); // English first
    const std::string &current();              // the code in use

    // the text in the language; the English when there is none. The reference stays valid until the language changes.
    const std::string &tr(const char *english);
    const std::string &tr(const std::string &english);
    // {0} {1}... replaced by the values (word order differs between languages: always number them)
    std::string fmt(const std::string &pattern, std::initializer_list<std::string> values);
    inline std::string trf(const char *english, std::initializer_list<std::string> values) { return fmt(tr(english), values); }
    // one / other: both forms are texts of their own ("{0} file" / "{0} files"); {0} is n
    std::string trn(const char *one, const char *other, long n);
}

// the short names the screens use
using i18n::tr;
using i18n::trf;
using i18n::trn;

// marks a text that is translated later (an array of titles, a table): the extractor finds it, tr() is applied where it is shown
#define TR_NOOP(text) text
