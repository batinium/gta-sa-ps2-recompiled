// [sa] See scrub.h. Hand-written matchers (no std::regex: logs run to megabytes and libstdc++'s regex recurses per
// character); each one is the regular expression of tools/bugreport.py / DeviceReport.java it stands for, named above it.
#include "debug/scrub.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <set>

namespace sa_debug
{
    namespace
    {
        bool isSpace(unsigned char c) { return c == ' ' || (c >= 9 && c <= 13); }
        bool isAlpha(unsigned char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }
        bool isAlnum(unsigned char c) { return isAlpha(c) || (c >= '0' && c <= '9'); }
        // Python's \w for text that is mostly ASCII: letters, digits, _ and every byte of a UTF-8 letter
        bool isWord(unsigned char c) { return isAlnum(c) || c == '_' || c >= 0x80; }
        bool isSlash(char c) { return c == '/' || c == '\\'; }
        char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

        using Matcher = size_t (*)(const std::string &, size_t); // length of the match at i, 0: none

        std::string applyRule(const std::string &text, Matcher match, const std::string &replacement)
        {
            std::string out;
            out.reserve(text.size());
            for (size_t i = 0; i < text.size();)
            {
                const size_t n = match(text, i);
                if (n)
                {
                    out += replacement;
                    i += n;
                }
                else
                    out += text[i++];
            }
            return out;
        }

        std::string replaceLiteral(const std::string &text, const std::string &from, const std::string &to)
        {
            if (from.empty())
                return text;
            std::string out;
            size_t i = 0;
            for (;;)
            {
                const size_t p = text.find(from, i);
                if (p == std::string::npos)
                    break;
                out.append(text, i, p - i);
                out += to;
                i = p + from.size();
            }
            out.append(text, i, std::string::npos);
            return out;
        }

        bool startsAt(const std::string &t, size_t i, const char *lit)
        {
            for (size_t k = 0; lit[k]; ++k)
                if (i + k >= t.size() || t[i + k] != lit[k])
                    return false;
            return true;
        }
        bool startsAtNoCase(const std::string &t, size_t i, const char *lit)
        {
            for (size_t k = 0; lit[k]; ++k)
                if (i + k >= t.size() || lower(t[i + k]) != lit[k])
                    return false;
            return true;
        }

        // (?:\b[A-Za-z]:)?[\\/][^\s"'=]*?\.(?:iso|ISO|bin|BIN)\b      any path to a disc image
        size_t matchDiscImage(const std::string &t, size_t i)
        {
            size_t p = i;
            if (!isSlash(t[i]))
            {
                const bool drive = isAlpha(static_cast<unsigned char>(t[i])) && i + 2 < t.size() && t[i + 1] == ':' && isSlash(t[i + 2]) &&
                                   (i == 0 || !isWord(static_cast<unsigned char>(t[i - 1])));
                if (!drive)
                    return 0;
                p = i + 2;
            }
            for (size_t q = p + 1; q < t.size(); ++q)
            {
                const unsigned char c = static_cast<unsigned char>(t[q]);
                if (isSpace(c) || c == '"' || c == '\'' || c == '=')
                    return 0;
                if (c == '.' &&
                    (startsAt(t, q + 1, "iso") || startsAt(t, q + 1, "ISO") || startsAt(t, q + 1, "bin") || startsAt(t, q + 1, "BIN") ||
                     startsAt(t, q + 1, "chd") || startsAt(t, q + 1, "CHD")) &&
                    (q + 4 >= t.size() || !isWord(static_cast<unsigned char>(t[q + 4]))))
                    return q + 4 - i;
            }
            return 0;
        }

        // the run of characters of [^/\s"'] (and not \ when asked) from `from`: its length
        size_t component(const std::string &t, size_t from, bool stopAtBackslash)
        {
            size_t e = from;
            while (e < t.size())
            {
                const unsigned char c = static_cast<unsigned char>(t[e]);
                if (isSpace(c) || c == '"' || c == '\'' || c == '/' || (stopAtBackslash && c == '\\'))
                    break;
                ++e;
            }
            return e - from;
        }

