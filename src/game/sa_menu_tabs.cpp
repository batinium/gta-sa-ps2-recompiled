// See sa_menu_tabs.h.
#include "game/sa_menu_tabs.h"
#include "util/env.h" // sa_env::rawValue
#include "util/str.h" // sa_util::lower

#include "game/sa_cleo.h"
#include "game/sa_modkeys.h"
#include "game/sa_modmgr.h"
#include "game/sa_modmgr_catalog.h"
#include "game/sa_modmgr_detail.h"
#include "game/sa_modmgr_group.h"
#include "game/sa_modmgr_meta.h"
#include "game/sa_modmgr_view.h"
#include "game/sa_modprofiles.h"
#include "game/sa_modsettings_host.h"
#include "game/sa_mods.h"
#include "game/sa_trainer.h"
#include "platform/platform.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "util/settings_rows.h"
#include "ui/prompts.h"
#include "ui/prompts_menus.h"
#include "ui/menu_fit.h"
#include "ui/text_form.h"
#include "ui/unified_nav.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>

namespace gtasa::menu
{
    namespace
    {
        using Disc = mods::ModDisc;
        namespace detail = modmgr::detail;
        std::function<void()> g_close;

        // The rows are built every frame (twice): the data they show is cached and refreshed twice a second, and right after
        // one of the menu's own actions.
        struct Cache
        {
            std::chrono::steady_clock::time_point at{};
            bool valid = false;
            std::vector<Disc::ModReport> reports;
            std::vector<modmgr::Card> cards;
            modprofiles::Overview profiles; // the profiles and snapshots (mods_meta.json beside the mods folder)
            std::vector<modmgr::group::Pack> packs; // mods that came from one install (pack= in mod.ini): one group row each
            std::vector<Disc::Conflict> conflicts;
            bool restart = false;
            uint64_t gen = 0; // the loader's scan these reports are from
            modmgr::view::RowStats stats; // conflict counts per mod (status marks)
            std::vector<cleo::MenuItem> scripts;
            std::vector<std::string> running;
        } g_c;

        int g_modCat = -1; // the Mods tab's category chip: -1 = All, else a modmgr::meta::Category index

        void refresh(bool force = false)
        {
            const auto now = std::chrono::steady_clock::now();
            if (!force && g_c.valid && now - g_c.at < std::chrono::milliseconds(500))
                return;
            g_c.at = now;
            g_c.valid = true;
            g_c.reports.clear();
            g_c.cards.clear();
            g_c.packs.clear();
            g_c.profiles = {};
            g_c.conflicts.clear();
            if (Disc *m = mods::current())
            {
                g_c.reports = m->reports();
                g_c.conflicts = m->conflicts();
                g_c.restart = m->restartNeeded();
                g_c.gen = m->generation();
                for (const Disc::ModReport &r : g_c.reports)
                    g_c.cards.push_back(modmgr::makeCard(r));
                g_c.packs = modmgr::group::packs(g_c.cards);
                g_c.profiles = modprofiles::overview(m->root());
                g_c.stats = modmgr::view::rowStats(g_c.conflicts);
                if (!g_c.restart)
                    modmgr::view::clearRestartNotes();
            }
            else
                g_c.stats.clear();
            g_c.scripts.clear();
            g_c.running.clear();
            if (cleo::enabled())
            {
                g_c.scripts = cleo::menuItems();
                g_c.running = cleo::runningScripts();
            }
        }

        using sa_util::lower; // std::tolower byte by byte (util/str.h)
        void closeMenu()
        {
            if (g_close)
                g_close();
        }
        Row action(const char *label, std::function<void()> f, std::string value = "", std::string help = "")
        {
            Row r;
            r.kind = Row::Item;
            r.label = label;
            r.value = std::move(value);
            r.enter = std::move(f);
            r.help = std::move(help);
            return r;
        }
        Row info(const char *label, std::string value, std::string help = "")
        {
            Row r;
            r.kind = Row::Info;
            r.label = label;
            r.value = std::move(value);
            r.help = std::move(help);
            return r;
        }
        Row page(const char *label, int pageId, std::string value = "", std::string help = "")
        {
            Row r;
            r.kind = Row::Sub;
            r.label = label;
            r.value = std::move(value);
            r.page = pageId;
            r.help = std::move(help);
            return r;
        }

        Row modSubRow(const char *label, int pageId, int arg, std::string value, std::string help)
        {
            Row r = page(label, pageId, std::move(value), std::move(help));
            r.arg = arg;
            return r;
        }

        // the description of one mod: who made it, what it is, what the loader did, what it replaces and who it fights with
        std::string modHelp(const modmgr::Card &c)
        {
            std::string h = c.name + (c.name != c.folder ? "  (folder " + c.folder + ")" : "") + "\n\n"; // the whole name: rows cut long ones with "..."
            if (!c.author.empty() || !c.version.empty())
                h += (c.author.empty() ? "" : "By " + c.author) + (c.version.empty() ? "" : (c.author.empty() ? "" : ", ") + std::string("version ") + c.version) + "\n";
            if (!c.description.empty())
                h += c.description + "\n";
            if (!c.summary.empty() && c.summary != c.description)
                h += "\nWhat it changes: " + c.summary + "\n";
            h += std::string("\nType: ") + modmgr::categoryName(c.category) + (c.planned ? " (not usable yet)" : "") + "\n";
            {
                // [sa] the launcher's categories (sa_modmgr_meta.h), the same words as the Mod Bay card page's chips
                std::string cl;
                for (modmgr::meta::Category k : c.cats.all())
                    cl += (cl.empty() ? "" : ", ") + std::string(modmgr::meta::categoryLabel(k));
                if (!cl.empty() && modmgr::view::newUi())
                    h += "Category: " + cl + "\n";
            }
            h += "Status: " + (c.badgeText.empty() ? std::string(c.enabled ? "on" : "off") : c.badgeText) + "\n";
            h += "Files in use: " + std::to_string(c.activeFiles) + " of " + std::to_string(c.totalFiles) + "\n";
            h += "Priority: " + std::to_string(c.priority) + " (a higher one wins a conflict)\n";
            if (!c.replaces.empty())
            {
                h += "\nReplaces:\n";
                size_t n = 0;
                for (const modmgr::Replace &r : c.replaces)
                {
                    if (++n > 6)
                    {
                        h += "  and " + std::to_string(c.replaces.size() - 6) + " more\n";
                        break;
                    }
                    h += "  " + r.text + "\n";
                }
            }
            int fights = 0;
            for (const Disc::Conflict &cf : g_c.conflicts)
                if (cf.winner == c.folder || std::find(cf.losers.begin(), cf.losers.end(), c.folder) != cf.losers.end())
                    ++fights;
            if (fights)
                h += "\nConflicts: " + std::to_string(fights) + " file(s) shared with another mod (Conflicts page).\n";
            if (g_c.restart)
                h += "\nData files changed since start: restart to use them.\n";
            return h;
        }

        void toggleMod(const std::string &folder, bool on)
        {
            Disc *m = mods::current();
            if (!m || !m->setEnabled(folder, !on))
                return;
            const bool hadData = m->modNeedsRestart(folder); // [sa] counted before the rescan: a data mod switched off still needs the restart
            m->reload();
            const bool restart = m->restartNeeded() && (hadData || m->modNeedsRestart(folder));
            if (restart)
            {
                modmgr::noteRestartChange();
                modmgr::view::noteRestart(folder);
            }
            trainer::showToast(folder + (on ? " switched off" : " switched on") +
                               (restart ? ": data files apply at the next start" : ""));
            refresh(true);
        }
        void movePriority(const std::string &folder, int dir)
        {
            Disc *m = mods::current();
            if (!m)
                return;
            if (!m->movePriority(folder, dir))
            {
                trainer::showToast(folder + (dir > 0 ? " already loads last (wins every conflict)" : " already loads first"));
                return;
            }
            m->reload();
            trainer::showToast(folder + (dir > 0 ? ": priority raised" : ": priority lowered"));
            refresh(true);
        }

