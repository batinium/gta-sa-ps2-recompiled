#include "mods_native.h"
#include "json.h"

#include "game/sa_mod_external.h" // SA_MODEXT_RUNS, isAllFailedError: whether this device runs an installed unpacker
#include "game/sa_mod_install.h"
#include "util/u8path.h" // u8 / pathOf
#include "util/file_io.h" // uniqueDir
#include "util/kv.h"  // truthy: the shared key=value helpers
#include "util/str.h" // lower / trim: the shared string helpers
#ifdef SA_MODS_ZLIB
#include "game/sa_mod_install_zlib.h"
#endif

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <system_error>
#include <tuple>

namespace launcher::modsnative
{
    namespace fs = std::filesystem;
    namespace mi = gtasa::modinstall;

    namespace
    {
        const char *kState = "modmanager.ini";
        const char *kInbox = "_install";

        struct Fail
        {
            std::string code, message;
        };

        using sa_util::lower;
        using sa_util::trim;
        std::string extOf(const fs::path &p) { return lower(p.extension().string()); }
        using sa_util::pathOf; // UTF-8 text as a path (src/util/u8path.h)
        using sa_util::u8;     // a path as UTF-8 text

        // ---- JSON text out ----
        // ---- the file kinds (tools/mods.py) ----
        using sa_util::isOneOf; // e is one of the names (src/util/str.h)
        using mi::isAudio; // the loader's file kinds: src/game/sa_mod_install.h
        using mi::isData;
        using mi::isDisc;
        bool isScript(const std::string &e) { return e == ".lua"; }
        bool isProgram(const std::string &e) { return isOneOf(e, {".cs", ".cs3", ".cs4", ".cm", ".cleo", ".asi", ".dll", ".exe"}); }

        std::vector<fs::path> children(const fs::path &dir)
        {
            std::vector<fs::path> out;
            std::error_code ec;
            for (const fs::directory_entry &d : fs::directory_iterator(dir, ec))
                out.push_back(d.path());
            std::sort(out.begin(), out.end(), [](const fs::path &a, const fs::path &b) { return a.string() < b.string(); });
            return out;
        }
        // the folders the lists show: not hidden, not the inbox
        std::vector<fs::path> modFolders(const fs::path &root)
        {
            std::vector<fs::path> out;
            std::error_code ec;
            for (const fs::path &p : children(root))
            {
                const std::string n = p.filename().string();
                if (fs::is_directory(p, ec) && !n.empty() && n[0] != '.' && n != kInbox)
                    out.push_back(p);
            }
            return out;
        }

        // ---- modmanager.ini ----
        using Pairs = std::vector<std::pair<std::string, std::string>>;
        using State = mi::ManagerIni; // the one reader / text form: src/game/sa_mod_install.h
        void writeState(const fs::path &root, const State &st)
        {
            const fs::path tmp = root / ".modmanager.ini.tmp";
            {
                std::ofstream o(tmp, std::ios::binary | std::ios::trunc);
                o << mi::managerIniText(st.enabled, st.priority, st.allow);
                if (!o)
                    throw Fail{"error", "cannot write " + std::string(kState)};
            }
            std::error_code ec;
            fs::rename(tmp, root / kState, ec);
            if (ec)
                throw Fail{"error", "cannot write " + std::string(kState) + ": " + ec.message()};
        }
        using sa_util::truthy;
        std::map<std::string, std::string> lowerMap(const Pairs &p)
        {
            std::map<std::string, std::string> m;
            for (const auto &kv : p)
                m[lower(kv.first)] = kv.second;
            return m;
        }

        std::map<std::string, std::string> modIni(const fs::path &folder)
        {
            std::map<std::string, std::string> v;
            std::ifstream f(folder / "mod.ini");
            std::string line;
            while (std::getline(f, line))
            {
                const size_t eq = line.find('=');
                if (eq != std::string::npos)
                    v[lower(trim(line.substr(0, eq)))] = trim(line.substr(eq + 1));
            }
            return v;
        }
        std::string get(const std::map<std::string, std::string> &m, const char *k, const std::string &def = "")
        {
            const auto it = m.find(k);
            return it == m.end() ? def : it->second;
        }
        int toInt(const std::string &s, int def)
        {
            const std::string t = trim(s);
            if (t.empty())
                return def;
            char *end = nullptr;
            const long v = std::strtol(t.c_str(), &end, 10);
            return *end ? def : int(v);
        }

