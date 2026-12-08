#include "mod_profiles.h"

#include "core/i18n.h"
#include "game/sa_modmgr_meta.h" // splitCommas
#include "model/mod_meta.h"
#include "model/system.h"
#include "platform/platform.h"
#include "ui/text_field.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "util/str.h" // join / trim

#include <algorithm>
#include <chrono>
#include <map>
#include <memory>

namespace screens::modprof
{
    using namespace render;
    using ui::ButtonStyle;
    namespace fs = std::filesystem;
    namespace mm = launcher::modmeta;

    namespace
    {
        enum class Ask
        {
            None,
            New,
            Rename,
            Delete,
            Switch,
        };

        struct Page
        {
            std::unique_ptr<mm::Store> store; // null: no data (the demo list, or before the first frame)
            fs::path root;
            std::map<std::string, mm::Mod> mods; // by folder
            std::vector<mm::Profile> profiles;
            std::vector<std::string> categories;
            std::string active;
            size_t listStamp = 0;      // what the page's mod list held when the data was read
            fs::file_time_type metaTime{};
            double checkedAt = -10;    // when mods_meta.json's time was last looked at
            std::string filter;        // the category shown ("": all)
            std::string picked;        // the profile picked in the bar
            Ask ask = Ask::None;
            std::string field;         // the name being typed (new / rename)
            int switchChanges = 0;     // the dry run's count for the confirmation
            std::string undoId, undoWhat; // the snapshot taken before the last switch / import, and what it undoes
            std::string warned;        // the warning already shown once
            bool demoDone = false;
            // the edit sheet
            bool editOpen = false;
            float editNeed = 0; // the edit sheet's content height last frame (a narrow phone wraps the categories onto more rows)
            std::string editFolder, fName, fCategory, fNewCategory, fTags, fNote, editError;
        };
        Page g;

        double wall() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

        std::string metaCategoryLabel(const std::string &key)
        {
            static const std::map<std::string, const char *> labels = {
                {"cars", TR_NOOP("Cars")},          {"peds/skins", TR_NOOP("Peds / skins")}, {"weapons", TR_NOOP("Weapons")},
                {"scripts/cleo", TR_NOOP("Scripts / CLEO")}, {"textures/hd", TR_NOOP("Textures / HD")}, {"audio", TR_NOOP("Audio")},
                {"maps", TR_NOOP("Maps")},          {"misc", TR_NOOP("Misc")}};
            const auto it = labels.find(key);
            return it == labels.end() ? key : tr(it->second);
        }

        // the page's mod list as a number: a command that changed it (on / off, a new mod) reads the data again
        size_t listStampOf(const App &app)
        {
            const launcher::Json &list = app.mods["mods"];
            size_t h = list.size() * 1315423911u;
            for (size_t i = 0; i < list.size(); ++i)
                h = (h ^ std::hash<std::string>{}(list[i]["name"].str() + (list[i]["enabled"].boolean() ? "1" : "0") +
                                                   std::to_string(int(list[i]["priority"].num(50))))) * 1099511628211ull;
            return h;
        }

        fs::file_time_type metaTimeOf()
        {
            std::error_code ec;
            const fs::file_time_type t = fs::last_write_time(g.store->metaFile(), ec);
            return ec ? fs::file_time_type{} : t;
        }

        void reloadData()
        {
            if (!g.store)
                return;
            g.store->load();
            g.mods.clear();
            for (mm::Mod &m : g.store->mods())
                g.mods[m.folder] = std::move(m);
            g.profiles = g.store->profiles();
            g.categories = g.store->categories();
            g.active = g.store->active();
            g.metaTime = metaTimeOf();
            if (!g.store->warning().empty() && g.store->warning() != g.warned)
            {
                g.warned = g.store->warning();
                toast(g.store->writable() ? tr("mods_meta.json was damaged. A copy is kept as .corrupt.")
                                          : tr("mods_meta.json is newer. Update the launcher."),
                      theme::kAmber);
            }
            bool pickedThere = false;
            for (const mm::Profile &p : g.profiles)
                pickedThere = pickedThere || p.name == g.picked;
            if (!pickedThere)
                g.picked = !g.active.empty() ? g.active : g.profiles.empty() ? std::string() : g.profiles.front().name;
        }