        // ---- one mod's detail (sa_modmgr_detail.h), built once per scan ----
        std::map<std::string, detail::ModDetail> g_det;
        uint64_t g_detGen = 0;
        std::string g_detailMod; // the folder of the mod whose pages are open (set by the row that opens them)
        std::string g_find;      // the Mods list's search text ("" = none)

        bool resolveNamed(const std::string &leaf, detail::Named &o)
        {
            modmgr::Thing t;
            if (!modmgr::resolveModelFile(leaf, t))
                return false;
            o = {t.kind, t.name, t.id};
            return true;
        }
        const Disc::ModReport *reportOf(const std::string &folder)
        {
            for (const Disc::ModReport &r : g_c.reports)
                if (r.name == folder)
                    return &r;
            return nullptr;
        }
        const modmgr::Card *cardOf(const std::string &folder)
        {
            for (const modmgr::Card &c : g_c.cards)
                if (c.folder == folder)
                    return &c;
            return nullptr;
        }
        const detail::ModDetail &detailOf(const std::string &folder)
        {
            static const detail::ModDetail none;
            if (g_c.gen != g_detGen)
            {
                g_det.clear();
                g_detGen = g_c.gen;
            }
            if (const auto it = g_det.find(folder); it != g_det.end())
                return it->second;
            if (const Disc::ModReport *r = reportOf(folder))
                return g_det.emplace(folder, detail::buildDetail(*r, g_c.conflicts, resolveNamed)).first->second;
            return none;
        }
        // names of a group, "Cadrona, Infernus, +4 more"
        std::string namesOf(const detail::Group &g, size_t max)
        {
            std::string s;
            size_t n = 0;
            for (const detail::Item &it : g.items)
            {
                if (n++ >= max)
                {
                    s += ", +" + std::to_string(g.items.size() - max) + " more";
                    break;
                }
                s += (s.empty() ? "" : ", ") + it.name;
            }
            return s;
        }
        // [sa] why the CLEO script `file` (leaf name) of this mod stopped, "" when it did not
        std::string cleoStopReason(const std::string &folder, const std::string &file)
        {
            const std::string mod = sa_util::lower(folder) + "/", leaf = sa_util::lower(file);
            for (const std::string &s : cleo::stoppedScripts())
            {
                const size_t colon = s.find(": ");
                if (colon != std::string::npos && s.compare(0, mod.size(), mod) == 0 && sa_util::leafName(s.substr(0, colon)) == leaf)
                    return s.substr(colon + 2);
            }
            return "";
        }
        // the plain "what it does" text: the description panel of the row and of the page
        std::string doesText(const modmgr::Card &c, const detail::ModDetail &d)
        {
            std::string h;
            h += d.summary.empty() ? "Nothing in this mod can change the game here.\n" : "Changes: " + d.summary + ".\n";
            for (const detail::Group &g : d.groups)
                h += "\n" + std::string(detail::kindLabel(g.kind)) + " (" + std::to_string(g.items.size()) + "): " + namesOf(g, 12) + "\n";
            for (const detail::Group &g : d.groups)
                if (g.kind == detail::Kind::Cleo)
                    for (const detail::Item &it : g.items)
                        if (const std::string why = cleoStopReason(c.folder, it.name); !why.empty())
                            h += "\nSTOPPED: " + it.name + " does not run here: " + why + "\n";
            if (d.notUsed)
                h += "\n" + std::to_string(d.notUsed) + " thing(s) are left out by the loader (the mod's switch row says why).\n";
            if (d.pcOnly)
                h += std::to_string(d.pcOnly) + " PC code / CLEO data file(s) are not installed. PC plug-ins (.asi / .dll) are Windows code and cannot run on this PS2 version.\n";
            if (d.wins || d.loses)
                h += "\nConflicts: wins " + std::to_string(d.wins) + ", loses " + std::to_string(d.loses) + " (the Conflicts row lists them).\n";
            bool data = false;
            if (const Disc::ModReport *r = reportOf(c.folder))
                for (const Disc::FileReport &f : r->entries)
                    if (f.restart && (f.status == Disc::FileStatus::Loaded || f.status == Disc::FileStatus::Merged))
                        data = true;
            h += data ? "\nNeeds a restart for its data files and new model ids; the rest applies at once.\n" : "\nNo restart needed.\n";
            return h;
        }
        std::string whyText(const modmgr::Card &c)
        {
            std::string h = c.verdict.chip + ": " + c.verdict.headline + "\n";
            for (const modmgr::Why &w : c.verdict.why)
            {
                h += "\n" + std::string(modmgr::groupTitle(w.group)) + ": " + w.text;
                if (const std::string ex = modmgr::whyExamples(w); !ex.empty())
                    h += " (" + ex + ")";
            }
            return h + "\n";
        }
        // the row line of a mod in the list: counts by kind, the author after it
        std::string rowLine(const modmgr::Card &c, const detail::ModDetail &d)
        {
            std::string l = d.summary.empty() ? std::string("changes nothing here") : d.summary;
            if (!c.author.empty())
                l += "  -  " + c.author;
            return l;
        }