        // ---- list ----
        struct Described
        {
            std::set<std::string> kinds;
            long files = 0, unsupported = 0;
            long long size = 0;
            std::set<std::string> names; // what the mod replaces (lower-case file names), for conflicts
        };
        Described describe(const fs::path &folder)
        {
            Described d;
            std::error_code ec;
            for (fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
            {
                std::error_code e2;
                if (!it->is_regular_file(e2) && !it->is_symlink(e2))
                    continue;
                const std::string name = it->path().filename().string(), e = extOf(it->path());
                ++d.files;
                const auto sz = fs::file_size(it->path(), e2);
                if (!e2)
                    d.size += (long long)sz;
                if (isScript(e))
                    d.kinds.insert("script");
                else if (isOneOf(e, {".dff", ".txd", ".col"}))
                    d.kinds.insert("model");
                else if (isData(e))
                    d.kinds.insert("data");
                else if (e == ".ifp")
                    d.kinds.insert("animation");
                else if (isProgram(e) || isAudio(e))
                    ++d.unsupported;
                const std::string l = lower(name);
                if ((isDisc(e) || isData(e) || isScript(e) || isProgram(e) || isAudio(e)) && l != "mod.ini" && l != "readme.txt")
                    d.names.insert(l);
            }
            return d;
        }

        // bytes in a folder, all levels (an inbox folder is shown with its size)
        unsigned long long folderBytes(const fs::path &dir)
        {
            unsigned long long total = 0;
            std::error_code ec;
            for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
            {
                std::error_code e2;
                if (it->is_regular_file(e2))
                    total += (unsigned long long)it->file_size(e2);
            }
            return total;
        }

        // what waits: archives (.zip .7z .rar) in the inbox and in the mods folder, and folders in the inbox (a folder in the
        // mods folder itself is already a mod). tools/mods.py read_inbox lists the same.
        std::string inboxJson(const fs::path &root)
        {
            std::string o = "[";
            bool first = true;
            std::error_code ec;
            for (const fs::path &folder : {root / kInbox, root})
            {
                std::vector<fs::path> names = children(folder);
                for (const fs::path &p : names)
                {
                    const std::string e = extOf(p), n = p.filename().string();
                    unsigned long long size = 0;
                    if (folder != root && fs::is_directory(p, ec) && !n.empty() && n[0] != '.')
                        size = folderBytes(p);
                    else if (fs::is_regular_file(p, ec) && (e == ".zip" || e == ".7z" || e == ".rar"))
                    {
                        size = (unsigned long long)fs::file_size(p, ec);
                        if (ec)
                            continue;
                    }
                    else
                        continue;
                    const std::string why = mi::inboxFailure(root, p); // a phone's game could not install it
                    o += std::string(first ? "" : ", ") + "{\"name\": " + jsonQuote(n) + ", \"size\": " + std::to_string(size) +
                         (why.empty() ? std::string() : ", \"error\": " + jsonQuote(why) + ", \"cannot_unpack\": " + (mi::cannotUnpackHere(why) ? "true" : "false")) + "}";
                    first = false;
                }
            }
            return o + "]";
        }

        std::string listing(const fs::path &root)
        {
            std::error_code ec;
            const State st = mi::readManagerIni(root / kState);
            const auto switches = lowerMap(st.enabled), order = lowerMap(st.priority), allowed = lowerMap(st.allow);
            struct Mod
            {
                std::string name, title, pack, author, version, path, description, homepage, allowed;
                bool enabled = true, wantsScript = false;
                Described d;
                int priority = 50;
                double added = 0;
                std::vector<std::string> conflicts;
                size_t conflictFiles = 0;
            };
            std::vector<Mod> mods;
            if (fs::is_directory(root, ec))
                for (const fs::path &p : modFolders(root))
                {
                    Mod m;
                    m.name = p.filename().string();
                    const auto ini = modIni(p);
                    m.title = get(ini, "name").empty() ? m.name : get(ini, "name");
                    const std::string own = get(ini, "enabled", "1");
                    m.enabled = !(own == "0" || own == "false" || own == "no" || own == "off");
                    if (auto it = switches.find(lower(m.name)); it != switches.end())
                        m.enabled = truthy(it->second);
                    m.d = describe(p);
                    const auto t = fs::last_write_time(p, ec);
                    if (!ec)
                    {
                        // the file clock to seconds since 1970 (what os.path.getmtime gives)
                        const auto sys = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
                            t - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
                        m.added = std::chrono::duration<double>(sys.time_since_epoch()).count();
                    }
                    auto pr = order.find(lower(m.name));
                    m.priority = toInt(pr != order.end() ? pr->second : get(ini, "priority", "50"), 50);
                    m.pack = get(ini, "pack");
                    m.author = get(ini, "author");
                    m.version = get(ini, "version");
                    m.path = u8(p);
                    m.description = get(ini, "description");
                    m.homepage = get(ini, "homepage");
                    if (auto a = allowed.find(lower(m.name)); a != allowed.end())
                        m.allowed = a->second;
                    m.wantsScript = fs::is_directory(p / "cleo", ec) || get(ini, "permissions").find("cleo_globals") != std::string::npos;
                    mods.push_back(std::move(m));
                }
            for (Mod &m : mods)
            {
                std::set<std::string> shared;
                for (const Mod &o : mods)
                {
                    if (&o == &m || !(m.enabled && o.enabled))
                        continue;
                    bool any = false;
                    for (const std::string &n : m.d.names)
                        if (o.d.names.count(n))
                        {
                            shared.insert(n);
                            any = true;
                        }
                    if (any)
                        m.conflicts.push_back(o.name);
                }
                std::sort(m.conflicts.begin(), m.conflicts.end());
                m.conflictFiles = shared.size();
            }
            std::sort(mods.begin(), mods.end(), [](const Mod &a, const Mod &b) {
                if (a.added != b.added)
                    return a.added > b.added;
                return lower(a.name) < lower(b.name);
            });
            std::string o = "{\"result\": \"ok\", \"command\": \"list\", \"root\": " + jsonQuote(u8(root)) + ", \"exists\": " +
                            (fs::is_directory(root, ec) ? "true" : "false") + ", \"mods\": [";
            for (size_t i = 0; i < mods.size(); ++i)
            {
                const Mod &m = mods[i];
                char added[40];
                std::snprintf(added, sizeof added, "%.3f", m.added);
                std::vector<std::string> kinds(m.d.kinds.begin(), m.d.kinds.end());
                o += std::string(i ? ", " : "") + "{\"name\": " + jsonQuote(m.name) + ", \"title\": " + jsonQuote(m.title) + ", \"enabled\": " +
                     (m.enabled ? "true" : "false") + ", \"kinds\": " + jsonList(kinds) + ", \"files\": " + std::to_string(m.d.files) +
                     ", \"size\": " + std::to_string(m.d.size) + ", \"unsupported\": " + std::to_string(m.d.unsupported) +
                     ", \"pack\": " + jsonQuote(m.pack) + ", \"author\": " + jsonQuote(m.author) + ", \"version\": " + jsonQuote(m.version) + ", \"path\": " + jsonQuote(m.path) +
                     ", \"description\": " + jsonQuote(m.description) + ", \"homepage\": " + jsonQuote(m.homepage) + ", \"priority\": " + std::to_string(m.priority) +
                     ", \"added\": " + added + ", \"allowed\": " + jsonQuote(m.allowed) + ", \"wants_script\": " + (m.wantsScript ? "true" : "false") +
                     ", \"conflicts\": " + jsonList(m.conflicts) + ", \"conflict_files\": " + std::to_string(m.conflictFiles) + "}";
            }
            return o + "], \"inbox\": " + inboxJson(root) + "}";
        }

        // ---- changes ----
        fs::path findMod(const fs::path &root, const std::string &name)
        {
            std::error_code ec;
            const bool plain = !name.empty() && name != "." && name != ".." && name.find('/') == std::string::npos &&
                               name.find('\\') == std::string::npos && name.find('\0') == std::string::npos;
            const fs::path p = root / pathOf(name);
            if (!plain || !fs::is_directory(p, ec))
                throw Fail{"no_mod", "no mod called " + name + " in " + u8(root)};
            return p;
        }

        std::string done(const char *command, const std::string &name, const std::string &message, const std::string &extra = "")
        {
            return "{\"result\": \"ok\", \"command\": " + jsonQuote(command) + (name.empty() ? "" : ", \"name\": " + jsonQuote(name)) + extra +
                   ", \"message\": " + jsonQuote(message) + "}";
        }

        std::string switchAll(const fs::path &root, bool on)
        {
            State st = mi::readManagerIni(root / kState);
            std::set<std::string> seen;
            for (auto &kv : st.enabled)
            {
                kv.second = on ? "1" : "0";
                seen.insert(lower(kv.first));
            }
            const auto folders = modFolders(root);
            for (const fs::path &p : folders)
                if (!seen.count(lower(p.filename().string())))
                    st.enabled.emplace_back(p.filename().string(), on ? "1" : "0");
            writeState(root, st);
            return done(on ? "enable-all" : "disable-all", "",
                        "All " + std::to_string(folders.size()) + " mods are " + (on ? "on" : "off") + ": applies at the next start");
        }

        std::string switchOne(const fs::path &root, const std::string &name, bool on)
        {
            findMod(root, name);
            State st = mi::readManagerIni(root / kState);
            bool found = false;
            for (auto &kv : st.enabled)
                if (lower(kv.first) == lower(name))
                {
                    kv.second = on ? "1" : "0";
                    found = true;
                    break;
                }
            if (!found)
                st.enabled.emplace_back(name, on ? "1" : "0");
            writeState(root, st);
            return done(on ? "enable" : "disable", name,
                        name + " is " + (on ? "on" : "off") + ": applies at the next start (or press R in the game's mod manager)");
        }

        // allow / revoke: the [allow] line the in-game manager writes (tools/mods.py switch_script_access, sa_mods.cpp setPermission)
        std::string scriptAccess(const fs::path &root, const std::string &name, bool on)
        {
            findMod(root, name);
            State st = mi::readManagerIni(root / kState);
            const std::string perm = "cleo_globals";
            std::string joined;
            size_t at = st.allow.size();
            for (size_t i = 0; i < st.allow.size(); ++i)
                if (lower(st.allow[i].first) == lower(name))
                    at = i;
            if (at < st.allow.size())
            {
                std::stringstream ss(st.allow[at].second);
                std::string t;
                while (std::getline(ss, t, ','))
                    if (!trim(t).empty() && lower(trim(t)) != perm)
                        joined += (joined.empty() ? "" : ",") + trim(t);
            }
            if (on)
                joined += (joined.empty() ? "" : ",") + perm;
            if (at < st.allow.size())
                st.allow[at].second = joined;
            else
                st.allow.emplace_back(name, joined);
            writeState(root, st);
            return done(on ? "allow" : "revoke", name, name + ": script access " + (on ? "allowed" : "revoked") + ": applies at the next start");
        }

        // several mods at once (the phone's pack switch): every name checked first, one write
        std::string switchMany(const fs::path &root, const std::vector<std::string> &names, bool on)
        {
            for (const std::string &n : names)
                findMod(root, n);
            State st = mi::readManagerIni(root / kState);
            for (const std::string &n : names)
            {
                bool found = false;
                for (auto &kv : st.enabled)
                    if (lower(kv.first) == lower(n))
                    {
                        kv.second = on ? "1" : "0";
                        found = true;
                        break;
                    }
                if (!found)
                    st.enabled.emplace_back(n, on ? "1" : "0");
            }
            writeState(root, st);
            return done(on ? "enable" : "disable", names.front(),
                        std::to_string(names.size()) + " mods are " + (on ? "on" : "off") + ": applies at the next start");
        }

        // load order: step -1 earlier (lower priority, applied first), +1 later (wins); distinct priorities are written
        std::string move(const fs::path &root, const std::string &name, int step)
        {
            findMod(root, name);
            State st = mi::readManagerIni(root / kState);
            const auto saved = lowerMap(st.priority);
            struct Entry
            {
                int priority;
                std::string lowerName, name;
            };
            std::vector<Entry> entries;
            for (const fs::path &p : modFolders(root))
            {
                const std::string n = p.filename().string();
                const auto it = saved.find(lower(n));
                entries.push_back({toInt(it != saved.end() ? it->second : get(modIni(p), "priority", "50"), 50), lower(n), n});
            }
            std::sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) {
                return std::tie(a.priority, a.lowerName, a.name) < std::tie(b.priority, b.lowerName, b.name);
            });
            size_t at = 0;
            while (at < entries.size() && entries[at].name != name)
                ++at;
            const long to = long(at) + step;
            if (at < entries.size() && to >= 0 && to < long(entries.size()))
                std::swap(entries[at], entries[size_t(to)]);
            st.priority.clear();
            for (size_t i = 0; i < entries.size(); ++i)
                st.priority.emplace_back(entries[i].name, std::to_string(std::min<size_t>(100, 10 + i * 2)));
            writeState(root, st);
            return done(step > 0 ? "later" : "earlier", name, name + " now loads " + (step > 0 ? "later (wins more files)" : "earlier"));
        }

