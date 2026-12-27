// [core] The mods list and the actions of the Mods tab and the Mod Bay card view (mods_menu_data.h). The list and every change to the
// mods folder go through Host::manager, the launcher's Mods page's code (menu/mods_folder.h), so the game and the launcher agree.
#include "core/mods/menu/mods_menu_data.h"

#include "../../../../launcher/core/text.h" // core::sizeText: the launcher's "1.4 GB" / "3 KB"
#include "../../../../launcher/model/json.h"

#include "core/mods/menu/mod_text.h" // typedPath
#include "core/mods/mod_meta.h" // saveMeta: a mod's shown name in its mod.ini
#include "platform/platform.h"  // relaunchSelf
#include "runtime/ps2_control.h"
#include "ui/gametext.h"
#include "ui/text_form.h"
#include "ui/toast.h"
#include "util/show_folder.h"
#include "util/str.h"
#include "util/strfmt.h"
#include "util/u8path.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <set>
#include <thread>

namespace core::modsmenu::data
{
    namespace
    {
        namespace fs = std::filesystem;
        namespace ms = core::modstatus;
        using Clock = std::chrono::steady_clock;
        using ui::gametext::tagged;

        Host g_host;
        List g_list;
        Clock::time_point g_readAt{};
        bool g_stale = true;
        std::map<std::string, bool> g_atStart; // lower-case folder -> on, as the game started with it
        bool g_startKnown = false;
        int g_otherChanges = 0; // installs and load order changes
        std::string g_find;
        std::function<void()> g_formBack;

        std::mutex g_doneMutex;
        std::vector<std::string> g_done; // messages of finished installs, for the main thread
        std::atomic<int> g_installs{0};

        std::vector<std::string> stringList(const launcher::Json &list)
        {
            std::vector<std::string> out;
            for (size_t i = 0; i < list.size(); ++i)
                out.push_back(list[i].str());
            return out;
        }

        // one command of the launcher's mods code; its message, or why it failed
        std::string run(const std::vector<std::string> &args, bool &ok)
        {
            const Host::Answer o = g_host.manager ? g_host.manager(args) : Host::Answer{};
            ok = o.ok;
            if (!o.ok)
                return o.error;
            return launcher::Json::parse(o.json)["message"].str();
        }

        void readModList()
        {
            bool ok = false;
            const Host::Answer o = g_host.manager ? g_host.manager({"list"}) : Host::Answer{true, "{}", {}};
            List l;
            const launcher::Json j = launcher::Json::parse(o.json, &ok);
            if (!o.ok || !ok)
                l.error = o.error.empty() ? "The mods folder cannot be read." : o.error;
            const launcher::Json &mods = j["mods"];
            for (size_t i = 0; i < mods.size(); ++i)
            {
                const launcher::Json &x = mods[i];
                Mod m;
                m.folder = x["name"].str();
                m.title = x["title"].str(m.folder);
                m.author = x["author"].str();
                m.version = x["version"].str();
                m.description = x["description"].str();
                m.path = x["path"].str();
                m.pack = x["pack"].str();
                m.on = x["enabled"].boolean(true);
                m.kinds = stringList(x["kinds"]);
                m.conflicts = stringList(x["conflicts"]);
                m.conflictFiles = static_cast<int>(x["conflict_files"].num());
                m.files = static_cast<long>(x["files"].num());
                m.bytes = static_cast<long long>(x["size"].num());
                m.priority = static_cast<int>(x["priority"].num(50));
                m.status.chip = ms::chipForKey(x["chip"].str());
                m.status.why = x["why"].str();
                m.status.n = static_cast<int>(x["why_n"].num());
                m.status.name = x["why_name"].str();
                l.mods.push_back(std::move(m));
            }
            if (g_host.own) // [bully] the game's own content first (Host::own)
            {
                std::vector<Mod> own;
                for (const Host::Own &o : g_host.own())
                {
                    Mod m;
                    m.folder = o.folder, m.title = o.title, m.version = o.version, m.description = o.description;
                    m.on = o.on, m.files = o.files, m.bytes = o.bytes, m.kinds = o.kinds, m.own = true;
                    m.status.chip = o.on ? ms::Chip::Works : ms::Chip::Off;
                    if (o.on && o.status)
                        m.status = *o.status;
                    m.author = o.author, m.priority = o.priority, m.problem = o.problem, m.report = o.report;
                    m.conflicts = o.conflicts, m.conflictFiles = o.conflictFiles;
                    own.push_back(std::move(m));
                }
                l.mods.insert(l.mods.begin(), std::make_move_iterator(own.begin()), std::make_move_iterator(own.end()));
            }
            const launcher::Json &inbox = j["inbox"];
            for (size_t i = 0; i < inbox.size(); ++i)
                l.inbox.push_back(inbox[i]["name"].str());
            if (!g_startKnown && l.error.empty()) // the first look is the state the game started with: it was read at its start
            {
                for (const Mod &m : l.mods)
                    g_atStart[sa_util::lower(m.folder)] = m.on;
                g_startKnown = true;
            }
            g_list = std::move(l);
            g_readAt = Clock::now();
            g_stale = false;
        }