        // a text form over the game; the menu closes while it is up and comes back on the Mods tab after it
        void showForm(ui::textform::Form f)
        {
            f.onClose = [] { trainer::openTab("mods"); };
            closeMenu();
            ui::textform::openForm(std::move(f));
        }
        void saveMetaFields(const std::string &folder, const std::vector<std::pair<std::string, std::string>> &fields)
        {
            Disc *m = mods::current();
            const Disc::ModReport *r = reportOf(folder);
            if (!m || !r)
                return;
            if (fields.empty())
            {
                trainer::showToast("Nothing changed.");
                return;
            }
            std::string why;
            if (!modmgr::meta::saveMeta(r->dir, fields, why))
            {
                trainer::showToast("Could not save: " + why);
                return;
            }
            m->reload();
            refresh(true);
            trainer::showToast(folder + ": saved to its mod.ini. The folder keeps its name.");
        }
        // Rename: the title shown in the menus only. The folder is the mod's identity (load order, saves, scripts that name its path).
        void renameMod(const std::string &folder)
        {
            const modmgr::Card *c = cardOf(folder);
            if (!c)
                return;
            ui::textform::Form f;
            f.title = "RENAME MOD";
            f.note = "Changes the name shown in the menus. The folder \"" + folder + "\" keeps its name: load order, saves and scripts use it. Clear the field to get the automatic name back.";
            f.fields.push_back({"Name", c->name, 80, false});
            const std::string was = c->name;
            f.onSave = [folder, was](const std::vector<std::string> &v) {
                std::vector<std::pair<std::string, std::string>> fields;
                if (v[0] != was)
                    fields.emplace_back("name", v[0]);
                saveMetaFields(folder, fields);
            };
            showForm(std::move(f));
        }
        void editInfo(const std::string &folder)
        {
            const modmgr::Card *c = cardOf(folder);
            if (!c)
                return;
            ui::textform::Form f;
            f.title = "EDIT MOD INFO";
            f.note = "Only the shown text changes. Clear a field to get it back.";
            f.fields.push_back({"Name", c->name, 80, false});
            f.fields.push_back({"Author", c->author, 80, false});
            f.fields.push_back({"Description", c->description, 500, true});
            const std::vector<std::string> was = {c->name, c->author, c->description};
            f.onSave = [folder, was](const std::vector<std::string> &v) {
                static const char *const keys[3] = {"name", "author", "description"};
                std::vector<std::pair<std::string, std::string>> fields;
                for (size_t i = 0; i < 3; ++i)
                    if (v[i] != was[i])
                        fields.emplace_back(keys[i], v[i]);
                saveMetaFields(folder, fields);
            };
            showForm(std::move(f));
        }
        void findModForm()
        {
            ui::textform::Form f;
            f.title = "FIND A MOD";
            f.note = "Matches the name, folder, author, kinds and the things a mod changes. Clear the field to show every mod.";
            f.fields.push_back({"Search", g_find, 40, false});
            f.saveLabel = "Find";
            f.onSave = [](const std::vector<std::string> &v) { g_find = v[0]; };
            showForm(std::move(f));
        }
        void installFromPath()
        {
            ui::textform::Form f;
            f.title = "INSTALL FROM A PATH";
            f.note = "A .zip, .7z, .rar or a folder on this device. A leading ~ is your home folder.";
            f.fields.push_back({"Path", "", 400, false});
            f.saveLabel = "Install";
            f.onSave = [](const std::vector<std::string> &v) {
                std::string path = v[0];
                while (!path.empty() && std::isspace(static_cast<unsigned char>(path.back())))
                    path.pop_back();
                if (path.size() >= 2 && (path.front() == '\'' || path.front() == '"') && path.back() == path.front())
                    path = path.substr(1, path.size() - 2);
                if (!path.empty() && path[0] == '~')
                    if (const char *home = sa_env::rawValue("HOME"))
                        path = std::string(home) + path.substr(1);
                if (!path.empty())
                    modmgr::queueDrop(path, false, std::string());
            };
            showForm(std::move(f));
        }
        void toggleScriptAccess(const std::string &folder)
        {
            Disc *m = mods::current();
            const Disc::ModReport *r = reportOf(folder);
            if (!m || !r || r->wants.empty())
                return;
            const std::string perm = r->wants.front();
            const bool on = std::find(r->allowed.begin(), r->allowed.end(), perm) != r->allowed.end();
            if (!m->setPermission(folder, perm, !on))
                return;
            m->reload();
            cleo::requestReload();
            refresh(true);
            trainer::showToast(folder + (on ? ": script access revoked" : ": script access allowed, scripts restarted"));
        }

        // ---- profiles (sa_modprofiles.h): the sets of mods that are on, in tools/mod_profiles.py's file ----
        std::string g_profile;            // the profile whose page is open
        std::string g_armedDelete;        // the profile whose "Delete" was pressed once
        std::string g_prevKey;            // the cached preview of "Switch to it": profile + scan
        modprofiles::Outcome g_prev;
        std::filesystem::path modsRoot()
        {
            Disc *m = mods::current();
            return m ? m->root() : std::filesystem::path();
        }
        // what switching to `name` would change (the preview reads files: asked once per scan, not every frame)
        const modprofiles::Outcome &previewOf(const std::string &name)
        {
            const std::string key = name + "|" + std::to_string(g_c.gen) + "|" + g_c.profiles.active;
            if (key != g_prevKey)
            {
                g_prevKey = key;
                g_prev = modprofiles::preview(modsRoot(), name);
            }
            return g_prev;
        }
        void profileDone(const std::string &text)
        {
            g_prevKey.clear();
            g_armedDelete.clear();
            trainer::showToast(text);
            refresh(true);
        }
        std::string withRestart(const std::string &text, int restarts)
        {
            return text + (restarts ? ": data files apply at the next start" : "");
        }
        void switchProfile(const std::string &name)
        {
            const modprofiles::Outcome pv = modprofiles::preview(modsRoot(), name);
            if (!pv.ok)
                return profileDone(pv.message);
            modprofiles::Outcome o;
            const int restarts = modmgr::rescanAfterWrite(pv.folders, [&] { o = modprofiles::switchTo(modsRoot(), name); });
            profileDone(withRestart(o.message, o.ok ? restarts : 0));
        }
        void restoreSwitches(const std::string &id)
        {
            const modprofiles::Outcome pv = modprofiles::restoreSnapshot(modsRoot(), id, true);
            if (!pv.ok)
                return profileDone(pv.message);
            modprofiles::Outcome o;
            const int restarts = modmgr::rescanAfterWrite(pv.folders, [&] { o = modprofiles::restoreSnapshot(modsRoot(), id, false); });
            profileDone(withRestart(o.message, o.ok ? restarts : 0));
        }
        // the name form: a new profile of the mods that are on now, or a new name for one
        void profileNameForm(const std::string &oldName)
        {
            ui::textform::Form f;
            const bool isNew = oldName.empty();
            f.title = isNew ? "NEW PROFILE" : "RENAME PROFILE";
            f.note = isNew ? "Saves which mods are on, and their order, as a profile."
                           : "Changes the profile's name only. The mods are not touched.";
            f.fields.push_back({"Name", isNew ? "Profile " + std::to_string(g_c.profiles.profiles.size() + 1) : oldName, 80, false});
            f.saveLabel = isNew ? "Save profile" : "Rename";
            f.onSave = [oldName](const std::vector<std::string> &v) {
                const modprofiles::Outcome o = oldName.empty() ? modprofiles::createFromCurrent(modsRoot(), v[0]) : modprofiles::renameProfile(modsRoot(), oldName, v[0]);
                if (o.ok && !oldName.empty())
                    g_profile = v[0];
                profileDone(o.message);
            };
            showForm(std::move(f));
        }
        std::string profileNames()
        {
            std::string n;
            for (const modprofiles::ProfileInfo &p : g_c.profiles.profiles)
                n += (n.empty() ? "" : ", ") + p.name;
            return n.empty() ? "none yet" : n;
        }
        // the home page's row
        Row profileHomeRow()
        {
            const modprofiles::Overview &o = g_c.profiles;
            Row r = page("Profile", kModsProfiles, o.profiles.empty() ? "none yet" : std::to_string(o.profiles.size()),
                         "A profile is a saved set of mods that are on, with their order. Profiles: " + profileNames() + ".");
            r.label = "Profile: " + (o.active.empty() ? std::string("none") : o.active);
            r.longName = true;
            r.sub = o.active.empty() ? "switch, save or restore a set of mods" : "active profile; open to switch, save, rename or restore";
            return r;
        }
        void profilesPage(std::vector<Row> &rows)
        {
            const modprofiles::Overview &o = g_c.profiles;
            if (!o.usable)
            {
                rows.push_back(info("Profiles", "no mods folder", "There is no mods folder to keep profiles for."));
                return;
            }
            if (!o.writable || !o.warning.empty())
                rows.push_back(info(o.writable ? "Note" : "Read only", "", o.warning.empty() ? "mods_meta.json was written by a newer version: profiles can be read, not changed." : o.warning));
            if (o.writable)
                rows.push_back(action("Save the mods that are on as a new profile...", [] { profileNameForm(""); }, "", "Names the mods that are on now (and their load order) as a profile, and makes it the active one."));
            for (size_t i = 0; i < o.profiles.size(); ++i)
            {
                const modprofiles::ProfileInfo &p = o.profiles[i];
                const std::string name = p.name;
                Row r = modSubRow("", kModsProfile, 0, p.active ? "active" : std::to_string(p.mods) + " mods",
                                  p.name + "\n\n" + std::to_string(p.mods) + " mods on" + (p.missing ? ", " + std::to_string(p.missing) + " of its mods are not installed here" : "") + ".\nUpdated " + p.updated + ".\n\nOpen it to switch to it, save the mods that are on into it, rename or delete it.");
                r.label = p.name;
                r.longName = true;
                r.sub = std::to_string(p.mods) + " mods  -  updated " + p.updated;
                if (p.active)
                    r.marks.push_back({"ACTIVE", static_cast<int>(modmgr::view::Tone::Green)});
                if (p.missing)
                    r.marks.push_back({std::to_string(p.missing) + " MISSING", static_cast<int>(modmgr::view::Tone::Amber)});
                r.stripe = p.active ? static_cast<int>(modmgr::view::Tone::Green) : -1;
                r.enter = [name] { g_profile = name; g_armedDelete.clear(); };
                rows.push_back(std::move(r));
            }
            if (o.profiles.empty())
                rows.push_back(info("No profiles yet", "", "Turn on the mods you want, then \"Save the mods that are on as a new profile\"."));
            rows.push_back(modSubRow("Restore a snapshot", kModsSnapshots, 0, std::to_string(o.snapshots.size()),
                                     "The game keeps the last 20 sets of switches, so a change can be undone."));
        }
        void profilePage(std::vector<Row> &rows)
        {
            const modprofiles::Overview &o = g_c.profiles;
            const auto it = std::find_if(o.profiles.begin(), o.profiles.end(), [](const modprofiles::ProfileInfo &p) { return p.name == g_profile; });
            if (it == o.profiles.end())
            {
                rows.push_back(info("This profile is gone", "", "It was deleted or renamed. Go back to the list."));
                return;
            }
            const std::string name = it->name;
            {
                Row r = info("Profile", it->active ? "active" : "", name + "\n\n" + std::to_string(it->mods) + " mods on" + (it->missing ? ", " + std::to_string(it->missing) + " of its mods are not installed here" : "") + ".\nUpdated " + it->updated + ".");
                r.sub = std::to_string(it->mods) + " mods  -  updated " + it->updated;
                r.longName = true;
                rows.push_back(std::move(r));
            }
            if (!o.writable)
            {
                rows.push_back(info("Read only", "", o.warning.empty() ? "mods_meta.json was written by a newer version: nothing here can be changed." : o.warning));
                return;
            }
            const modprofiles::Outcome &pv = previewOf(name);
            rows.push_back(action("Switch to it", [name] { switchProfile(name); }, pv.ok ? modprofiles::changeText(pv) : "",
                                  pv.ok ? "Turns this profile's mods on and every other mod off, in its load order: " + modprofiles::changeText(pv) +
                                              ". Data files apply at the next start."
                                        : pv.message));
            rows.push_back(action("Save the mods that are on into it", [name] {
                const modprofiles::Outcome r = modprofiles::saveCurrent(modsRoot(), name);
                profileDone(r.message);
            }, "", "Replaces this profile's mods and load order with what is on now."));
            rows.push_back(action("Rename...", [name] { profileNameForm(name); }, "", "Changes the profile's name only. The mods are not touched."));
            if (g_armedDelete == name)
            {
                Row r = action("Press again to delete it", [name] {
                    const modprofiles::Outcome r2 = modprofiles::deleteProfile(modsRoot(), name);
                    profileDone(r2.message);
                }, "", "Deletes the profile. The mods stay exactly as they are.");
                r.back = true; // the profile is gone: back to the list
                rows.push_back(std::move(r));
            }
            else
                rows.push_back(action("Delete", [name] { g_armedDelete = name; }, "", "Deletes the profile (asks once more). The mods stay exactly as they are."));
        }
        void snapshotsPage(std::vector<Row> &rows)
        {
            const modprofiles::Overview &o = g_c.profiles;
            if (o.snapshots.empty())
                rows.push_back(info("No snapshots yet", "", "A snapshot is taken before every profile switch."));
            for (const modprofiles::SnapshotInfo &sn : o.snapshots)
            {
                const std::string id = sn.id;
                Row r = action("", [id] { restoreSwitches(id); }, std::to_string(sn.mods) + " on",
                               sn.time + "\n" + sn.reason + "\n\nEnter restores the switches and order of that moment.");
                r.label = sn.time;
                r.sub = sn.reason;
                rows.push_back(std::move(r));
            }
        }

