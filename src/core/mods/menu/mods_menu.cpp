// [core] The F5 menu's Mods and Scripts modTabs (mods_menu.h): the pages, their rows and what the rows do. The rows are the shared tab
// menu's (ui/tab_menu.h), with the two-line mod rows San Andreas' Mods tab has: a second line, status marks, a state stripe.
#include "core/mods/menu/mods_menu.h"
#include "core/mods/menu/mods_menu_data.h"
#include "core/mods/menu/mod_text.h" // aboutHead

#include "runtime/ps2_control.h"
#include "ui/gametext.h"
#include "ui/overlay_exit.h"
#include "ui/text_form.h"
#include "ui/toast.h"
#include "util/str.h"
#include "util/strfmt.h"
#include "util/u8path.h"

#include <algorithm>
#include <deque>
#include <string>

namespace core::modsmenu
{
    namespace
    {
        using Row = ui::tabmenu::Row;
        using ui::gametext::tagged;
        namespace d = data;

        enum class Kind
        {
            Home,
            Mod,
            Conflicts,
            Order,
            Scripts
        };
        struct Page
        {
            Kind kind = Kind::Home;
            std::string folder; // Kind::Mod
            std::string title;
            ui::tabmenu::Cursor place;
        };
        std::deque<Page> g_pages(1);
        std::string g_chipKind; // the Mods tab's chip: "" All, else a kind

        Row modsInfo(const std::string &label, const std::string &value, const std::string &help = {})
        {
            Row r;
            r.kind = Row::Info;
            r.label = label, r.value = value, r.help = help;
            return r;
        }
        Row modsAction(const std::string &label, std::function<void()> go, const std::string &value, const std::string &help)
        {
            Row r;
            r.kind = Row::Item;
            r.label = label, r.value = value, r.help = help;
            r.enter = std::move(go);
            return r;
        }
        Row pageRow(const std::string &label, Kind kind, const std::string &value, const std::string &help, const std::string &folder = {})
        {
            Row r;
            r.kind = Row::Sub;
            r.label = label, r.value = value, r.help = help;
            r.enter = [label, kind, folder] { g_pages.push_back({kind, folder, label, {}}); };
            return r;
        }

        std::string lastWins()
        {
            return d::managed() ? tagged("The mod loaded last wins. Change the order on the Load order page.", {}) : tagged("The mod loaded last wins. Switch one of them off to use the other.", {});
        }

        void leaveMenu()
        {
            ui::tabmenu::closed();
            ui::overlay::closed();
        }
        // a text form over the game: the menu goes, and comes back on the Mods tab after it
        void beforeForm()
        {
            d::setFormBack([] { ui::tabmenu::nav().openAt("mods"); });
            leaveMenu();
        }

        std::string modText(const d::Mod &m)
        {
            std::string h = aboutHead(m.title, m.folder, m.author, m.version, m.description);
            h += "\n" + tagged("Status: {0}", {d::chipWord(m)}) + "\n" + d::whyLine(m) + "\n";
            if (d::managed())
                h += tagged("Priority: {0} (a higher one wins a conflict)", {std::to_string(m.priority)}) + "\n";
            return h + "\n" + tagged("Every change here applies at the next start.", {});
        }

        Row modListRow(const d::Mod &m)
        {
            Row r;
            r.kind = Row::Toggle;
            r.label = m.title;
            r.longName = true;
            r.value = m.on ? d::chipWord(m) : "off";
            r.on = m.on;
            r.sub = d::modLine(m);
            if (m.on)
                r.marks.push_back({d::chipWord(m), d::tone(m)});
            if (m.on && !m.conflicts.empty())
                r.marks.push_back({tagged("CONFLICT {0}", {std::to_string(m.conflicts.size())}), 3});
            if (d::needsRestart(m.folder))
                r.marks.push_back({TR_NOOP("RESTART"), 5});
            r.stripe = m.on ? d::tone(m) : -1;
            const std::string folder = m.folder, title = m.title;
            const bool on = m.on;
            r.open = [folder, title] { g_pages.push_back({Kind::Mod, folder, title, {}}); };
            r.enter = r.left = r.right = [folder, on] { d::switchMod(folder, !on); };
            r.help = modText(m);
            return r;
        }

