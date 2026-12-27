#include "mod_meta.h"

#include "core/mods/mod_install.h"  // readManagerIni / managerIniText: the one modmanager.ini reader and text form
#include "core/mods/mod_meta.h"  // iniGet / splitCommas: mod.ini values (the Mod Bay's reader)
#include "util/clock.h"           // localStamp
#include "util/env.h"             // SA_MODS_META
#include "util/file_io.h"         // readFile / writeFileAtomic
#include "util/kv.h"              // truthy / falsy
#include "util/str.h"             // trim / lowerAscii / wholeNumberOr / utf8Length / utf8Prefix
#include "util/u8path.h"          // u8 / pathOf

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <map>
#include <set>

namespace launcher::modmeta
{
    namespace mi = core::modinstall;
    namespace mm = core::modmeta;
    using sa_util::lowerAscii;
    using sa_util::pathOf;
    using sa_util::trim;
    using sa_util::u8;

    namespace
    {
        constexpr int kVersion = 1;
        constexpr const char *kMetaFile = "mods_meta.json";
        constexpr const char *kSnapDir = "mods_snapshots";
        constexpr const char *kState = "modmanager.ini";
        constexpr const char *kInbox = "_install";
        constexpr const char *kExportFormat = "sa-mods-meta-export";
        constexpr size_t kKeepSnapshots = 20;
        constexpr uintmax_t kMaxImport = 8u << 20; // an export is a few KB; a bigger file is not one

        // the mod index's finer categories onto the fixed list (tools/mod_profiles.py INDEX_CATEGORIES)
        std::string indexCategory(const std::string &c)
        {
            // each fixed category, then the index's names it takes ('|' between them)
            static const char *const groups[][2] = {{"cars", "vehicle|aircraft|bike"}, {"peds/skins", "ped/skin|player model"},
                                                    {"weapons", "weapon"}, {"scripts/cleo", "script (CLEO/.cs)"},
                                                    {"textures/hd", "timecycle/weather|HUD/UI"}, {"audio", "sound"},
                                                    {"maps", "map/interior"}, {"misc", "animation|tool/misc|junk"}};
            for (const auto &g : groups)
                if (!c.empty() && ("|" + std::string(g[1]) + "|").find("|" + c + "|") != std::string::npos)
                    return g[0];
            return {};
        }

        // ---- JSON values (touch::json keeps the key order, so unknown keys stay where they were) ----
        Value *member(Value &o, const std::string &key)
        {
            for (auto &kv : o.obj)
                if (kv.first == key)
                    return &kv.second;
            return nullptr;
        }
        void erase(Value &o, const std::string &key)
        {
            o.obj.erase(std::remove_if(o.obj.begin(), o.obj.end(), [&](const auto &kv) { return kv.first == key; }), o.obj.end());
        }
        Value jstr(const std::string &s) { return Value::makeString(s); }
        Value jnum(long n) { return Value::makeNumber(double(n)); }
        Value textList(const std::vector<std::string> &v)
        {
            Value a = Value::makeArray();
            for (const std::string &s : v)
                a.arr.push_back(jstr(s));
            return a;
        }
        // a whole number (JSON has no ints: an integral number), else nothing
        std::optional<long> wholeOf(const Value *v)
        {
            if (!v || !v->isNumber() || v->num != double(long(v->num)))
                return std::nullopt;
            return long(v->num);
        }
        std::string textOf(const Value *v) { return v && v->isString() ? v->str : std::string(); }
        std::vector<std::string> textsOf(const Value *v)
        {
            std::vector<std::string> out;
            if (v && v->isArray())
                for (const Value &e : v->arr)
                    if (e.isString())
                        out.push_back(e.str);
            return out;
        }
        // Python's == on parsed JSON: objects compare without regard to key order
        bool same(const Value &a, const Value &b)
        {
            if (a.type != b.type)
                return false;
            switch (a.type)
            {
            case Value::Type::Null: return true;
            case Value::Type::Bool: return a.b == b.b;
            case Value::Type::Number: return a.num == b.num;
            case Value::Type::String: return a.str == b.str;
            case Value::Type::Array:
                if (a.arr.size() != b.arr.size())
                    return false;
                for (size_t i = 0; i < a.arr.size(); ++i)
                    if (!same(a.arr[i], b.arr[i]))
                        return false;
                return true;
            case Value::Type::Object:
                if (a.obj.size() != b.obj.size())
                    return false;
                for (const auto &kv : a.obj)
                {
                    const Value *o = b.find(kv.first);
                    if (!o || !same(kv.second, *o))
                        return false;
                }
                return true;
            }
            return false;
        }

        Value emptyMeta()
        {
            Value m = Value::makeObject();
            m.set("version", jnum(kVersion));
            m.set("mods", Value::makeObject());
            m.set("categories", Value::makeArray());
            m.set("profiles", Value::makeArray());
            m.set("active", Value{});
            return m;
        }

        Value *findProfile(Value &meta, const std::string &name)
        {
            Value *ps = member(meta, "profiles");
            if (!ps)
                return nullptr;
            for (Value &p : ps->arr)
                if (textOf(p.find("name")) == name)
                    return &p;
            for (Value &p : ps->arr)
                if (lowerAscii(textOf(p.find("name"))) == lowerAscii(name))
                    return &p;
            return nullptr;
        }