        // ---- one mod's own settings (sa_modsettings.h): rows built from what the mod declares ----
        namespace mset = modsettings;
        struct KeyCapture
        {
            std::string mod, key;
            bool armed = false; // the press that started it is let go
            std::chrono::steady_clock::time_point seen{};
        } g_cap;
        // The row of a Key setting waits for the next key press: Esc / Backspace / the arrows cancel (the menu may close too), Enter is the press
        // that started it. Polled while the page is built (every frame it is on screen); gives up when the page is not drawn for a second.
        void pollKeyCapture()
        {
            if (g_cap.mod.empty())
                return;
            const auto now = std::chrono::steady_clock::now();
            if (now - g_cap.seen > std::chrono::seconds(1))
                g_cap = {};
            g_cap.seen = now;
            if (g_cap.mod.empty())
                return;
            const auto pressed = [](int k) { return platform::keyPressed(k) || ps2control::keyPressed(k); };
            const auto down = [](int k) { return platform::keyDown(k) || ps2control::keyDown(k); };
            if (!g_cap.armed)
            {
                bool any = false;
                for (int k = 1; k < platform::KEY_COUNT && !any; ++k)
                    any = down(k);
                g_cap.armed = !any;
                return;
            }
            for (int k = 1; k < platform::KEY_COUNT; ++k)
            {
                if (!pressed(k))
                    continue;
                if (k == platform::KEY_ESCAPE || k == platform::KEY_BACKSPACE || k == platform::KEY_ENTER || k == platform::KEY_KP_ENTER || k == platform::KEY_UP || k == platform::KEY_DOWN ||
                    k == platform::KEY_LEFT || k == platform::KEY_RIGHT)
                {
                    g_cap = {};
                    return;
                }
                const std::string name = mset::host::canonKey(platform::keyName(k));
                if (name.empty())
                    continue;
                std::string why;
                const bool ok = mset::host::setValue(g_cap.mod, g_cap.key, name, why);
                trainer::showToast(ok ? g_cap.key + ": " + name + " (the Mod keys page shows clashes)" : "Not changed: " + why);
                g_cap = {};
                return;
            }
        }
        std::string settingHelp(const mset::host::Item &it)
        {
            const mset::Def &d = it.def;
            std::string h = d.label + (d.label != d.key ? "  (" + d.key + ")" : "") + "\n\n";
            if (!d.help.empty())
                h += d.help + "\n\n";
            h += std::string("Default: ") + mset::displayText(d, d.def);
            if (d.type == mset::Type::Number)
                h += "   Range: " + mset::numberText(d.min, d.step) + " to " + mset::numberText(d.max, d.step) + ", step " + mset::numberText(d.step, d.step);
            if (d.type == mset::Type::Choice)
            {
                h += "\nChoices: ";
                for (size_t i = 0; i < d.options.size(); ++i)
                    h += (i ? ", " : "") + d.options[i];
            }
            if (d.type == mset::Type::Key)
                h += "\nEnter, then press a key, or pick one with Left / Right.";
            h += d.mapped() ? "\n\nStored in the mod's own file " + d.file + " (" + d.iniKey + ")." : "";
            if (d.fromLua)
                h += " Declared by the mod's script.";
            return h;
        }
        Row settingRow(const std::string &mod, const mset::host::Item &it)
        {
            const mset::Def &d = it.def;
            const std::string key = d.key;
            Row r;
            r.label = d.label;
            r.longName = true;
            r.sub = d.help;
            r.help = settingHelp(it);
            r.value = mset::displayText(d, it.value);
            const auto set = [mod, key](const std::string &v) {
                std::string why;
                if (!mset::host::setValue(mod, key, v, why))
                    trainer::showToast("Not changed: " + why);
            };
            const auto step = [mod, key](int dir) {
                std::string why;
                if (!mset::host::stepSetting(mod, key, dir, why))
                    trainer::showToast("Not changed: " + why);
            };
            if (d.type == mset::Type::Toggle)
            {
                r.kind = Row::Toggle;
                r.on = it.value == "1";
                r.enter = r.left = r.right = [set, on = r.on] { set(on ? "0" : "1"); };
            }
            else
            {
                r.kind = Row::Adjust;
                r.left = [step] { step(-1); };
                r.right = [step] { step(+1); };
                if (d.type == mset::Type::Key)
                {
                    const bool waiting = g_cap.mod == mod && g_cap.key == key;
                    if (waiting)
                        r.value = "press a key...";
                    r.enter = [mod, key] { g_cap = {mod, key, false, std::chrono::steady_clock::now()}; };
                }
                else
                    r.enter = [step] { step(+1); };
            }
            if (it.value != d.def)
                r.marks.push_back({"CHANGED", static_cast<int>(modmgr::view::Tone::Teal)});
            return r;
        }
        void settingsPage(std::vector<Row> &rows)
        {
            const Disc::ModReport *rep = reportOf(g_detailMod);
            if (!rep)
            {
                rows.push_back(info("This mod is gone", "", "It was removed or renamed in the mods folder. Go back to the list."));
                return;
            }
            pollKeyCapture();
            const std::string mod = g_detailMod;
            const mset::host::ModSettings ms = mset::host::of(mod, rep->dir);
            for (const std::string &p : ms.problems)
                rows.push_back(info("Declaration problem", "", p + "\n\nSome of this mod's settings could not be read."));
            for (const mset::host::Item &it : ms.items)
                rows.push_back(settingRow(mod, it));
            if (ms.items.empty())
                rows.push_back(info("No settings", "", "This mod has no settings."));
            else
                rows.push_back(action("Restore the defaults", [mod] {
                    mset::host::resetAll(mod);
                    trainer::showToast("Settings: defaults restored");
                }, "", "Puts every setting of this mod back to its default."));
        }