        void installRows(const d::List &l, std::vector<Row> &rows)
        {
            rows.push_back(modsAction("Install all (inbox)", [] { d::installWaiting(); }, d::installing() ? tagged("installing", {}) : tagged("{0} waiting", {std::to_string(l.inbox.size())}),
                                  "Installs the .zip, .7z or .rar files you put in the mods folder."));
            rows.push_back(modsAction("Install from a path...", [] {
                beforeForm();
                ui::textform::Form f;
                f.title = "INSTALL FROM A PATH";
                f.note = "A .zip, .7z, .rar or a folder on this device. A leading ~ is your home folder.";
                f.fields.push_back({"Path", "", 400, false});
                f.saveLabel = "Install";
                f.onSave = [](const std::vector<std::string> &v) { d::installFrom(v[0]); };
                f.onClose = [] { ui::tabmenu::nav().openAt("mods"); };
                ui::textform::openForm(std::move(f));
            }, "", "Type the path of a mod archive or folder."));
        }

        void homeRows(std::vector<Row> &rows, int &listAt)
        {
            const d::List &l = d::modList();
            rows.push_back(modsAction("Mod Bay (card view)", [] {
                leaveMenu();
                openCards();
            }, "", "The full-page Mod Bay with pictures and details."));
            const std::string root = sa_util::u8(d::host().modsRoot);
            const std::string notice = d::host().notice ? d::host().notice() : std::string();
            if (!notice.empty())
            {
                Row r = modsInfo(TR_NOOP("Note"), "", notice);
                r.sub = notice;
                r.wholeSub = true;
                rows.push_back(std::move(r));
            }
            if (!d::managed())
                rows.push_back(modsInfo("How to install", "", d::host().howToInstall));
            else
                rows.push_back(modsInfo("How to install", "zip > mods folder > Install all",
                                tagged("1. Get the mod as a .zip, .7z or .rar, or an unpacked folder.", {}) + "\n" +
                                    tagged("2. Put it in the mods folder: {0}", {root}) + "\n" + tagged("3. Choose \"Install all (inbox)\".", {}) + "\n" +
                                    tagged("4. Restart if the game asks.", {}) + "\n\n" +
                                    tagged("PC plug-ins (.asi / .dll) are Windows code: they cannot run on this PS2 version and are skipped.", {})));
            size_t on = 0;
            for (const d::Mod &m : l.mods)
                on += m.on ? 1u : 0u;
            rows.push_back(modsInfo("Installed mods", tagged("{0} on", {std::to_string(on)}),
                                tagged("{0} mods installed, {1} on.", {std::to_string(l.mods.size()), std::to_string(on)}) + "\n\n" +
                                    tagged("One folder is one mod. Every change here applies at the next start.", {})));
            rows.push_back(modsAction("Rescan the mods folder", [] {
                d::modListChanged();
                ui::toast::show(tagged("Rescanned the mods folder ({0})", {std::to_string(d::modList().mods.size())}));
            }, "", "Reads the mods folder again: new, removed and changed mods show here. The game takes them at the next start."));
            if (d::managed())
                installRows(l, rows);
            // always there (dimmed without changes): a row that comes and goes would move the mods under a finger that just switched one
            {
                const int n = d::pendingChanges();
                Row r = modsAction("Restart now", [] {
                    if (d::pendingChanges() > 0)
                        d::restartNow();
                }, tagged(n == 1 ? "{0} change" : "{0} changes", {std::to_string(n)}),
                                   "The mods are laid over the game's files when it starts: what you changed here applies once it starts again.");
                r.enabled = n > 0;
                rows.push_back(std::move(r));
            }
            rows.push_back(modsAction("Open the mods folder", [] { d::showModFolder(""); }, "", "Shows the mods folder in your file browser (on a phone: its path)."));
            size_t pairs = 0;
            for (const d::Mod &m : l.mods)
                pairs += m.on ? m.conflicts.size() : 0u;
            rows.push_back(pageRow("Conflicts", Kind::Conflicts, std::to_string(pairs / 2), "Game files that more than one enabled mod changes, and who wins."));
            if (d::managed())
                rows.push_back(pageRow("Load order", Kind::Order, "", "Move a mod up or down: the one loaded last wins a conflict."));
            rows.push_back(modsAction("Find a mod...", [] {
                beforeForm();
                d::findForm();
            }, d::searchText(), "Matches the name, folder, author, kinds and the things a mod changes."));
            if (!d::searchText().empty())
                rows.push_back(modsAction("Clear the search", [] { d::clearFind(); }, "", "Show every mod again."));
            if (!l.error.empty())
                rows.push_back(modsInfo("Mods", "not loaded", l.error));
            listAt = static_cast<int>(rows.size());
            for (const d::Mod &m : l.mods)
                if (d::modMatches(m, g_chipKind, d::searchText()))
                    rows.push_back(modListRow(m));
            if (l.mods.empty())
                rows.push_back(modsInfo("No mods yet", "", d::managed() ? "Put a mod (.zip, .7z, .rar or a folder) in the mods folder, then Install all (inbox)." : d::host().howToInstall));
            else if (static_cast<int>(rows.size()) == listAt)
                rows.push_back(modsInfo("No mod matches", "", "Choose All, or clear the search."));
        }

