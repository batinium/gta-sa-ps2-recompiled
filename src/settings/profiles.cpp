// See profiles.h.
#include "settings/profiles.h"
#include "util/clock.h" // sa_clock::utcStamp
#include "util/str.h" // sa_util string helpers (trimChars, splitVerb)
#include "util/file_io.h" // sa_util::readFile

#include "platform/touch/touch_json.h"

#include <algorithm>
#include <cctype>
#include <ctime>
#include <fstream>
#include <map>
#include <sstream>
#include <system_error>

namespace settings::profiles
{
    namespace J = touch::json;

    namespace
    {
        std::vector<Member> g_gameMembers; // useMembers(): another game's files
    }

    void useMembers(std::vector<Member> files) { g_gameMembers = std::move(files); }

    const std::vector<Member> &members()
    {
        if (!g_gameMembers.empty())
            return g_gameMembers;
        static const std::vector<Member> m = {
            {"sa.ini", false, true},
            {"launcher.ini", false, true},
            {"trainer.ini", false, true},
            {"modkeys.ini", false, true}, // [sa] the keys the player changed for mods (core/mods/mod_keymap_core.h): per profile like the rest
            {"touch_controls.json", true, false},
        };
        return m;
    }

    namespace
    {
        using sa_util::readFile; // the whole file, "" when it can't be read (util/file_io.h)

        bool writeFile(const fs::path &p, const std::string &text)
        {
            std::error_code ec;
            if (p.has_parent_path())
                fs::create_directories(p.parent_path(), ec);
            fs::path tmp = p;
            tmp += ".tmp";
            {
                std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
                out << text;
                out.flush();
                if (!out)
                    return false;
            }
            fs::rename(tmp, p, ec);
            if (ec)
            {
                fs::remove(tmp, ec);
                return false;
            }
            return true;
        }

        bool isFile(const fs::path &p)
        {
            std::error_code ec;
            return fs::is_regular_file(p, ec);
        }

        fs::path memberPath(const Roots &r, const Member &m) { return (m.dataRoot ? r.data : r.settings) / m.name; }

        // spaces, tabs and line ends off both ends (util/str.h; not std::isspace's '\v' / '\f')
        using sa_util::trimBlank; // util/str.h: " \t\r\n" off both ends

        std::vector<std::string> splitLines(const std::string &text)
        {
            std::vector<std::string> out;
            std::string cur;
            for (char c : text)
            {
                if (c == '\n')
                {
                    out.push_back(cur);
                    cur.clear();
                }
                else
                    cur += c;
            }
            if (!cur.empty())
                out.push_back(cur);
            for (std::string &l : out)
                if (!l.empty() && l.back() == '\r')
                    l.pop_back();
            return out;
        }

        // key of a "key=value" line; false for comments, blanks, text without '='
        bool keyOf(const std::string &line, std::string &key, std::string &value)
        {
            const std::string t = trimBlank(line);
            if (t.empty() || t[0] == '#' || t[0] == ';')
                return false;
            const size_t eq = t.find('=');
            if (eq == std::string::npos)
                return false;
            key = trimBlank(t.substr(0, eq));
            value = trimBlank(t.substr(eq + 1));
            return !key.empty();
        }

        // the UTC time now for a backup folder name ("20261129-031500") or a file's "saved" field (ISO 8601): util/clock.h
        constexpr const char *kStampName = "%Y%m%d-%H%M%S", *kStampIso = "%Y-%m-%dT%H:%M:%SZ";

        // --- settings-meta.json: what the last start knew --------------------------------------------------
        struct Meta
        {
            int schema = 0; // 0: none recorded
            std::string appVersion, defaultSlug, activeSlug;
            bool present = false;
        };

        fs::path metaPath(const Roots &r) { return r.settings / "settings-meta.json"; }