        // ---- a pack: one group row for the mods of one install ----
        void togglePack(const modmgr::group::Pack &p)
        {
            const bool target = modmgr::group::flipTarget(p);
            std::vector<std::string> todo;
            for (const modmgr::Card &c : g_c.cards)
                if (std::find(p.folders.begin(), p.folders.end(), c.folder) != p.folders.end() && c.enabled != target)
                    todo.push_back(c.folder);
            trainer::showToast(p.name + ": " + modmgr::setManyEnabled(todo, target));
            refresh(true);
        }
        Row packRow(const modmgr::group::Pack &p, const modmgr::group::Entry &e)
        {
            const modmgr::group::Conflicts cf = modmgr::group::conflictsOf(p, g_c.conflicts);
            Row r;
            r.kind = Row::Toggle;
            r.label = p.name;
            r.longName = true;
            r.on = modmgr::group::groupOn(p);
            r.value = modmgr::group::onOffText(p);
            r.sub = (e.open ? "open  -  " : "") + modmgr::group::packSubLine(p) +
                    (e.matching != static_cast<int>(p.parts.size()) ? "  -  " + std::to_string(e.matching) + " of " + std::to_string(p.parts.size()) + " match" : "");
            for (const modmgr::view::Mark &m : modmgr::group::packMarks(p, cf))
                r.marks.push_back({m.text, static_cast<int>(m.tone)});
            r.stripe = p.on == 0 ? 0 : p.off == 0 ? static_cast<int>(modmgr::view::Tone::Green) : static_cast<int>(modmgr::view::Tone::Teal);
            const std::string key = p.key;
            r.open = [key] { modmgr::group::togglePackOpen(key); }; // Enter / a tap on the row / the chevron: open or close the group
            const modmgr::group::Pack copy = p;
            r.enter = r.left = r.right = [copy] { togglePack(copy); };
            r.help = modmgr::group::packHelp(p, cf, e.matching) + "\nEnter or a tap on the row " + (e.open ? "closes" : "opens") + " the group.";
            return r;
        }

        // ---- the mod's own pages ----
    } // namespace

    void registerSettings()
    {
        ui::menufit::registerSettings(); // [sa] Menu layout, Bottom sheet on phones (docs/UX_MENUS.md)
        modkeys::install();              // [sa] the `modkeys` command (Mods > Mod keys)
    }

    void setCloseHook(std::function<void()> closeMenu) { g_close = std::move(closeMenu); }

    const char *modsTitle(int arg)
    {
        static const char *const kTitles[kModsPageCount] = {"Mods", "Conflicts", "Load order", "Mod keys", "Game keys", "Mod", "Things", "This mod's conflicts", "Keys this mod uses", "Profiles", "Profile", "Snapshots", "Settings"}; // ModsPage order
        const int pg = arg & 0xFF;
        if (pg == kModsThings)
            return detail::kindLabel(static_cast<detail::Kind>(std::clamp(arg >> 8, 0, detail::kKindCount - 1)));
        return pg > kModsHome && pg < kModsPageCount ? kTitles[pg] : kTitles[kModsHome];
    }

    // ---- the Mods tab's category chips (the Mod Bay card page's, via sa_modmgr_view.h) ----
    int modChipCount()
    {
        if (!modmgr::view::newUi() || !mods::current())
            return 0;
        refresh();
        return static_cast<int>(modmgr::view::chips(g_c.cards).size());
    }
    std::string modChipLabel(int chip)
    {
        refresh();
        const std::vector<modmgr::view::Chip> cs = modmgr::view::chips(g_c.cards);
        return chip >= 0 && chip < static_cast<int>(cs.size()) ? cs[static_cast<size_t>(chip)].label : std::string();
    }
    int modChipIndex()
    {
        refresh();
        const std::vector<modmgr::view::Chip> cs = modmgr::view::chips(g_c.cards);
        for (size_t i = 0; i < cs.size(); ++i)
            if (cs[i].cat == g_modCat)
                return static_cast<int>(i);
        g_modCat = -1; // its last mod was removed
        return 0;
    }
    void setModChip(int chip)
    {
        refresh();
        const std::vector<modmgr::view::Chip> cs = modmgr::view::chips(g_c.cards);
        const int n = static_cast<int>(cs.size());
        if (n > 0)
            g_modCat = cs[static_cast<size_t>(((chip % n) + n) % n)].cat;
    }