        using sa_util::uniqueDir; // dir / name, else name-2, name-3 ... (src/util/file_io.h)

        // moved beside the mods folder (<data>/mods-removed), nothing is deleted
        std::string removeMod(const fs::path &root, const std::string &name)
        {
            const fs::path path = findMod(root, name);
            std::error_code ec;
            const fs::path bin = fs::absolute(root, ec).parent_path() / "mods-removed";
            fs::create_directories(bin, ec);
            char stamp[32];
            const std::time_t now = std::time(nullptr);
            std::tm tmv{};
#ifdef _WIN32
            localtime_s(&tmv, &now);
#else
            localtime_r(&now, &tmv);
#endif
            std::strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &tmv);
            const fs::path target = uniqueDir(bin, name + "-" + stamp);
            fs::rename(path, target, ec);
            if (ec) // another volume
            {
                ec.clear();
                fs::copy(path, target, fs::copy_options::recursive, ec);
                if (!ec)
                    fs::remove_all(path, ec);
            }
            if (ec)
                throw Fail{"error", "cannot remove " + name + ": " + ec.message()};
            State st = mi::readManagerIni(root / kState);
            auto drop = [&](Pairs &v) {
                v.erase(std::remove_if(v.begin(), v.end(), [&](const auto &kv) { return lower(kv.first) == lower(name); }), v.end());
            };
            drop(st.enabled);
            drop(st.priority);
            if (fs::is_regular_file(root / kState, ec))
                writeState(root, st);
            return done("remove", name, "Removed " + name + " (moved to " + u8(target) + ")", ", \"moved_to\": " + jsonQuote(u8(target)));
        }

        // ---- install ----
        constexpr const char *kAskBig = "mod_ask_big"; // the message is a question: the same command with --big is the yes
        mi::Options installOptions(bool one, bool big = false)
        {
            mi::Options o;
            o.onePack = one;
            o.allowBig = big;
#ifdef SA_MODS_ZLIB
            o.inflate = mi::inflateZlib;
#endif
            return o;
        }

        std::string failCode(const std::string &message)
        {
            if (message.rfind("not found", 0) == 0)
                return "not_found";
            if (message.rfind("no mod files found", 0) == 0)
                return "mod_empty";
            return "mod_failed";
        }

        // [sa] A computer unpacks a .7z / .rar itself with an unpacker that is already installed (src/game/sa_mod_external.h, called
        // by mi::install; SA_MODS_EXTERNAL=0 turns that off). A phone has none: there the archive waits in the inbox for the game.
        constexpr bool kUnpacksHere = SA_MODEXT_RUNS != 0;

        bool isArchive7r(const fs::path &p)
        {
            std::error_code ec;
            const std::string e = extOf(p);
            return (e == ".7z" || e == ".rar") && fs::is_regular_file(p, ec);
        }

        // the installer says no unpacker was found / none could open it: the archive stays in the inbox for a later try
        bool noUnpackerYet(const std::string &message)
        {
            return mi::cannotUnpackHere(message) || gtasa::modext::isAllFailedError(message);
        }

        // a .7z / .rar that cannot be opened here: it waits in the inbox (a phone: the game unpacks it when it starts)
        std::string queue(const fs::path &root, const fs::path &source)
        {
            std::error_code ec;
            const fs::path inbox = root / kInbox;
            fs::create_directories(inbox, ec);
            const fs::path target = inbox / source.filename();
            if (!mi::inboxFailure(root, target).empty())
                fs::remove(target, ec); // added again after it failed: the new file, and the game gets another try
            mi::inboxForget(root, source.filename().string());
            ec.clear();
            if (!fs::exists(target, ec))
                fs::copy_file(source, target, ec);
            if (ec)
                throw Fail{"error", "cannot copy " + source.filename().string() + " into the inbox: " + ec.message()};
            return source.filename().string();
        }

        // an inbox item the player gives up on: moved beside the mods folder like a removed mod, nothing is deleted
        std::string removeInbox(const fs::path &root, const std::string &name)
        {
            const bool plain = !name.empty() && name[0] != '.' && name.find('/') == std::string::npos &&
                               name.find('\\') == std::string::npos && name.find('\0') == std::string::npos;
            std::error_code ec;
            const fs::path bin = fs::absolute(root, ec).parent_path() / "mods-removed";
            int moved = 0;
            for (const fs::path &folder : {root / kInbox, root})
            {
                const fs::path p = folder / pathOf(name);
                const std::string e = extOf(p);
                const bool archive = e == ".zip" || e == ".7z" || e == ".rar";
                // (a folder directly in the mods folder is an installed mod, not an inbox item)
                if (!plain || !fs::exists(p, ec) || (folder == root && !(archive && fs::is_regular_file(p, ec))))
                    continue;
                fs::create_directories(bin, ec);
                const fs::path target = uniqueDir(bin, name);
                ec.clear();
                fs::rename(p, target, ec);
                if (ec) // another volume
                {
                    ec.clear();
                    fs::copy(p, target, fs::copy_options::recursive, ec);
                    if (!ec)
                        fs::remove_all(p, ec);
                }
                if (ec)
                    throw Fail{"error", "cannot remove " + name + ": " + ec.message()};
                ++moved;
            }
            if (!moved)
                throw Fail{"not_found", "not found in the inbox: " + name};
            mi::inboxForget(root, name);
            return done("remove-inbox", name, "Removed " + name + " from the inbox");
        }

        // `held`: why a queued archive was not unpacked here (a computer: no unpacker, with the install hint)
        std::string installMessage(const std::vector<std::string> &made, const std::vector<std::string> &queued, const std::string &single,
                                   const std::vector<std::string> &held)
        {
            if (!single.empty())
                return single;
            std::string m;
            if (!made.empty())
                m = made.size() == 1 ? "Installed " + made[0] : "Installed " + std::to_string(made.size()) + " mods";
            if (!queued.empty())
            {
                if (!m.empty())
                    m += ". ";
                if (kUnpacksHere)
                {
                    m += (queued.size() == 1 ? queued[0] + " was not installed" : std::to_string(queued.size()) + " archives were not installed") +
                         " and stay" + (queued.size() == 1 ? "s" : "") + " in the inbox";
                    if (!held.empty())
                        m += ": " + held[0]; // the unpacker's hint, once
                }
                else
                    m += (queued.size() == 1 ? queued[0] + " is queued" : std::to_string(queued.size()) + " archives are queued") +
                         ": the game tries to unpack " + (queued.size() == 1 ? "it" : "them") + " when it starts (if it cannot, use a .zip)";
            }
            return m.empty() ? "Nothing to install" : m;
        }

        std::string installMany(const fs::path &root, const std::vector<std::string> &args)
        {
            bool one = false, big = false;
            std::vector<fs::path> sources;
            for (size_t i = 1; i < args.size(); ++i)
                if (args[i] == "--one")
                    one = true;
                else if (args[i] == "--big")
                    big = true;
                else
                    sources.push_back(pathOf(args[i]));
            if (sources.empty())
                throw Fail{"error", "install: no path given"};
            std::vector<std::string> made, queued, held;
            std::string single;
            std::error_code ec;
            if (!big && kUnpacksHere) // asked before anything is installed: the yes runs the whole command again
                for (const fs::path &s : sources)
                    if (fs::is_directory(s, ec))
                        if (const unsigned long long n = folderBytes(s); n > mi::kMaxTotalBytes)
                            throw Fail{kAskBig, mi::bigQuestion(u8(s.filename()), n)};
            for (const fs::path &s : sources)
            {
                if (!fs::exists(s, ec))
                    throw Fail{"not_found", "not found: " + u8(s)};
                if (isArchive7r(s) && !kUnpacksHere)
                {
                    queued.push_back(queue(root, s));
                    continue;
                }
                const mi::Result r = mi::install(s, root, installOptions(one, big));
                if (!r.ok)
                {
                    if (r.askBig)
                        throw Fail{kAskBig, r.message};
                    if (isArchive7r(s) && noUnpackerYet(r.message)) // kept in the inbox, with the hint
                    {
                        queued.push_back(queue(root, s));
                        held.push_back(r.message);
                        continue;
                    }
                    throw Fail{failCode(r.message), r.message};
                }
                made.insert(made.end(), r.mods.begin(), r.mods.end());
                single = sources.size() == 1 ? r.message : "";
            }
            const std::string message = installMessage(made, queued, single, held);
            return done("install", "", message, ", \"mods\": " + jsonList(made) + ", \"queued\": " + jsonList(queued) + ", \"root\": " + jsonQuote(u8(root)));
        }

        // A scratch folder OUTSIDE the mods folder (the installer refuses a source inside it). The system temp folder is not
        // writable on a phone (no TMPDIR: /data/local/tmp), so the folder beside the mods folder comes first.
        fs::path scratchFolder(const fs::path &root)
        {
            std::error_code ec;
            const std::string tag = "sa-inbox-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
            std::vector<fs::path> where;
            where.push_back(fs::absolute(root, ec).parent_path() / ".sa-inbox-tmp");
            const fs::path sys = fs::temp_directory_path(ec);
            if (!ec && !sys.empty())
                where.push_back(sys);
            for (const fs::path &w : where)
            {
                const fs::path dir = w / tag;
                ec.clear();
                fs::create_directories(dir, ec);
                if (!ec && fs::is_directory(dir, ec))
                    return dir;
            }
            return {};
        }

        // the items waiting in the inbox now. A computer installs all of them, a .7z / .rar with an installed unpacker (see
        // kUnpacksHere); a phone only the .zip files and folders (the game takes a .7z / .rar at its next start; those stay). A
        // failed item stays in the inbox and the others still go; the first failure is reported at the end.
        std::string installInbox(const fs::path &root, bool big)
        {
            std::vector<std::string> made;
            int items = 0, waiting = 0; // waiting: .7z / .rar, which only the game can try (at its next start)
            int gaveUp = 0;             // ... and those it has tried and could not
            Fail firstFail;
            bool failed = false;
            std::string question; // the first folder over the size limit
            for (const mi::InboxItem &item : mi::inboxScan(root, 0))
            {
                if (!kUnpacksHere && !item.folder && extOf(item.path) != ".zip") // a phone: only the game can try a .7z / .rar
                {
                    ++(mi::inboxFailure(root, item.path).empty() ? waiting : gaveUp);
                    continue;
                }
                ++items;
                std::string err;
                if (!item.duplicate)
                {
                    std::error_code ec;
                    mi::Result r;
                    const fs::path tmp = item.folder ? fs::path() : scratchFolder(root);
                    if (item.folder) // read where it is: a folder can be gigabytes
                    {
                        mi::Options o = installOptions(false, big);
                        o.fromInbox = true;
                        r = mi::install(item.path, root, o);
                    }
                    else if (tmp.empty())
                    {
                        if (!failed)
                            firstFail = {"error", "cannot make a scratch folder to unpack " + item.name};
                        failed = true;
                        continue;
                    }
                    if (!item.folder)
                    {
                        fs::copy(item.path, tmp / item.path.filename(), fs::copy_options::recursive, ec);
                        if (ec)
                            r = {false, "cannot copy " + item.name + ": " + ec.message(), {}, {}};
                        else
                            r = mi::install(tmp / item.path.filename(), root, installOptions(false));
                        fs::remove_all(tmp, ec);
                        fs::remove(tmp.parent_path(), ec); // the .sa-inbox-tmp folder, when empty
                    }
                    if (r.askBig) // it waits for the person's yes; the others go on
                    {
                        question = question.empty() ? r.message : question;
                        --items;
                        continue;
                    }
                    if (!r.ok)
                    {
                        // an archive no installed unpacker could open (or none installed): it stays, the message has the hint
                        const bool held = isArchive7r(item.path) && noUnpackerYet(r.message);
                        if (!failed)
                            firstFail = {failCode(r.message), item.name + ": " + r.message + (held ? " (it stays in the inbox)" : "")};
                        failed = true;
                        continue;
                    }
                    made.insert(made.end(), r.mods.begin(), r.mods.end());
                }
                if (!mi::inboxFinish(root, item, !item.duplicate, err))
                {
                    if (!failed)
                        firstFail = {"error", err};
                    failed = true;
                }
            }
            if (!question.empty() && made.empty())
                throw Fail{kAskBig, question};
            if (failed && made.empty())
                throw firstFail;
            std::string message = items ? "Installed " + std::to_string(made.size()) + " mod" + (made.size() == 1 ? "" : "s") + " from " +
                                              std::to_string(items) + " item" + (items == 1 ? "" : "s") + " in the inbox"
                                        : "Nothing to install in the inbox";
            if (waiting)
                message = (items ? message + ". " : std::string()) + std::to_string(waiting) + " .rar / .7z file" + (waiting == 1 ? "" : "s") +
                          " still waiting: press Play and the game tries to unpack. If it cannot, repack as .zip on a computer";
            if (gaveUp)
                message = (items || waiting ? message + ". " : std::string()) + std::to_string(gaveUp) + " file" + (gaveUp == 1 ? "" : "s") +
                          " the game could not unpack: repack as .zip on a computer";
            if (failed)
                message += ". Not installed: " + firstFail.message;
            return done("install-inbox", "", message, ", \"mods\": " + jsonList(made) + ", \"queued\": []" +
                                                          (question.empty() ? std::string() : ", \"ask_big\": " + jsonQuote(question)));
        }
    }

    fs::path root(const fs::path &settingsIni, const fs::path &fallback)
    {
        if (const char *dir = std::getenv("SA_MODS_DIR"); dir && *dir)
            return pathOf(dir);
        fs::path ini = settingsIni;
        if (const char *env = std::getenv("SA_SETTINGS_INI"); env && *env)
            ini = pathOf(env);
        std::ifstream f(ini);
        std::string line, value;
        while (std::getline(f, line))
        {
            const size_t eq = line.find('=');
            if (eq != std::string::npos && trim(line.substr(0, eq)) == "mods_dir")
            {
                value = trim(line.substr(eq + 1));
                if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
                    value = value.substr(1, value.size() - 2);
            }
        }
        return value.empty() ? fallback : pathOf(value);
    }

    Outcome run(const fs::path &modsRoot, const std::vector<std::string> &args)
    {
        Outcome out;
        try
        {
            if (args.empty())
                throw Fail{"error", "no command"};
            const std::string &cmd = args[0];
            const std::string name = args.size() > 1 ? args[1] : "";
            if (cmd == "list")
                out.json = listing(modsRoot);
            else if (cmd == "install")
                out.json = installMany(modsRoot, args);
            else if (cmd == "install-inbox")
                out.json = installInbox(modsRoot, args.size() > 1 && args[1] == "--big");
            else if (cmd == "enable-all" || cmd == "disable-all")
                out.json = switchAll(modsRoot, cmd == "enable-all");
            else if ((cmd == "enable" || cmd == "disable") && args.size() > 2)
                out.json = switchMany(modsRoot, {args.begin() + 1, args.end()}, cmd == "enable"); // a pack's switch: all its parts
            else if (cmd == "enable" || cmd == "disable")
                out.json = switchOne(modsRoot, name, cmd == "enable");
            else if (cmd == "allow" || cmd == "revoke")
                out.json = scriptAccess(modsRoot, name, cmd == "allow");
            else if (cmd == "earlier" || cmd == "later")
                out.json = move(modsRoot, name, cmd == "later" ? 1 : -1);
            else if (cmd == "remove")
                out.json = removeMod(modsRoot, name);
            else if (cmd == "remove-inbox")
                out.json = removeInbox(modsRoot, name);
            else
                throw Fail{"error", "unknown mods command: " + cmd};
            out.ok = true;
        }
        catch (const Fail &f)
        {
            out.errorCode = f.code;
            out.errorMessage = f.message;
        }
        catch (const std::exception &e)
        {
            out.errorCode = "error";
            out.errorMessage = e.what();
        }
        return out;
    }
}