        Meta readMeta(const Roots &r)
        {
            Meta m;
            if (!isFile(metaPath(r)))
                return m;
            J::Value v;
            std::string err;
            if (!J::parse(readFile(metaPath(r)), v, err) || !v.isObject())
                return m; // unreadable: treated as none (the files themselves are untouched)
            m.present = true;
            m.schema = (int)v.number("schema", 0);
            m.appVersion = v.string("app_version");
            m.defaultSlug = v.string("default");
            m.activeSlug = v.string("active");
            return m;
        }

        bool writeMeta(const Roots &r, const Meta &m)
        {
            J::Value v = J::Value::makeObject();
            v.set("schema", J::Value::makeNumber(m.schema));
            v.set("app_version", J::Value::makeString(m.appVersion));
            v.set("default", J::Value::makeString(m.defaultSlug));
            v.set("active", J::Value::makeString(m.activeSlug));
            return writeFile(metaPath(r), J::write(v) + "\n");
        }

        fs::path profilesDir(const Roots &r) { return r.settings / "profiles"; }
        fs::path backupsDir(const Roots &r) { return r.settings / "backups"; }

        std::string safeReason(const std::string &s)
        {
            std::string o;
            for (char c : s)
                o += (std::isalnum((unsigned char)c) || c == '.' || c == '-') ? c : '_';
            return o.size() > 40 ? o.substr(0, 40) : o;
        }

        // -1 / 0 / 1 for dotted numbers ("0.1.10" > "0.1.9"; a suffix after '-' or '+' is ignored); 2: not comparable
        int compareDotted(const std::string &a, const std::string &b)
        {
            auto parts = [](const std::string &v, std::vector<long> &out) {
                std::string core = v.substr(0, v.find_first_of("-+ "));
                if (!core.empty() && (core[0] == 'v' || core[0] == 'V'))
                    core.erase(0, 1);
                std::string cur;
                for (size_t i = 0; i <= core.size(); ++i)
                {
                    if (i == core.size() || core[i] == '.')
                    {
                        if (cur.empty() || cur.size() > 9)
                            return false;
                        out.push_back(std::stol(cur));
                        cur.clear();
                    }
                    else if (std::isdigit((unsigned char)core[i]))
                        cur += core[i];
                    else
                        return false;
                }
                return true;
            };
            std::vector<long> x, y;
            if (!parts(a, x) || !parts(b, y))
                return 2;
            for (size_t i = 0; i < std::max(x.size(), y.size()); ++i)
            {
                const long p = i < x.size() ? x[i] : 0, q = i < y.size() ? y[i] : 0;
                if (p != q)
                    return p < q ? -1 : 1;
            }
            return 0;
        }

        struct Loaded
        {
            std::string name, saved, appVersion;
            std::map<std::string, std::string> files;
        };

        bool parseProfile(const std::string &text, Loaded &out, std::string &error)
        {
            J::Value v;
            std::string perr;
            if (!J::parse(text, v, perr) || !v.isObject())
            {
                error = "not a profile file (" + (perr.empty() ? std::string("not an object") : perr) + ")";
                return false;
            }
            if (v.string("format") != kFormatTag)
            {
                error = "not a profile file of this game (format tag missing)";
                return false;
            }
            if ((int)v.number("version", 0) > kFormat)
            {
                error = "this profile was made by a newer version; update the game to read it";
                return false;
            }
            const J::Value *files = v.find("files");
            if (!files || !files->isObject())
            {
                error = "the profile holds no files";
                return false;
            }
            out.name = v.string("name");
            out.saved = v.string("saved");
            out.appVersion = v.string("app_version");
            for (const auto &[k, f] : files->obj)
                if (f.isString())
                    out.files[k] = f.str;
            if (out.name.empty())
            {
                error = "the profile has no name";
                return false;
            }
            return true;
        }

        fs::path profilePath(const Roots &r, const std::string &slug) { return profilesDir(r) / (slug + ".json"); }

        // the name a player typed or a slug -> the slug of an existing profile ("" when none)
        std::string find(const Roots &r, const std::string &name)
        {
            const std::string want = slugFor(name);
            if (want.empty())
                return {};
            return isFile(profilePath(r, want)) ? want : std::string();
        }