        // /Users/[^/\s"']+        macOS
        size_t matchMacHome(const std::string &t, size_t i)
        {
            if (!startsAt(t, i, "/Users/"))
                return 0;
            const size_t n = component(t, i + 7, false);
            return n ? 7 + n : 0;
        }
        // /home/[^/\s"']+         Linux
        size_t matchLinuxHome(const std::string &t, size_t i)
        {
            if (!startsAt(t, i, "/home/"))
                return 0;
            const size_t n = component(t, i + 6, false);
            return n ? 6 + n : 0;
        }
        // [A-Za-z]:[\\/]+Users[\\/]+[^\\/\s"']+    Windows (case-insensitive)
        size_t matchWinHome(const std::string &t, size_t i)
        {
            if (!isAlpha(static_cast<unsigned char>(t[i])) || i + 2 >= t.size() || t[i + 1] != ':' || !isSlash(t[i + 2]))
                return 0;
            size_t p = i + 2;
            while (p < t.size() && isSlash(t[p]))
                ++p;
            if (!startsAtNoCase(t, p, "users"))
                return 0;
            p += 5;
            if (p >= t.size() || !isSlash(t[p]))
                return 0;
            while (p < t.size() && isSlash(t[p]))
                ++p;
            const size_t n = component(t, p, true);
            return n ? p + n - i : 0;
        }

        // content://\S+
        size_t matchContent(const std::string &t, size_t i)
        {
            if (!startsAt(t, i, "content://"))
                return 0;
            size_t e = i + 10;
            while (e < t.size() && !isSpace(static_cast<unsigned char>(t[e])))
                ++e;
            return e > i + 10 ? e - i : 0;
        }
        bool pathStop(unsigned char c) { return isSpace(c) || c == ':' || c == ';' || c == ',' || c == ')'; }
        size_t tokenAfter(const std::string &t, size_t i, const char *prefix)
        {
            if (!startsAt(t, i, prefix))
                return 0;
            const size_t from = i + std::char_traits<char>::length(prefix);
            size_t e = from;
            while (e < t.size() && !pathStop(static_cast<unsigned char>(t[e])))
                ++e;
            return e > from ? e - i : 0;
        }
        // /storage/[^\s:;,)]+   /sdcard/[^\s:;,)]+   /data/app/[^\s:;,)]+
        size_t matchStorage(const std::string &t, size_t i) { return tokenAfter(t, i, "/storage/"); }
        size_t matchSdcard(const std::string &t, size_t i) { return tokenAfter(t, i, "/sdcard/"); }
        size_t matchDataApp(const std::string &t, size_t i) { return tokenAfter(t, i, "/data/app/"); }
        // /data/(?:user|data)/\d*/?[^\s/]+
        size_t matchDataUser(const std::string &t, size_t i)
        {
            if (!startsAt(t, i, "/data/user/") && !startsAt(t, i, "/data/data/"))
                return 0;
            const size_t p = i + 11;
            size_t d = p;
            while (d < t.size() && t[d] >= '0' && t[d] <= '9')
                ++d;
            // \d* is greedy and backs off one digit at a time; the / is optional (tried present first)
            for (size_t digitsEnd = d + 1; digitsEnd-- > p;)
                for (int slash = 1; slash >= 0; --slash)
                {
                    size_t q = digitsEnd;
                    if (slash)
                    {
                        if (q >= t.size() || t[q] != '/')
                            continue;
                        ++q;
                    }
                    size_t e = q;
                    while (e < t.size() && !isSpace(static_cast<unsigned char>(t[e])) && t[e] != '/')
                        ++e;
                    if (e > q)
                        return e - i;
                }
            return 0;
        }
        // [A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\.[A-Za-z]{2,}
        bool localChar(unsigned char c) { return isAlnum(c) || c == '.' || c == '_' || c == '%' || c == '+' || c == '-'; }
        size_t matchEmail(const std::string &t, size_t i)
        {
            if (!localChar(static_cast<unsigned char>(t[i])) || (i > 0 && localChar(static_cast<unsigned char>(t[i - 1]))))
                return 0; // a run is tried from its first character only (a later start ends the same way)
            size_t e = i;
            while (e < t.size() && localChar(static_cast<unsigned char>(t[e])))
                ++e;
            if (e >= t.size() || t[e] != '@')
                return 0;
            const size_t d = e + 1;
            size_t de = d;
            while (de < t.size() && (isAlnum(static_cast<unsigned char>(t[de])) || t[de] == '.' || t[de] == '-'))
                ++de;
            // greedy domain, backing off to the last dot (one or more characters after the @) followed by 2+ letters
            for (size_t dot = de; dot-- > d + 1;)
            {
                if (t[dot] != '.')
                    continue;
                size_t letters = 0;
                while (dot + 1 + letters < t.size() && isAlpha(static_cast<unsigned char>(t[dot + 1 + letters])))
                    ++letters;
                if (letters >= 2)
                    return dot + 1 + letters - i;
            }
            return 0;
        }

