// [sa] Small string helpers the game, the launcher and the headless tests share (header-only, standard C++): case,
// whitespace, prefixes / suffixes, UTF-8 out, the last part of a path written as text. ONE copy here instead of one per
// file (docs/HELPERS.md3_REPORT.md). launcher/core/text.h forwards to it.
#pragma once

#include <cctype>
#include <cstdint>
#include <initializer_list>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace sa_util
{
    // a copy in lower case through std::tolower byte by byte (the game's copies; the same as lowerAscii in the "C" locale,
    // which the game never changes)
    inline std::string lower(std::string s)
    {
        for (char &c : s)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    }

    // a copy in lower case, ASCII letters only (UTF-8 bytes are left alone whatever the locale)
    // '*' and '?' wildcards, case-insensitive ('/' and '\\' are the same) (moved from sa_mods.cpp; also CLEO's file search)
    inline bool wildcard(const std::string &pattern, const std::string &text)
    {
        auto norm = [](std::string s) {
            for (char &c : s)
                c = c == '\\' ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return s;
        };
        const std::string p = norm(pattern), t = norm(text);
        size_t pi = 0, ti = 0, star = std::string::npos, mark = 0;
        while (ti < t.size())
        {
            if (pi < p.size() && (p[pi] == '?' || p[pi] == t[ti]))
                ++pi, ++ti;
            else if (pi < p.size() && p[pi] == '*')
                star = pi++, mark = ti;
            else if (star != std::string::npos)
                pi = star + 1, ti = ++mark;
            else
                return false;
        }
        while (pi < p.size() && p[pi] == '*')
            ++pi;
        return pi == p.size();
    }
    inline std::string lowerAscii(std::string s)
    {
        for (char &c : s)
            if (c >= 'A' && c <= 'Z')
                c = static_cast<char>(c - 'A' + 'a');
        return s;
    }

    // a copy in upper case through std::toupper byte by byte (the game's copies, as lower())
    inline std::string upper(std::string s)
    {
        for (char &c : s)
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        return s;
    }

    // s without the std::isspace characters at both ends
    inline std::string trim(const std::string &s)
    {
        size_t a = 0, b = s.size();
        while (a < b && std::isspace(static_cast<unsigned char>(s[a])))
            ++a;
        while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1])))
            --b;
        return s.substr(a, b - a);
    }

    // s starts with prefix
    inline bool startsWith(std::string_view s, std::string_view prefix)
    {
        return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
    }

    // s ends with suffix
    inline bool endsWith(std::string_view s, std::string_view suffix)
    {
        return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
    }

    // part occurs somewhere in s (std::string::find; an empty part is always found)
    inline bool contains(std::string_view s, std::string_view part) { return s.find(part) != std::string_view::npos; }

    // every `from` in s becomes `to`; whether there was one
    inline bool replaceEvery(std::string &s, std::string_view from, std::string_view to)
    {
        bool any = false;
        for (size_t at = from.empty() ? std::string::npos : s.find(from); at != std::string::npos; at = s.find(from, at + to.size()))
        {
            s.replace(at, from.size(), to);
            any = true;
        }
        return any;
    }

    // whether s is UTF-8 (ASCII is)
    inline bool validUtf8(const std::string &s)
    {
        size_t i = 0;
        while (i < s.size())
        {
            const unsigned char c = static_cast<unsigned char>(s[i]);
            size_t n = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : 99;
            if (n == 99 || i + n >= s.size())
                return false;
            for (size_t k = 1; k <= n; ++k)
                if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80)
                    return false;
            i += n + 1;
        }
        return true;
    }
    // a code point appended as UTF-8 (1 to 4 bytes)
    inline void appendUtf8(std::string &out, uint32_t cp)
    {
        if (cp < 0x80)
            out += static_cast<char>(cp);
        else if (cp < 0x800)
        {
            out += static_cast<char>(0xC0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
        else if (cp < 0x10000)
        {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
        else
        {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }

    // 8-bit text of a PC game file (a CLEO script's file name) as UTF-8: UTF-8 stays as it is; otherwise two letters of
    // 0xC0-0xFF in a row read as Windows-1251 (Cyrillic: Russian mods), else every byte as Latin-1. Never throws, so the
    // result can always become a std::filesystem::path (Windows refuses a name that is not UTF-8).
    inline std::string eightBitToUtf8(const std::string &s)
    {
        if (validUtf8(s))
            return s;
        bool cyrillic = false;
        for (size_t i = 1; i < s.size() && !cyrillic; ++i)
            cyrillic = static_cast<unsigned char>(s[i - 1]) >= 0xC0 && static_cast<unsigned char>(s[i]) >= 0xC0;
        std::string out;
        for (unsigned char c : s)
            appendUtf8(out, cyrillic && c >= 0xC0 ? 0x410u + (c - 0xC0u) : cyrillic && c == 0xA8 ? 0x401u : cyrillic && c == 0xB8 ? 0x451u : c);
        return out;
    }

    // the parts joined with `sep` between them; the separator goes in only once the text is not empty, so empty leading
    // parts leave no separator behind ({"", "a"} -> "a")
    inline std::string join(const std::vector<std::string> &parts, const char *sep)
    {
        std::string s;
        for (const std::string &x : parts)
            s += (s.empty() ? "" : sep) + x;
        return s;
    }

    // s without the characters of `chars` at both ends (trim() strips std::isspace; " \t\r\n" leaves '\v' / '\f')
    inline std::string trimChars(const std::string &s, const char *chars)
    {
        const size_t a = s.find_first_not_of(chars);
        if (a == std::string::npos)
            return {};
        return s.substr(a, s.find_last_not_of(chars) - a + 1);
    }

    // s without ' ', '\t', '\r', '\n' at both ends (trim() also strips '\v' / '\f'): the key=value readers of env.txt / profiles
    inline std::string trimBlank(const std::string &s) { return trimChars(s, " \t\r\n"); }

    // s without the characters of `right` at its end, then without those of `left` at its start: the ini line trims that
    // drop a trailing "\r" (or "\n") but keep a leading one (sa.ini, saved_places.ini, the data home's location.txt)
    inline std::string trimEnds(std::string s, std::string_view right, std::string_view left)
    {
        while (!s.empty() && right.find(s.back()) != std::string_view::npos)
            s.pop_back();
        size_t b = 0;
        while (b < s.size() && left.find(s[b]) != std::string_view::npos)
            ++b;
        return s.substr(b);
    }

    // a control command's "verb rest": split at the first space; no space: verb = all of text, rest = ""
    inline void splitVerb(const std::string &text, std::string &verb, std::string &rest)
    {
        const size_t sp = text.find(' ');
        verb = text.substr(0, sp);
        rest = sp == std::string::npos ? std::string() : text.substr(sp + 1);
    }

    // the parts of `text` between separators (any character of `seps`), in order ("a;;b" -> "a", "", "b"); a trailing
    // separator leaves no empty part after it and an empty text has none
    inline std::vector<std::string> splitParts(const std::string &text, std::string_view seps)
    {
        std::vector<std::string> parts;
        size_t at = 0;
        while (at < text.size())
        {
            size_t end = text.find_first_of(seps, at);
            if (end == std::string::npos)
                end = text.size();
            parts.push_back(text.substr(at, end - at));
            at = end + 1;
        }
        return parts;
    }

    // splitParts at one separator character (it may be '\0')
    inline std::vector<std::string> splitParts(const std::string &text, char sep)
    {
        return splitParts(text, std::string_view(&sep, 1));
    }

    // whether s is exactly one of the words (case-sensitive): isOneOf(ext, {".dff", ".txd"})
    inline bool isOneOf(std::string_view s, std::initializer_list<const char *> words)
    {
        for (const char *w : words)
            if (s == w)
                return true;
        return false;
    }

    // the blank-separated words of a text ("a  b\tc" gives a, b, c)
    inline std::vector<std::string> splitWords(const std::string &text)
    {
        std::vector<std::string> out;
        std::istringstream in(text);
        for (std::string w; in >> w;)
            out.push_back(w);
        return out;
    }

    // the part of a path (as text, either separator) after the last slash
    inline std::string leafName(const std::string &path)
    {
        const size_t cut = path.find_last_of("/\\");
        return cut == std::string::npos ? path : path.substr(cut + 1);
    }

    // a whole decimal number (blanks around it allowed, a sign too), else `fallback` ("", "4x", "1.5" give it): Python's int()
    inline long wholeNumberOr(const std::string &text, long fallback)
    {
        const std::string t = trim(text);
        size_t i = (!t.empty() && (t[0] == '-' || t[0] == '+')) ? 1 : 0;
        if (i >= t.size())
            return fallback;
        long v = 0;
        for (; i < t.size(); ++i)
        {
            if (t[i] < '0' || t[i] > '9' || v > 100000000L)
                return fallback;
            v = v * 10 + (t[i] - '0');
        }
        return t[0] == '-' ? -v : v;
    }

    // how many code points UTF-8 text holds (continuation bytes are not counted)
    inline size_t utf8Length(std::string_view s)
    {
        size_t n = 0;
        for (unsigned char c : s)
            n += (c & 0xC0) != 0x80;
        return n;
    }

    // the first `maxPoints` code points of UTF-8 text (never half of one)
    inline std::string utf8Prefix(const std::string &s, size_t maxPoints)
    {
        size_t points = 0, i = 0;
        for (; i < s.size(); ++i)
            if ((static_cast<unsigned char>(s[i]) & 0xC0) != 0x80 && points++ == maxPoints)
                break;
        return s.substr(0, i);
    }

    // a folder name from any text: letters of every alphabet, digits and " ._-()+" stay, the rest becomes _ (tools/mods.py clean_name)
    inline std::string nameCharsOnly(const std::string &s)
    {
        const bool utf8 = validUtf8(s);
        std::string out;
        for (unsigned char c : s)
            out += ((c >= 0x80 && utf8) || (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                    std::string_view(" ._-()+").find(static_cast<char>(c)) != std::string_view::npos)
                       ? static_cast<char>(c)
                       : '_';
        return out;
    }

    // the pieces between every `sep`, empty ones too ("" gives one empty piece)
    inline std::vector<std::string> split(const std::string &s, char sep)
    {
        std::vector<std::string> out;
        std::string cur;
        for (char c : s)
        {
            if (c == sep)
            {
                out.push_back(cur);
                cur.clear();
            }
            else
                cur += c;
        }
        out.push_back(cur);
        return out;
    }
}
