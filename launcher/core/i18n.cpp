#include "i18n.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unordered_map>

namespace i18n
{
    namespace
    {
        struct Catalog
        {
            Language info;
            std::unordered_map<std::string, std::string> lines;
        };
        std::vector<Catalog> g_catalogs;
        std::vector<Language> g_languages;
        std::string g_current = "en";
        const Catalog *g_active = nullptr;
        std::unordered_map<const char *, const std::string *> g_cache; // literals: one lookup per text per language

        std::string unescape(const std::string &s)
        {
            std::string out;
            for (size_t i = 0; i < s.size(); ++i)
            {
                if (s[i] == '\\' && i + 1 < s.size())
                {
                    const char c = s[++i];
                    out += c == 'n' ? '\n' : c == 't' ? '\t' : c;
                }
                else
                    out += s[i];
            }
            return out;
        }

        Catalog parse(const std::string &text)
        {
            Catalog c;
            std::istringstream in(text);
            std::string line;
            while (std::getline(in, line))
            {
                if (!line.empty() && line.back() == '\r')
                    line.pop_back();
                if (line.empty() || line[0] == '#')
                    continue;
                if (line[0] == '@')
                {
                    const size_t sp = line.find(' ');
                    const std::string key = line.substr(1, sp == std::string::npos ? std::string::npos : sp - 1);
                    const std::string value = sp == std::string::npos ? "" : line.substr(sp + 1);
                    if (key == "code")
                        c.info.code = value;
                    else if (key == "name")
                        c.info.name = value;
                    continue;
                }
                const size_t tab = line.find('\t');
                if (tab == std::string::npos)
                    continue;
                const std::string value = unescape(line.substr(tab + 1));
                if (!value.empty())
                    c.lines[unescape(line.substr(0, tab))] = value;
            }
            return c;
        }

        void add(Catalog c)
        {
            if (c.info.code.empty())
                return;
            for (Catalog &old : g_catalogs)
                if (old.info.code == c.info.code)
                {
                    old = std::move(c); // a file in the data folder replaces the built-in one
                    return;
                }
            g_catalogs.push_back(std::move(c));
        }

        std::string lowerCode(std::string s)
        {
            for (char &c : s)
            {
                c = char(std::tolower((unsigned char)c));
                if (c == '_')
                    c = '-';
            }
            return s;
        }
    }

    void select(const std::string &wanted, const std::string &systemLanguage)
    {
        std::string want = wanted == "system" || wanted.empty() ? systemLanguage : wanted;
        want = lowerCode(want);
        const Catalog *pick = nullptr;
        // exact code, else the same language (pt-br -> pt, "es-MX" -> es)
        for (const Catalog &c : g_catalogs)
            if (lowerCode(c.info.code) == want)
                pick = &c;
        if (!pick)
            for (const Catalog &c : g_catalogs)
            {
                const std::string code = lowerCode(c.info.code);
                if (want.compare(0, code.size(), code) == 0 && (want.size() == code.size() || want[code.size()] == '-'))
                    pick = &c;
            }
        if (!pick)
            for (const Catalog &c : g_catalogs)
                if (want.size() >= 2 && lowerCode(c.info.code).compare(0, 2, want, 0, 2) == 0 && lowerCode(c.info.code).find('-') == 2)
                    pick = &c; // "pt" -> pt-BR
        g_active = pick && pick->info.code != "en" ? pick : nullptr;
        g_current = pick ? pick->info.code : "en";
        g_cache.clear();
    }

    void init(const std::string &wanted, const std::string &extraFolder, const std::string &systemLanguage)
    {
        g_catalogs.clear();
        for (int i = 0; i < kEmbeddedCount; ++i)
            add(parse(kEmbedded[i].text));
        if (!extraFolder.empty())
        {
            std::error_code ec;
            for (const auto &e : std::filesystem::directory_iterator(extraFolder, ec))
                if (e.path().extension() == ".lang")
                {
                    std::ifstream f(e.path(), std::ios::binary);
                    std::ostringstream s;
                    s << f.rdbuf();
                    add(parse(s.str()));
                }
        }
        if (std::none_of(g_catalogs.begin(), g_catalogs.end(), [](const Catalog &c) { return c.info.code == "en"; }))
        {
            Catalog en;
            en.info = {"en", "English"};
            g_catalogs.insert(g_catalogs.begin(), std::move(en));
        }
        std::stable_sort(g_catalogs.begin(), g_catalogs.end(), [](const Catalog &a, const Catalog &b) {
            return (a.info.code == "en") != (b.info.code == "en") ? a.info.code == "en" : a.info.name < b.info.name;
        });
        g_languages.clear();
        for (const Catalog &c : g_catalogs)
            g_languages.push_back(c.info);
        select(wanted, systemLanguage);
    }

    const std::vector<Language> &languages() { return g_languages; }
    const std::string &current() { return g_current; }

    const std::string &tr(const char *english)
    {
        static const std::string empty;
        if (!english)
            return empty;
        const auto hit = g_cache.find(english);
        if (hit != g_cache.end())
            return *hit->second;
        static std::unordered_map<std::string, std::string> keep; // the English texts themselves (stable references)
        const std::string *found = nullptr;
        if (g_active)
        {
            const auto it = g_active->lines.find(english);
            if (it != g_active->lines.end())
                found = &it->second;
        }
        if (!found)
            found = &keep.emplace(english, english).first->second;
        g_cache[english] = found;
        return *found;
    }

    const std::string &tr(const std::string &english)
    {
        static std::unordered_map<std::string, std::string> keep;
        if (g_active)
        {
            const auto it = g_active->lines.find(english);
            if (it != g_active->lines.end())
                return it->second;
        }
        return keep.emplace(english, english).first->second;
    }

    std::string fmt(const std::string &pattern, std::initializer_list<std::string> values)
    {
        std::string out;
        size_t seq = 0;
        for (size_t i = 0; i < pattern.size(); ++i)
        {
            if (pattern[i] == '{')
            {
                const size_t close = pattern.find('}', i);
                if (close != std::string::npos && close - i <= 3)
                {
                    const std::string n = pattern.substr(i + 1, close - i - 1);
                    const bool digits = n.find_first_not_of("0123456789") == std::string::npos;
                    const size_t index = n.empty() ? seq++ : digits ? size_t(std::atoi(n.c_str())) : size_t(-1);
                    if (index < values.size())
                    {
                        out += *(values.begin() + index);
                        i = close;
                        continue;
                    }
                }
            }
            out += pattern[i];
        }
        return out;
    }

    std::string trn(const char *one, const char *other, long n) { return fmt(tr(n == 1 ? one : other), {std::to_string(n)}); }
}