        // a failure in the launcher's words
        std::string failureText(const mm::Result &r)
        {
            static const std::map<std::string, const char *> words = {
                    {"meta_version", TR_NOOP("mods_meta.json is newer. Update the launcher.")},
                    {"profile_exists", TR_NOOP("There is already a profile with that name.")},
                    {"bad_name", TR_NOOP("A profile name is 1 to 80 characters.")},
                    {"no_profile", TR_NOOP("That profile is gone. Press Refresh.")},
                    {"bad_export", TR_NOOP("That isn't a .json export of mod names and profiles.")},
                    {"not_found", TR_NOOP("The file is gone.")},
                    {"no_mod", TR_NOOP("That mod is no longer in the mods folder.")}};
            const auto it = words.find(r.code);
            return it != words.end() ? tr(it->second) : trf("That did not work: {0}", {r.message});
        }

        // the result of a change, as a toast; the page's list is read again when the switches changed
        bool report(const mm::Result &r, const std::string &success, bool switches)
        {
            if (!r.ok)
                toast(failureText(r), theme::kRed);
            else if (!success.empty())
                toast(success, theme::kTeal);
            if (switches)
                shell.modsAsked = false;
            reloadData();
            return r.ok;
        }

        void offerUndo(const mm::Result &r, const std::string &what)
        {
            if (r.ok && !r.snapshot.empty())
            {
                g.undoId = r.snapshot;
                g.undoWhat = what;
            }
        }

        void doSwitch(const std::string &name)
        {
            const mm::Result r = g.store->profileSwitch(name);
            offerUndo(r, trf("Switched to {0}", {name}));
            report(r, trn("Profile switched ({0} change).",
                          "Profile switched ({0} changes).", long(r.changes.size())), true);
        }

        void openEdit(const std::string &folder)
        {
            const auto it = g.mods.find(folder);
            if (it == g.mods.end())
                return;
            const mm::Mod &m = it->second;
            g.editOpen = true;
            g.editFolder = folder;
            g.fName = m.displaySource == "meta" ? m.displayName : std::string();
            g.fCategory = m.categorySource == "meta" ? m.category : std::string();
            g.fNewCategory.clear();
            g.fTags = sa_util::join(m.tags, ", ");
            g.fNote = m.note;
            g.editError.clear();
            ui::focusField("#mp-name");
        }

        // --screen mods:edit | mods:switch | mods:new in a screenshot run: the sheet open, a switch made (its Undo), the name field
        void demoOnce(App &app)
        {
            if (g.demoDone || !shell.options.screenshot || g.mods.empty())
                return;
            g.demoDone = true;
            const std::string &s = shell.options.screen;
            if (s == "mods:edit")
                openEdit(g.mods.begin()->first);
            else if (s == "mods:new")
            {
                g.ask = Ask::New;
                g.field = tr("Story, no HD");
                ui::pushId("#mp-bar"); // the field's id is the bar's
                ui::focusField("#mp-field");
                ui::popId();
            }
            else if (s == "mods:switch")
                for (const mm::Profile &p : g.profiles)
                    if (!p.active && !app.busy())
                    {
                        doSwitch(p.name);
                        break;
                    }
        }

        bool canChange(const App &app) { return g.store && g.store->writable() && !app.busy(); }

        // A screenshot run never opens a file panel (it would be a real window): Export... / Import... take the file named by
        // SA_LAUNCHER_PICK_FILE there (tools/launcher_mod_profiles_check.py), else do nothing. A real window asks the player.
        bool scriptedPick(fs::path &out)
        {
            if (!shell.options.screenshot)
                return false;
            out = launcher::pathFrom(sa_env::strOr("SA_LAUNCHER_PICK_FILE"));
            return true;
        }

        void exportMetaTo(const fs::path &out)
        {
            if (g.store && !out.empty())
                report(g.store->exportTo(out), trf("Exported to {0} (names and profiles, no mod files)", {launcher::pathText(out.filename())}), false);
        }

        void importMetaFrom(const fs::path &in)
        {
            if (!g.store || in.empty())
                return;
            const mm::Result r = g.store->importFrom(in);
            offerUndo(r, trf("Imported {0}", {launcher::pathText(in.filename())}));
            report(r, trf("Imported: {0} mods, {1} new and {2} replaced profiles", {std::to_string(r.mods), std::to_string(r.profilesAdded),
                                                                                   std::to_string(r.profilesReplaced)}), false);
        }