        // known keys get their types back (a hand-edited file may hold anything); unknown keys stay as they are
        Value &normalizeMeta(Value &meta)
        {
            Value *mods = member(meta, "mods");
            if (!mods || !mods->isObject())
                mods = &meta.set("mods", Value::makeObject());
            mods->obj.erase(std::remove_if(mods->obj.begin(), mods->obj.end(), [](const auto &kv) { return !kv.second.isObject(); }),
                            mods->obj.end());
            Value cats = Value::makeArray();
            if (const Value *c = meta.find("categories"); c && c->isArray())
                for (const Value &e : c->arr)
                    if (e.isString() && !trim(e.str).empty())
                        cats.arr.push_back(e);
            meta.set("categories", cats);
            Value profiles = Value::makeArray();
            if (const Value *ps = meta.find("profiles"); ps && ps->isArray())
                for (Value p : ps->arr)
                    if (p.isObject() && !trim(textOf(p.find("name"))).empty())
                    {
                        for (const char *key : {"enabled", "order"})
                            p.set(key, textList(textsOf(p.find(key))));
                        profiles.arr.push_back(p);
                    }
            meta.set("profiles", profiles);
            const Value *active = meta.find("active");
            if (!active || !active->isString() || !findProfile(meta, active->str))
                meta.set("active", Value{});
            return meta;
        }

        // ---- time ----
        std::chrono::system_clock::time_point wallNow() { return std::chrono::system_clock::now(); }
        std::time_t seconds(std::chrono::system_clock::time_point t) { return std::chrono::system_clock::to_time_t(t); }
        std::string isoTime(std::chrono::system_clock::time_point t) { return sa_clock::isoLocal(seconds(t)); }
        // a snapshot's id: the time to the microsecond (tools/mod_profiles.py "%Y%m%d-%H%M%S-%f"), so the names sort by time
        std::string snapshotId(std::chrono::system_clock::time_point t)
        {
            const long long micro = std::chrono::duration_cast<std::chrono::microseconds>(t.time_since_epoch()).count() % 1000000;
            char tail[16];
            std::snprintf(tail, sizeof tail, "-%06lld", micro);
            return sa_clock::localStamp("%Y%m%d-%H%M%S", seconds(t)) + tail;
        }

        fs::path absolutePath(const fs::path &p)
        {
            std::error_code ec;
            fs::path a = fs::absolute(p, ec).lexically_normal();
            if (!a.has_filename() && a.has_parent_path() && a != a.root_path())
                a = a.parent_path(); // "mods/" is "mods"
            return a;
        }

        // ---- the mods folder as the game sees it ----
        struct Live
        {
            bool enabled = false;
            int priority = 50;
        };
        using State = std::vector<std::pair<std::string, Live>>; // in the folder listing's order

        // the names in a folder that do not start with '.': its folders, or its files
        std::vector<std::string> entryNames(const fs::path &dir, bool folders)
        {
            std::vector<std::string> out;
            std::error_code ec;
            for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
            {
                const std::string n = u8(it->path().filename());
                std::error_code e2;
                if (!n.empty() && n[0] != '.' && (folders ? it->is_directory(e2) : it->is_regular_file(e2)))
                    out.push_back(n);
            }
            return out;
        }

        std::vector<std::string> modFolderNames(const fs::path &root)
        {
            std::vector<std::string> out = entryNames(root, true);
            out.erase(std::remove(out.begin(), out.end(), std::string(kInbox)), out.end());
            std::stable_sort(out.begin(), out.end(), [](const std::string &a, const std::string &b) { return lowerAscii(a) < lowerAscii(b); });
            return out;
        }

        // the snapshot files (<id>.json), oldest first
        std::vector<std::string> snapshotFiles(const fs::path &dir)
        {
            std::vector<std::string> out;
            for (const std::string &n : entryNames(dir, false))
                if (n.size() > 5 && n.compare(n.size() - 5, 5, ".json") == 0)
                    out.push_back(n);
            std::sort(out.begin(), out.end());
            return out;
        }

        // on / off and the priority as the game reads them: modmanager.ini, then the mod's mod.ini, then on / 50
        State liveState(const fs::path &root)
        {
            const mi::ManagerIni st = mi::readManagerIni(root / kState);
            std::map<std::string, std::string> on, prio;
            for (const auto &kv : st.enabled)
                on[lowerAscii(kv.first)] = kv.second;
            for (const auto &kv : st.priority)
                prio[lowerAscii(kv.first)] = kv.second;
            State out;
            for (const std::string &n : modFolderNames(root))
            {
                const fs::path ini = root / pathOf(n) / "mod.ini";
                Live l;
                const auto o = on.find(lowerAscii(n));
                l.enabled = o != on.end() ? sa_util::truthy(o->second) : !sa_util::falsy(lowerAscii(trim(mm::iniGet(ini, "enabled"))));
                const auto p = prio.find(lowerAscii(n));
                l.priority = int(sa_util::wholeNumberOr(p != prio.end() ? p->second : mm::iniGet(ini, "priority"), 50)); // none / "": 50
                out.emplace_back(n, l);
            }
            return out;
        }
        const Live *liveOf(const State &s, const std::string &folder)
        {
            for (const auto &kv : s)
                if (kv.first == folder)
                    return &kv.second;
            return nullptr;
        }

