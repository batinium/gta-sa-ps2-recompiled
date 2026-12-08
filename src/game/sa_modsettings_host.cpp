// [sa] See sa_modsettings_host.h.
#include "game/sa_modsettings_host.h"

#include "game/sa_modkeys.h"
#include "game/sa_mods.h"
#include "platform/platform.h"
#include "util/file_io.h"
#include "util/str.h"
#include "util/u8path.h"

#include <algorithm>
#include <chrono>
#include <deque>
#include <map>
#include <mutex>

namespace gtasa::modsettings::host
{
    namespace
    {
        namespace fs = std::filesystem;
        using Clock = std::chrono::steady_clock;

        struct Mod
        {
            fs::path dir;
            std::vector<Def> declared; // mod.ini, then settings.json
            std::vector<std::string> problems;
            std::vector<Def> lua;      // settings.register
            std::map<std::string, std::string> values; // key -> normalized text
            std::string sig;           // of the files above, to notice an edit
            Clock::time_point checked{};
            bool loaded = false;
        };
        std::mutex g_mu;
        std::map<std::string, Mod> g_mods; // by the mod's folder name
        std::deque<Change> g_changes;
        uint64_t g_syncGen = ~0ull;

        std::string canon(const std::string &n) { return canonKey(n); }

        fs::path settingsIni(const Mod &m) { return m.dir / "settings.ini"; }
        std::string statSig(const fs::path &p)
        {
            std::error_code ec;
            if (!fs::is_regular_file(p, ec))
                return "-";
            return std::to_string(static_cast<long long>(fs::file_size(p, ec))) + "@" + std::to_string(static_cast<long long>(fs::last_write_time(p, ec).time_since_epoch().count()));
        }
        std::vector<Def> everyDef(const Mod &m)
        {
            std::vector<Def> v = m.declared;
            mergeDefs(v, m.lua);
            return v;
        }
        fs::path mapped(const Mod &m, const Def &d) { return m.dir / sa_util::pathOf(d.file); }
        std::string fileSig(const Mod &m)
        {
            std::string s = statSig(m.dir / "mod.ini") + statSig(m.dir / "settings.json") + statSig(settingsIni(m));
            for (const Def &d : everyDef(m))
                if (d.mapped())
                    s += statSig(mapped(m, d));
            return s;
        }

        // reads the declarations and every value; keeps the Lua definitions and what they hold
        void load(Mod &m)
        {
            m.declared.clear();
            m.problems.clear();
            const std::string modIni = sa_util::readFile(m.dir / "mod.ini");
            if (!modIni.empty())
            {
                Parsed p = fromIniText(modIni, canon);
                m.declared = std::move(p.defs);
                m.problems = std::move(p.problems);
            }
            const std::string json = sa_util::readFile(m.dir / "settings.json");
            if (!json.empty())
            {
                Parsed p = fromJsonText(json, canon);
                mergeDefs(m.declared, p.defs);
                m.problems.insert(m.problems.end(), p.problems.begin(), p.problems.end());
            }
            const std::string own = sa_util::readFile(settingsIni(m));
            m.values.clear();
            for (const Def &d : everyDef(m))
            {
                std::string raw = d.def;
                if (d.mapped())
                {
                    std::string v;
                    if (iniRead(sa_util::readFile(mapped(m, d)), d.iniKey, v))
                        raw = v;
                }
                else
                {
                    bool found = false;
                    const std::string v = valueIn(own, d.key, &found);
                    if (found)
                        raw = v;
                }
                m.values[d.key] = normalize(d, raw, canon);
            }
            m.sig = fileSig(m);
            m.checked = Clock::now();
            m.loaded = true;
        }
        Mod &modState(const std::string &name, const fs::path &dir)
        {
            Mod &m = g_mods[name];
            if (!dir.empty() && m.dir != dir)
                m.dir = dir, m.loaded = false;
            if (m.dir.empty())
                return m;
            if (!m.loaded)
                load(m);
            else if (Clock::now() - m.checked > std::chrono::milliseconds(500))
            {
                m.checked = Clock::now();
                if (fileSig(m) != m.sig)
                    load(m);
            }
            return m;
        }
        const Def *defOf(const Mod &m, const std::string &key, std::vector<Def> &store)
        {
            store = everyDef(m);
            for (const Def &d : store)
                if (sa_util::lower(d.key) == sa_util::lower(key))
                    return &d;
            return nullptr;
        }
        // the enabled mods' key settings, as claims (the lock is held)
        void publishLocked(const std::vector<std::string> &enabled)
        {
            std::vector<modkeys::Claim> claims;
            for (const std::string &name : enabled)
            {
                const auto it = g_mods.find(name);
                if (it == g_mods.end())
                    continue;
                for (const Def &d : everyDef(it->second))
                {
                    if (d.type != Type::Key)
                        continue;
                    const auto v = it->second.values.find(d.key);
                    const int key = v == it->second.values.end() || v->second.empty() ? 0 : modkeys::keyOfName(v->second);
                    if (key)
                        claims.push_back({name, d.label, key});
                }
            }
            modkeys::setClaims(std::move(claims));
        }
        std::vector<std::string> enabledNames()
        {
            std::vector<std::string> out;
            if (mods::ModDisc *m = mods::current())
                for (const auto &e : m->enabledMods())
                    out.push_back(e.name);
            return out;
        }
    }