        void exportFile()
        {
            if (fs::path picked; scriptedPick(picked))
                return exportMetaTo(picked);
            shell.pending = [] {
                fs::path out;
                if (g.store && platform::saveFileDialog(out, tr("Export mod names and profiles").c_str(), "mods-profiles.json",
                                                        {{tr("Mod names and profiles (*.json)").c_str(), "*.json"}}, "json"))
                    exportMetaTo(out);
            };
        }

        void importFile()
        {
            if (fs::path picked; scriptedPick(picked))
                return importMetaFrom(picked);
            shell.pending = [] {
                fs::path in;
                if (g.store && platform::openFileDialog(in, tr("Import mod names and profiles").c_str(),
                                                        {{tr("Mod names and profiles (*.json)").c_str(), "*.json"}, {tr("All files").c_str(), "*"}}))
                    importMetaFrom(in);
            };
        }

        // a button that toggles a choice (the category filter, the profiles, the sheet's categories): 30 dp, wraps at the edge
        bool choiceButton(float x0, float w, float &x, float &y, const std::string &label, bool selected, bool enabled = true)
        {
            const float bw = ui::buttonWidth(label, 0, px(theme::smallText())) - px(10);
            if (x > x0 && x + bw > x0 + w)
            {
                x = x0;
                y += px(36);
            }
            const bool hit = ui::button(label, {x, y, bw, px(30)}, selected ? ButtonStyle::Secondary : ButtonStyle::Ghost, 0, enabled,
                                        px(theme::smallText()), selected ? kFontSemibold : kFontBody);
            x += bw + px(6);
            return hit;
        }
    }

    void syncPage(App &app)
    {
        if (shell.options.demo == "mods")
        {
            g.store.reset(); // the demo list has no folders
            return;
        }
        const fs::path root = app.modsFolder();
        bool again = false;
        if (!g.store || root != g.root)
        {
            g.root = root;
            g.store = std::make_unique<mm::Store>(root, app.root / "tools" / "mod_index_seed.json");
            g.filter.clear();
            g.undoId.clear();
            again = true;
        }
        if (const size_t stamp = listStampOf(app); stamp != g.listStamp)
        {
            g.listStamp = stamp;
            again = true;
        }
        if (const double now = wall(); now - g.checkedAt > 2.0)
        {
            g.checkedAt = now;
            again = again || metaTimeOf() != g.metaTime; // tools/mods.py or the game changed it
        }
        if (again)
            reloadData();
        demoOnce(app);
    }

    std::string title(const std::string &folder)
    {
        const auto it = g.mods.find(folder);
        return g.store && it != g.mods.end() ? it->second.displayName : std::string();
    }

    std::string withNote(const std::string &folder, const std::string &description)
    {
        const auto it = g.mods.find(folder);
        if (!g.store || it == g.mods.end() || it->second.note.empty())
            return description;
        return it->second.note + (description.empty() ? "" : "  \xC2\xB7  " + description);
    }

    std::string categoryChip(const std::string &folder)
    {
        const auto it = g.mods.find(folder);
        return g.store && it != g.mods.end() ? metaCategoryLabel(it->second.category) : std::string();
    }

    bool shown(const std::string &folder)
    {
        if (!g.store || g.filter.empty())
            return true;
        const auto it = g.mods.find(folder);
        return it != g.mods.end() && it->second.category == g.filter;
    }

    float categoryBar(float x0, float w, float y)
    {
        if (!g.store || g.mods.empty())
            return y;
        std::map<std::string, int> counts;
        for (const auto &kv : g.mods)
            ++counts[kv.second.category];
        if (!g.filter.empty() && !counts.count(g.filter))
            g.filter.clear(); // the category emptied
        if (counts.size() < 2)
            return y; // nothing to choose between
        float x = x0;
        ui::pushId("#mp-cats");
        if (choiceButton(x0, w, x, y, tr("All") + " " + std::to_string(g.mods.size()), g.filter.empty()))
            g.filter.clear();
        for (const std::string &c : g.categories)
            if (counts.count(c) && choiceButton(x0, w, x, y, metaCategoryLabel(c) + " " + std::to_string(counts[c]), g.filter == c))
                g.filter = g.filter == c ? std::string() : c;
        ui::popId();
        return y + px(40);
    }