        // the folders in the order the game applies them (lower priority first, same priority by name): the last one wins
        std::vector<std::string> loadOrder(const State &s)
        {
            std::vector<std::pair<std::string, Live>> v = s;
            std::stable_sort(v.begin(), v.end(), [](const auto &a, const auto &b) {
                return a.second.priority != b.second.priority ? a.second.priority < b.second.priority : lowerAscii(a.first) < lowerAscii(b.first);
            });
            std::vector<std::string> out;
            for (const auto &kv : v)
                out.push_back(kv.first);
            return out;
        }
        std::vector<std::string> enabledInOrder(const State &s)
        {
            std::vector<std::string> out;
            for (const std::string &f : loadOrder(s))
                if (liveOf(s, f)->enabled)
                    out.push_back(f);
            return out;
        }

        // n distinct priorities in 1..100, rising (one mod: 50); over 100 mods some share one and the game goes by name
        std::vector<int> spreadPriorities(size_t n)
        {
            std::vector<int> out;
            for (size_t i = 0; i < n; ++i)
                out.push_back(n <= 1 ? 50 : int(1 + (i * 99) / (n - 1)));
            return out;
        }

        // the names that are mod folders, spelled as on disk (case ignored, first wins), and the ones that are not
        void onDisk(const std::vector<std::string> &names, const std::vector<std::string> &folders, std::vector<std::string> &found,
                    std::vector<std::string> &missing)
        {
            std::map<std::string, std::string> byLower;
            for (const std::string &f : folders)
                byLower.emplace(lowerAscii(f), f);
            std::set<std::string> seen;
            for (const std::string &n : names)
            {
                const auto it = byLower.find(lowerAscii(n));
                if (it == byLower.end())
                    missing.push_back(n);
                else if (seen.insert(lowerAscii(it->second)).second)
                    found.push_back(it->second);
            }
        }
        std::vector<std::string> folderNames(const State &s)
        {
            std::vector<std::string> out;
            for (const auto &kv : s)
                out.push_back(kv.first);
            return out;
        }
        std::vector<std::string> sortedUnique(std::vector<std::string> v)
        {
            std::sort(v.begin(), v.end());
            v.erase(std::unique(v.begin(), v.end()), v.end());
            std::stable_sort(v.begin(), v.end(), [](const std::string &a, const std::string &b) { return lowerAscii(a) < lowerAscii(b); });
            return v;
        }

        bool saveManagerIni(const fs::path &root, const mi::ManagerIni &st)
        {
            return sa_util::writeFileAtomic(root / kState, mi::managerIniText(st.enabled, st.priority, st.allow, st.wins));
        }

        // modmanager.ini with each folder of `state` on when its lower-case name is in `on`, and the `prio` priorities; [allow]
        // and the lines of other names stay. The changes; nothing written on a dry run. False when the file cannot be written.
        bool setSwitches(const fs::path &root, const State &state, const std::set<std::string> &on,
                         const std::vector<std::pair<std::string, int>> &prio, bool dryRun, std::vector<Change> &changes)
        {
            auto wanted = [&prio](const std::string &f, int current) {
                for (const auto &kv : prio)
                    if (kv.first == f)
                        return kv.second;
                return current;
            };
            for (const auto &[f, l] : state)
            {
                const bool wantOn = on.count(lowerAscii(f)) != 0;
                const int wantP = wanted(f, l.priority);
                if (wantOn != l.enabled || wantP != l.priority)
                    changes.push_back({f, l.enabled, wantOn, l.priority, wantP});
            }
            if (dryRun)
                return true;
            mi::ManagerIni st = mi::readManagerIni(root / kState);
            for (const auto &kv : state)
                sa_util::setNoCase<std::string>(st.enabled, kv.first, on.count(lowerAscii(kv.first)) ? "1" : "0");
            for (const auto &kv : prio)
                sa_util::setNoCase<std::string>(st.priority, kv.first, std::to_string(kv.second));
            return saveManagerIni(root, st);
        }

        std::set<std::string> lowerSet(const std::vector<std::string> &v)
        {
            std::set<std::string> s;
            for (const std::string &x : v)
                s.insert(lowerAscii(x));
            return s;
        }

        // a mod's "order" is the priority the tools last wrote for it: after a switch / restore the mods that have one get the new value
        void syncOrder(Value &meta, const fs::path &root)
        {
            const State state = liveState(root);
            if (Value *mods = member(meta, "mods"))
                for (auto &[folder, entry] : mods->obj)
                    if (entry.find("order"))
                        if (const Live *l = liveOf(state, folder))
                            entry.set("order", jnum(l->priority));
        }

        Result errorResult(const std::string &code, const std::string &message)
        {
            Result r;
            r.code = code;
            r.message = message;
            return r;
        }

        // a profile name: 1 to 80 characters, no control characters ("" when it is not one)
        std::string cleanProfileName(const std::string &name)
        {
            const std::string n = trim(name);
            if (n.empty() || sa_util::utf8Length(n) > 80)
                return {};
            for (unsigned char c : n)
                if (c < 32)
                    return {};
            return n;
        }

        std::string plural(size_t n, const char *one, const char *many) { return std::to_string(n) + " " + (n == 1 ? one : many); }
    }

    const std::vector<std::string> &fixedCategories()
    {
        static const std::vector<std::string> c = {"cars", "peds/skins", "weapons", "scripts/cleo", "textures/hd", "audio", "maps", "misc"};
        return c;
    }

    fs::path metaFilePath(const fs::path &modsRoot)
    {
        if (const char *own = sa_env::nonEmpty("SA_MODS_META"))
            return absolutePath(pathOf(own));
        return absolutePath(modsRoot).parent_path() / kMetaFile;
    }

