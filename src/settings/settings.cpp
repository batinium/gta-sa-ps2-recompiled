// See settings.h.
#include "settings/settings.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "settings/profiles.h"
#include "util/str.h" // sa_util::trimEnds

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace settings
{
    namespace
    {
        std::vector<Spec> g_specs;
        std::unordered_map<std::string, size_t> g_index;
        std::unordered_map<std::string, int> g_values, g_startValues;
        std::mutex g_mutex; // g_values (read from other threads)
        std::filesystem::path g_ini;
        bool g_keepFile = false; // keepFile()
        std::unordered_set<std::string> g_overridden; // by their environment variable, at load()
        std::unordered_map<std::string, std::string> g_loaded; // every key = value of sa.ini at load()
        std::map<std::string, std::string> g_state;            // setState() values, written by save()
        int g_legacyFrom = -1; // the defaults.version of the sa.ini this run started from (-1: a new install, or already current)
        std::set<std::string> g_dropped; // keys dropped as an old default (Spec::staleDefault)
        bool g_backedUp = false;         // sa.ini.bak written this run
        bool g_marked = false; // load() has decided the first-install defaults once this run: a reload never redoes it

        bool valid(const Spec &s, int v)
        {
            switch (s.type)
            {
            case Type::Toggle: return v == 0 || v == 1;
            case Type::Integer: return v >= s.min && v <= s.max;
            case Type::Choice:
                return std::any_of(s.choices.begin(), s.choices.end(), [&](const Choice &c) { return c.value == v; });
            case Type::Key: return (v > 0 || (v == 0 && s.optional)) && v < 512;
            case Type::Action: return v == 0;
            }
            return false;
        }

        // an sa.ini line or part of one: '\r', ' ', '\t' off its end, ' ', '\t' off its start (util/str.h trimEnds)
        std::string trimIni(const std::string &s) { return sa_util::trimEnds(s, "\r \t", " \t"); }

        // Rewrites sa.ini: our keys updated in place, missing ones appended, every other line kept as it was.
        void save()
        {
            if (g_ini.empty() || g_keepFile)
                return;
            std::vector<std::string> lines;
            {
                std::ifstream in(g_ini);
                std::string line;
                while (std::getline(in, line))
                    lines.push_back(line);
            }
            if (!g_dropped.empty() && !g_backedUp)
            {
                // [sa] the file as the player had it, before the migration rewrites it
                std::error_code ec;
                std::filesystem::path bak = g_ini;
                bak += ".bak";
                std::filesystem::copy_file(g_ini, bak, std::filesystem::copy_options::overwrite_existing, ec);
                g_backedUp = !ec;
                if (ec)
                    std::fprintf(stderr, "[settings] could not back up %s (%s)\n", g_ini.string().c_str(), ec.message().c_str());
            }
            std::unordered_map<std::string, bool> written;
            std::lock_guard<std::mutex> lock(g_mutex);
            for (std::string &line : lines)
            {
                const std::string t = trimIni(line);
                const size_t eq = t.find('=');
                if (t.empty() || t[0] == '#' || t[0] == ';' || eq == std::string::npos)
                    continue;
                const std::string key = trimIni(t.substr(0, eq));
                if (g_overridden.count(key))
                    continue; // the environment's value is for this run only
                if (auto it = g_values.find(key); it != g_values.end() && g_index.count(key))
                {
                    if (g_specs[g_index[key]].transient)
                        continue;
                    // a dropped old default that still is the default: the line goes (the file holds differing values only)
                    if (g_dropped.count(key) && it->second == g_specs[g_index[key]].defaultValue)
                    {
                        line = "\x01"; // marker: not written below
                        written[key] = true;
                        continue;
                    }
                    line = key + "=" + std::to_string(it->second);
                    written[key] = true;
                }
                else if (auto st = g_state.find(key); st != g_state.end())
                {
                    line = key + "=" + st->second;
                    written[key] = true;
                }
            }
            for (const Spec &s : g_specs)
            {
                const int v = g_values[s.key];
                if (!s.transient && !written[s.key] && !g_overridden.count(s.key) && v != s.defaultValue)
                    lines.push_back(s.key + "=" + std::to_string(v));
            }
            for (const auto &[key, text] : g_state)
                if (!written[key])
                    lines.push_back(key + "=" + text);
            std::filesystem::path tmp = g_ini;
            tmp += ".tmp";
            {
                std::ofstream out(tmp, std::ios::trunc);
                for (const std::string &line : lines)
                    if (line != "\x01")
                        out << line << "\n";
                if (!out)
                    return;
            }
            std::error_code ec;
            std::filesystem::rename(tmp, g_ini, ec);
            if (ec)
                std::fprintf(stderr, "[settings] could not write %s\n", g_ini.string().c_str());
        }
    }

    void add(Spec spec)
    {
        g_index[spec.key] = g_specs.size();
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_values[spec.key] = spec.defaultValue;
        }
        g_specs.push_back(std::move(spec));
    }

    const std::vector<Spec> &all() { return g_specs; }

    const Spec *byKey(const std::string &key)
    {
        for (const Spec &s : g_specs)
            if (s.key == key)
                return &s;
        return nullptr;
    }

    std::vector<std::string> pages()
    {
        std::vector<std::string> out;
        for (const Spec &s : g_specs)
            if (std::find(out.begin(), out.end(), s.page) == out.end())
                out.push_back(s.page);
        return out;
    }

    // [sa] page notes (setPageNote); main thread
    namespace
    {
        std::vector<std::pair<std::string, std::function<std::string()>>> g_pageNotes;
    }
    void setPageNote(const std::string &page, std::function<std::string()> note)
    {
        for (auto &n : g_pageNotes)
            if (n.first == page)
            {
                n.second = std::move(note);
                return;
            }
        g_pageNotes.emplace_back(page, std::move(note));
    }
    std::string pageNote(const std::string &page)
    {
        for (const auto &n : g_pageNotes)
            if (n.first == page && n.second)
                return n.second();
        return {};
    }

    int value(const std::string &key)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        auto it = g_values.find(key);
        return it != g_values.end() ? it->second : 0;
    }

    bool overridden(const std::string &key) { return g_overridden.count(key) != 0; }

    bool changedSinceStart(const std::string &key)
    {
        auto it = g_startValues.find(key);
        return it != g_startValues.end() && it->second != value(key);
    }

    bool set(const std::string &key, int v)
    {
        auto it = g_index.find(key);
        if (it == g_index.end() || overridden(key))
            return false;
        const Spec &s = g_specs[it->second];
        if (!valid(s, v))
            return false;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            if (g_values[key] == v)
                return true;
            g_values[key] = v;
        }
        save();
        if (s.apply == Apply::Live && s.onChange)
            s.onChange(v);
        return true;
    }

    void load(const std::filesystem::path &ini)
    {
        g_ini = ini;
        std::unordered_map<std::string, std::string> found; // sa.ini key -> value text
        {
            std::ifstream in(ini);
            std::string line;
            while (std::getline(in, line))
            {
                const std::string t = trimIni(line);
                const size_t eq = t.find('=');
                if (t.empty() || t[0] == '#' || t[0] == ';' || eq == std::string::npos)
                    continue;
                found[trimIni(t.substr(0, eq))] = trimIni(t.substr(eq + 1));
            }
        }
        // [sa] Old defaults saved as explicit lines (Spec::staleDefault) go before anything reads the file's values: the file's
        // version is decided below from the same text, so read it here too. A new default only reaches a player whose file does not
        // pin the old one; a value the player really chose (any other number) stays.
        {
            const auto m = found.find("defaults.version");
            const int v = m == found.end() ? 0 : std::atoi(m->second.c_str());
            for (const Spec &s : g_specs)
            {
                if (s.transient || s.staleDefault < 0 || v >= s.staleIn || s.staleDefault == s.defaultValue)
                    continue;
                if (auto it = found.find(s.key); it != found.end() && std::atoi(it->second.c_str()) == s.staleDefault)
                {
                    std::fprintf(stderr, "[settings] defaults.version %d -> %d: dropped %s=%s (an old default, now %d); the old file is kept as sa.ini.bak\n",
                                 v, profiles::kDefaultsVersion, s.key.c_str(), it->second.c_str(), s.defaultValue);
                    found.erase(it);
                    g_dropped.insert(s.key);
                }
            }
        }
        auto take = [](const Spec &s, const std::string &text, const char *from) {
            const int v = std::atoi(text.c_str());
            if (!valid(s, v))
            {
                std::fprintf(stderr, "[settings] %s: ignoring %s=%s\n", from, s.key.c_str(), text.c_str());
                return;
            }
            std::lock_guard<std::mutex> lock(g_mutex);
            g_values[s.key] = v;
        };
        const std::string iniName = ini.string();
        for (const Spec &s : g_specs)
        {
            if (s.transient)
                continue;
            if (auto it = found.find(s.key); it != found.end())
                take(s, it->second, iniName.c_str());
            else if (auto old = found.find(s.alias); !s.alias.empty() && old != found.end())
                take(s, old->second, iniName.c_str());
            if (const char *e = s.env.empty() ? nullptr : sa_env::nonEmpty(s.env.c_str()))
            {
                take(s, e, s.env.c_str());
                g_overridden.insert(s.key);
            }
        }
        // [sa] Spec::yieldsDefault: a new binding does not take a key the player already gave to something else
        for (const Spec &s : g_specs)
        {
            if (!s.yieldsDefault || found.count(s.key) != 0 || g_overridden.count(s.key) != 0)
                continue;
            for (const Spec &o : g_specs)
                if (&o != &s && o.type == Type::Key && std::find(s.sharesWith.begin(), s.sharesWith.end(), o.key) == s.sharesWith.end() &&
                    value(o.key) == s.defaultValue)
                {
                    std::lock_guard<std::mutex> lock(g_mutex);
                    g_values[s.key] = 0;
                    break;
                }
        }
        // [sa] First-install defaults: a setting whose default changed keeps its old value for a player who already has
        // an sa.ini without the "defaults.version" mark (the file only holds values that differ from the default, so a
        // missing key meant the old default). A new install gets the new defaults and the mark.
        constexpr const char *kMark = "defaults.version";
        constexpr int kVersion = profiles::kDefaultsVersion; // 4
        // The decision is kept in memory (g_legacyFrom): a reload() before the first save has written the mark (a profile load,
        // or a run that never saves) must neither lose the legacy values nor hand them back over a value changed in the menu
        // (a change saves, which writes the mark and the values, so a later reload reads them from the file).
        const auto mark = found.find(kMark);
        const int fileVersion = mark == found.end() ? 0 : std::atoi(mark->second.c_str());
        if (!g_marked)
        {
            // An sa.ini that exists but holds no lines at all counts as a new install: there is no reliable sign of an
            // older install (a new build also creates the profiles, backups and touch layout before its first save).
            // The phone's launcher writes the disc ("iso=") into sa.ini before the first run: that line is not such a sign.
            bool onlyDisc = true;
            for (const auto &kv : found)
                if (kv.first != kMark && kv.first != "iso")
                {
                    onlyDisc = false;
                    break;
                }
            g_legacyFrom = (mark == found.end() && onlyDisc) || fileVersion >= kVersion ? -1 : fileVersion;
        }
        if (g_legacyFrom >= 0 && fileVersion < kVersion)
        {
            for (const Spec &s : g_specs)
                if (!s.transient && s.legacyDefault >= 0 && g_legacyFrom < s.changedIn && found.find(s.key) == found.end() &&
                    g_dropped.count(s.key) == 0 && g_overridden.count(s.key) == 0 && valid(s, s.legacyDefault))
                {
                    std::lock_guard<std::mutex> lock(g_mutex);
                    g_values[s.key] = s.legacyDefault;
                }
        }
        if (fileVersion < kVersion)
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_state[kMark] = std::to_string(kVersion);
        }
        g_marked = true;
        std::lock_guard<std::mutex> lock(g_mutex);
        g_startValues = g_values;
        g_loaded = std::move(found);
    }

    std::filesystem::path iniPath() { return g_ini; }
    void keepFile() { g_keepFile = true; }
    std::vector<std::string> droppedKeys() { return {g_dropped.begin(), g_dropped.end()}; }
    void commitMigration()
    {
        if (!g_dropped.empty() && !g_keepFile)
            save();
    }

    std::string state(const std::string &key)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (auto it = g_state.find(key); it != g_state.end())
            return it->second;
        auto it = g_loaded.find(key);
        return it != g_loaded.end() ? it->second : std::string();
    }

    void setState(const std::vector<std::pair<std::string, std::string>> &values)
    {
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            for (const auto &[key, text] : values)
                g_state[key] = text;
        }
        save();
    }

    void applyAll()
    {
        for (const Spec &s : g_specs)
            if (s.onChange && s.type != Type::Action)
                s.onChange(value(s.key));
    }

    void reload()
    {
        const std::filesystem::path ini = g_ini;
        if (ini.empty())
            return;
        const std::unordered_map<std::string, int> start = g_startValues;
        std::unordered_map<std::string, int> before;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            before = g_values;
            for (const Spec &s : g_specs)
                if (!s.transient && !g_overridden.count(s.key))
                    g_values[s.key] = s.defaultValue;
        }
        load(ini); // values from the file; g_startValues is the new state, put the run's own back below
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_startValues = start;
        }
        for (const Spec &s : g_specs)
            if (s.onChange && s.type != Type::Action && !s.transient && before[s.key] != value(s.key))
                s.onChange(value(s.key));
    }

    void setChoices(const std::string &key, std::vector<Choice> choices)
    {
        if (auto it = g_index.find(key); it != g_index.end())
            g_specs[it->second].choices = std::move(choices);
    }

    void setLabel(const std::string &key, const std::string &label)
    {
        const auto it = g_index.find(key);
        if (it == g_index.end() || g_specs[it->second].label == label)
            return;
        g_specs[it->second].label = label;
    }

    void refresh()
    {
        bool changed = false;
        for (const Spec &s : g_specs)
        {
            if (!s.read)
                continue;
            const int v = s.read();
            std::lock_guard<std::mutex> lock(g_mutex);
            if (valid(s, v) && g_values[s.key] != v)
            {
                g_values[s.key] = v;
                changed = true;
            }
        }
        if (changed)
            save();
    }
}