    float profileBar(App &app, Rect r)
    {
        if (!g.store)
            return r.y;
        float y = r.y;
        const bool can = canChange(app);
        ui::pushId("#mp-bar");
        // the profiles, the active one marked
        ui::label(kFontSemibold, px(theme::smallText()), {r.x, y, px(70), px(30)}, theme::kDim, tr("Profile"));
        float x = r.x + px(70);
        if (g.profiles.empty())
            ui::label(kFontBody, px(theme::smallText()), {x, y, r.w - px(70) - px(150), px(30)}, theme::kFaint,
                      tr("None yet: save the mods that are on now as a profile."));
        for (const mm::Profile &p : g.profiles)
            if (choiceButton(r.x + px(70), r.w - px(70) - px(150), x, y, p.active ? "\xE2\x97\x8F " + p.name : p.name, p.name == g.picked))
            {
                g.picked = p.name;
                g.ask = Ask::None;
            }
        {
            const std::string label = tr("New profile");
            const float bw = ui::buttonWidth(label, theme::icon::kSave, px(theme::smallText()));
            if (ui::button(label, {r.right() - bw, r.y, bw, px(30)}, ButtonStyle::Secondary, theme::icon::kSave, can, px(theme::smallText())))
            {
                g.ask = Ask::New;
                g.field.clear();
                ui::focusField("#mp-field");
            }
        }
        y += px(38);

        // the second line: what to do with the picked one, a question, or a name to type (y moves under it)
        const float h = px(32);
        if (g.ask == Ask::New || g.ask == Ask::Rename)
        {
            const float fw = std::min(px(320), r.w * 0.45f);
            const ui::FieldEvent e = ui::textField("#mp-field", {r.x, y, fw, h}, g.field,
                                                   g.ask == Ask::New ? tr("A name for the mods that are on now") : tr("The new name"), 160);
            float bx = r.x + fw + px(8);
            const std::string ok = g.ask == Ask::New ? tr("Save profile") : tr("Rename");
            const float ow = ui::buttonWidth(ok, 0, px(theme::smallText()));
            const bool go = ui::button(ok, {bx, y, ow, h}, ButtonStyle::Primary, 0, can && !sa_util::trim(g.field).empty(), px(theme::smallText())) ||
                            (e == ui::FieldEvent::Enter && can && !sa_util::trim(g.field).empty());
            bx += ow + px(8);
            const std::string cancel = tr("Cancel");
            if (ui::button(cancel, {bx, y, ui::buttonWidth(cancel, 0, px(theme::smallText())), h}, ButtonStyle::Ghost, 0, true, px(theme::smallText())))
                g.ask = Ask::None;
            if (go)
            {
                const std::string name = sa_util::trim(g.field);
                const bool made = g.ask == Ask::New ? report(g.store->profileNew(name, false, true), trf("Profile {0} saved", {name}), false)
                                                    : report(g.store->profileRename(g.picked, name), trf("Renamed to {0}", {name}), false);
                if (made)
                {
                    g.picked = name;
                    g.ask = Ask::None;
                    ui::clearFieldFocus();
                }
            }
            y += h + px(10);
        }
        else if (g.ask == Ask::Delete || g.ask == Ask::Switch)
        {
            const std::string question = g.ask == Ask::Delete ? trf("Delete the profile {0}? The mods are not changed.", {g.picked})
                                                              : trn("Switch to the profile? {0} mod changes.", "Switch to the profile? {0} mods change.",
                                                                    long(g.switchChanges));
            const std::string yes = g.ask == Ask::Delete ? tr("Delete") : trf("Switch to {0}", {g.picked}), no = tr("Cancel");
            const float yw = ui::buttonWidth(yes, 0, px(theme::smallText())), nw = ui::buttonWidth(no, 0, px(theme::smallText()));
            ui::label(kFontBody, px(theme::smallText()), {r.x, y, std::max(0.0f, r.w - yw - nw - px(24)), h}, theme::kAmber, question);
            if (ui::button(yes, {r.right() - yw - nw - px(8), y, yw, h}, g.ask == Ask::Delete ? ButtonStyle::Danger : ButtonStyle::Primary, 0, can,
                           px(theme::smallText())))
            {
                if (g.ask == Ask::Delete)
                    report(g.store->profileDelete(g.picked), trf("Profile {0} deleted", {g.picked}), false);
                else
                    doSwitch(g.picked);
                g.ask = Ask::None;
            }
            if (ui::button(no, {r.right() - nw, y, nw, h}, ButtonStyle::Ghost, 0, true, px(theme::smallText())))
                g.ask = Ask::None;
            y += h + px(10);
        }
        else
        {
            const bool have = !g.picked.empty();
            const bool isActive = have && g.picked == g.active;
            std::vector<ui::RowButton> buttons = {
                {isActive ? tr("Active") : tr("Switch to it"), ButtonStyle::Primary, theme::icon::kSync, can && have && !isActive},
                {tr("Save the mods that are on"), ButtonStyle::Secondary, theme::icon::kSave, can && have},
                {tr("Rename"), ButtonStyle::Ghost, 0, can && have},
                {tr("Delete"), ButtonStyle::Ghost, theme::icon::kCancel, can && have},
                {tr("Export..."), ButtonStyle::Ghost, theme::icon::kOpen, g.store != nullptr},
                {tr("Import..."), ButtonStyle::Ghost, theme::icon::kOpenFile, can},
            };
            if (!g.undoId.empty())
                buttons.push_back({trf("Undo: {0}", {g.undoWhat}), ButtonStyle::Secondary, theme::icon::kUndo, can});
            const int hit = ui::buttonRow({r.x, y, r.w, h}, y, buttons, 32);
            switch (hit)
            {
            case 0:
            {
                const mm::Result dry = g.store->profileSwitch(g.picked, true);
                if (dry.ok)
                {
                    g.switchChanges = int(dry.changes.size());
                    g.ask = Ask::Switch;
                }
                else
                    report(dry, {}, false);
                break;
            }
            case 1: report(g.store->profileSave(g.picked), trf("Profile {0} saved: the mods that are on now", {g.picked}), false); break;
            case 2:
                g.ask = Ask::Rename;
                g.field = g.picked;
                ui::focusField("#mp-field");
                break;
            case 3: g.ask = Ask::Delete; break;
            case 4: exportFile(); break;
            case 5: importFile(); break;
            case 6:
            {
                const mm::Result r2 = g.store->snapshotRestore(g.undoId, true);
                if (report(r2, tr("Back to how it was before"), true))
                    g.undoId.clear();
                break;
            }
            default: break;
            }
        }
        ui::popId();
        return y;
    }