    // ---- one mod's pages ----
    namespace
    {
        void detailPage(std::vector<Row> &rows)
        {
            const modmgr::Card *c = cardOf(g_detailMod);
            const Disc::ModReport *rep = reportOf(g_detailMod);
            if (!c || !rep)
            {
                rows.push_back(info("This mod is gone", "", "It was removed or renamed in the mods folder. Go back to the list."));
                return;
            }
            const detail::ModDetail &d = detailOf(c->folder);
            const std::string folder = c->folder;
            const bool isOn = c->enabled;
            Row sw;
            sw.kind = Row::Toggle;
            sw.label = c->name;
            sw.longName = true;
            sw.on = isOn;
            sw.value = isOn ? "on" : "off";
            // [sa] the verdict is said once: the badge (the chip, coloured) and one line (the headline); the reasons are this row's help
            sw.sub = c->verdict.headline;
            sw.marks.push_back({c->verdict.chip, static_cast<int>(modmgr::view::badgeTone(c->badge))});
            sw.enter = sw.left = sw.right = [folder, isOn] { toggleMod(folder, isOn); };
            sw.help = whyText(*c) + "\n" + modHelp(*c);
            rows.push_back(std::move(sw));
            {
                Row r = info("What it does", "", doesText(*c, d));
                r.sub = d.summary.empty() ? "changes nothing here" : d.summary;
                rows.push_back(std::move(r));
            }
            if (const modsettings::host::ModSettings ms = modsettings::host::of(folder, rep->dir); !ms.items.empty()) // [sa] only when the mod declares settings
            {
                int changed = 0;
                for (const modsettings::host::Item &it : ms.items)
                    changed += it.value != it.def.def ? 1 : 0;
                Row r = modSubRow("Settings", kModsSettings, 0, std::to_string(ms.items.size()),
                                  "This mod's own settings (" + std::to_string(ms.items.size()) + "), built from what the mod declares: switches, steppers, choices and keys. " +
                                      (changed ? std::to_string(changed) + " differ from the defaults. " : "") + "Saved with the mod.");
                if (changed)
                    r.marks.push_back({std::to_string(changed) + " CHANGED", static_cast<int>(modmgr::view::Tone::Teal)});
                rows.push_back(std::move(r));
            }
            for (const detail::Group &g : d.groups)
            {
                Row r = modSubRow(detail::kindLabel(g.kind), kModsThings, static_cast<int>(g.kind), std::to_string(g.items.size()),
                               std::string(detail::kindLabel(g.kind)) + " (" + std::to_string(g.items.size()) + "): " + namesOf(g, 30) + "\n\nOpen the list for what each one replaces and who wins it.");
                rows.push_back(std::move(r));
            }
            if (!d.conflicts.empty())
                rows.push_back(modSubRow("Conflicts", kModsMyConflicts, 0, "wins " + std::to_string(d.wins) + " / loses " + std::to_string(d.loses),
                                      "Game files this mod shares with another enabled mod, and who wins each. The mod loaded last wins."));
            else
                rows.push_back(info("Conflicts", "none", "No other enabled mod changes the same game files."));
            size_t keyCount = 0;
            for (const modkeys::KeyUse &k : modkeys::keyUses())
                keyCount += k.mod == folder ? 1u : 0u;
            if (keyCount)
                rows.push_back(modSubRow("Keys it uses", kModsMyKeys, 0, std::to_string(keyCount), "The keys this mod's scripts react to (exact when seen in use, else found in the script's file)."));
            {
                Row r;
                r.kind = Row::Adjust;
                r.label = "Load order";
                r.value = std::to_string(c->priority);
                r.left = [folder] { movePriority(folder, -1); };
                r.right = [folder] { movePriority(folder, +1); };
                r.help = "Left loads it earlier (wins less), Right later (wins more). Only matters where two mods change the same file.";
                rows.push_back(std::move(r));
            }
            if (!rep->wants.empty())
            {
                const bool on = std::find(rep->allowed.begin(), rep->allowed.end(), rep->wants.front()) != rep->allowed.end();
                Row r;
                r.kind = Row::Toggle;
                r.label = "Script access";
                r.on = on;
                r.value = on ? "allowed" : "asked";
                r.enter = r.left = r.right = [folder] { toggleScriptAccess(folder); };
                r.help = "Big script packs need this. Changing it restarts the scripts.";
                rows.push_back(std::move(r));
            }
            rows.push_back(action("Rename...", [folder] { renameMod(folder); }, "",
                                  "Changes the name shown in the menus. The folder \"" + folder + "\" keeps its name: load order, saves and scripts that name its path use it."));
            rows.push_back(action("Edit author and description...", [folder] { editInfo(folder); }, "", "Name, author and description, saved to this mod's mod.ini. The original archive is not changed."));
            {
                std::string cl;
                for (modmgr::meta::Category k : c->cats.all())
                    cl += (cl.empty() ? "" : ", ") + std::string(modmgr::meta::categoryLabel(k));
                Row r = info("Category", "", "Main category: " + modmgr::view::categoryLine(*c) + (modmgr::view::alsoLine(*c).empty() ? "" : "\n" + modmgr::view::alsoLine(*c)) +
                                                  "");
                r.sub = modmgr::view::categoryLine(*c) + (modmgr::view::alsoLine(*c).empty() ? "" : "  (" + modmgr::view::alsoLine(*c) + ")");
                rows.push_back(std::move(r));
            }
            {
                Row r = info("Folder", "", "The mod's folder in the mods folder: " + folder + "\n\nRename changes only the shown name.");
                r.sub = folder;
                rows.push_back(std::move(r));
            }
            for (const std::string &need : rep->missing)
                rows.push_back(info("Needs a mod", need, "This mod needs the mod \"" + need + "\", which is not installed or is switched off."));
            if (!rep->updateUrl.empty())
            {
                Row r = info("Update page", "", rep->updateUrl + "\n\nThe game downloads nothing.");
                r.sub = rep->updateUrl;
                rows.push_back(std::move(r));
            }
            if (!c->readme.empty())
            {
                Row r = info("Read me", "", c->readme.size() > 6000 ? c->readme.substr(0, 6000) + "\n..." : c->readme);
                r.sub = modmgr::view::oneLine(c->readme);
                rows.push_back(std::move(r));
            }
        }
        void thingsPage(int kindArg, std::vector<Row> &rows)
        {
            const detail::Kind kind = static_cast<detail::Kind>(std::clamp(kindArg, 0, detail::kKindCount - 1));
            const detail::ModDetail &d = detailOf(g_detailMod);
            for (const detail::Group &g : d.groups)
            {
                if (g.kind != kind)
                    continue;
                size_t n = 0;
                for (const detail::Item &it : g.items)
                {
                    if (++n > 300)
                    {
                        rows.push_back(info("and more", std::to_string(g.items.size() - 300), "The list shows the first 300; the card view's Files tab lists every file."));
                        break;
                    }
                    Row r;
                    r.kind = Row::Info;
                    r.label = it.name;
                    r.longName = true;
                    r.value = it.state == detail::State::Applied ? "" : it.state == detail::State::Loses ? "loses" : it.state == detail::State::Off ? "off" : "unused";
                    r.sub = it.what + (it.replaces.empty() ? "" : "  -  " + it.replaces);
                    if (!it.rivals.empty())
                        r.marks.push_back({it.merged ? "MERGED" : it.wins ? "WINS" : "LOSES", it.merged ? 1 : it.wins ? 2 : 3});
                    r.stripe = it.state == detail::State::Applied ? 2 : it.state == detail::State::Loses ? 3 : it.state == detail::State::Off ? -1 : 4;
                    r.help = it.name + "\n" + detail::itemLineText(it) + "\nFiles: " + it.files + "\n" + detail::itemMoreText(it);
                    if (it.kind == detail::Kind::PcPlugin) // never "unused" as if something failed to match
                        r.value = it.what.rfind("Windows code", 0) == 0 ? "PC only" : "script data", r.stripe = -1;
                    if (const std::string why = it.kind == detail::Kind::Cleo ? cleoStopReason(g_detailMod, it.name) : std::string(); !why.empty())
                        r.value = "stopped", r.stripe = 4, r.help += "\nStopped: " + why;
                    rows.push_back(std::move(r));
                }
            }
            if (rows.empty())
                rows.push_back(info("Nothing here", "", "This mod has no things of this kind."));
        }
        void myConflictsPage(std::vector<Row> &rows)
        {
            for (const detail::ConflictLine &cl : detailOf(g_detailMod).conflicts)
            {
                std::string others;
                for (const std::string &o : cl.others)
                    others += (others.empty() ? "" : ", ") + o;
                Row r;
                r.kind = Row::Info;
                r.label = sa_util::leafName(cl.target);
                r.longName = true;
                r.value = cl.merged ? "merged" : cl.wins ? "wins" : "loses";
                r.sub = (cl.merged ? "merged with " : cl.wins ? "wins over " : "loses to ") + others;
                r.stripe = cl.merged ? 1 : cl.wins ? 2 : 3;
                r.help = cl.target + "\n" + r.sub + (cl.note.empty() ? "" : "\n" + cl.note) + "\n\nThe mod loaded last wins. Change the order on the mod's page (Load order).";
                rows.push_back(std::move(r));
            }
            if (rows.empty())
                rows.push_back(info("No conflicts", "", "No other enabled mod changes the same game files."));
        }
        void myKeysPage(std::vector<Row> &rows)
        {
            for (const modkeys::KeyUse &k : modkeys::keyUses())
            {
                if (k.mod != g_detailMod)
                    continue;
                Row r;
                r.kind = Row::Info;
                r.label = platform::keyName(k.key);
                r.value = k.exact ? "seen" : "found";
                r.sub = k.file;
                r.help = std::string(platform::keyName(k.key)) + " in " + k.file + "\n" + (k.exact ? "The mod's script asked for this key while it ran (or named it in Lua)." : "Found by reading the script's file (best effort): not yet seen in use.") +
                         "\n\nThe Mod keys page of the Mods tab shows clashes with the game's own keys.";
                rows.push_back(std::move(r));
            }
            if (rows.empty())
                rows.push_back(info("No keys", "", "No key found for this mod yet."));
        }
    } // namespace