        void noteToast(const std::string &text) { ui::toast::show(text, 5.0f); }
        const char *kNextStart = TR_NOOP("It applies at the next start.");
    }

    const Host &host() { return g_host; }
    void useHost(Host h) { g_host = std::move(h); }
    bool managed() { return static_cast<bool>(g_host.manager); }

    const List &modList()
    {
        if (g_stale || Clock::now() - g_readAt > std::chrono::seconds(4))
            readModList();
        return g_list;
    }
    void modListChanged() { g_stale = true; }
    const Mod *modByFolder(const std::string &folder)
    {
        for (const Mod &m : modList().mods)
            if (m.folder == folder)
                return &m;
        return nullptr;
    }

    std::string fileKindLabel(const std::string &kind)
    {
        return kind == "script"      ? TR_NOOP("Scripts")
               : kind == "model"     ? TR_NOOP("Models")
               : kind == "data"      ? TR_NOOP("Data files")
               : kind == "animation" ? TR_NOOP("Animations")
               : kind == "sound"     ? TR_NOOP("Sounds")
                                     : kind;
    }

    std::vector<Chip> kindChips()
    {
        std::vector<Chip> out{{"", static_cast<int>(modList().mods.size())}};
        for (const char *k : {"script", "model", "data", "animation", "sound"})
        {
            int n = 0;
            for (const Mod &m : modList().mods)
                n += std::count(m.kinds.begin(), m.kinds.end(), k) ? 1 : 0;
            if (n)
                out.push_back({k, n});
        }
        return out;
    }
    std::string kindChipName(const Chip &c)
    {
        // "All 12" / "Scripts 3", as San Andreas' chips
        return c.kind.empty() ? tagged("All {0}", {std::to_string(c.count)}) : tagged("{0}", {fileKindLabel(c.kind)}) + " " + std::to_string(c.count);
    }
    bool modMatches(const Mod &m, const std::string &kind, const std::string &findText)
    {
        if (!kind.empty() && !std::count(m.kinds.begin(), m.kinds.end(), kind))
            return false;
        if (findText.empty())
            return true;
        std::string hay = m.title + " " + m.folder + " " + m.author + " " + m.description + " " + m.pack;
        for (const std::string &k : m.kinds)
            hay += " " + k + " " + fileKindLabel(k);
        return sa_util::lower(hay).find(sa_util::lower(findText)) != std::string::npos;
    }