        bool memberKnown(const std::string &name)
        {
            for (const Member &m : members())
                if (name == m.name)
                    return true;
            return false;
        }
    }

    // ---------------------------------------------------------------------------------------------------------
    bool isPersonalKey(const std::string &key, const std::string &value)
    {
        std::string k = key;
        std::transform(k.begin(), k.end(), k.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        static const char *exact[] = {"iso", "apk", "user", "username", "name", "account", "email", "host", "ip"};
        for (const char *e : exact)
            if (k == e)
                return true;
        if (k.rfind("window.", 0) == 0) // placement: this computer's screens
            return true;
        if (k.rfind("net.", 0) == 0) // multiplayer: the player's name, join codes, a friend's address
            return true;
        for (const char *tail : {"dir", "path", "folder", "iso", "file"})
        {
            const std::string t = tail;
            if (k.size() >= t.size() && k.compare(k.size() - t.size(), t.size(), t) == 0)
                return true;
        }
        // a value that is an absolute path or names a home folder
        if (!value.empty())
        {
            if (value[0] == '/' || value[0] == '~' || (value.size() > 2 && value[1] == ':' && (value[2] == '\\' || value[2] == '/')) ||
                value.rfind("\\\\", 0) == 0)
                return true;
            if (value.find("/Users/") != std::string::npos || value.find("\\Users\\") != std::string::npos ||
                value.find("/home/") != std::string::npos)
                return true;
        }
        return false;
    }

    std::vector<std::pair<std::string, std::string>> parseIni(const std::string &text)
    {
        std::vector<std::pair<std::string, std::string>> out;
        for (const std::string &line : splitLines(text))
        {
            std::string k, v;
            if (keyOf(line, k, v))
                out.emplace_back(k, v);
        }
        return out;
    }

    DefaultsFile classifyDefaults(const std::vector<std::pair<std::string, std::string>> &keys)
    {
        DefaultsFile file;
        for (const auto &[key, value] : keys)
            file.noteDefaultsKey(key, value);
        return file;
    }

    bool needsDefaultsMark(const std::string &iniText)
    {
        return classifyDefaults(parseIni(iniText)).needsMark();
    }

    std::string setKeys(const std::string &text, const std::vector<std::pair<std::string, std::string>> &values)
    {
        std::vector<std::string> out;
        std::map<std::string, bool> done;
        for (const std::string &line : splitLines(text))
        {
            std::string k, v;
            bool replaced = false;
            if (keyOf(line, k, v))
                for (const auto &[key, val] : values)
                    if (key == k)
                    {
                        if (!done[k])
                            out.push_back(k + "=" + val);
                        done[k] = true;
                        replaced = true;
                        break;
                    }
            if (!replaced)
                out.push_back(line);
        }
        for (const auto &[key, val] : values)
            if (!done[key])
                out.push_back(key + "=" + val);
        std::string t;
        for (const std::string &l : out)
            t += l + "\n";
        return t;
    }

    std::string filterIni(const std::string &text)
    {
        std::string out;
        for (const auto &[k, v] : parseIni(text))
            if (!isPersonalKey(k, v))
                out += k + "=" + v + "\n";
        return out;
    }

    std::string mergeIni(const std::string &current, const std::string &incoming,
                         const std::function<bool(const std::string &)> &resetKnown)
    {
        std::map<std::string, std::string> in;
        std::vector<std::string> order;
        for (const auto &[k, v] : parseIni(incoming))
            if (!isPersonalKey(k, v))
            {
                if (!in.count(k))
                    order.push_back(k);
                in[k] = v;
            }
        std::vector<std::string> out;
        std::map<std::string, bool> written;
        for (const std::string &line : splitLines(current))
        {
            std::string k, v;
            if (!keyOf(line, k, v))
            {
                out.push_back(line);
                continue;
            }
            if (isPersonalKey(k, v))
            {
                out.push_back(line); // this computer's own, never changed by a profile
                continue;
            }
            if (auto it = in.find(k); it != in.end())
            {
                if (!written[k]) // a repeated key keeps its first line (the last one wins when read: drop repeats)
                    out.push_back(k + "=" + it->second);
                written[k] = true;
            }
            else if (resetKnown && resetKnown(k))
                continue; // back to its default: absent from the file
            else
                out.push_back(line); // unknown to the profile and to this build, or no reset asked: kept
        }
        for (const std::string &k : order)
            if (!written[k])
                out.push_back(k + "=" + in[k]);
        std::string text;
        for (const std::string &l : out)
            text += l + "\n";
        return text;
    }

    // ---------------------------------------------------------------------------------------------------------
    const std::vector<Step> &builtinSteps()
    {
        // schema 0 -> 1: sa.ini from before the versioned settings is taken as it is (nothing renamed). A later step
        // (from = 1: renames / removes) is added here with its test in tests/profiles when a key is renamed.
        static const std::vector<Step> steps = {Step{0, {}, {}}};
        return steps;
    }

    std::string migrateIni(const std::string &text, int from, int to, const std::vector<Step> &steps,
                           std::vector<std::string> &log)
    {
        std::vector<std::string> lines = splitLines(text);
        for (int s = from; s < to; ++s)
        {
            for (const Step &st : steps)
            {
                if (st.from != s)
                    continue;
                for (const auto &[oldKey, newKey] : st.renames)
                {
                    bool newExists = false;
                    for (const std::string &l : lines)
                    {
                        std::string k, v;
                        if (keyOf(l, k, v) && k == newKey)
                            newExists = true;
                    }
                    for (std::string &l : lines)
                    {
                        std::string k, v;
                        if (!keyOf(l, k, v) || k != oldKey)
                            continue;
                        if (newExists)
                        {
                            l = "# kept from before schema " + std::to_string(s + 1) + " (" + newKey + " is set): " + k + "=" + v;
                            log.push_back("schema " + std::to_string(s + 1) + ": " + oldKey + " not moved, " + newKey + " already set");
                        }
                        else
                        {
                            l = newKey + "=" + v;
                            newExists = true;
                            log.push_back("schema " + std::to_string(s + 1) + ": " + oldKey + " -> " + newKey);
                        }
                    }
                }
                for (const std::string &gone : st.removes)
                    for (std::string &l : lines)
                    {
                        std::string k, v;
                        if (keyOf(l, k, v) && k == gone)
                        {
                            l = "# removed in schema " + std::to_string(s + 1) + ": " + k + "=" + v;
                            log.push_back("schema " + std::to_string(s + 1) + ": " + gone + " removed (kept as a comment)");
                        }
                    }
            }
        }
        std::string out;
        for (const std::string &l : lines)
            out += l + "\n";
        return out;
    }

    // ---------------------------------------------------------------------------------------------------------
    fs::path makeBackup(const Roots &r, const std::string &reason, int keep)
    {
        std::vector<std::pair<const Member *, fs::path>> present;
        for (const Member &m : members())
            if (isFile(memberPath(r, m)))
                present.emplace_back(&m, memberPath(r, m));
        if (present.empty())
            return {};
        std::error_code ec;
        const fs::path base = backupsDir(r);
        fs::create_directories(base, ec);
        const std::string stem = sa_clock::utcStamp(kStampName) + "-" + safeReason(reason);
        fs::path dir = base / stem;
        for (int n = 2; fs::exists(dir, ec); ++n)
            dir = base / (stem + "-" + std::to_string(n));
        fs::create_directories(dir, ec);
        if (ec)
            return {};
        for (const auto &[m, p] : present)
            fs::copy_file(p, dir / m->name, fs::copy_options::overwrite_existing, ec);
        // prune: names start with the UTC time, so the sort is the age
        std::vector<std::string> all = listBackups(r);
        for (size_t i = (size_t)std::max(keep, 1); i < all.size(); ++i)
            fs::remove_all(base / all[i], ec);
        return dir;
    }

    std::vector<std::string> listBackups(const Roots &r)
    {
        std::vector<std::string> names;
        std::error_code ec;
        for (const auto &e : fs::directory_iterator(backupsDir(r), ec))
            if (e.is_directory(ec))
                names.push_back(e.path().filename().string());
        std::sort(names.begin(), names.end(), std::greater<>());
        return names;
    }

    bool restoreBackup(const Roots &r, const std::string &name, std::string &error)
    {
        if (name.empty() || name.find('/') != std::string::npos || name.find('\\') != std::string::npos || name == "..")
        {
            error = "bad backup name";
            return false;
        }
        const fs::path dir = backupsDir(r) / name;
        std::error_code ec;
        if (!fs::is_directory(dir, ec))
        {
            error = "no such backup: " + name;
            return false;
        }
        makeBackup(r, "before-restore");
        for (const Member &m : members())
            if (isFile(dir / m.name))
                if (!writeFile(memberPath(r, m), readFile(dir / m.name)))
                {
                    error = std::string("could not write ") + m.name;
                    return false;
                }
        return true;
    }

    // ---------------------------------------------------------------------------------------------------------
    Report startup(const Roots &r, const std::string &appVersion)
    {
        return startup(r, appVersion, builtinSteps(), kSchema);
    }

    Report startup(const Roots &r, const std::string &appVersion, const std::vector<Step> &steps, int schema)
    {
        Report rep;
        rep.toSchema = schema;
        Meta meta = readMeta(r);
        rep.firstRun = !meta.present;
        rep.fromSchema = meta.schema;
        const fs::path ini = r.settings / "sa.ini";

        if (meta.present && meta.schema > schema)
        { // settings written by a newer build: touch nothing, back up once per (version) so a rollback is possible
            rep.downgrade = true;
            rep.log.push_back("settings are schema " + std::to_string(meta.schema) + ", this build knows " +
                              std::to_string(schema) + ": kept as they are, nothing migrated");
            if (meta.appVersion != appVersion)
            {
                rep.backup = makeBackup(r, "downgrade-" + meta.appVersion + "-to-" + appVersion);
                meta.appVersion = appVersion; // a second start does not back up again; schema stays the newer one
                writeMeta(r, meta);
            }
            return rep;
        }

        // a clean start: no sa.ini, or one that holds only this computer's own keys (a reinstall's launcher wrote iso=)
        if (rep.firstRun && (!isFile(ini) || filterIni(readFile(ini)).empty()))
        {
            // a clean start (or a reinstall that kept the data home): the default profile, when there is one
            // meta is gone with the install only when the data home was; the profiles folder may remain
            std::string dflt;
            {
                std::ifstream in(profilesDir(r) / "default.txt");
                std::getline(in, dflt);
                dflt = trimBlank(dflt);
            }
            if (!dflt.empty() && isFile(profilePath(r, dflt)))
            {
                std::string err;
                if (load(r, dflt, err))
                {
                    rep.appliedDefault = true;
                    rep.log.push_back("no settings yet: the default profile '" + dflt + "' was applied");
                    meta.activeSlug = dflt;
                    meta.defaultSlug = dflt;
                }
                else
                    rep.log.push_back("the default profile '" + dflt + "' could not be applied: " + err);
            }
        }

        const bool schemaOld = meta.schema < schema;
        // the launcher and the game share these files: an older build never lowers the recorded version (no backup
        // ping-pong between a new launcher and a game that was not rebuilt yet); only a newer one counts as an update
        const int cmp = meta.present ? compareDotted(meta.appVersion, appVersion) : 0;
        const bool versionChanged = meta.present && (cmp == -1 || (cmp == 2 && meta.appVersion != appVersion));
        rep.updated = versionChanged;
        const bool havefiles = isFile(ini) || isFile(r.settings / "launcher.ini") || isFile(r.data / "touch_controls.json");
        if ((schemaOld || versionChanged) && havefiles)
        {
            const std::string why = schemaOld && meta.present
                                        ? "migrate-schema-" + std::to_string(meta.schema) + "-to-" + std::to_string(schema)
                                        : versionChanged ? "update-" + meta.appVersion + "-to-" + appVersion : "adopt";
            rep.backup = makeBackup(r, why);
            rep.log.push_back("backup of the settings before the change: " + (rep.backup.empty() ? std::string("(none)") : rep.backup.filename().string()));
        }
        if (schemaOld && isFile(ini))
        {
            std::vector<std::string> log;
            const std::string before = readFile(ini);
            const std::string after = migrateIni(before, meta.schema, schema, steps, log);
            if (after != before)
            {
                if (writeFile(ini, after))
                {
                    rep.migrated = true;
                    for (const std::string &l : log)
                        rep.log.push_back(l);
                }
                else
                {
                    rep.log.push_back("sa.ini could not be rewritten: migration skipped, the file is as it was");
                    return rep; // meta not advanced: tried again at the next start, the backup exists
                }
            }
            else
                for (const std::string &l : log)
                    rep.log.push_back(l);
        }
        meta.schema = schema;
        if (!meta.present || cmp != 1)
            meta.appVersion = appVersion;
        meta.present = true;
        writeMeta(r, meta);
        return rep;
    }

    // ---------------------------------------------------------------------------------------------------------
    std::string slugFor(const std::string &name)
    {
        std::string s;
        bool dash = false;
        for (unsigned char c : name)
        {
            if (std::isalnum(c))
            {
                s += (char)std::tolower(c);
                dash = false;
            }
            else if (!s.empty() && !dash && (c == ' ' || c == '-' || c == '_' || c == '.' || c >= 0x80 || std::ispunct(c)))
            {
                s += '-';
                dash = true;
            }
        }
        while (!s.empty() && s.back() == '-')
            s.pop_back();
        if (s.size() > 48)
            s.resize(48);
        // a reserved name would be a file in the profiles folder that is not a profile
        if (s == "default" || s == "index")
            s += "-profile";
        return s;
    }

    namespace
    {
        void setDefaultFile(const Roots &r, const std::string &slug)
        {
            std::error_code ec;
            if (slug.empty())
                fs::remove(profilesDir(r) / "default.txt", ec);
            else
                writeFile(profilesDir(r) / "default.txt", slug + "\n");
        }
    }

    std::string defaultName(const Roots &r)
    {
        std::ifstream in(profilesDir(r) / "default.txt");
        std::string s;
        std::getline(in, s);
        s = trimBlank(s);
        if (s.empty() || !isFile(profilePath(r, s)))
            return {};
        Loaded l;
        std::string e;
        return parseProfile(readFile(profilePath(r, s)), l, e) ? l.name : std::string();
    }

    std::string activeName(const Roots &r)
    {
        const Meta m = readMeta(r);
        if (m.activeSlug.empty() || !isFile(profilePath(r, m.activeSlug)))
            return {};
        Loaded l;
        std::string e;
        return parseProfile(readFile(profilePath(r, m.activeSlug)), l, e) ? l.name : std::string();
    }

    std::vector<Info> list(const Roots &r)
    {
        std::vector<Info> out;
        std::error_code ec;
        std::string dflt;
        {
            std::ifstream in(profilesDir(r) / "default.txt");
            std::getline(in, dflt);
            dflt = trimBlank(dflt);
        }
        const Meta meta = readMeta(r);
        for (const auto &e : fs::directory_iterator(profilesDir(r), ec))
        {
            if (!e.is_regular_file(ec) || e.path().extension() != ".json")
                continue;
            Loaded l;
            std::string err;
            if (!parseProfile(readFile(e.path()), l, err))
                continue;
            Info i;
            i.name = l.name;
            i.slug = e.path().stem().string();
            i.saved = l.saved;
            i.appVersion = l.appVersion;
            i.isDefault = i.slug == dflt;
            i.active = i.slug == meta.activeSlug;
            for (const auto &[k, v] : l.files)
                i.files.push_back(k);
            out.push_back(i);
        }
        std::sort(out.begin(), out.end(), [](const Info &a, const Info &b) { return a.slug < b.slug; });
        return out;
    }

    namespace
    {
        std::string buildProfileText(const std::string &name, const std::string &appVersion,
                                     const std::map<std::string, std::string> &files)
        {
            J::Value v = J::Value::makeObject();
            v.set("format", J::Value::makeString(kFormatTag));
            v.set("version", J::Value::makeNumber(kFormat));
            v.set("name", J::Value::makeString(name));
            v.set("saved", J::Value::makeString(sa_clock::utcStamp(kStampIso)));
            v.set("app_version", J::Value::makeString(appVersion));
            J::Value f = J::Value::makeObject();
            for (const auto &[k, t] : files)
                f.set(k, J::Value::makeString(t));
            v.set("files", f);
            return J::write(v) + "\n";
        }
    }

    bool save(const Roots &r, const std::string &name, const std::string &appVersion, std::string &error)
    {
        const std::string clean = trimBlank(name);
        const std::string slug = slugFor(clean);
        if (slug.empty())
        {
            error = "a profile needs a name with letters or digits";
            return false;
        }
        std::map<std::string, std::string> files;
        for (const Member &m : members())
        {
            const fs::path p = memberPath(r, m);
            if (!isFile(p))
                continue;
            const std::string text = readFile(p);
            files[m.name] = m.ini ? filterIni(text) : text;
        }
        if (files.empty())
        {
            error = "nothing to save yet (no settings file)";
            return false;
        }
        if (!writeFile(profilePath(r, slug), buildProfileText(clean, appVersion, files)))
        {
            error = "could not write the profile";
            return false;
        }
        Meta m = readMeta(r);
        m.activeSlug = slug;
        if (m.schema == 0)
            m.schema = kSchema, m.appVersion = appVersion;
        writeMeta(r, m);
        return true;
    }

    bool load(const Roots &r, const std::string &name, std::string &error,
              const std::function<bool(const std::string &)> &resetKnown)
    {
        const std::string slug = find(r, name);
        if (slug.empty())
        {
            error = "no profile called '" + name + "'";
            return false;
        }
        Loaded l;
        if (!parseProfile(readFile(profilePath(r, slug)), l, error))
            return false;
        makeBackup(r, "before-load-" + slug);
        for (const Member &m : members())
        {
            auto it = l.files.find(m.name);
            if (it == l.files.end())
                continue;
            const fs::path p = memberPath(r, m);
            const std::string text = m.ini ? mergeIni(isFile(p) ? readFile(p) : std::string(), it->second, resetKnown) : it->second;
            if (!writeFile(p, text))
            {
                error = std::string("could not write ") + m.name;
                return false;
            }
        }
        Meta meta = readMeta(r);
        meta.activeSlug = slug;
        if (meta.schema == 0)
            meta.schema = kSchema;
        writeMeta(r, meta);
        return true;
    }

    bool rename(const Roots &r, const std::string &name, const std::string &newName, std::string &error)
    {
        const std::string slug = find(r, name);
        if (slug.empty())
        {
            error = "no profile called '" + name + "'";
            return false;
        }
        const std::string clean = trimBlank(newName);
        const std::string nslug = slugFor(clean);
        if (nslug.empty())
        {
            error = "a profile needs a name with letters or digits";
            return false;
        }
        if (nslug != slug && isFile(profilePath(r, nslug)))
        {
            error = "a profile called '" + clean + "' exists";
            return false;
        }
        Loaded l;
        if (!parseProfile(readFile(profilePath(r, slug)), l, error))
            return false;
        if (!writeFile(profilePath(r, nslug), buildProfileText(clean, l.appVersion, l.files)))
        {
            error = "could not write the profile";
            return false;
        }
        Meta m = readMeta(r);
        const std::string dflt = [&] {
            std::ifstream in(profilesDir(r) / "default.txt");
            std::string s;
            std::getline(in, s);
            return trimBlank(s);
        }();
        if (nslug != slug)
        {
            std::error_code ec;
            fs::remove(profilePath(r, slug), ec);
            if (m.activeSlug == slug)
                m.activeSlug = nslug;
            if (dflt == slug)
                setDefaultFile(r, nslug);
            writeMeta(r, m);
        }
        return true;
    }

    bool remove(const Roots &r, const std::string &name, std::string &error)
    {
        const std::string slug = find(r, name);
        if (slug.empty())
        {
            error = "no profile called '" + name + "'";
            return false;
        }
        std::error_code ec;
        fs::remove(profilePath(r, slug), ec);
        Meta m = readMeta(r);
        if (m.activeSlug == slug)
        {
            m.activeSlug.clear();
            writeMeta(r, m);
        }
        std::ifstream in(profilesDir(r) / "default.txt");
        std::string d;
        std::getline(in, d);
        in.close();
        if (trimBlank(d) == slug)
            setDefaultFile(r, "");
        return true;
    }

    bool setDefault(const Roots &r, const std::string &name, std::string &error)
    {
        if (trimBlank(name).empty())
        {
            setDefaultFile(r, "");
            return true;
        }
        const std::string slug = find(r, name);
        if (slug.empty())
        {
            error = "no profile called '" + name + "'";
            return false;
        }
        setDefaultFile(r, slug);
        return true;
    }

    fs::path exportsDir(const Roots &r) { return r.settings / "profile-exports"; }
    fs::path importsDir(const Roots &r) { return r.settings / "profile-imports"; }

    bool exportTo(const Roots &r, const std::string &name, const fs::path &file, std::string &error)
    {
        const std::string slug = find(r, name);
        if (slug.empty())
        {
            error = "no profile called '" + name + "'";
            return false;
        }
        Loaded l;
        if (!parseProfile(readFile(profilePath(r, slug)), l, error))
            return false;
        // re-filtered on the way out: a profile file edited by hand (or from an older build) never carries a path
        std::map<std::string, std::string> files;
        for (const auto &[k, t] : l.files)
        {
            bool ini = false;
            for (const Member &m : members())
                if (k == m.name)
                    ini = m.ini;
            files[k] = ini ? filterIni(t) : t;
        }
        if (!writeFile(file, buildProfileText(l.name, l.appVersion, files)))
        {
            error = "could not write " + file.string();
            return false;
        }
        return true;
    }

    bool importFrom(const Roots &r, const fs::path &file, std::string &usedName, std::string &error)
    {
        if (!isFile(file))
        {
            error = "no such file: " + file.string();
            return false;
        }
        Loaded l;
        if (!parseProfile(readFile(file), l, error))
            return false;
        std::map<std::string, std::string> files;
        for (const auto &[k, t] : l.files)
        {
            if (!memberKnown(k))
                continue; // a file this build does not manage is not stored
            bool ini = false;
            for (const Member &m : members())
                if (k == m.name)
                    ini = m.ini;
            files[k] = ini ? filterIni(t) : t; // personal keys of a foreign file are dropped on the way in
        }
        if (files.empty())
        {
            error = "the profile holds nothing this game keeps";
            return false;
        }
        std::string base = trimBlank(l.name);
        std::string name = base;
        for (int n = 2; isFile(profilePath(r, slugFor(name))); ++n)
            name = base + " " + std::to_string(n);
        if (slugFor(name).empty())
        {
            error = "the profile's name has no letters or digits";
            return false;
        }
        if (!writeFile(profilePath(r, slugFor(name)), buildProfileText(name, l.appVersion, files)))
        {
            error = "could not write the profile";
            return false;
        }
        usedName = name;
        return true;
    }

    std::string summary(const Roots &r)
    {
        const std::vector<Info> all = list(r);
        std::string s = "Profiles: " + std::to_string(all.size());
        const std::string a = activeName(r), d = defaultName(r);
        if (!a.empty())
            s += ", active: " + a;
        if (!d.empty())
            s += ", default: " + d;
        s += ", backups: " + std::to_string(listBackups(r).size());
        return s;
    }
}