    fs::path snapshotDir(const fs::path &modsRoot) { return metaFilePath(modsRoot).parent_path() / kSnapDir; }

    Store::Store(fs::path modsRoot, fs::path seedFile) : m_root(std::move(modsRoot)), m_seedFile(std::move(seedFile)), m_meta(emptyMeta()) {}

    bool Store::load()
    {
        m_warning.clear();
        m_writable = true;
        m_meta = emptyMeta();
        const fs::path path = metaFile();
        std::error_code ec;
        if (!fs::exists(path, ec))
            return true;
        Value meta;
        std::string error;
        if (!touch::json::parse(sa_util::readFile(path), meta, error) || !meta.isObject())
        {
            fs::path aside = path;
            aside += ".corrupt-" + sa_clock::localStamp("%Y%m%d-%H%M%S");
            fs::rename(path, aside, ec);
            m_warning = u8(path) + " could not be read (" + (error.empty() ? "not a JSON object" : error) + "); " +
                        (ec ? "left in place" : "kept as " + u8(aside)) + ", starting with an empty one";
            return true;
        }
        if (const Value *v = meta.find("version"))
        {
            const std::optional<long> n = wholeOf(v);
            if (!n || *n > kVersion)
            {
                m_writable = false;
                m_warning = u8(path) + " is version " + (n ? std::to_string(*n) : std::string("?")) + ", newer than this launcher (" +
                            std::to_string(kVersion) + "): update it; the file is not changed";
                return false;
            }
        }
        meta.set("version", jnum(kVersion));
        m_meta = normalizeMeta(meta);
        return true;
    }

    bool Store::save(Value &meta, Result &r)
    {
        meta.set("version", jnum(kVersion));
        if (sa_util::writeFileAtomic(metaFile(), touch::json::write(meta)))
            return true;
        r.ok = false;
        r.code = "error";
        r.message = "cannot write " + u8(metaFile());
        return false;
    }

    const Value *Store::seedEntry(const std::string &folder) const
    {
        if (!m_seed)
        {
            m_seed = Value::makeObject();
            std::string error;
            Value v;
            if (!m_seedFile.empty() && touch::json::parse(sa_util::readFile(m_seedFile), v, error) && v.isObject())
                m_seed = std::move(v);
        }
        if (const Value *e = m_seed->find(folder))
            return e;
        for (const auto &kv : m_seed->obj)
            if (lowerAscii(kv.first) == lowerAscii(folder))
                return &kv.second;
        return nullptr;
    }

    std::vector<std::string> Store::categories() const
    {
        std::vector<std::string> out = fixedCategories();
        for (const std::string &c : textsOf(m_meta.find("categories")))
            if (std::find(out.begin(), out.end(), c) == out.end())
                out.push_back(c);
        return out;
    }

    std::string Store::active() const { return textOf(m_meta.find("active")); }

    Mod Store::describe(const std::string &folder) const
    {
        const State state = liveState(m_root);
        const Live *l = liveOf(state, folder);
        return describeWith(folder, l ? l->enabled : false, l ? l->priority : 50);
    }

    Mod Store::describeWith(const std::string &folder, bool enabled, int priority) const
    {
        static const Value kNone = Value::makeObject();
        const Value *mods = m_meta.find("mods");
        const Value *mp = mods ? mods->find(folder) : nullptr;
        const Value &m = mp ? *mp : kNone;
        const fs::path ini = m_root / pathOf(folder) / "mod.ini";
        const Value *se = seedEntry(folder);
        // mod.ini name=: the player's own when `edited=` names it (the Mod Bay), else the author's or the installer's (a pack
        // part's name such as "Other shit"), which comes after the cleaned name in the mod index
        std::string iniName = trim(mm::iniGet(ini, "name"));
        while (!iniName.empty() && iniName.front() == '"')
            iniName.erase(0, 1);
        while (!iniName.empty() && iniName.back() == '"')
            iniName.pop_back();
        bool edited = false;
        for (const std::string &e : mm::splitCommas(mm::iniGet(ini, "edited")))
            edited = edited || lowerAscii(e) == "name";
        const std::string indexName = se ? textOf(se->find("display")) : std::string();
        Mod out;
        out.folder = folder;
        out.displayName = textOf(m.find("display_name"));
        out.displaySource = "meta";
        if (trim(out.displayName).empty())
        {
            const std::pair<std::string, const char *> chain[] = {
                {edited ? iniName : std::string(), "mod.ini"}, {indexName, "index"}, {iniName, "mod.ini"}, {folder, "folder"}};
            out.displayName = folder;
            out.displaySource = "folder";
            for (const auto &[v, s] : chain)
                if (!trim(v).empty())
                {
                    out.displayName = v;
                    out.displaySource = s;
                    break;
                }
        }
        out.displayName = trim(out.displayName);
        out.category = textOf(m.find("category"));
        out.categorySource = "meta";
        if (trim(out.category).empty())
        {
            out.category = se ? indexCategory(textOf(se->find("category"))) : "";
            out.categorySource = "index";
            if (out.category.empty())
            {
                out.category = "misc";
                out.categorySource = "default";
            }
        }
        out.tags = textsOf(m.find("tags"));
        out.note = textOf(m.find("note"));
        out.order = int(wholeOf(m.find("order")).value_or(0));
        out.enabled = enabled;
        out.priority = priority;
        out.indexed = se != nullptr;
        out.status = se ? textOf(se->find("status")) : std::string();
        return out;
    }