    int tone(const Mod &m)
    {
        switch (m.status.chip)
        {
        case ms::Chip::Works: return 2;
        case ms::Chip::Partly:
        case ms::Chip::Replaced: return 3;
        case ms::Chip::NotSupported:
        case ms::Chip::NeedsAccess: return 4;
        case ms::Chip::NotTried: return 5;
        default: return 0;
        }
    }
    std::string chipWord(const Mod &m) { return ms::chipText(m.on ? m.status.chip : ms::Chip::Off); }
    std::string whyLine(const Mod &m)
    {
        if (m.on && !m.problem.empty())
            return m.problem;
        const char *pattern = ms::reasonText(m.on ? m.status.why : "off");
        return *pattern ? tagged(pattern, {std::to_string(m.status.n), m.status.name}) : std::string();
    }
    std::string modLine(const Mod &m)
    {
        std::string kinds;
        for (const std::string &k : m.kinds)
            kinds += (kinds.empty() ? "" : ", ") + tagged("{0}", {fileKindLabel(k)});
        std::string l = kinds.empty() ? tagged("no game files", {}) : kinds;
        l += "  -  " + tagged("{0} files, {1}", {std::to_string(m.files), ::core::sizeText(static_cast<double>(m.bytes))});
        if (!m.author.empty())
            l += "  -  " + m.author;
        return l;
    }

    std::string startReport(const Mod &m)
    {
        const core::discfiles::ModUse *u = g_host.applied ? g_host.applied(m.folder) : nullptr;
        if (!u)
            return m.report;
        std::string types;
        for (const std::string &t : u->types)
            types += (types.empty() ? "" : " ") + t;
        std::string t = u->files ? tagged("It replaces or adds {0} of the game's files ({1}).", {std::to_string(u->files), types})
                                 : tagged("It gives the game no file of its own.", {});
        if (u->same)
            t += "\n" + tagged("{0} files are the same as the game's own.", {std::to_string(u->same)});
        if (!u->lost.empty())
        {
            std::map<std::string, std::vector<std::string>> by; // the winner -> the files it takes
            for (size_t i = 0; i < u->lost.size() && i < u->lostTo.size(); ++i)
                by[u->lostTo[i]].push_back(u->lost[i]);
            for (const auto &[winner, files] : by)
                t += "\n" + tagged("{0} wins {1} of its files: {2}", {winner, std::to_string(files.size()), sa_util::join(std::vector<std::string>(files.begin(), files.begin() + std::min<size_t>(files.size(), 6)), ", ") + (files.size() > 6 ? " ..." : "")});
        }
        if (!u->unused.empty())
            t += "\n" + tagged("Not used here: {0} files, for example {1}", {std::to_string(u->unused.size()), u->unused[0]});
        if (!u->fixed.empty())
            t += "\n" + tagged("Program files a mod cannot replace: {0}", {u->fixed[0]});
        for (const std::string &b : u->broken)
            t += "\n" + tagged("Cannot be used: {0}", {b});
        return t;
    }

    bool winsOver(const Mod &m, const Mod &other)
    {
        return m.priority != other.priority ? m.priority > other.priority : sa_util::lower(m.folder) > sa_util::lower(other.folder);
    }

    // ---- actions ----
    void switchMod(std::string folder, bool on)
    {
        bool ok = false;
        std::string message;
        if (const Mod *own = modByFolder(folder); own && own->own) // [bully] the game's own content (Host::own)
            ok = g_host.switchOwn && g_host.switchOwn(folder, on, message);
        else
            message = run({on ? "enable" : "disable", folder}, ok);
        modListChanged();
        const Mod *m = modByFolder(folder);
        const std::string name = m ? m->title : folder;
        noteToast(ok ? tagged(on ? "{0} is on. {1}" : "{0} is off. {1}", {name, tagged(kNextStart, {})}) : message);
    }
    void moveInOrder(std::string folder, int step)
    {
        bool ok = false;
        const std::string message = run({step > 0 ? "later" : "earlier", folder}, ok);
        modListChanged();
        if (ok)
            ++g_otherChanges;
        noteToast(ok ? tagged(step > 0 ? "{0} loads later and wins more files. {1}" : "{0} loads earlier. {1}", {folder, tagged(kNextStart, {})}) : message);
    }