    float detailRows(App &app, Rect r, float y, const std::string &folder, bool editable)
    {
        const auto it = g.mods.find(folder);
        if (!g.store || it == g.mods.end())
            return y;
        const mm::Mod &m = it->second;
        auto row = [&](const std::string &name, const std::string &value) {
            ui::label(kFontBody, px(theme::smallText()), {r.x, y, px(100), px(22)}, theme::kFaint, name);
            ui::label(kFontBody, px(theme::smallText()), {r.x + px(104), y, r.w - px(104), px(22)}, theme::kText, value);
            y += px(24);
        };
        row(tr("Your category"), metaCategoryLabel(m.category));
        if (!m.tags.empty())
            row(tr("Tags"), sa_util::join(m.tags, ", "));
        if (!m.note.empty())
            y += ui::paragraph(kFontBody, px(theme::smallText()), {r.x, y, r.w, 0}, theme::kDim, m.note) + px(4);
        if (editable)
        {
            const std::string label = tr("Edit name, category and note");
            if (ui::button(label, {r.x, y + px(4), r.w, px(theme::tap(34))}, ButtonStyle::Ghost, theme::icon::kDocument, canChange(app)))
                openEdit(folder);
            y += px(theme::tap(34) + 10);
        }
        return y;
    }

    void drawEditSheet(App &app, Rect window)
    {
        if (!g.editOpen || !g.store)
            return;
        const auto it = g.mods.find(g.editFolder);
        if (it == g.mods.end())
        {
            g.editOpen = false;
            return;
        }
        const mm::Mod &m = it->second;
        // a box in the middle over a dim page (a click on the dim or Escape closes it, nothing is saved)
        const Rect box = core::centred(window, std::min(px(560), window.w - px(32)), std::min(std::max(px(560), g.editNeed), window.h - px(32)));
        const Layer previous = setLayer(Layer::Overlay);
        ui::beginLayer(kLayerDialog, true);
        rect(window, theme::kScrim);
        bool close = platform::input.key(platform::kKeyEscape);
        close = ui::interact(ui::id("#mp-scrim"), window, false).clicked || close;
        dialogPanel(box);
        const float x = box.x + px(28), w = box.w - px(56);
        float y = box.y + px(24);
        ui::label(kFontSemibold, px(21), {x, y, w, px(28)}, theme::kText, trf("Edit {0}", {m.displayName}));
        y += px(32);
        y += ui::paragraph(kFontBody, px(theme::smallText()), {x, y, w, 0}, theme::kDim,
                           trf("Folder: {0}. Only the name shown here changes.", {m.folder})) + px(12);
        auto caption = [&](const std::string &t) {
            ui::label(kFontSemibold, px(theme::smallText()), {x, y, w, px(20)}, theme::kText, t);
            y += px(24);
        };
        caption(tr("Display name"));
        ui::textField("#mp-name", {x, y, w, px(36)}, g.fName, tr("Empty: the mod's own name"), 360);
        y += px(46);
        caption(tr("Category"));
        {
            float cx = x;
            ui::pushId("#mp-sheet-cats");
            for (const std::string &c : g.categories)
                if (choiceButton(x, w, cx, y, metaCategoryLabel(c), g.fNewCategory.empty() && sa_util::lowerAscii(g.fCategory) == sa_util::lowerAscii(c)))
                {
                    g.fCategory = g.fCategory == c ? std::string() : c;
                    g.fNewCategory.clear();
                }
            ui::popId();
            y += px(38);
            ui::textField("#mp-newcat", {x, y, std::min(w, px(260)), px(34)}, g.fNewCategory, tr("Or a new category"), 120);
            y += px(44);
        }
        caption(tr("Tags (a comma between them)"));
        ui::textField("#mp-tags", {x, y, w, px(36)}, g.fTags, tr("glen-park, night"), 400);
        y += px(46);
        caption(tr("Note"));
        ui::textField("#mp-note", {x, y, w, px(36)}, g.fNote, tr("Anything you want to remember about it"), 600);
        y += px(46);
        if (!g.editError.empty())
            ui::label(kFontBody, px(theme::smallText()), {x, y, w, px(22)}, theme::kRed, g.editError);

        if (!g.editError.empty())
            y += px(26);
        g.editNeed = y - box.y + px(40 + 24 + 6); // the buttons under the fields, never over them
        if (g.editNeed > box.h + 0.5f)
            ui::keepAnimating(); // one more frame at the taller size
        Rect row{x, std::max(y + px(6), box.bottom() - px(24) - px(40)), w, px(40)};
        const std::string saveL = tr("Save"), cancelL = tr("Cancel");
        const float sw = ui::buttonWidth(saveL, theme::icon::kCheck), cw = ui::buttonWidth(cancelL);
        const bool save = ui::button(saveL + "##mp-save", {row.right() - sw, row.y, sw, row.h}, ButtonStyle::Primary, theme::icon::kCheck, canChange(app)) ||
                          (platform::input.key(platform::kKeyEnter) && canChange(app));
        if (ui::button(cancelL + "##mp-cancel", {row.right() - sw - px(10) - cw, row.y, cw, row.h}, ButtonStyle::Ghost))
            close = true;
        if (save)
        {
            mm::Edit e;
            e.name = g.fName;
            e.category = sa_util::trim(g.fNewCategory).empty() ? g.fCategory : g.fNewCategory;
            e.tags = gtasa::modmgr::meta::splitCommas(g.fTags);
            e.note = g.fNote;
            const mm::Result r = g.store->setMeta(g.editFolder, e);
            if (r.ok)
            {
                report(r, {}, false);
                const auto now = g.mods.find(g.editFolder);
                toast(trf("Saved {0}", {now != g.mods.end() ? now->second.displayName : g.editFolder}), theme::kTeal);
                close = true;
            }
            else
                g.editError = failureText(r);
        }
        if (close)
        {
            g.editOpen = false;
            ui::clearFieldFocus();
        }
        ui::endLayer();
        setLayer(previous);
    }
}