        // (?i)\b(?:token|password|passwd)\b["']?\s*[:=]\s*["']?[^\s"',;&]+  : the whole field (tools/bugreport.py _SECRET_FIELD)
        bool wordChar(unsigned char c) { return isAlnum(c) || c == '_'; }
        size_t matchSecretField(const std::string &t, size_t i)
        {
            if (i > 0 && wordChar(static_cast<unsigned char>(t[i - 1])))
                return 0;
            size_t k = 0;
            for (const char *w : {"token", "password", "passwd"})
                if (startsAtNoCase(t, i, w))
                {
                    k = std::char_traits<char>::length(w);
                    break;
                }
            if (!k || (i + k < t.size() && wordChar(static_cast<unsigned char>(t[i + k]))))
                return 0;
            size_t p = i + k;
            auto quote = [&](size_t q) { return q < t.size() && (t[q] == '"' || t[q] == '\'') ? q + 1 : q; };
            auto skipSpace = [&](size_t q) {
                while (q < t.size() && isSpace(static_cast<unsigned char>(t[q])))
                    ++q;
                return q;
            };
            p = skipSpace(quote(p));
            if (p >= t.size() || (t[p] != ':' && t[p] != '='))
                return 0;
            p = quote(skipSpace(p + 1));
            const size_t from = p;
            while (p < t.size() && !isSpace(static_cast<unsigned char>(t[p])) && t[p] != '"' && t[p] != '\'' && t[p] != ',' && t[p] != ';' && t[p] != '&')
                ++p;
            return p > from ? p - i : 0;
        }

        bool isoLine(const std::string &line)
        {
            size_t a = 0;
            while (a < line.size() && isSpace(static_cast<unsigned char>(line[a])))
                ++a;
            if (!startsAtNoCase(line, a, "iso"))
                return false;
            size_t b = a + 3;
            while (b < line.size() && isSpace(static_cast<unsigned char>(line[b])))
                ++b;
            return b < line.size() && line[b] == '=';
        }

        // multiplayer's join codes, the address joined last and the player's name: nobody else's business. New net.* keys are
        // left out too, until they are named here (tools/bugreport.py _NET_LINE is the same rule)
        bool privateNetLine(const std::string &line)
        {
            size_t a = 0;
            while (a < line.size() && isSpace(static_cast<unsigned char>(line[a])))
                ++a;
            if (!startsAtNoCase(line, a, "net."))
                return false;
            for (const char *shown : {"net.players", "net.trainer", "net.hurt", "net.map", "net.streets"})
                if (startsAtNoCase(line, a, shown))
                {
                    size_t b = a + std::string(shown).size();
                    while (b < line.size() && isSpace(static_cast<unsigned char>(line[b])))
                        ++b;
                    if (b < line.size() && line[b] == '=')
                        return false;
                }
            return true;
        }
    }

    std::vector<std::string> homeSpellings(const std::string &home)
    {
        std::set<std::string> out;
        auto trim = [](std::string s) {
            while (!s.empty() && (s.back() == '/' || s.back() == '\\'))
                s.pop_back();
            return s;
        };
        if (!home.empty() && home != "~" && home != "/")
        {
            out.insert(trim(home));
            std::error_code ec;
            const std::filesystem::path real = std::filesystem::weakly_canonical(home, ec);
            out.insert(trim(ec ? home : real.string()));
            std::string fwd = home;
            std::replace(fwd.begin(), fwd.end(), '\\', '/');
            out.insert(trim(fwd));
        }
        std::vector<std::string> list;
        for (const std::string &h : out)
            if (h.size() > 1)
                list.push_back(h);
        std::stable_sort(list.begin(), list.end(), [](const std::string &a, const std::string &b) { return a.size() > b.size(); });
        return list;
    }

    ScrubRules rulesFromEnvironment()
    {
        ScrubRules r;
        r.homes = homeSpellings(sa_env::firstNonEmpty({"HOME", "USERPROFILE"}));
        r.user = sa_env::firstNonEmpty({"LOGNAME", "USER", "USERNAME"});
        return r;
    }