    std::vector<Mod> Store::mods() const
    {
        std::vector<Mod> out;
        const State state = liveState(m_root);
        for (const std::string &f : loadOrder(state))
            out.push_back(describeWith(f, liveOf(state, f)->enabled, liveOf(state, f)->priority));
        return out;
    }

    std::vector<Profile> Store::profiles() const
    {
        std::vector<Profile> out;
        const std::vector<std::string> folders = modFolderNames(m_root);
        const std::string act = active();
        if (const Value *ps = m_meta.find("profiles"))
            for (const Value &p : ps->arr)
            {
                Profile s;
                s.name = textOf(p.find("name"));
                s.active = !act.empty() && s.name == act;
                std::vector<std::string> found;
                onDisk(textsOf(p.find("enabled")), folders, found, s.missing);
                s.enabled = int(found.size());
                s.updated = textOf(p.find("updated"));
                out.push_back(s);
            }
        return out;
    }

    std::vector<std::string> Store::missing() const
    {
        std::set<std::string> folders;
        for (const std::string &f : modFolderNames(m_root))
            folders.insert(lowerAscii(f));
        std::vector<std::string> names;
        if (const Value *mods = m_meta.find("mods"))
            for (const auto &kv : mods->obj)
                names.push_back(kv.first);
        if (const Value *ps = m_meta.find("profiles"))
            for (const Value &p : ps->arr)
                for (const char *key : {"enabled", "order"})
                    for (const std::string &n : textsOf(p.find(key)))
                        names.push_back(n);
        std::vector<std::string> out;
        for (const std::string &n : sortedUnique(names))
            if (!folders.count(lowerAscii(n)))
                out.push_back(n);
        return out;
    }

    // ---- snapshots ----
    std::string Store::takeSnapshot(const std::string &reason, Result &r)
    {
        const auto t = wallNow();
        const fs::path dir = snapshotDir(m_root);
        const std::string id = snapshotId(t);
        const State state = liveState(m_root);
        Value snap = Value::makeObject();
        snap.set("version", jnum(kVersion));
        snap.set("id", jstr(id));
        snap.set("time", jstr(isoTime(t)));
        snap.set("reason", jstr(reason));
        snap.set("root", jstr(u8(absolutePath(m_root))));
        snap.set("active", active().empty() ? Value{} : jstr(active()));
        snap.set("enabled", textList(enabledInOrder(state)));
        snap.set("order", textList(loadOrder(state)));
        Value prio = Value::makeObject();
        for (const auto &kv : state)
            prio.set(kv.first, jnum(kv.second.priority));
        snap.set("priority", prio);
        snap.set("meta", m_meta);
        if (!sa_util::writeFileAtomic(dir / pathOf(id + ".json"), touch::json::write(snap)))
        {
            r = errorResult("error", "cannot write a snapshot in " + u8(dir));
            return {};
        }
        // the newest 20 stay
        const std::vector<std::string> files = snapshotFiles(dir);
        std::error_code ec;
        for (size_t i = 0; i + kKeepSnapshots < files.size(); ++i)
            fs::remove(dir / pathOf(files[i]), ec);
        return id;
    }

    std::vector<Snapshot> Store::snapshots() const
    {
        const fs::path dir = snapshotDir(m_root);
        std::vector<Snapshot> out;
        for (const std::string &n : snapshotFiles(dir))
        {
            Snapshot s;
            s.id = n.substr(0, n.size() - 5);
            Value v;
            std::string error;
            if (touch::json::parse(sa_util::readFile(dir / pathOf(n)), v, error) && v.isObject())
            {
                s.time = textOf(v.find("time"));
                s.reason = textOf(v.find("reason"));
                s.active = textOf(v.find("active"));
                const Value *e = v.find("enabled");
                s.enabled = e && e->isArray() ? int(e->arr.size()) : 0;
            }
            else
                s.reason = "unreadable";
            out.push_back(s);
        }
        return out;
    }

    Result Store::snapshotTake(const std::string &reason)
    {
        if (!m_writable)
            return errorResult("meta_version", m_warning);
        Result r;
        r.snapshot = takeSnapshot(reason.empty() ? "by hand" : reason, r);
        if (r.snapshot.empty())
            return r;
        r.ok = true;
        r.message = "Snapshot " + r.snapshot;
        return r;
    }