    std::string canonKey(const std::string &name)
    {
        const std::string t = sa_util::trim(name);
        if (t.empty())
            return "";
        const int k = modkeys::keyOfName(t);
        return k ? std::string(platform::keyName(k)) : std::string();
    }

    const std::vector<std::string> &keyChoices()
    {
        static const std::vector<std::string> v = [] {
            std::vector<std::string> out = {""};
            for (int k = platform::KEY_F1; k <= platform::KEY_F12; ++k)
                out.push_back(platform::keyName(k));
            for (int k : {platform::KEY_INSERT, platform::KEY_HOME, platform::KEY_END, platform::KEY_PAGE_UP, platform::KEY_PAGE_DOWN, platform::KEY_DELETE})
                out.push_back(platform::keyName(k));
            for (int d = 0; d <= 9; ++d)
                out.push_back(platform::keyName(platform::KEY_KP_0 + d));
            return out;
        }();
        return v;
    }

    ModSettings of(const std::string &name, const fs::path &dir)
    {
        std::lock_guard<std::mutex> l(g_mu);
        const Mod &m = modState(name, dir);
        ModSettings out;
        for (const Def &d : everyDef(m))
            out.items.push_back({d, m.values.count(d.key) ? m.values.at(d.key) : d.def});
        out.problems = m.problems;
        return out;
    }
    bool hasSettings(const std::string &name, const fs::path &dir)
    {
        std::lock_guard<std::mutex> l(g_mu);
        const Mod &m = modState(name, dir);
        return !m.declared.empty() || !m.lua.empty();
    }
    std::string valueOf(const std::string &name, const std::string &key)
    {
        std::lock_guard<std::mutex> l(g_mu);
        const auto it = g_mods.find(name);
        if (it == g_mods.end())
            return "";
        Mod &m = modState(name, {});
        std::vector<Def> store;
        const Def *d = defOf(m, key, store);
        if (!d)
            return "";
        const auto v = m.values.find(d->key);
        return v == m.values.end() ? d->def : v->second;
    }
    bool def(const std::string &name, const std::string &key, Def &out)
    {
        std::lock_guard<std::mutex> l(g_mu);
        const auto it = g_mods.find(name);
        if (it == g_mods.end())
            return false;
        std::vector<Def> store;
        const Def *d = defOf(it->second, key, store);
        if (!d)
            return false;
        out = *d;
        return true;
    }