        // of a mod in the manager's folder: its place in the order, the name it shows
        void orderAndName(const d::Mod &m, std::vector<Row> &rows)
        {
            const std::string folder = m.folder;
            Row r;
            r.kind = Row::Adjust;
            r.label = "Load order";
            r.value = std::to_string(m.priority);
            r.left = [folder] { d::moveInOrder(folder, -1); };
            r.right = [folder] { d::moveInOrder(folder, +1); };
            r.help = "Left loads it earlier (wins less), Right later (wins more). Only matters where two mods change the same file.";
            rows.push_back(std::move(r));
            rows.push_back(modsAction("Rename...", [folder] {
                beforeForm();
                d::renameForm(folder);
            }, "", tagged("Changes the name shown in the menus. The folder \"{0}\" keeps its name: load order, saves and scripts that name its path use it.", {folder})));
        }

        void modRows(const std::string &folder, std::vector<Row> &rows)
        {
            const d::Mod *found = d::modByFolder(folder);
            if (!found)
            {
                rows.push_back(modsInfo("This mod is gone", "", "It was removed or renamed in the mods folder. Go back to the list."));
                return;
            }
            const d::Mod m = *found;
            Row sw;
            sw.kind = Row::Toggle;
            sw.label = m.title;
            sw.longName = true;
            sw.on = m.on;
            sw.value = m.on ? "on" : "off";
            sw.sub = d::whyLine(m);
            sw.wholeSub = true;
            sw.marks.push_back({d::chipWord(m), m.on ? d::tone(m) : 0});
            if (d::needsRestart(m.folder))
                sw.marks.push_back({TR_NOOP("RESTART"), 5});
            sw.enter = sw.left = sw.right = [folder, on = m.on] { d::switchMod(folder, !on); };
            sw.help = modText(m);
            rows.push_back(std::move(sw));
            {
                Row r = modsInfo("What it changes", "", tagged("{0}", {d::modLine(m)}));
                r.sub = d::modLine(m);
                rows.push_back(std::move(r));
            }
            if (const std::string applied = d::startReport(m); !applied.empty())
            {
                Row r = modsInfo("At this start", "", applied);
                r.sub = applied.substr(0, applied.find('\n'));
                r.wholeSub = true;
                rows.push_back(std::move(r));
            }
            else
                rows.push_back(modsInfo("At this start", m.on ? "not loaded" : "off", m.on ? "The game started before this mod was switched on or installed: it is taken at the next start." : "This mod is switched off."));
            if (m.own && d::managed()) // [bully] the game's own content (Host::own): it lies under every mod, has no folder here and no load order
            {
                if (!m.version.empty())
                    rows.push_back(modsInfo("Version", m.version, tagged("Version: {0}", {m.version})));
                rows.push_back(modsInfo("Where it is", "", "It is not in the mods folder: the launcher keeps it in the game's data folder. Mods win over it. The launcher's Mods page can export it for your other devices."));
                return;
            }
            // who wins: the mod loaded later (a higher priority, then the later folder name)
            if (m.conflicts.empty())
                rows.push_back(modsInfo("Conflicts", "none", "No other enabled mod changes the same game files."));
            for (const std::string &other : m.conflicts)
            {
                const d::Mod *o = d::modByFolder(other);
                const bool wins = o && d::winsOver(m, *o);
                Row r = modsInfo(o ? o->title : other, wins ? "wins" : "loses",
                             tagged(d::managed() ? "Both change files of the same name ({0} files in all)." : "Both change the same things of the game ({0} in all).", {std::to_string(m.conflictFiles)}) + "\n" +
                                 tagged("{0} wins: it loads later.", {wins ? m.title : (o ? o->title : other)}) + "\n\n" + lastWins());
                r.longName = true;
                r.marks.push_back({wins ? TR_NOOP("WINS") : TR_NOOP("LOSES"), wins ? 2 : 3});
                rows.push_back(std::move(r));
            }
            if (d::managed())
                orderAndName(m, rows);
            rows.push_back(modsAction("Open its folder", [folder] { d::showModFolder(folder); }, "", "Shows this mod's folder in your file browser (on a phone: its path)."));
            {
                Row r = modsInfo("Folder", "", tagged("The mod's folder in the mods folder: {0}", {folder}) + (d::managed() ? "\n\n" + tagged("Rename changes only the shown name.", {}) : std::string()));
                r.sub = folder;
                rows.push_back(std::move(r));
            }
        }

