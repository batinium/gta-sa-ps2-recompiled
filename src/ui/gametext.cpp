// See gametext.h.
#include "ui/gametext.h"

#include "util/file_io.h"
#include "util/kv.h"
#include "util/langfile.h"
#include "util/str.h"
#include "util/u8path.h"

#include <algorithm>
#include <mutex>
#include <sstream>
#include <unordered_map>

namespace ui::gametext
{
    namespace
    {
        std::mutex g_mx; // the toasts may come from the game thread; the menus draw on the main one
        std::vector<sa_lang::Catalog> g_catalogs;
        std::vector<Language> g_languages;
        std::string g_current = "en", g_fixed, g_launcher, g_system;
        const sa_lang::Catalog *g_active = nullptr;
        unsigned g_generation = 1;
        std::unordered_map<const char *, std::pair<std::string, const std::string *>> g_literals; // literal -> its text in the language (or the kept English)
        std::unordered_map<std::string, std::string> g_keep;              // the English of literals the language lacks

        bool g_trace = false;
        std::unordered_map<std::string, int> g_misses; // texts without a line (only while tracing), bounded
        std::unordered_map<std::string, std::string> g_tagged; // a tagged text -> what the language makes of it

        // the player's choice, or "system"
        std::string wantedNow() { return g_fixed.empty() || g_fixed == "system" ? (g_launcher.empty() ? "system" : g_launcher) : g_fixed; }

        void activate()
        {
            const std::string wanted = wantedNow();
            const sa_lang::Catalog *pick = sa_lang::pickLang(g_catalogs, wanted, g_system.empty() ? "en" : g_system);
            g_active = pick && pick->info.code != "en" ? pick : nullptr;
            g_current = pick ? pick->info.code : "en";
            g_literals.clear();
            g_tagged.clear();
            ++g_generation;
        }

        constexpr char kTag = '\x01', kSep = '\x02', kEnd = '\x03'; // tag pattern sep value sep value end; a value may hold the same

        bool isTagged(const std::string &s) { return s.find(kTag) != std::string::npos; }

        // the pattern and values of the tagged text that starts at `at` (which moves behind its end)
        std::vector<std::string> parts(const std::string &s, size_t &at)
        {
            std::vector<std::string> out(1);
            int inner = 0;
            for (++at; at < s.size(); ++at)
            {
                const char c = s[at];
                if (c == kEnd && inner == 0)
                {
                    ++at;
                    break;
                }
                if (c == kSep && inner == 0)
                {
                    out.emplace_back();
                    continue;
                }
                inner += c == kTag ? 1 : c == kEnd ? -1 : 0;
                out.back() += c;
            }
            return out;
        }

        const std::string *findText(const std::string &english);
        // the language's line for a text, without noting a miss (a value of a tagged text may be a name)
        const std::string *knownText(const std::string &english);

        // a text with tagged ones in it; english: the patterns as written
        std::string expand(const std::string &s, bool english)
        {
            std::string out;
            for (size_t at = 0; at < s.size();)
            {
                if (s[at] != kTag)
                {
                    const size_t next = std::min(s.find(kTag, at), s.size());
                    out.append(s, at, next - at);
                    at = next;
                    continue;
                }
                std::vector<std::string> p = parts(s, at);
                const std::string *t = english ? nullptr : findText(p[0]);
                const std::string pattern = t ? *t : p[0];
                p.erase(p.begin());
                for (std::string &v : p)
                    if (isTagged(v))
                        v = expand(v, english);
                    else if (const std::string *tv = english ? nullptr : knownText(v)) // a label, "On": shown in the language; names and numbers are not
                        v = *tv;
                out += sa_lang::fillValues(pattern, p.data(), p.size());
            }
            return out;
        }

        // the same, kept: the menus ask for it every frame
        const std::string &taggedText(const std::string &s, bool english)
        {
            std::unordered_map<std::string, std::string> &cache = g_tagged;
            const std::string key = english ? s + "\x04" : s;
            const auto hit = cache.find(key);
            if (hit != cache.end())
                return hit->second;
            if (cache.size() > 512)
                cache.clear();
            return cache.emplace(key, expand(s, english)).first->second;
        }

        const std::string *knownText(const std::string &english)
        {
            if (!g_active)
                return nullptr;
            const auto it = g_active->lines.find(english);
            return it == g_active->lines.end() ? nullptr : &it->second;
        }

        const std::string *findText(const std::string &english)
        {
            const auto it = g_active ? g_active->lines.find(english) : std::unordered_map<std::string, std::string>::const_iterator();
            if (g_active && it != g_active->lines.end())
                return &it->second;
            if (g_trace && g_misses.size() < 4000)
                ++g_misses[english];
            return nullptr;
        }

    }

    void init(const std::string &extraFolder)
    {
        std::lock_guard<std::mutex> lock(g_mx);
        g_catalogs.clear();
        for (int i = 0; i < kEmbeddedCount; ++i)
            sa_lang::addCatalog(g_catalogs, sa_lang::parseLang(kEmbedded[i].text));
        if (!extraFolder.empty())
            sa_lang::addFolder(g_catalogs, sa_util::pathOf(extraFolder));
        sa_lang::sortCatalogs(g_catalogs);
        g_languages.clear();
        for (const sa_lang::Catalog &c : g_catalogs)
            g_languages.push_back({c.info.code, c.info.name});
        activate();
    }