    void modsRows(int arg, std::vector<Row> &rows)
    {
        const int pg = arg & 0xFF;
        refresh();
        if (!mods::current())
        {
            rows.push_back(info("Mods", "not loaded", "The mod loader is off, so there is nothing to list."));
            return;
        }
        if (pg == kModsDetail)
            return detailPage(rows);
        if (pg == kModsThings)
            return thingsPage(arg >> 8, rows);
        if (pg == kModsMyConflicts)
            return myConflictsPage(rows);
        if (pg == kModsMyKeys)
            return myKeysPage(rows);
        if (pg == kModsSettings)
            return settingsPage(rows);
        if (pg == kModsProfiles)
            return profilesPage(rows);
        if (pg == kModsProfile)
            return profilePage(rows);
        if (pg == kModsSnapshots)
            return snapshotsPage(rows);
        if (pg == kModsKeys || pg == kModsGameKeys) // [sa] SA_MODKEYS
            return pg == kModsKeys ? modkeys::keyRows(rows, kModsGameKeys) : modkeys::gameKeyRows(rows);
        if (pg == kModsConflicts)
        {
            if (g_c.conflicts.empty())
                rows.push_back(info("No conflicts", "", "No two enabled mods change the same game file."));
            for (const Disc::Conflict &cf : g_c.conflicts)
            {
                std::string losers;
                for (const std::string &l : cf.losers)
                    losers += (losers.empty() ? "" : ", ") + l;
                Row r = info(cf.target.c_str(), cf.merged ? "merged" : "",
                             cf.winner + " wins over " + losers + (cf.note.empty() ? "" : "\n" + cf.note) +
                                 "\n\nThe mod loaded last wins. Change the order on the Load order page.");
                r.longName = true;
                if (!cf.merged)
                {
                    r.sub = cf.winner + " wins";
                    r.wholeSub = true;
                }
                r.help = cf.target + "\n" + r.help;
                rows.push_back(std::move(r));
            }
            return;
        }
        if (pg == kModsOrder)
        {
            for (const modmgr::Card &c : g_c.cards)
            {
                Row r;
                r.kind = Row::Adjust;
                r.label = c.name;
                r.longName = true;
                r.value = std::to_string(c.priority);
                const std::string f = c.folder;
                r.left = [f] { movePriority(f, -1); };
                r.right = [f] { movePriority(f, +1); };
                r.help = modHelp(c) + "\nLeft loads it earlier, Right later. Later wins on the same file.";
                rows.push_back(std::move(r));
            }
            if (g_c.cards.empty())
                rows.push_back(info("No mods", ""));
            return;
        }
        // ---- home ----
        rows.push_back(action("Mod Bay (card view)", [] {
            closeMenu();
            modmgr::setOpen(true);
        }, "", "The full-page Mod Bay with a picture, status badge and details for each mod."));
        rows.push_back(info("How to install", "zip > mods folder > Install all",
                            "1. Get the mod as a .zip, .7z or .rar, or an unpacked folder.\n"
                            "2. Put it in the mods folder: " + modmgr::inboxPath() + "\n"
                            "3. Choose \"Install all (inbox)\".\n"
                            "4. Restart if the game asks.\n"
                            "5. If the mod WANTS script access, " + ui::prompts::keyOrWord(ui::prompts::device(), "open the Mod Bay (" + ui::prompts::modsKeyName() + "), select it and press A", "open the Mod Bay from the Mods tab, select it and tap Allow script access",
                                                                                         "open the Mod Bay from the Mods tab, select it, press R3 and choose Allow script access") + ".\n\n"
                            "PC plug-ins (.asi / .dll) are Windows code: they cannot run on this PS2 version and are skipped."));
        size_t on = 0;
        for (const modmgr::Card &c : g_c.cards)
            on += c.enabled ? 1u : 0u;
        rows.push_back(info("Installed mods", std::to_string(on) + " on",
                            std::to_string(g_c.cards.size()) + " mods installed, " + std::to_string(on) + " on.\n\nOne folder is one mod. Some changes apply at the next start."));
        if (modmgr::available())
            rows.push_back(profileHomeRow());
        rows.push_back(action("Rescan the mods folder", [] {
            if (Disc *m = mods::current())
            {
                const std::string r = m->reload();
                trainer::showToast(r.rfind("ok", 0) == 0 ? "Rescanned the mods folder (" + r.substr(std::min<size_t>(3, r.size())) + ")" : r);
                refresh(true);
            }
        }, "", "Rescans the mods folder. New, removed and changed mods are picked up without a restart."));
        rows.push_back(action("Install all (inbox)", [] {
            if (modmgr::inboxItems().empty())
                trainer::showToast("Nothing waiting. Put the mod (.zip .7z .rar) in " + modmgr::inboxPath() + " first.");
            else
                modmgr::installInbox(true);
        }, std::to_string(modmgr::inboxItems().size()) + " waiting", "Installs the .zip, .7z or .rar files you put in the mods folder."));
#if defined(__ANDROID__) // [android] UNTESTED: a folder the file manager / browser downloads reach (Storage Access Framework)
        rows.push_back(action("Choose mods folder...", [] { platform::requestExternalModsFolder(); }, "",
                              "Copies the mods in a folder you pick. The originals stay."));
#endif
        rows.push_back(action("Install from a path...", [] { installFromPath(); }, "", "Type the path of a mod archive or folder."));
        if (modmgr::restartChanges() > 0 || g_c.restart)
            rows.push_back(action("Restart now", [] {
                if (!platform::relaunchSelf())
                    trainer::showToast("Close the game and start it again.");
            }, "", "Some changes (data files, new model ids) apply only at the next start."));
        rows.push_back(action("Open the mods folder", [] { modmgr::openModsFolder(); }, "", "Shows the mods folder in your file browser (on a phone: its path)."));
        rows.push_back(page("Conflicts", kModsConflicts, std::to_string(g_c.conflicts.size()), "Game files that more than one enabled mod changes, and who wins."));
        rows.push_back(page("Load order", kModsOrder, "", "Move a mod up or down: the one loaded last wins a conflict."));
        if (modkeys::switchedOn()) // [sa] SA_MODKEYS
            rows.push_back(page("Mod keys", kModsKeys, modkeys::homeValue(), "The keys the enabled mods' scripts react to, and where one is also a key of the game."));
        rows.push_back(action("Find a mod...", [] { findModForm(); }, g_find, "Matches the name, folder, author, kinds and the things a mod changes."));
        if (!g_find.empty())
            rows.push_back(action("Clear the search", [] { g_find.clear(); }, "", "Show every mod again."));
        if (modmgr::view::newUi())
        {
            Row t;
            t.kind = Row::Toggle;
            t.label = "Also match mods that only touch it";
            t.on = modmgr::view::touches();
            t.enter = t.left = t.right = [] { modmgr::view::setTouches(!modmgr::view::touches()); g_c.at = std::chrono::steady_clock::time_point{}; };
            t.help = "On: a category also lists mods that only partly belong to it.";
            rows.push_back(std::move(t));
        }
        const bool newUi = modmgr::view::newUi();
        if (newUi)
            (void)modChipIndex(); // forgets a category whose last mod was removed
        const std::string findLow = lower(g_find);
        // the filters (category chip, search) work on the mods; a pack shows when any of its parts matches ("N of M match")
        const auto matches = [&](const modmgr::Card &c) {
            if (newUi && !modmgr::view::inCategory(c, g_modCat))
                return false;
            if (!findLow.empty())
            {
                const std::string hay = c.searchText + " " + lower(detailOf(c.folder).summary);
                if (hay.find(findLow) == std::string::npos)
                    return false;
            }
            return true;
        };
        const std::vector<modmgr::group::Entry> list = modmgr::group::groupLayout(g_c.cards, g_c.packs, matches, modmgr::group::isPackOpen, !findLow.empty());
        for (const modmgr::group::Entry &e : list)
        {
            if (e.header())
            {
                rows.push_back(packRow(g_c.packs[static_cast<size_t>(e.pack)], e));
                continue;
            }
            const modmgr::Card &c = g_c.cards[static_cast<size_t>(e.card)];
            Row r;
            r.kind = Row::Toggle;
            r.label = c.name;
            r.indent = e.pack >= 0 ? 1 : 0; // a part of an open pack stands under its group row
            r.longName = true;
            r.page = kModsDetail; // Enter / a tap on the row / the chevron open the mod's page, the switch and Left / Right flip it
            r.value = c.enabled ? c.badgeText : "off";
            {
                const std::string f = c.folder;
                r.open = [f] { g_detailMod = f; };
            }
            if (newUi)
            {
                // [sa] the Mod Bay card page's row: category and one-line description, status marks, the state stripe
                const Disc::ModReport *rep = nullptr;
                for (const Disc::ModReport &m : g_c.reports)
                    if (m.name == c.folder)
                    {
                        rep = &m;
                        break;
                    }
                r.sub = rowLine(c, detailOf(c.folder));
                for (const modmgr::view::Mark &m : modmgr::view::marks(c, g_c.stats, rep))
                    r.marks.push_back({m.text, static_cast<int>(m.tone)});
                r.stripe = static_cast<int>(modmgr::view::stateTone(c, g_c.stats));
            }
            r.on = c.enabled;
            const std::string f = c.folder;
            const bool isOn = c.enabled;
            r.enter = r.left = r.right = [f, isOn] { toggleMod(f, isOn); };
            r.help = modHelp(c) + "\n" + doesText(c, detailOf(c.folder));
            rows.push_back(std::move(r));
        }
        if (g_c.cards.empty())
            rows.push_back(info("No mods yet", "", "Drop a mod (.zip, .7z, .rar or a folder) on the game window, or use Install a mod..."));
    }