    namespace
    {
        void runInstall(std::vector<std::string> args)
        {
            ++g_installs;
            noteToast(tagged("Installing...", {}));
            std::thread([args] {
                bool ok = false;
                std::string message = run(args, ok);
                if (ok)
                    message += ". " + std::string(kNextStart);
                {
                    std::lock_guard<std::mutex> lock(g_doneMutex);
                    g_done.push_back(message);
                }
                --g_installs;
            }).detach();
        }
    }
    void installWaiting()
    {
        if (modList().inbox.empty())
        {
            noteToast(tagged("Nothing waiting. Put the mod (.zip .7z .rar) in {0} first.", {sa_util::u8(g_host.modsRoot)}));
            return;
        }
        runInstall({"install-inbox"});
    }
    void installFrom(const std::string &given)
    {
        const std::string path = typedPath(given);
        if (!path.empty())
            runInstall({"install", path});
    }
    bool installing() { return g_installs > 0; }

    void takeFinished()
    {
        std::vector<std::string> done;
        {
            std::lock_guard<std::mutex> lock(g_doneMutex);
            done.swap(g_done);
        }
        for (const std::string &d : done)
        {
            ++g_otherChanges;
            modListChanged();
            noteToast(d);
        }
    }

    void setFormBack(std::function<void()> back) { g_formBack = std::move(back); }
    namespace
    {
        void openModForm(ui::textform::Form f)
        {
            f.onClose = [back = g_formBack] {
                if (back)
                    back();
            };
            ui::textform::openForm(std::move(f));
        }
    }
    void renameForm(const std::string &folder)
    {
        const Mod *m = modByFolder(folder);
        if (!m)
            return;
        ui::textform::Form f;
        f.title = "RENAME MOD";
        f.note = tagged("Changes the name shown in the menus. The folder \"{0}\" keeps its name: load order, saves and scripts use it. Clear the field to get the automatic name back.", {folder});
        f.fields.push_back({"Name", m->title, 80, false});
        const std::string was = m->title, dir = m->path;
        f.onSave = [folder, was, dir](const std::vector<std::string> &v) {
            if (v[0] == was)
                return noteToast(tagged("Nothing changed.", {}));
            std::string why;
            if (!core::modmeta::saveMeta(sa_util::pathOf(dir), {{"name", v[0]}}, why))
                return noteToast(tagged("Could not save: {0}", {why}));
            modListChanged();
            noteToast(tagged("{0}: saved to its mod.ini. The folder keeps its name.", {folder}));
        };
        openModForm(std::move(f));
    }
    void findForm()
    {
        ui::textform::Form f;
        f.title = "FIND A MOD";
        f.note = "Matches the name, folder, author, kinds and the things a mod changes. Clear the field to show every mod.";
        f.fields.push_back({"Search", g_find, 40, false});
        f.saveLabel = "Find";
        f.onSave = [](const std::vector<std::string> &v) { g_find = sa_util::trim(v[0]); };
        openModForm(std::move(f));
    }
    const std::string &searchText() { return g_find; }
    void clearFind() { g_find.clear(); }

    void showModFolder(const std::string &folder)
    {
        const fs::path dir = folder.empty() ? g_host.modsRoot : g_host.modsRoot / sa_util::pathOf(folder);
        if (ps2control::hiddenMode() || !sa_util::showFolder(dir)) // a test run opens nothing; a phone has nothing to open it with
            noteToast(tagged("Mods folder: {0}", {sa_util::u8(dir)}));
    }
    void restartNow()
    {
        if (!platform::relaunchSelf())
            noteToast(tagged("Close the game and start it again.", {}));
    }
    int pendingChanges()
    {
        int n = g_otherChanges;
        for (const Mod &m : modList().mods)
            if (const auto at = g_atStart.find(sa_util::lower(m.folder)); at != g_atStart.end() && at->second != m.on)
                ++n;
        return n;
    }
    bool needsRestart(const std::string &folder)
    {
        const auto at = g_atStart.find(sa_util::lower(folder));
        const Mod *m = modByFolder(folder);
        return m && (at == g_atStart.end() ? g_startKnown : at->second != m->on);
    }
}