    Result Store::snapshotRestore(const std::string &id, bool withMeta, bool dryRun)
    {
        if (!m_writable)
            return errorResult("meta_version", m_warning);
        const fs::path dir = snapshotDir(m_root);
        std::string leaf = u8(pathOf(id).filename());
        if (leaf.size() < 5 || leaf.compare(leaf.size() - 5, 5, ".json") != 0)
            leaf += ".json";
        std::error_code ec;
        if (!fs::is_regular_file(dir / pathOf(leaf), ec))
            return errorResult("no_snapshot", "no snapshot " + id + " in " + u8(dir));
        Value snap;
        std::string error;
        if (!touch::json::parse(sa_util::readFile(dir / pathOf(leaf)), snap, error) || !snap.isObject() || !snap.find("enabled") ||
            !snap.find("enabled")->isArray())
            return errorResult("bad_snapshot", "snapshot " + id + " cannot be read: " + (error.empty() ? "not a snapshot" : error));
        const std::string sid = textOf(snap.find("id")).empty() ? id : textOf(snap.find("id"));
        Result r;
        if (!dryRun && (r.snapshot = takeSnapshot("before restoring snapshot " + sid, r)).empty())
            return r;
        // back to the snapshot's switches and priorities (folders that are gone are reported, not created)
        const State state = liveState(m_root);
        std::map<std::string, std::string> byLower;
        for (const auto &kv : state)
            byLower.emplace(lowerAscii(kv.first), kv.first);
        std::vector<std::pair<std::string, int>> wantP;
        std::vector<std::string> named;
        if (const Value *prio = snap.find("priority"); prio && prio->isObject())
            for (const auto &kv : prio->obj)
            {
                named.push_back(kv.first);
                const auto f = byLower.find(lowerAscii(kv.first));
                if (f != byLower.end())
                    if (const std::optional<long> p = wholeOf(&kv.second))
                        wantP.emplace_back(f->second, int(*p));
            }
        const std::vector<std::string> enabled = textsOf(snap.find("enabled"));
        named.insert(named.end(), enabled.begin(), enabled.end());
        for (const std::string &n : sortedUnique(named))
            if (!byLower.count(lowerAscii(n)))
                r.missing.push_back(n);
        if (!setSwitches(m_root, state, lowerSet(enabled), wantP, dryRun, r.changes))
            return errorResult("error", "cannot write " + u8(m_root / kState));
        if (!dryRun)
        {
            Value restored = m_meta;
            if (withMeta)
                if (const Value *old = snap.find("meta"); old && old->isObject())
                {
                    restored = *old;
                    normalizeMeta(restored);
                }
            syncOrder(restored, m_root);
            if (!save(restored, r))
                return r;
            m_meta = restored;
        }
        r.ok = true;
        r.message = std::string(dryRun ? "Would restore" : "Restored") + " snapshot " + sid + ": " + plural(r.changes.size(), "change", "changes");
        return r;
    }

    // ---- profiles ----
    Result Store::profileNew(const std::string &name, bool empty, bool activate)
    {
        if (!m_writable)
            return errorResult("meta_version", m_warning);
        const std::string n = cleanProfileName(name);
        if (n.empty())
            return errorResult("bad_name", "a profile name is 1 to 80 characters, no control characters");
        if (const Value *p = findProfile(m_meta, n))
            return errorResult("profile_exists", "there is already a profile called " + textOf(p->find("name")) + " (save overwrites it)");
        Value p = Value::makeObject();
        p.set("name", jstr(n));
        p.set("created", jstr(isoTime(wallNow())));
        const State state = liveState(m_root);
        p.set("enabled", textList(empty ? std::vector<std::string>{} : enabledInOrder(state)));
        p.set("order", textList(empty ? std::vector<std::string>{} : loadOrder(state)));
        p.set("updated", jstr(isoTime(wallNow())));
        Value meta = m_meta;
        member(meta, "profiles")->arr.push_back(p);
        if (activate)
            meta.set("active", jstr(n));
        Result r;
        if (!save(meta, r))
            return r;
        m_meta = meta;
        r.ok = true;
        r.message = "Profile " + n + " made: " + std::to_string(textsOf(p.find("enabled")).size()) + " mods on";
        return r;
    }

    Result Store::profileSave(const std::string &name)
    {
        if (!m_writable)
            return errorResult("meta_version", m_warning);
        const std::string n = cleanProfileName(name.empty() ? active() : name);
        if (n.empty())
            return errorResult("bad_name", "a profile name is 1 to 80 characters, no control characters");
        Value meta = m_meta;
        Value *p = findProfile(meta, n);
        if (!p)
        {
            Value fresh = Value::makeObject();
            fresh.set("name", jstr(n));
            fresh.set("created", jstr(isoTime(wallNow())));
            member(meta, "profiles")->arr.push_back(fresh);
            p = &member(meta, "profiles")->arr.back();
        }
        const State state = liveState(m_root);
        p->set("enabled", textList(enabledInOrder(state)));
        p->set("order", textList(loadOrder(state)));
        p->set("updated", jstr(isoTime(wallNow())));
        const std::string saved = textOf(p->find("name"));
        const size_t on = textsOf(p->find("enabled")).size();
        meta.set("active", jstr(saved));
        Result r;
        if (!save(meta, r))
            return r;
        m_meta = meta;
        r.ok = true;
        r.message = "Profile " + saved + " saved: " + std::to_string(on) + " mods on";
        return r;
    }