        void conflictRows(std::vector<Row> &rows)
        {
            bool any = false;
            for (const d::Mod &m : d::modList().mods)
                for (const std::string &other : m.conflicts)
                {
                    const d::Mod *o = d::modByFolder(other);
                    if (!o || !d::winsOver(m, *o)) // each pair once, at its winner
                        continue;
                    any = true;
                    Row r = modsInfo(m.title + "  /  " + o->title, "", tagged("{0} wins over {1}", {m.title, o->title}) + "\n\n" +
                                                                      lastWins());
                    r.longName = true;
                    r.sub = tagged("{0} wins", {m.title});
                    r.wholeSub = true;
                    rows.push_back(std::move(r));
                }
            if (!any)
                rows.push_back(modsInfo("No conflicts", "", "No two enabled mods change the same game file."));
        }

        void orderRows(std::vector<Row> &rows)
        {
            std::vector<const d::Mod *> order;
            for (const d::Mod &m : d::modList().mods)
                if (!m.own) // [bully] the game's own content lies under every mod (Host::own)
                    order.push_back(&m);
            std::sort(order.begin(), order.end(), [](const d::Mod *a, const d::Mod *b) { return d::winsOver(*b, *a); }); // the first loads first
            for (const d::Mod *m : order)
            {
                Row r;
                r.kind = Row::Adjust;
                r.label = m->title;
                r.longName = true;
                r.value = std::to_string(m->priority);
                const std::string f = m->folder;
                r.left = [f] { d::moveInOrder(f, -1); };
                r.right = [f] { d::moveInOrder(f, +1); };
                r.enabled = m->on;
                r.help = modText(*m) + "\n" + tagged("Left loads it earlier, Right later. Later wins on the same file.", {});
                rows.push_back(std::move(r));
            }
            if (order.empty())
                rows.push_back(modsInfo("No mods", ""));
        }

        void scriptRows(std::vector<Row> &rows)
        {
            const Host &h = d::host();
            const std::vector<Script> all = h.scripts ? h.scripts() : std::vector<Script>();
            size_t running = 0;
            for (const Script &s : all)
                running += s.running ? 1u : 0u;
            rows.push_back(modsInfo("Scripts", tagged("{0} running", {std::to_string(running)}),
                                tagged("{0} script collections in the enabled mods, {1} running.", {std::to_string(all.size()), std::to_string(running)}) + "\n\n" +
                                    tagged("A collection is a folder with main.lua. A stopped one starts again when a game is loaded.", {})));
            if (h.restartScripts)
                rows.push_back(modsAction(TR_NOOP("Restart all scripts"), [] { d::host().restartScripts(); }, "",
                                      "Stops every collection and starts it again, as the game did at its start. A changed file is read at the next start."));
            if (h.runScript)
                rows.push_back(modsAction("Stop all running scripts", [all] {
                    for (const Script &s : all)
                        if (s.running)
                            d::host().runScript(s.id, false);
                }, std::to_string(running), "Stops every running collection. Switch one on again to start it."));
            for (const Script &s : all)
            {
                Row r;
                r.kind = Row::Toggle;
                r.label = s.name;
                r.longName = true;
                r.on = s.running;
                r.value = s.running ? "running" : "stopped";
                r.sub = tagged("Mod: {0}", {s.mod}) + (s.note.empty() ? "" : "  -  " + s.note);
                const int id = s.id;
                const bool on = s.running;
                if (h.runScript)
                    r.enter = r.left = r.right = [id, on] { d::host().runScript(id, !on); };
                r.help = s.name + "\n" + tagged(on ? "Running" : "Stopped", {}) + "\n" + tagged("Mod: {0}", {s.mod}) + (s.note.empty() ? "" : "\n" + s.note) + "\n\n" +
                         tagged(on ? "Switch it off to stop it." : "Switch it on to start it.", {});
                rows.push_back(std::move(r));
            }
            if (all.empty())
                rows.push_back(modsInfo("No scripts", "", "No script collections in the enabled mods. Install a mod with scripts from the Mods tab."));
        }

