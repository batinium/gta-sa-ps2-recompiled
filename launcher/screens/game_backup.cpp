// The compiled game kept and put back: Settings > "Compiled game" and "I have a backup" in Setup. On a computer the program that was built
// goes into one file (tools/game_backup.py, App::startGameCopy); on a phone it is the game pack ("Save a copy", model/pack_status.h).
// Saves and settings are never part of it, and nothing here sends it anywhere: no share button, on purpose.
#include "shell.h"

#include "model/pack_status.h"
#include "model/phone_build.h"
#include "model/system.h"
#include "platform/platform.h"
#include "util/env.h"

#include <future>

namespace screens
{
    using ui::ButtonStyle;
    namespace fs = std::filesystem;

    namespace
    {
        std::future<std::vector<std::string>> g_saving; // a phone's copies: each name in Downloads, "" for one that failed

        bool phoneSet() { return !launcher::caps().runsTools; }

        std::vector<const core::Title *> allTitles()
        {
            std::vector<const core::Title *> out;
            for (const core::Title &t : core::kTitles)
                out.push_back(&t);
            return out;
        }

        // what the player does with a file or folder dialog, between frames; SA_LAUNCHER_PICK_FILE answers it in a screenshot run
        void withPick(bool folder, const std::string &title, const std::string &pattern, std::function<void(const fs::path &)> then)
        {
            auto pick = [=] {
                fs::path picked;
                if (shell.options.screenshot)
                    picked = launcher::pathFrom(sa_env::strOr("SA_LAUNCHER_PICK_FILE"));
                else if (folder ? !platform::openFolderDialog(picked, title.c_str(), launcher::knownFolder(launcher::Folder::Documents))
                                : !platform::openFileDialog(picked, title.c_str(), {{pattern.c_str(), pattern.c_str()}, {tr("All files").c_str(), "*"}}))
                    return;
                if (!picked.empty())
                    then(picked);
            };
            if (shell.options.screenshot)
                pick();
            else
                shell.pending = pick;
        }

        void backUp(App &app, const std::vector<const core::Title *> &titles)
        {
            if (!phoneSet())
                return withPick(true, tr("Save the backup in"), "", [&app, titles](const fs::path &folder) { app.startGameCopy(false, folder, titles); });
            savePacks(app, titles);
        }

        // the file, then the question (Dialog::RestoreGame)
        void askRestore(App &app, std::vector<const core::Title *> titles)
        {
            if (titles.empty())
                return;
            // a phone's pack is one title's: one after the other
            std::vector<const core::Title *> now = titles, later;
            if (phoneSet())
                now = {titles.front()}, later.assign(titles.begin() + 1, titles.end());
            const std::string which = now.size() == 1 && core::kSeveralTitles ? trf("Choose the backup of {0}", {now[0]->title}) : tr("Choose your backup");
            withPick(false, which, phoneSet() ? "*" + launcher::pack::fileEnding() : std::string("*.zip"), [&app, now, later](const fs::path &file) {
                shell.restoreFile = file;
                shell.restoreTitles = now;
                shell.restoreThen = later.empty() ? std::function<void()>() : [&app, later] { askRestore(app, later); };
                openDialog(Dialog::RestoreGame);
            });
        }

        std::string titleState(App &app, const core::Title &t)
        {
            if (phoneSet() && &t == &core::openTitle())
                return launcher::pack::line(app.packStatus);
            return app.titleSetUp(t) ? tr("Ready to play") : app.titleBuilt(t) ? tr("No disc chosen yet.") : tr("Not set up yet");
        }
    }

    bool savingPacks() { return g_saving.valid(); }

    void savePacks(App &app, const std::vector<const core::Title *> &titles)
    {
        if (app.packDemo || g_saving.valid())
            return;
        std::vector<App::TitlePack> packs;
        for (const core::Title *t : titles)
            if (app.titleBuilt(*t))
                packs.push_back(app.titlePack(*t));
        g_saving = std::async(std::launch::async, [packs] {
            std::vector<std::string> names;
            for (const App::TitlePack &p : packs)
                names.push_back(launcher::pack::saveCopy(p.folder, p.expect, p.file));
            return names;
        });
    }