    Result Store::profileSwitch(const std::string &name, bool dryRun)
    {
        if (!m_writable)
            return errorResult("meta_version", m_warning);
        Value meta = m_meta;
        const Value *p = findProfile(meta, name);
        if (!p)
        {
            std::string names;
            for (const Profile &x : profiles())
                names += (names.empty() ? "" : ", ") + x.name;
            return errorResult("no_profile", "no profile called " + name + " (profiles: " + (names.empty() ? "none" : names) + ")");
        }
        const std::string pname = textOf(p->find("name"));
        Result r;
        if (!dryRun && (r.snapshot = takeSnapshot("before switching to profile " + pname, r)).empty())
            return r;
        // every mod folder on when the profile names it; with an order, the priorities rewritten so its folders load in that
        // order after the ones it leaves out (those keep theirs)
        const State state = liveState(m_root);
        const std::vector<std::string> folders = folderNames(state);
        std::vector<std::string> on, ordered, missingOrder;
        onDisk(textsOf(p->find("enabled")), folders, on, r.missing);
        onDisk(textsOf(p->find("order")), folders, ordered, missingOrder);
        std::vector<std::pair<std::string, int>> newPrio;
        if (!ordered.empty())
        {
            const std::set<std::string> listed = lowerSet(ordered);
            const std::vector<std::string> current = loadOrder(state);
            std::vector<std::string> full;
            for (const std::string &f : current)
                if (!listed.count(lowerAscii(f)))
                    full.push_back(f);
            full.insert(full.end(), ordered.begin(), ordered.end());
            if (full != current) // already in that order: the priorities stay as they are
            {
                const std::vector<int> spread = spreadPriorities(full.size());
                for (size_t i = 0; i < full.size(); ++i)
                    newPrio.emplace_back(full[i], spread[i]);
            }
        }
        if (!setSwitches(m_root, state, lowerSet(on), newPrio, dryRun, r.changes))
            return errorResult("error", "cannot write " + u8(m_root / kState));
        r.missing.insert(r.missing.end(), missingOrder.begin(), missingOrder.end());
        r.missing = sortedUnique(r.missing);
        if (!dryRun)
        {
            meta.set("active", jstr(pname));
            syncOrder(meta, m_root);
            if (!save(meta, r))
                return r;
            m_meta = meta;
        }
        r.ok = true;
        r.message = std::string(dryRun ? "Would switch to" : "Switched to") + " profile " + pname + ": " + plural(r.changes.size(), "change", "changes") +
                    (dryRun ? "" : ", applies at the next start");
        return r;
    }

    Result Store::profileRename(const std::string &name, const std::string &newName)
    {
        if (!m_writable)
            return errorResult("meta_version", m_warning);
        Value meta = m_meta;
        Value *p = findProfile(meta, name);
        if (!p)
            return errorResult("no_profile", "no profile called " + name);
        const std::string n = cleanProfileName(newName);
        if (n.empty())
            return errorResult("bad_name", "a profile name is 1 to 80 characters, no control characters");
        const Value *other = findProfile(meta, n);
        if (other && other != p)
            return errorResult("profile_exists", "there is already a profile called " + textOf(other->find("name")));
        const std::string old = textOf(p->find("name"));
        p->set("name", jstr(n));
        p->set("updated", jstr(isoTime(wallNow())));
        if (textOf(meta.find("active")) == old)
            meta.set("active", jstr(n));
        Result r;
        if (!save(meta, r))
            return r;
        m_meta = meta;
        r.ok = true;
        r.message = "Profile " + old + " is now " + n;
        return r;
    }

    Result Store::profileDelete(const std::string &name)
    {
        if (!m_writable)
            return errorResult("meta_version", m_warning);
        Value meta = m_meta;
        Value *p = findProfile(meta, name);
        if (!p)
            return errorResult("no_profile", "no profile called " + name);
        const std::string old = textOf(p->find("name"));
        auto &list = member(meta, "profiles")->arr;
        list.erase(list.begin() + (p - list.data()));
        if (textOf(meta.find("active")) == old)
            meta.set("active", Value{});
        Result r;
        if (!save(meta, r))
            return r;
        m_meta = meta;
        r.ok = true;
        r.message = "Profile " + old + " deleted (the mods are not changed)";
        return r;
    }

    // ---- names, categories, tags, notes, order ----
    Result Store::setMeta(const std::string &folder, const Edit &edit)
    {
        if (!m_writable)
            return errorResult("meta_version", m_warning);
        std::error_code ec;
        const bool plain = !folder.empty() && folder != "." && folder != ".." && folder.find_first_of("/\\") == std::string::npos;
        if (!plain || !fs::is_directory(m_root / pathOf(folder), ec))
            return errorResult("no_mod", "no mod called " + folder + " in " + u8(m_root));
        if (edit.order && (*edit.order < 0 || *edit.order > 100))
            return errorResult("bad_order", "the load order is 1 to 100 (higher loads later and wins); 0 clears it");
        Value meta = m_meta;
        Value *mods = member(meta, "mods");
        Value *entry = member(*mods, folder);
        if (!entry)
            entry = &mods->set(folder, Value::makeObject());
        auto setText = [entry](const char *key, const std::string &v) {
            if (v.empty())
                erase(*entry, key);
            else
                entry->set(key, jstr(v));
        };
        if (edit.name)
            setText("display_name", sa_util::utf8Prefix(trim(*edit.name), 120));
        if (edit.category)
        {
            const std::string c = trim(*edit.category);
            std::string known;
            for (const std::string &k : fixedCategories())
                if (known.empty() && lowerAscii(k) == lowerAscii(c))
                    known = k;
            for (const std::string &k : textsOf(meta.find("categories")))
                if (known.empty() && lowerAscii(k) == lowerAscii(c))
                    known = k;
            if (!c.empty() && known.empty())
            {
                member(meta, "categories")->arr.push_back(jstr(c));
                known = c;
            }
            setText("category", known);
        }
        if (edit.tags)
        {
            std::vector<std::string> tags;
            for (const std::string &raw : *edit.tags)
            {
                const std::string t = trim(raw);
                bool dup = false;
                for (const std::string &x : tags)
                    dup = dup || lowerAscii(x) == lowerAscii(t);
                if (!t.empty() && !dup)
                    tags.push_back(t);
            }
            if (tags.empty())
                erase(*entry, "tags");
            else
                entry->set("tags", textList(tags));
        }
        if (edit.note)
            setText("note", trim(*edit.note));
        if (edit.order)
        {
            if (*edit.order == 0)
                erase(*entry, "order");
            else
            {
                entry->set("order", jnum(*edit.order));
                mi::ManagerIni st = mi::readManagerIni(m_root / kState);
                sa_util::setNoCase<std::string>(st.priority, folder, std::to_string(*edit.order));
                if (!saveManagerIni(m_root, st))
                    return errorResult("error", "cannot write " + u8(m_root / kState));
            }
        }
        if (entry->obj.empty())
            erase(*mods, folder);
        Result r;
        if (!save(meta, r))
            return r;
        m_meta = meta;
        r.ok = true;
        r.message = "Saved " + describe(folder).displayName + " (" + folder + ")";
        return r;
    }

