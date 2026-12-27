#include "util/env.h"
#include "mods_native.h"
#include "json.h"

#include "core/mods/mod_clickteam.h" // an Install Creator installer waits like an archive
#include "core/mods/mod_external.h" // SA_MODEXT_RUNS: whether this is a computer
#include "core/mods/mod_install.h"
#include "core/mods/mod_pack.h"   // which parts of a pack stay off
#include "core/mods/mod_meta.h" // packKey
#include "core/mods/mod_rank.h" // a single file against one in a game archive
#include "core/mods/mod_status.h" // the chip of a mod: does it work
#include "util/u8path.h" // u8 / pathOf
#include "util/kv.h"  // truthy: the shared key=value helpers
#include "util/str.h" // lower / trim: the shared string helpers
#ifdef SA_MODS_ZLIB
#include "core/mods/mod_install_zlib.h"
#endif

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <system_error>
#include <thread>
#include <tuple>

namespace launcher::modsnative
{
    namespace fs = std::filesystem;
    namespace mi = core::modinstall;
    namespace ms = core::modstatus;

    namespace
    {
        const char *kState = "modmanager.ini";
        const char *kInbox = "_install";

        struct Fail
        {
            std::string code, message;
        };
        PackResolver &packResolver() // a function's static: mod_packs.cpp registers while the program starts
        {
            static PackResolver resolver;
            return resolver;
        }

        // [bully] the game's own content in the inbox (setInboxTaker): set by the game's part, read by an install on another thread
        std::mutex g_takerMutex;
        InboxTaker g_taker;
        InboxTaker inboxTaker()
        {
            const std::lock_guard<std::mutex> lock(g_takerMutex);
            return g_taker;
        }

        using sa_util::lower;
        using sa_util::trim;
        std::string extOf(const fs::path &p) { return lower(sa_util::u8(p.extension())); }
        using sa_util::pathOf; // UTF-8 text as a path (src/util/u8path.h)
        using sa_util::u8;     // a path as UTF-8 text

        // ---- JSON text out ----
        // ---- the file kinds (tools/mods.py) ----
        using sa_util::isOneOf; // e is one of the names (src/util/str.h)
        using mi::isAudio; // the loader's file kinds: src/core/mods/mod_install.h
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
            std::sort(out.begin(), out.end(), [](const fs::path &a, const fs::path &b) { return sa_util::u8(a) < sa_util::u8(b); });
            return out;
        }
        // the folders the lists show: not hidden, not the inbox
        std::vector<fs::path> modFolders(const fs::path &root)
        {
            std::vector<fs::path> out;
            std::error_code ec;
            for (const fs::path &p : children(root))
            {
                const std::string n = sa_util::u8(p.filename());
                if (fs::is_directory(p, ec) && !n.empty() && n[0] != '.' && n != kInbox)
                    out.push_back(p);
            }
            return out;
        }