        class Pages final : public ui::tabmenu::Model
        {
        public:
            bool isOpen() const override { return ui::tabmenu::nav().open(); }
            void close() override { leaveMenu(); }
            void reset() override
            {
                g_pages.clear();
                const bool scripts = ui::tabmenu::nav().tab() == "scripts";
                g_pages.push_back({scripts ? Kind::Scripts : Kind::Home, {}, scripts ? "Scripts" : "Mods", {}});
                d::modListChanged(); // the tab opened: read the folder again
            }
            size_t depth() const override { return g_pages.size(); }
            ui::tabmenu::Cursor &cursor() override { return g_pages.back().place; }
            void pop() override
            {
                if (g_pages.size() > 1)
                    g_pages.pop_back();
            }
            void rows(std::vector<Row> &out) override
            {
                d::takeFinished();
                out.clear();
                m_listAt = 0;
                const Page p = g_pages.back();
                switch (p.kind)
                {
                case Kind::Home: homeRows(out, m_listAt); break;
                case Kind::Mod: modRows(p.folder, out); break;
                case Kind::Conflicts: conflictRows(out); break;
                case Kind::Order: orderRows(out); break;
                case Kind::Scripts: scriptRows(out); break;
                }
            }
            std::string help(const Row &row) override { return row.help; }
            std::string path() override { return ui::tabmenu::pagePath(g_pages); }
            std::string pageKey() override
            {
                return sa_str::fmt("/mods/%d/%d", static_cast<int>(g_pages.size()), static_cast<int>(g_pages.back().kind));
            }
            bool home() const { return g_pages.back().kind == Kind::Home; }
            int chipCount() override { return home() ? static_cast<int>(d::kindChips().size()) : 0; }
            int chip() override
            {
                const std::vector<d::Chip> cs = d::kindChips();
                for (size_t i = 0; i < cs.size(); ++i)
                    if (cs[i].kind == g_chipKind)
                        return static_cast<int>(i);
                g_chipKind.clear(); // its last mod went
                return 0;
            }
            std::string chipName(int i) override
            {
                const std::vector<d::Chip> cs = d::kindChips();
                return i >= 0 && i < static_cast<int>(cs.size()) ? d::kindChipName(cs[static_cast<size_t>(i)]) : std::string();
            }
            void chooseChip(int i) override
            {
                const std::vector<d::Chip> cs = d::kindChips();
                const int n = static_cast<int>(cs.size());
                if (n)
                    g_chipKind = cs[static_cast<size_t>((i % n + n) % n)].kind;
            }
            bool chipsLeaveArrows() override { return true; } // Left / Right flip a mod's switch; T and Triangle change the chip
            int rowAfterChip(const std::vector<Row> &) override { return m_listAt; }

        private:
            int m_listAt = 0;
        } g_model;
    }

    void install(Host host)
    {
        d::useHost(std::move(host));
        installCardsCommand(); // `modbay open|close|state|sel N|toggle|chip N`: the card view from a test run (mod_cards.cpp)
    }

    std::vector<ui::unified::Tab> modTabs()
    {
        std::vector<ui::unified::Tab> t;
        t.push_back({"mods", TR_NOOP("Mods"), "Add-ons",
                     d::managed() ? TR_NOOP("The mods folder: switch mods on and off, install, see conflicts and the load order. Changes apply at the next start.")
                                  : TR_NOOP("The mods of this game: switch them on and off, see what each did at the start and which change the same things. Changes apply at the next start."), "",
                     ui::unified::TabKind::Page, {}});
        if (d::host().scripts)
            t.push_back({"scripts", TR_NOOP("Scripts"), "Add-ons", TR_NOOP("Script collections of the enabled mods: which run, start and stop them, restart them all."), "",
                         ui::unified::TabKind::Page, {}});
        return t;
    }
    bool ownsTab(const std::string &tab) { return tab == "mods" || tab == "scripts"; }
    ui::tabmenu::Model &tabModel() { return g_model; }
}