    void startFrom(const std::string &settingsFolder, const std::string &system)
    {
        const std::filesystem::path dir = sa_util::pathOf(settingsFolder);
        init(settingsFolder.empty() ? std::string() : sa_util::u8(dir / "lang"));
        std::string launcher;
        std::istringstream in(settingsFolder.empty() ? std::string() : sa_util::readFile(dir / "launcher.ini"));
        for (std::string line, k, v; std::getline(in, line);)
            if (!line.empty() && line[0] != '#' && sa_util::splitLine(line, k, v) && k == "language")
                launcher = v;
        setSources(launcher, system);
    }

    void setSources(const std::string &launcher, const std::string &system)
    {
        std::lock_guard<std::mutex> lock(g_mx);
        g_launcher = launcher;
        g_system = system;
        activate();
    }

    void choose(const std::string &fixed)
    {
        std::lock_guard<std::mutex> lock(g_mx);
        if (fixed == g_fixed)
            return;
        g_fixed = fixed;
        activate();
    }

    // dup-ok: the same name and shape as the launcher's i18n (launcher/core/i18n.h): one API in both programs

    const std::vector<Language> &languages() { return g_languages; }
    const std::string &codeInUse() { return g_current; }
    std::string codeNow()
    {
        std::lock_guard<std::mutex> lock(g_mx);
        return g_current;
    }
    std::string codeWanted()
    {
        std::lock_guard<std::mutex> lock(g_mx);
        const std::string wanted = wantedNow();
        return wanted != "system" ? wanted : g_system.empty() ? "en" : g_system;
    }
    bool english() { return g_active == nullptr; }
    unsigned generation() { return g_generation; }

    // dup-ok: the same name and shape as the launcher's i18n (launcher/core/i18n.h): one API in both programs

    const std::string &tr(const std::string &english)
    {
        if (!g_active && !g_trace && !isTagged(english))
            return english;
        std::lock_guard<std::mutex> lock(g_mx);
        if (isTagged(english))
            return taggedText(english, !g_active);
        const std::string *t = findText(english);
        return t ? *t : english;
    }

    const std::string &tr(const char *literal)
    {
        static const std::string empty;
        if (!literal)
            return empty;
        std::lock_guard<std::mutex> lock(g_mx);
        // the address alone is no proof: a buffer (a page title built each frame) can have another text at the same place
        const auto hit = g_literals.find(literal);
        if (hit != g_literals.end() && hit->second.first == literal)
            return *hit->second.second;
        const std::string key = literal;
        if (isTagged(key))
            return taggedText(key, !g_active);
        const std::string *t = findText(key);
        if (!t)
            t = &g_keep.emplace(key, key).first->second;
        g_literals[literal] = {key, t};
        return *t;
    }

    std::string trs(const std::string &english) { return tr(english); }

    std::string tagged(const char *pattern, std::initializer_list<std::string> values)
    {
        std::string out(1, kTag);
        out += pattern ? pattern : "";
        for (const std::string &v : values)
        {
            out += kSep;
            out += v;
        }
        out += kEnd;
        return out;
    }

    std::string plainText(const std::string &s)
    {
        if (!isTagged(s))
            return s;
        std::lock_guard<std::mutex> lock(g_mx);
        return taggedText(s, true);
    }

    void traceMisses(bool on)
    {
        std::lock_guard<std::mutex> lock(g_mx);
        g_trace = on;
        g_literals.clear(); // literals are looked up again, so their misses are seen
        if (!on)
            g_misses.clear();
    }

    std::vector<std::string> misses()
    {
        std::lock_guard<std::mutex> lock(g_mx);
        std::vector<std::string> out;
        for (const auto &m : g_misses)
            out.push_back(m.first);
        std::sort(out.begin(), out.end());
        return out;
    }

    size_t textCount()
    {
        std::lock_guard<std::mutex> lock(g_mx);
        return g_active ? g_active->lines.size() : 0;
    }

    // dup-ok: the same name and shape as the launcher's i18n (launcher/core/i18n.h): one API in both programs

    std::string trf(const char *pattern, std::initializer_list<std::string> values) { return sa_lang::fillValues(tr(pattern), values); }

    // dup-ok: the same name and shape as the launcher's i18n (launcher/core/i18n.h): one API in both programs

    std::string trn(const char *one, const char *other, long n) { return sa_lang::fillValues(tr(n == 1 ? one : other), {std::to_string(n)}); }

    bool matchesText(const std::string &english, const std::string &needle)
    {
        if (needle.empty())
            return true;
        if (sa_util::lowerAscii(plainText(english)).find(needle) != std::string::npos)
            return true;
        if (!g_active)
            return false;
        return sa_util::lowerAscii(tr(english)).find(needle) != std::string::npos;
    }

    int valueForCode(const std::string &code)
    {
        if (code.empty())
            return 0;
        unsigned h = 2166136261u; // FNV-1a of the lower-case code, 30 bits, never 0
        for (char c : sa_lang::lowerCode(code))
            h = (h ^ static_cast<unsigned char>(c)) * 16777619u;
        h &= 0x3FFFFFFFu;
        return static_cast<int>(h ? h : 1u);
    }

    std::string codeForValue(int value)
    {
        if (value == 0)
            return {};
        for (const Language &l : g_languages)
            if (l.code != "en" && valueForCode(l.code) == value)
                return l.code;
        return {};
    }
}