        // ---- modmanager.ini ----
        using Pairs = std::vector<std::pair<std::string, std::string>>;
        using State = mi::ManagerIni; // the one reader / text form: src/core/mods/mod_install.h
        void writeState(const fs::path &root, const State &st)
        {
            const fs::path tmp = root / ".modmanager.ini.tmp";
            {
                std::ofstream o(tmp, std::ios::binary | std::ios::trunc);
                o << mi::managerIniText(st.enabled, st.priority, st.allow, st.wins);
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
            long files = 0, plugins = 0; // plugins: PC code (.asi .dll .exe .cleo)
            long long size = 0;
            ms::Print print;
            ms::Guess guess;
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
                const std::string name = sa_util::u8(it->path().filename()), e = extOf(it->path());
                ++d.files;
                const auto sz = fs::file_size(it->path(), e2);
                if (!e2)
                    d.size += (long long)sz;
                d.guess.add(sa_util::lowerAscii(u8(it->path().filename())));
                if (const auto time = fs::last_write_time(it->path(), e2); !e2)
                    d.print.add(ms::slashed(u8(it->path().lexically_relative(folder))), (unsigned long long)sz, ms::unixSeconds(time));
                if (isOneOf(e, {".asi", ".dll", ".exe", ".cleo"}))
                    ++d.plugins;
                else if (isScript(e) || isProgram(e))
                    d.kinds.insert("script");
                else if (isOneOf(e, {".dff", ".txd", ".col"}))
                    d.kinds.insert("model");
                else if (isData(e))
                    d.kinds.insert("data");
                else if (e == ".ifp")
                    d.kinds.insert("animation");
                else if (isAudio(e))
                    d.kinds.insert("sound");
                else if (core::modkinds::isOfGame(e))
                    d.kinds.insert("data");
                const std::string l = lower(name);
                // not .lua: a mod runs its own main.lua, nobody else's. Where a .lua is a game file (Bully's STimeCycle.lua, isOfGame),
                // the .lua files of a script collection (a folder with main.lua, or below _derpy_script_loader) still are the mod's own
                if (isScript(e) && (lower(u8(it->path().lexically_relative(folder))).find("_derpy_script_loader") != std::string::npos ||
                                    fs::is_regular_file(it->path().parent_path() / "main.lua", e2)))
                    continue;
                if ((isDisc(e) || isData(e) || isProgram(e) || isAudio(e) || core::modkinds::isOfGame(e)) && l != "mod.ini" && l != "readme.txt")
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
                    const std::string e = extOf(p), n = sa_util::u8(p.filename());
                    unsigned long long size = 0;
                    if (folder != root && fs::is_directory(p, ec) && !n.empty() && n[0] != '.')
                        size = folderBytes(p);
                    else if (fs::is_regular_file(p, ec) && (e == ".zip" || e == ".7z" || e == ".rar" || (e == ".exe" && core::clickteam::isInstaller(p))))
                    {
                        size = (unsigned long long)fs::file_size(p, ec);
                        if (ec)
                            continue;
                    }
                    else
                        continue;
                    const std::string why = mi::inboxFailure(root, p); // it was tried on this phone and could not be installed
                    o += std::string(first ? "" : ", ") + "{\"name\": " + jsonQuote(n) + ", \"size\": " + std::to_string(size) +
                         (why.empty() ? std::string() : ", \"error\": " + jsonQuote(why)) + "}";
                    first = false;
                }
            }
            return o + "]";
        }

        // is it on: the mod manager's switch, else its own mod.ini
        bool modIsOn(const std::map<std::string, std::string> &ini, const std::map<std::string, std::string> &switches, const std::string &folder)
        {
            if (const auto it = switches.find(lower(folder)); it != switches.end())
                return truthy(it->second);
            const std::string own = get(ini, "enabled", "1");
            return !(own == "0" || own == "false" || own == "no" || own == "off");
        }

        // The models, textures and collision in the game archives a mod brings (its gta3.img), as San Andreas' loader uses them: an archive
        // of the whole game counts only with img_full=1 (`full`)
        std::set<std::string> archivedNames(const fs::path &folder, bool full)
        {
            std::set<std::string> names;
            std::error_code ec;
            for (fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
                if (std::error_code e2; extOf(it->path()) == ".img" && it->is_regular_file(e2) && core::modrank::isGameArchive(lower(sa_util::u8(it->path().filename()))))
                    names.merge(core::modrank::archiveNames(it->path(), full ? core::modrank::kMostEntries : core::modrank::kWholeCopy));
            return names;
        }

        std::string listing(const fs::path &root)
        {
            std::error_code ec;
            const State st = mi::readManagerIni(root / kState);
            const auto switches = lowerMap(st.enabled), order = lowerMap(st.priority), allowed = lowerMap(st.allow);
            const core::modpack::LeftOff leftOff = core::modpack::readLeftOff(root);
            struct Mod
            {
                std::string name, title, pack, packId, packVersion, author, version, path, description, homepage, allowed, id;
                bool enabled = true, wantsScript = false;
                Described d;
                int priority = 50;
                double added = 0;
                std::set<std::string> packed; // names in its game archives (gta3.img ...)
                std::vector<std::string> conflicts, winsOver, byOrder;
                size_t conflictFiles = 0;
                ms::Status status;
            };
            std::vector<Mod> mods;
            if (fs::is_directory(root, ec))
                for (const fs::path &p : modFolders(root))
                {
                    Mod m;
                    m.name = sa_util::u8(p.filename());
                    const auto ini = modIni(p);
                    m.title = get(ini, "name").empty() ? m.name : get(ini, "name");
                    m.enabled = modIsOn(ini, switches, m.name);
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
                    m.packId = get(ini, "pack_id");
                    m.packVersion = get(ini, "pack_version");
                    m.author = get(ini, "author");
                    m.version = get(ini, "version");
                    m.path = u8(p);
                    m.description = get(ini, "description");
                    m.homepage = get(ini, "homepage");
                    if (auto a = allowed.find(lower(m.name)); a != allowed.end())
                        m.allowed = a->second;
                    m.id = get(ini, "id");
                    m.wantsScript = fs::is_directory(p / "cleo", ec) || fs::is_regular_file(p / "scripts" / "main.lua", ec);
                    m.allowed = ms::accessRevoked(m.allowed) ? "" : ms::kPermissions;
                    if (m.enabled)
                        m.packed = archivedNames(p, truthy(get(ini, "img_full", "0")));
                    mods.push_back(std::move(m));
                }
            const core::modrank::Choices choices = core::modrank::choicesOf(st.wins);
            auto common = [](const std::set<std::string> &a, const std::set<std::string> &b, std::set<std::string> &into) { // any? `into` gets them
                bool any = false;
                for (const std::string &n : a)
                    if (b.count(n))
                        into.insert(n), any = true;
                return any;
            };
            for (Mod &m : mods)
            {
                std::set<std::string> shared;
                for (const Mod &o : mods)
                {
                    if (&o == &m || !(m.enabled && o.enabled))
                        continue;
                    // the same kind of file on both sides: the load order; a single file against one in a game archive: mod_rank.h
                    const bool singles = common(m.d.names, o.d.names, shared), archives = common(m.packed, o.packed, shared);
                    const bool overIt = common(m.d.names, o.packed, shared), underIt = common(m.packed, o.d.names, shared);
                    if (singles || archives || overIt || underIt)
                        m.conflicts.push_back(o.name);
                    if (singles || archives)
                        m.byOrder.push_back(o.name);
                    if ((overIt && core::modrank::looseWins(m.name, o.name, choices)) || (underIt && !core::modrank::looseWins(o.name, m.name, choices)))
                        m.winsOver.push_back(o.name);
                }
                for (std::vector<std::string> *v : {&m.conflicts, &m.byOrder, &m.winsOver})
                    std::sort(v->begin(), v->end());
                m.conflictFiles = shared.size();
            }
            // does it work: the game's own answer of its last start, else a guess (src/core/mods/mod_status.h)
            const ms::Records records = ms::readRecords(root);
            std::set<std::string> on;
            for (const Mod &m : mods)
                if (m.enabled)
                    for (const std::string &n : {m.name, m.title, m.id})
                        if (!n.empty())
                            on.insert(sa_util::lowerAscii(n));
            for (Mod &m : mods)
            {
                const auto rec = records.find(sa_util::lowerAscii(m.name));
                m.status = ms::shownStatus(rec == records.end() ? nullptr : &rec->second, {m.enabled, !m.allowed.empty(), m.d.print.text()},
                                      [&on](const std::string &name) { return on.count(sa_util::lowerAscii(name)) != 0; }, m.d.guess);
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
                     ", \"size\": " + std::to_string(m.d.size) + ", \"unsupported\": " + std::to_string(m.d.plugins) +
                     ", \"pack\": " + jsonQuote(m.pack) + ", \"pack_id\": " + jsonQuote(m.packId) + ", \"pack_version\": " + jsonQuote(m.packVersion) +
                     ", \"left_off\": " + (core::modpack::staysOff(leftOff, core::modmeta::packKey(m.pack), m.name) ? "true" : "false") + ", \"author\": " + jsonQuote(m.author) + ", \"version\": " + jsonQuote(m.version) + ", \"path\": " + jsonQuote(m.path) +
                     ", \"description\": " + jsonQuote(m.description) + ", \"homepage\": " + jsonQuote(m.homepage) + ", \"priority\": " + std::to_string(m.priority) +
                     ", \"added\": " + added + ", \"allowed\": " + jsonQuote(m.allowed) + ", \"wants_script\": " + (m.wantsScript ? "true" : "false") +
                     ", \"chip\": " + jsonQuote(ms::chipKey(m.status.chip)) + ", \"why\": " + jsonQuote(m.status.why) + ", \"why_n\": " + std::to_string(m.status.n) +
                     ", \"why_name\": " + jsonQuote(m.status.name) +
                     ", \"conflicts\": " + jsonList(m.conflicts) + ", \"conflict_files\": " + std::to_string(m.conflictFiles) +
                     ", \"by_order\": " + jsonList(m.byOrder) + ", \"wins_over\": " + jsonList(m.winsOver) + "}";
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

        // before `names` are switched off together: a pack that is off as a whole then keeps which parts were off already
        void noteLeftOff(const fs::path &root, const State &st, const std::vector<std::string> &names)
        {
            const auto switches = lowerMap(st.enabled);
            std::vector<core::modpack::PartState> all;
            for (const fs::path &p : modFolders(root))
            {
                const auto ini = modIni(p);
                const std::string folder = sa_util::u8(p.filename());
                all.push_back({folder, core::modmeta::packKey(get(ini, "pack")), modIsOn(ini, switches, folder)});
            }
            core::modpack::LeftOff l = core::modpack::readLeftOff(root);
            if (core::modpack::rememberLeftOff(l, all, names))
                core::modpack::writeLeftOff(root, l);
        }

        std::string switchAll(const fs::path &root, bool on)
        {
            State st = mi::readManagerIni(root / kState);
            const auto folders = modFolders(root);
            if (!on)
            {
                std::vector<std::string> names;
                for (const fs::path &p : folders)
                    names.push_back(sa_util::u8(p.filename()));
                noteLeftOff(root, st, names);
            }
            std::set<std::string> seen;
            for (auto &kv : st.enabled)
            {
                kv.second = on ? "1" : "0";
                seen.insert(lower(kv.first));
            }
            for (const fs::path &p : folders)
                if (!seen.count(lower(sa_util::u8(p.filename()))))
                    st.enabled.emplace_back(sa_util::u8(p.filename()), on ? "1" : "0");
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

        // allow / revoke: the [allow] line the in-game manager writes (tools/mods.py switch_script_access, sa_mods.cpp setScriptAccess)
        std::string scriptAccess(const fs::path &root, const std::string &name, bool on)
        {
            findMod(root, name);
            State st = mi::readManagerIni(root / kState);
            auto it = std::find_if(st.allow.begin(), st.allow.end(), [&](const auto &a) { return lower(a.first) == lower(name); });
            if (it == st.allow.end())
                it = st.allow.insert(it, {name, std::string()});
            it->second = ms::accessLine(it->second, on);
            writeState(root, st);
            return done(on ? "allow" : "revoke", name, name + ": script access " + (on ? "allowed" : "revoked") + ": applies at the next start");
        }

        // several mods at once (the phone's pack switch): every name checked first, one write
        std::string switchMany(const fs::path &root, const std::vector<std::string> &names, bool on)
        {
            for (const std::string &n : names)
                findMod(root, n);
            State st = mi::readManagerIni(root / kState);
            if (!on)
                noteLeftOff(root, st, names);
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

        // the mods in load order; one whose priority is 0 or less is switched off by it: not listed, unless it is `keep`
        std::vector<std::string> loadEntries(const fs::path &root, const State &st, const std::string &keep = {})
        {
            const auto saved = lowerMap(st.priority);
            std::vector<std::tuple<int, std::string, std::string>> entries; // priority, lower-case name, name
            for (const fs::path &p : modFolders(root))
            {
                const std::string n = sa_util::u8(p.filename());
                const auto it = saved.find(lower(n));
                const int priority = toInt(it != saved.end() ? it->second : get(modIni(p), "priority", "50"), 50);
                if (priority > 0 || n == keep)
                    entries.emplace_back(priority, lower(n), n);
            }
            std::sort(entries.begin(), entries.end());
            std::vector<std::string> names;
            for (const auto &e : entries)
                names.push_back(std::get<2>(e));
            return names;
        }
        // distinct priorities in this order: steps of two from 10 while they fit under 100, else one by one (no two the same)
        void writePriorities(const fs::path &root, State &st, const std::vector<std::string> &names)
        {
            std::set<std::string> listed;
            for (const std::string &n : names)
                listed.insert(lower(n));
            std::error_code ec;
            st.priority.erase(std::remove_if(st.priority.begin(), st.priority.end(),
                                             [&](const auto &kv) { return listed.count(lower(kv.first)) || !fs::is_directory(root / pathOf(kv.first), ec); }),
                              st.priority.end());
            for (size_t i = 0; i < names.size(); ++i)
                st.priority.emplace_back(names[i], std::to_string(names.size() <= 46 ? 10 + i * 2 : 1 + i));
            writeState(root, st);
        }

        // load order: step -1 earlier (lower priority, applied first), +1 later (wins)
        std::string move(const fs::path &root, const std::string &name, int step)
        {
            findMod(root, name);
            State st = mi::readManagerIni(root / kState);
            std::vector<std::string> names = loadEntries(root, st, name);
            const long at = std::find(names.begin(), names.end(), name) - names.begin(), to = at + step;
            if (at < long(names.size()) && to >= 0 && to < long(names.size()))
                std::swap(names[size_t(at)], names[size_t(to)]);
            writePriorities(root, st, names);
            return done(step > 0 ? "later" : "earlier", name, name + " now loads " + (step > 0 ? "later (wins more files)" : "earlier"));
        }

        // load order in one write: the named mods take the places they hold now in the order given; every other mod keeps its place
        // (`order NAME... --wins WINNER LOSER`: also the player's choice for these two, [wins], see core/mods/mod_rank.h)
        std::string order(const fs::path &root, std::vector<std::string> given)
        {
            std::vector<std::string> pair;
            if (const auto at = std::find(given.begin(), given.end(), "--wins"); at != given.end())
            {
                pair.assign(at + 1, given.end());
                given.erase(at, given.end());
                if (pair.size() != 2 || given.empty())
                    throw Fail{"bad_arguments", "order NAME... --wins WINNER LOSER"};
                for (const std::string &n : pair)
                    findMod(root, n);
            }
            for (const std::string &n : given)
                findMod(root, n);
            State st = mi::readManagerIni(root / kState);
            std::vector<std::string> names = loadEntries(root, st), wanted;
            for (const std::string &n : given)
                if (std::find(names.begin(), names.end(), n) != names.end() && std::find(wanted.begin(), wanted.end(), n) == wanted.end())
                    wanted.push_back(n);
            const std::set<std::string> moved(wanted.begin(), wanted.end());
            size_t next = 0;
            for (std::string &n : names)
                if (moved.count(n))
                    n = wanted[next++];
            if (!pair.empty())
                core::modrank::setWinner(st.wins, pair[0], pair[1]);
            writePriorities(root, st, names);
            return done("order", given.front(), "The load order is changed: applies at the next start");
        }

        // moved beside the mods folder (<data>/mods-removed), nothing is deleted
        std::string removeMod(const fs::path &root, const std::string &name)
        {
            const fs::path path = findMod(root, name);
            std::error_code ec;
            std::string error;
            const fs::path target = mi::moveToRemoved(root, path, name + "-" + mi::removedStamp(), error);
            if (target.empty())
                throw Fail{"error", "cannot remove " + name + ": " + error};
            State st = mi::readManagerIni(root / kState);
            auto drop = [&](Pairs &v) {
                v.erase(std::remove_if(v.begin(), v.end(), [&](const auto &kv) { return lower(kv.first) == lower(name); }), v.end());
            };
            drop(st.enabled);
            drop(st.priority);
            core::modrank::dropMod(st.wins, name);
            if (fs::is_regular_file(root / kState, ec))
                writeState(root, st);
            return done("remove", name, "Removed " + name + " (moved to " + u8(target) + ")", ", \"moved_to\": " + jsonQuote(u8(target)));
        }

        // every mod of a pack (mod.ini pack_id= or pack= equal to `key`, case ignored), moved like `remove` moves one
        std::string removePack(const fs::path &root, const std::string &packKey)
        {
            const std::string key = trim(packKey);
            if (key.empty()) // every mod without a pack has an empty pack name
                throw Fail{"bad_arguments", "remove-pack needs the name or the id of a pack"};
            std::vector<std::string> names;
            std::error_code ec;
            for (const fs::path &p : modFolders(root))
            {
                const auto ini = modIni(p);
                if (lower(key) == lower(get(ini, "pack_id")) || lower(key) == lower(get(ini, "pack")))
                    names.push_back(sa_util::u8(p.filename()));
            }
            if (names.empty())
                throw Fail{"no_mod", "no mods of the pack " + key + " in " + u8(root)};
            for (const std::string &n : names)
                removeMod(root, n);
            return done("remove-pack", "", "Removed " + std::to_string(names.size()) + " mods of " + key, ", \"names\": " + jsonList(names));
        }

        // ---- install ----
        // The events of the running install (Outcome run(..., sink)): same JSON as tools/mods.py's `@sa` lines
        const Sink *g_sink = nullptr;

        const char *stageTitle(const std::string &id)
        {
            if (id == "check")
                return "Checking the archive";
            if (id == "space")
                return "Checking the free space";
            if (id == "unpack")
                return "Unpacking";
            if (id == "sort")
                return "Putting the mods in place";
            return "Finishing";
        }

        bool sendProgress(const mi::Progress &p)
        {
            static thread_local std::string lastStage;
            // tests only: a small mod installs slowly enough for the page to be photographed mid-install (as tools/mods.py does)
            static const int slowMs = std::clamp(sa_env::intOr("SA_MODS_TEST_SLOW_MS", 0), 0, 2000);
            if (slowMs > 0)
                std::this_thread::sleep_for(std::chrono::milliseconds(slowMs));
            if (g_sink && g_sink->event)
            {
                if (p.stage != lastStage)
                {
                    lastStage = p.stage;
                    g_sink->event("{\"stage\": " + jsonQuote(p.stage) + ", \"title\": " + jsonQuote(stageTitle(p.stage)) + "}");
                }
                if (p.stage == "unpack" || p.stage == "sort")
                    g_sink->event("{\"progress\": " + std::to_string(p.bytesDone >> 20) + ", \"total\": " + std::to_string(p.bytesTotal >> 20) + ", \"note\": " +
                                  jsonQuote(p.mod) + ", \"bytes_done\": " + std::to_string(p.bytesDone) + ", \"bytes_total\": " + std::to_string(p.bytesTotal) +
                                  ", \"mods_done\": " + std::to_string(p.modsDone) + ", \"mods_total\": " + std::to_string(p.modsTotal) + ", \"mod\": " + jsonQuote(p.mod) + "}");
            }
            return !(g_sink && g_sink->cancelled && g_sink->cancelled->load());
        }

        // several files in one install (a drop of many, the inbox): which one is going, "2 of 6"
        void sendItem(size_t at, size_t count, const std::string &name)
        {
            if (g_sink && g_sink->event && count > 1)
                g_sink->event("{\"item\": " + std::to_string(at + 1) + ", \"items\": " + std::to_string(count) + ", \"name\": " + jsonQuote(name) + "}");
        }

        mi::Options installOptions(bool one)
        {
            mi::Options o;
            o.onePack = one;
            if (g_sink)
                o.progress = sendProgress;
#ifdef SA_MODS_ZLIB
            o.inflate = mi::inflateZipEntry;
            o.inflateStream = mi::inflateZlibStream;
#endif
            return o;
        }

        std::string failCode(const std::string &message)
        {
            if (message.rfind("not found", 0) == 0)
                return "not_found";
            if (message.rfind("no mod files found", 0) == 0)
                return "mod_empty";
            if (message == "cancelled")
                return "cancelled";
            if (message.rfind("not enough disk space", 0) == 0)
                return "no_space";
            if (message.rfind("unsafe path", 0) == 0 || message.find(" holds a link (") != std::string::npos)
                return "mod_unsafe";
            if (message.find("password") != std::string::npos) // the plain refusal, in its own words; a computer's launcher asks for it
                return "mod_password";
            if (message.rfind("damaged ", 0) == 0 || message.rfind("not a zip file", 0) == 0 || message.rfind("the archive is damaged", 0) == 0)
                return "mod_bad_archive";
            return "mod_failed";
        }

        // an inbox item the player gives up on: moved beside the mods folder like a removed mod, nothing is deleted
        std::string removeInbox(const fs::path &root, const std::string &name)
        {
            const bool plain = !name.empty() && name[0] != '.' && name.find('/') == std::string::npos &&
                               name.find('\\') == std::string::npos && name.find('\0') == std::string::npos;
            std::error_code ec;
            int moved = 0;
            for (const fs::path &folder : {root / kInbox, root})
            {
                const fs::path p = folder / pathOf(name);
                const std::string e = extOf(p);
                const bool archive = e == ".zip" || e == ".7z" || e == ".rar" || e == ".exe";
                // (a folder directly in the mods folder is an installed mod, not an inbox item)
                if (!plain || !fs::exists(p, ec) || (folder == root && !(archive && fs::is_regular_file(p, ec))))
                    continue;
                std::string error;
                if (mi::moveToRemoved(root, p, name, error).empty())
                    throw Fail{"error", "cannot remove " + name + ": " + error};
                ++moved;
            }
            if (!moved)
                throw Fail{"not_found", "not found in the inbox: " + name};
            mi::inboxForget(root, name);
            return done("remove-inbox", name, "Removed " + name + " from the inbox");
        }

        std::string installMany(const fs::path &root, const std::vector<std::string> &args)
        {
            bool one = false;
            std::vector<fs::path> sources;
            mi::PackOptions pack;
            for (size_t i = 1; i < args.size(); ++i)
                if (args[i] == "--one")
                    one = true;
                else if (args[i] == "--big")
                    ; // older scripts: there is nothing to ask any more
                else if (args[i] == "--pack-id" && i + 1 < args.size())
                    pack.id = args[++i];
                else if (args[i] == "--pack-name" && i + 1 < args.size())
                    pack.name = args[++i];
                else if (args[i] == "--pack-version" && i + 1 < args.size())
                    pack.version = args[++i];
                else if (args[i] == "--leave-off" && i + 1 < args.size())
                    pack.leaveOff.push_back(args[++i]);
                else if (args[i] == "--skip" && i + 1 < args.size())
                    pack.skip.push_back(args[++i]);
                else if (args[i] == "--whole-archive")
                    pack.wholeArchive = true;
                else if (args[i] == "--archive-of" && i + 1 < args.size())
                    pack.archiveOf.push_back(args[++i]);
                else if (args[i] == "--leave-out" && i + 1 < args.size())
                    pack.leaveOut.push_back(args[++i]);
                else if (args[i] == "--replace" && i + 1 < args.size())
                    pack.replace.push_back(args[++i]);
                else if (args[i] == "--priority" && i + 1 < args.size())
                {
                    const std::string v = args[++i];
                    const size_t eq = v.rfind('=');
                    if (eq != std::string::npos && eq + 1 < v.size() && v.find_first_not_of("0123456789", eq + 1) == std::string::npos)
                        pack.priority.emplace_back(v.substr(0, eq), std::min(100, std::atoi(v.c_str() + eq + 1)));
                }
                else
                    sources.push_back(pathOf(args[i]));
            std::vector<mi::LeftOut> leftAll;
            std::vector<std::string> leftOffAll, replacedAll, notes;
            std::string packName;
            if (sources.empty())
                throw Fail{"error", "install: no path given"};
            std::vector<std::string> made;
            std::string single;
            std::error_code ec;
            for (const fs::path &s : sources)
            {
                sendItem(size_t(&s - sources.data()), sources.size(), u8(s.filename()));
                if (!fs::exists(s, ec))
                    throw Fail{"not_found", "not found: " + u8(s)};
                mi::Options opt = installOptions(one);
                opt.pack = pack;
                const mi::Result r = mi::install(s, root, opt);
                if (!r.ok)
                    throw Fail{failCode(r.message), r.message};
                made.insert(made.end(), r.mods.begin(), r.mods.end());
                leftAll.insert(leftAll.end(), r.left.begin(), r.left.end());
                notes.insert(notes.end(), r.notes.begin(), r.notes.end());
                leftOffAll.insert(leftOffAll.end(), r.leftOff.begin(), r.leftOff.end());
                replacedAll.insert(replacedAll.end(), r.replaced.begin(), r.replaced.end());
                if (!r.pack.empty())
                    packName = r.pack;
                single = sources.size() == 1 ? r.message : "";
#ifdef __ANDROID__ // the app's own copy of a chosen file (LauncherBridge.stage, cache/picked): installed, so its gigabytes go
                if (const fs::path dir = s.parent_path(); dir.filename() == "picked" && dir.parent_path().filename() == "cache")
                    fs::remove_all(s, ec);
#endif
            }
            const std::string message = !single.empty() ? single : "Installed " + std::to_string(made.size()) + " mods";
            std::string leftJson = "[";
            for (size_t i = 0; i < leftAll.size(); ++i)
                leftJson += std::string(i ? ", " : "") + "{\"what\": " + jsonQuote(leftAll[i].what) + ", \"files\": " + std::to_string(leftAll[i].files) + ", \"bytes\": " +
                            std::to_string(leftAll[i].bytes) + ", \"why\": " + jsonQuote(leftAll[i].why) + "}";
            leftJson += "]";
            if (!pack.name.empty())
                packName = pack.name;
            return done("install", "", message,
                        ", \"mods\": " + jsonList(made) + ", \"queued\": [], \"root\": " + jsonQuote(u8(root)) + ", \"left\": " + leftJson +
                            ", \"replaced\": " + jsonList(replacedAll) + ", \"left_off\": " + jsonList(leftOffAll) + ", \"notes\": " + jsonList(notes) + ", \"pack\": " + jsonQuote(made.empty() ? "" : packName) +
                            ", \"pack_id\": " + jsonQuote(pack.id) + ", \"pack_version\": " + jsonQuote(pack.version));
        }

        // What a killed install left is undone, or finished when its mods were all in place (mi::recover). Never called while an install runs.
        std::string cleanUp(const fs::path &root)
        {
            bool clear = true;
            const bool did = mi::recover(root, clear);
            return done("cleanup", "", !clear ? "A file in the mods folder is in use: the stopped install is undone at the next try"
                                       : did  ? "Cleaned up what the stopped install left behind"
                                              : "Nothing to clean up");
        }

        // the items waiting in the inbox now: .zip, .7z, .rar and folders. A failed item stays in the inbox and the others still go; the
        // first failure is reported at the end. On a phone the reason is kept (the list shows it) when trying again cannot help.
        std::string installInbox(const fs::path &root)
        {
            std::vector<std::string> made, taken; // taken: what the game's part said of an item of its own
            int items = 0;
            Fail firstFail;
            bool failed = false;
            const InboxTaker taker = inboxTaker();
            const std::vector<mi::InboxItem> waiting = mi::inboxScan(root, 0);
            for (const mi::InboxItem &item : waiting)
            {
                sendItem(size_t(items), waiting.size(), item.name);
                ++items;
                std::string err;
                if (!item.duplicate && taker.claims && taker.take && taker.claims(item.path)) // [bully] the game's own content, not a mod
                {
                    std::string said;
                    if (!taker.take(item.path, said, err))
                    {
                        if (!failed)
                            firstFail = {"error", item.name + ": " + err + " (it stays in the inbox)"};
                        failed = true;
                        continue;
                    }
                    taken.push_back(said);
                    if (!mi::inboxFinish(root, item, false, err))
                    {
                        if (!failed)
                            firstFail = {"error", err};
                        failed = true;
                    }
                    continue;
                }
                if (!item.duplicate)
                {
                    mi::Options o = installOptions(false);
                    if (packResolver())
                        packResolver()(item.path, o.pack); // its recipe: parts to leave off, priorities (the same as an install from its card)
                    o.fromInbox = true; // read where it is: it can be gigabytes
                    const mi::Result r = mi::install(item.path, root, o);
                    if (!r.ok)
                    {
                        const bool hopeless = mi::cannotUnpackHere(r.message);
                        if (hopeless && !SA_MODEXT_RUNS)
                            mi::inboxMarkFailed(root, item.path, r.message);
                        if (!failed)
                            firstFail = {failCode(r.message), item.name + ": " + r.message + (hopeless ? " (it stays in the inbox)" : "")};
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
            if (failed && made.empty() && taken.empty())
                throw firstFail;
            const int modItems = items - static_cast<int>(taken.size());
            std::string message = modItems > 0 ? "Installed " + std::to_string(made.size()) + " mod" + (made.size() == 1 ? "" : "s") + " from " +
                                                     std::to_string(modItems) + " item" + (modItems == 1 ? "" : "s") + " in the inbox"
                                  : taken.empty() ? "Nothing to install in the inbox"
                                                  : "";
            for (auto said = taken.rbegin(); said != taken.rend(); ++said)
                message = message.empty() ? *said : *said + ". " + message;
            if (failed)
                message += ". Not installed: " + firstFail.message;
            return done("install-inbox", "", message, ", \"mods\": " + jsonList(made) + ", \"queued\": []");
        }
    }

    void setPackResolver(PackResolver resolver) { packResolver() = std::move(resolver); }

    void setInboxTaker(InboxTaker taker)
    {
        const std::lock_guard<std::mutex> lock(g_takerMutex);
        g_taker = std::move(taker);
    }

    bool inboxClaimed(const fs::path &root)
    {
        const InboxTaker taker = inboxTaker();
        if (!taker.claims)
            return false;
        std::error_code ec;
        for (const fs::path &folder : {root / kInbox, root}) // where inboxScan looks: the inbox, and archives in the mods folder
            for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
                if (it->is_regular_file(ec) && taker.claims(it->path()))
                    return true;
        return false;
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

    Outcome run(const fs::path &modsRoot, const std::vector<std::string> &args, const Sink *sink)
    {
        Outcome out;
        g_sink = sink;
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
                out.json = installInbox(modsRoot);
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
            else if (cmd == "order" && args.size() > 1)
                out.json = order(modsRoot, {args.begin() + 1, args.end()});
            else if (cmd == "remove")
                out.json = removeMod(modsRoot, name);
            else if (cmd == "remove-inbox")
                out.json = removeInbox(modsRoot, name);
            else if (cmd == "remove-pack")
                out.json = removePack(modsRoot, name);
            else if (cmd == "cleanup") // an install here undoes itself when it is stopped; only a crash or a power cut leaves something
                out.json = cleanUp(modsRoot);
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