    std::string scrub(const std::string &input, const ScrubRules &rules)
    {
        std::string text = input;
        std::vector<std::string> isos;
        for (const std::string &p : rules.isoPaths)
            if (!p.empty())
                isos.push_back(p);
        std::stable_sort(isos.begin(), isos.end(), [](const std::string &a, const std::string &b) { return a.size() > b.size(); });
        for (const std::string &iso : isos)
            text = replaceLiteral(text, iso, "<disc image>");
        text = applyRule(text, matchDiscImage, "<disc image>");
        for (const std::string &h : rules.homes)
            text = replaceLiteral(text, h, "~");
        text = applyRule(text, matchMacHome, "~");
        text = applyRule(text, matchLinuxHome, "~");
        text = applyRule(text, matchWinHome, "~");
        if (rules.user.size() >= 3)
        {
            std::string out;
            const std::string &u = rules.user;
            for (size_t i = 0; i < text.size();)
            {
                if (text.compare(i, u.size(), u) == 0 && (i == 0 || !isAlnum(static_cast<unsigned char>(text[i - 1]))) &&
                    (i + u.size() >= text.size() || !isAlnum(static_cast<unsigned char>(text[i + u.size()]))))
                {
                    out += "<user>";
                    i += u.size();
                }
                else
                    out += text[i++];
            }
            text.swap(out);
        }
        if (rules.phoneRules)
        {
            text = applyRule(text, matchContent, "content://<file>");
            text = applyRule(text, matchStorage, "/storage/<file>");
            text = applyRule(text, matchSdcard, "/sdcard/<file>");
            text = applyRule(text, matchDataUser, "<app>");
            text = applyRule(text, matchDataApp, "<apk>");
            text = applyRule(text, matchEmail, "<email>");
        }
        return applyRule(text, matchSecretField, "<secret removed>"); // after everything else, so it also covers the phone's text
    }

    std::vector<std::string> isoPathsFromIni(const std::string &text)
    {
        std::vector<std::string> out;
        size_t i = 0;
        while (i < text.size())
        {
            size_t e = text.find('\n', i);
            const size_t end = e == std::string::npos ? text.size() : e;
            const std::string line = text.substr(i, end - i);
            if (isoLine(line))
            {
                std::string v = line.substr(line.find('=') + 1);
                while (!v.empty() && isSpace(static_cast<unsigned char>(v.back())))
                    v.pop_back();
                size_t s = 0;
                while (s < v.size() && isSpace(static_cast<unsigned char>(v[s])))
                    ++s;
                v = v.substr(s);
                while (!v.empty() && v.front() == '"')
                    v.erase(v.begin());
                while (!v.empty() && v.back() == '"')
                    v.pop_back();
                if (!v.empty())
                    out.push_back(v);
            }
            if (e == std::string::npos)
                break;
            i = e + 1;
        }
        return out;
    }

    std::string scrubIni(const std::string &text, const ScrubRules &rules)
    {
        std::string kept;
        size_t i = 0;
        while (i < text.size())
        {
            size_t e = text.find('\n', i);
            const size_t end = e == std::string::npos ? text.size() : e;
            std::string line = text.substr(i, end - i);
            if (!line.empty() && line.back() == '\r')
                line.pop_back(); // str.splitlines drops the \r of \r\n
            if (!isoLine(line) && !privateNetLine(line))
            {
                kept += line;
                kept += '\n';
            }
            if (e == std::string::npos)
                break;
            i = e + 1;
        }
        if (!text.empty() && text.back() != '\n' && !kept.empty())
            kept.pop_back(); // "\n".join(lines) + ("\n" only when the text ended with one)
        return scrub(kept, rules);
    }

    bool allowedName(const std::string &path)
    {
        static const char *const never[] = {"mc0", "mc1", "cache", "saves", "memcard", "achievements"};
        static const char *const ext[] = {".iso", ".chd", ".bin", ".img", ".elf", ".exe", ".dll", ".so", ".dylib", ".mcd", ".ps2", ".sav", ".max", ".psu"};
        size_t i = 0;
        while (i <= path.size())
        {
            size_t e = path.find_first_of("/\\", i);
            if (e == std::string::npos)
                e = path.size();
            std::string part = path.substr(i, e - i);
            for (char &c : part)
                c = lower(c);
            for (const char *n : never)
                if (part == n)
                    return false;
            if (part.rfind("mc0_", 0) == 0) // the other cards: free roam's, a mod script's
                return false;
            i = e + 1;
        }
        const size_t slash = path.find_last_of("/\\");
        const size_t dot = path.rfind('.');
        if (dot != std::string::npos && (slash == std::string::npos || dot > slash))
        {
            std::string x = path.substr(dot);
            for (char &c : x)
                c = lower(c);
            for (const char *bad : ext)
                if (x == bad)
                    return false;
        }
        return true;
    }
}