    void pollSavedPacks()
    {
        if (!g_saving.valid())
            return;
        ui::wakeAt(ui::state.wall + 0.3);
        if (g_saving.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return;
        std::string saved;
        bool failed = false;
        for (const std::string &name : g_saving.get())
            if (name.empty())
                failed = true;
            else
                saved += (saved.empty() ? "" : ", ") + name;
        if (!saved.empty())
            toast(trf("Saved in Downloads: {0}", {saved}));
        if (failed || saved.empty())
            toast(tr("Couldn't save the copy. Free some space and try again."), theme::kRed);
    }

    void restoreGameNow(App &app)
    {
        const auto then = std::exchange(shell.restoreThen, nullptr);
        if (!phoneSet())
            app.startGameCopy(true, shell.restoreFile, shell.restoreTitles);
        else if (!shell.restoreTitles.empty())
        {
            launcher::pack::PackSource source;
            source.path = shell.restoreFile;
            source.name = launcher::pathText(shell.restoreFile.filename());
            std::string message;
            const bool ok = app.importPackOf(*shell.restoreTitles.front(), source, message);
            toast(message, ok ? theme::kTeal : theme::kRed);
            if (ok && then)
                then();
        }
    }

    bool gameBackupHere() { return launcher::caps().runsTools || launcher::caps().hasPackImport; }

    void gameBackupRows(App &app, Rect r, float &y)
    {
        const bool phone = phoneSet(), several = core::kSeveralTitles;
        para(r, y, phone ? tr("Keep a copy of the game pack for a reinstall or a new phone, so that you don't have to make it again.")
                         : tr("Keep a copy of the game that was built, for a reinstall or another computer of the same kind, so that you don't have to build it again."));
        para(r, y, tr("Your saves and settings are not in it. It's made from your disc: keep it for yourself and don't share it."), theme::kFaint);
        const bool free = app.takes() && !app.gameRunning && !savingPacks();
        const bool canKeep = !phone || launcher::pack::canSave() || app.packDemo; // (an Android before 10 can only take one back)
        const float h = theme::tap(38);
        bool anyBuilt = false;
        for (const core::Title &t : core::kTitles)
        {
            const bool built = app.titleBuilt(t);
            anyBuilt = anyBuilt || built;
            if (several)
                y += row({r.x, y, r.w, 0}, t.title, titleState(app, t)) + px(2);
            // ("##": the same words for each title)
            const int hit = ui::buttonRow(r, y, {{tr("Back up") + "##game-" + t.id, ButtonStyle::Secondary, theme::icon::kSave, free && built && canKeep},
                                                 {tr("Restore") + "##game-" + t.id, ButtonStyle::Ghost, theme::icon::kUndo, free}}, h);
            if (hit == 0)
                backUp(app, {&t});
            else if (hit == 1)
                askRestore(app, {&t});
            y += px(4);
        }
        if (several)
        {
            divider(r, y);
            const int hit = ui::buttonRow(r, y, {{tr("Back up both games") + "##compiled", ButtonStyle::Ghost, theme::icon::kSave, free && anyBuilt && canKeep},
                                                 {tr("Restore both games") + "##compiled", ButtonStyle::Ghost, theme::icon::kUndo, free}}, h);
            if (hit == 0)
                backUp(app, allTitles());
            else if (hit == 1)
                askRestore(app, allTitles());
            y += px(4);
        }
        gameBackupNote(app, r, y);
    }

    void gameBackupNote(App &app, Rect r, float &y)
    {
        if (const launcher::Task *t = app.task.get(); t && !t->finished && (t->kind == "game_backup" || t->kind == "game_restore"))
        {
            busyLine(r, y, t->total > 0 ? trf("{0}: {1} of {2} MB", {t->title, std::to_string(t->done), std::to_string(t->total)}) : t->title);
            y += px(30);
            ui::wakeAt(ui::state.wall + 0.25);
        }
        else if (savingPacks())
        {
            busyLine(r, y, tr("Saving the copy..."));
            y += px(30);
        }
        else if (!app.gameCopyError.empty())
            para(r, y, app.gameCopyError, theme::kRed);
        else if (!app.gameCopyNote.empty())
            para(r, y, app.gameCopyNote, theme::kTeal);
    }

    void haveBackupButton(App &app, Rect r, float &y)
    {
        if (!gameBackupHere())
            return;
        const std::string label = tr("I have a backup");
        const float h = px(theme::tap(38));
        if (ui::button(label, {r.x, y, std::min(r.w, ui::buttonWidth(label, theme::icon::kUndo)), h}, ButtonStyle::Ghost, theme::icon::kUndo, app.takes() && !app.gameRunning))
            askRestore(app, {&core::openTitle()});
        y += h + px(8);
        gameBackupNote(app, r, y);
    }
}