    bool setValue(const std::string &name, const std::string &key, const std::string &raw, std::string &why)
    {
        std::lock_guard<std::mutex> l(g_mu);
        const auto it = g_mods.find(name);
        if (it == g_mods.end())
            return why = "this mod has no settings", false;
        Mod &m = modState(name, {});
        std::vector<Def> store;
        const Def *d = defOf(m, key, store);
        if (!d)
            return why = "no setting called " + key, false;
        bool ok = true;
        const std::string value = normalize(*d, raw, canon, &ok);
        if (!ok)
            return why = "'" + raw + "' does not fit " + d->key + " (" + settingTypeName(d->type) + ")", false;
        if (m.values[d->key] == value)
            return true;
        if (d->mapped())
        {
            const fs::path p = mapped(m, *d);
            if (!sa_util::writeFileAtomic(p, iniWith(sa_util::readFile(p), d->iniKey, value)))
                return why = "cannot write " + d->file, false;
        }
        else if (!sa_util::writeFileAtomic(settingsIni(m), withValue(sa_util::readFile(settingsIni(m)), d->key, value)))
            return why = "cannot write settings.ini", false;
        m.values[d->key] = value;
        m.sig = fileSig(m);
        g_changes.push_back({name, d->key, value});
        if (d->type == Type::Key)
            publishLocked(enabledNames());
        return true;
    }

    bool stepSetting(const std::string &name, const std::string &key, int dir, std::string &why)
    {
        Def d;
        if (!def(name, key, d))
            return why = "no setting called " + key, false;
        const std::string cur = valueOf(name, key);
        if (d.type != Type::Key)
            return setValue(name, key, stepped(d, cur, dir), why);
        const std::vector<std::string> &c = keyChoices();
        size_t at = 0;
        for (size_t i = 0; i < c.size(); ++i)
            if (c[i] == cur)
                at = i;
        const size_t n = c.size();
        return setValue(name, key, c[(at + (dir < 0 ? n - 1 : 1)) % n], why);
    }

    void resetAll(const std::string &name)
    {
        std::vector<Def> defs;
        {
            std::lock_guard<std::mutex> l(g_mu);
            const auto it = g_mods.find(name);
            if (it == g_mods.end())
                return;
            defs = everyDef(it->second);
        }
        std::string why;
        for (const Def &d : defs)
            setValue(name, d.key, d.def, why);
    }

    bool registerLua(const std::string &name, const fs::path &dir, Def d, std::string &why)
    {
        std::lock_guard<std::mutex> l(g_mu);
        Mod &m = modState(name, dir);
        if (d.mapped() && !safeRelative(d.file))
            return why = d.key + ": file must be a path below the mod's folder", false;
        d.fromLua = true;
        std::vector<Def> one = {d};
        mergeDefs(m.lua, one);
        load(m); // the stored value (settings.ini, or the mod's own ini) for the new definition
        publishLocked(enabledNames());
        return true;
    }
    void clearLua(const std::string &name)
    {
        std::lock_guard<std::mutex> l(g_mu);
        const auto it = g_mods.find(name);
        if (it == g_mods.end() || it->second.lua.empty())
            return;
        it->second.lua.clear();
        it->second.loaded = false;
    }

    std::vector<Change> takeChanges()
    {
        std::lock_guard<std::mutex> l(g_mu);
        std::vector<Change> out(g_changes.begin(), g_changes.end());
        g_changes.clear();
        return out;
    }

    void syncEnabled()
    {
        mods::ModDisc *md = mods::current();
        if (!md)
            return;
        const uint64_t gen = md->generation();
        std::lock_guard<std::mutex> l(g_mu);
        if (gen == g_syncGen)
            return;
        g_syncGen = gen;
        std::vector<std::string> names;
        for (const auto &e : md->enabledMods())
        {
            names.push_back(e.name);
            modState(e.name, e.dir); // loads the declarations (nothing is made for a mod without any: it stays an empty entry)
        }
        publishLocked(names);
    }
}