    void cleoRows(std::vector<Row> &rows)
    {
        refresh();
        if (!cleo::enabled())
        {
            rows.push_back(info("CLEO", "off", "CLEO scripts are switched off."));
            return;
        }
        size_t running = 0;
        for (const cleo::MenuItem &it : g_c.scripts)
            running += it.running ? 1u : 0u;
        rows.push_back(info("Scripts", std::to_string(g_c.running.size()) + " running",
                            std::to_string(g_c.scripts.size()) + " scripts on request, " + std::to_string(g_c.running.size()) + " running.\n\n.csi scripts start only when you switch them on."));
        rows.push_back(action("Reload all scripts", [] {
            cleo::requestReload();
            refresh(true);
        }, "", "Stops every script and starts the enabled mods' scripts again from their files. Use after editing a script."));
        rows.push_back(action("Stop all running scripts", [] {
            cleo::requestStopAll();
            refresh(true);
        }, std::to_string(g_c.running.size()), "Stops every running script thread. Switch a script on again to restart it."));
        auto runningHas = [&](const std::string &mod, const std::string &rel) {
            return std::find(g_c.running.begin(), g_c.running.end(), lower(mod + "/" + rel)) != g_c.running.end();
        };
        std::vector<std::string> listed;
        for (const cleo::MenuItem &it : g_c.scripts)
        {
            Row r;
            r.kind = Row::Toggle;
            r.label = it.title;
            r.longName = true;
            const bool on = runningHas(it.mod, it.rel);
            r.on = on;
            r.value = on ? "running" : "stopped";
            const std::string mod = it.mod, rel = it.rel;
            r.enter = r.left = r.right = [mod, rel, on] {
                if (on)
                    cleo::requestStop(mod, rel);
                else
                    cleo::requestStart(mod, rel);
                g_c.at = std::chrono::steady_clock::time_point{}; // refresh at the next frame
            };
            r.help = it.title + "\n" + std::string(on ? "Running" : "Stopped") + "\nMod: " + mod + "\nFile: " + rel + "\n\nSwitch it " + (on ? "off to stop it." : "on to start it.");
            listed.push_back(lower(mod + "/" + rel));
            rows.push_back(std::move(r));
        }
        // scripts that run without being on the list (started with the game)
        for (const std::string &who : g_c.running)
        {
            if (std::find(listed.begin(), listed.end(), who) != listed.end())
                continue;
            Row r;
            r.kind = Row::Toggle;
            r.label = who;
            r.longName = true;
            r.on = true;
            r.value = "running";
            const size_t slash = who.find('/');
            const std::string mod = who.substr(0, slash), rel = slash == std::string::npos ? "" : who.substr(slash + 1);
            r.enter = r.left = r.right = [mod, rel] {
                cleo::requestStop(mod, rel);
                g_c.at = std::chrono::steady_clock::time_point{};
            };
            r.help = who + "\nRunning (started with the game)\nMod: " + mod + "\nFile: " + rel + "\n\nSwitch it off to stop it. Reload all scripts starts it again.";
            rows.push_back(std::move(r));
        }
        if (g_c.scripts.empty() && g_c.running.empty())
            rows.push_back(info("No scripts", "", "No .csi / .cs scripts in the enabled mods. Install a mod with scripts from the Mods tab."));
    }

    std::string stateText()
    {
        refresh();
        size_t on = 0;
        for (const modmgr::Card &c : g_c.cards)
            on += c.enabled ? 1u : 0u;
        char b[96];
        std::snprintf(b, sizeof b, "mods=%zu/%zu cleo_scripts=%zu cleo_running=%zu", on, g_c.cards.size(), g_c.scripts.size(), g_c.running.size());
        return b;
    }
}