    // ---- export / import ----
    Result Store::exportTo(const fs::path &file) const
    {
        if (lowerAscii(u8(file.extension())) == ".zip")
            return errorResult("bad_export", "the launcher exports a .json file (a .zip export: python3 tools/mods.py export FILE.zip)");
        Value doc = Value::makeObject();
        doc.set("format", jstr(kExportFormat));
        doc.set("version", jnum(kVersion));
        doc.set("exported", jstr(isoTime(wallNow())));
        doc.set("meta", m_meta);
        if (!sa_util::writeFileAtomic(absolutePath(file), touch::json::write(doc)))
            return errorResult("error", "cannot write " + u8(file));
        const Value *mods = m_meta.find("mods");
        const Value *ps = m_meta.find("profiles");
        Result r;
        r.ok = true;
        r.mods = int(mods ? mods->obj.size() : 0);
        r.message = "Exported " + std::to_string(r.mods) + " mod entries and " + std::to_string(ps ? ps->arr.size() : 0) + " profiles to " +
                    u8(absolutePath(file)) + " (no mod files)";
        return r;
    }

    Result Store::importFrom(const fs::path &file, bool dryRun)
    {
        if (!m_writable)
            return errorResult("meta_version", m_warning);
        std::error_code ec;
        const std::string leaf = u8(file.filename());
        if (!fs::is_regular_file(file, ec))
            return errorResult("not_found", "not found: " + u8(file));
        if (fs::file_size(file, ec) > kMaxImport)
            return errorResult("bad_export", leaf + " is too big for an export");
        const std::string bytes = sa_util::readFile(file);
        if (bytes.compare(0, 4, "PK\x03\x04") == 0)
            return errorResult("bad_export", leaf + " is a .zip: the launcher imports a .json export (python3 tools/mods.py import reads a .zip)");
        Value doc;
        std::string error;
        if (!touch::json::parse(bytes, doc, error))
            return errorResult("bad_export", leaf + " cannot be read: " + error);
        if (doc.isObject() && textOf(doc.find("format")) == kExportFormat && doc.find("meta") && doc.find("meta")->isObject())
        {
            Value inner = *doc.find("meta");
            doc = std::move(inner);
        }
        if (!doc.isObject() || !(doc.find("mods") || doc.find("profiles")))
            return errorResult("bad_export", leaf + " is not a mods_meta export");
        if (const Value *v = doc.find("version"))
            if (!wholeOf(v) || *wholeOf(v) > kVersion)
                return errorResult("meta_version", "the export is a newer version than this launcher (" + std::to_string(kVersion) + ")");
        normalizeMeta(doc);
        Result r;
        if (!dryRun && (r.snapshot = takeSnapshot("before importing " + leaf, r)).empty())
            return r;
        // merged: per mod the imported fields win, categories are joined, a profile of the same name is replaced; the
        // active profile and the switches do not change
        Value merged = m_meta;
        Value *mods = member(merged, "mods");
        for (const auto &[folder, entry] : doc.find("mods")->obj)
        {
            Value *cur = member(*mods, folder);
            if (!cur)
                cur = &mods->set(folder, Value::makeObject());
            const Value before = *cur;
            for (const auto &kv : entry.obj)
                cur->set(kv.first, kv.second);
            r.mods += !same(*cur, before);
        }
        const std::vector<std::string> &fixed = fixedCategories();
        for (const std::string &c : textsOf(doc.find("categories")))
        {
            const std::vector<std::string> have = textsOf(merged.find("categories"));
            if (std::find(have.begin(), have.end(), c) == have.end() && std::find(fixed.begin(), fixed.end(), c) == fixed.end())
                member(merged, "categories")->arr.push_back(jstr(c));
        }
        for (const Value &p : doc.find("profiles")->arr)
        {
            Value *old = findProfile(merged, textOf(p.find("name")));
            if (!old)
            {
                member(merged, "profiles")->arr.push_back(p);
                ++r.profilesAdded;
            }
            else if (!same(*old, p))
            {
                *old = p;
                ++r.profilesReplaced;
            }
        }
        // the folders the export names that are not here (kept in the file, in case they are installed later; none is created)
        Store other(m_root);
        other.m_meta = doc;
        r.missing = other.missing();
        if (!dryRun)
        {
            if (!save(merged, r))
                return r;
            m_meta = merged;
        }
        r.ok = true;
        r.message = std::string(dryRun ? "Would import" : "Imported") + " " + std::to_string(r.mods) + " mod entries, " + std::to_string(r.profilesAdded) +
                    " new and " + std::to_string(r.profilesReplaced) + " replaced profiles" +
                    (r.missing.empty() ? "" : ", " + std::to_string(r.missing.size()) + " folders not in the mods folder (not created)");
        return r;
    }
}
