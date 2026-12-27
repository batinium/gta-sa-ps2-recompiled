// The Saves page's native half (model/saves_native.h): importing a PS2 save, exporting the card as a zip, and on a phone (no
// tools to run) the list, backup and restore that tools/backup.py does on a computer. Built into every launcher.
#include "tasks.h"
#include "tasks_internal.h"
#include "core/i18n.h"
#include "system.h"

#include "model/saves_native.h"
#include "model/report_share.h"
#include "util/env.h"
#include "util/str.h"

namespace launcher
{
    namespace fs = std::filesystem;

    // a phone has no Python: the same operations run in C++. SA_NATIVE_SAVES=1 makes a computer's launcher do the same (a check)
    bool App::nativeSaves() const { return !caps().runsTools || sa_env::is1("SA_NATIVE_SAVES"); }

    namespace
    {
        savesnative::CardGame saveCardOf(const core::Title &t)
        {
            savesnative::CardGame card = {core::kGame.cardPrefix, core::kGame.cardFolder, core::kGame.savesName, core::kGame.saveFile};
            if (t.cardFolder)
                card = {t.cardPrefix, t.cardFolder, t.savesName, t.saveFile, t.saveSize, t.saveTag, t.quickMark, t.title};
            card.gameId = t.id;
            card.psv = core::kGame.psvSaves;
            return card;
        }

        // the open title's card, and the other titles' to tell whose save a refused one is
        void useOpenCard()
        {
            static savesnative::CardGame others[core::kTitleCount];
            savesnative::CardGame card = saveCardOf(core::openTitle());
            for (const core::Title &t : core::kTitles)
                if (&t != &core::openTitle() && t.saveSize)
                    others[card.otherCount++] = saveCardOf(t);
            card.others = others;
            savesnative::setCard(card);
        }
    }

    void App::runSavesNative(const std::string &kind, const std::string &title, const std::vector<std::string> &args)
    {
        useOpenCard();
        const fs::path data = savesFolder();
        runNativeJob(kind, title, "(in the launcher, no tool) saves " + sa_util::join(args, " "), [data, args](const modsnative::Sink *) { return savesnative::run(data, args); });
    }

    void App::startSavesImport(const fs::path &source)
    {
        if (!takes())
            return;
        savesNote.clear();
        savesError.clear();
        runSavesNative("saves_import", tr("Importing a save"), {"import", pathText(source)});
    }

    namespace
    {
        // where an export goes: the place chosen, or on a phone (nothing chosen) its share folder (files/share on Android) for the share sheet
        fs::path exportPlace(const fs::path &chosen, const fs::path &gameBuild)
        {
            if (!chosen.empty())
                return chosen;
            std::error_code ec;
            fs::create_directories(gameBuild / "share", ec);
            return gameBuild / "share";
        }

        std::vector<savesnative::TitleCard> titleCards(const App &app)
        {
            std::vector<savesnative::TitleCard> out;
            for (const core::Title &t : core::kTitles)
                out.push_back({t.id, saveCardOf(t), app.titleData(t)});
            return out;
        }
    }

    void App::startSavesExportAll(const fs::path &chosen)
    {
        if (!takes())
            return;
        savesNote.clear();
        savesError.clear();
        runNativeJob("saves_export", tr("Backing up both games"), "(in the launcher, no tool) saves export-both",
                     [titles = titleCards(*this), dest = exportPlace(chosen, gameBuild())](const modsnative::Sink *) { return savesnative::exportTitles(titles, dest); });
    }

    void App::startSavesRestoreAll(const fs::path &file)
    {
        if (!takes())
            return;
        savesNote.clear();
        savesError.clear();
        runNativeJob("saves_import", tr("Restoring both games"), "(in the launcher, no tool) saves restore-both " + pathText(file),
                     [titles = titleCards(*this), file](const modsnative::Sink *) { return savesnative::restoreTitles(titles, file); });
    }

    // An export job: the "{dest}" in `args` becomes the folder or file chosen, or on a phone (nothing chosen) its share folder
    // (files/share on Android) for the share sheet.
    void App::startSavesExportJob(const std::string &title, std::vector<std::string> args, const fs::path &chosen)
    {
        if (!takes())
            return;
        savesNote.clear();
        savesError.clear();
        const fs::path dest = exportPlace(chosen, gameBuild());
        for (std::string &a : args)
            if (a == "{dest}")
                a = pathText(dest);
        runSavesNative("saves_export", title, args);
    }

    void App::startSavesExport(const fs::path &zip) { startSavesExportJob(tr("Exporting your saves"), {"export", "{dest}"}, zip); }

    void App::startSavesExportOne(const std::string &save, const std::string &format, const fs::path &dest)
    {
        startSavesExportJob(tr("Exporting a save"), {"export-save", save, "{dest}", format}, dest);
    }

    fs::path App::quickSavesFolder() const { return savesFolder() / "mc0" / sa_util::quicksave::kFolder; }

    void App::readQuickSaves()
    {
        useOpenCard(); // no save job runs now
        quickSaves = sa_util::quicksave::listSaves(quickSavesFolder(), savesnative::quickFormat());
    }

    void App::startSavesExportQuick(const std::string &file, const fs::path &dest)
    {
        startSavesExportJob(tr("Exporting a save"), {"export-quick", file, "{dest}"}, dest);
    }

    void App::deleteQuickSave(const std::string &file)
    {
        std::error_code ec;
        fs::remove(quickSavesFolder() / sa_util::pathOf(file), ec);
        readQuickSaves();
    }

    void App::startSavesExportCard(const fs::path &dest)
    {
        startSavesExportJob(tr("Exporting your saves as a memory card image"), {"export-card", "{dest}"}, dest);
    }

    // the answer of a saves task: the Saves sheet shows savesNote / savesError, then the lists are read again
    void App::finishSavesTask(const std::string &kind, bool ok, const std::string &message, const std::string &path)
    {
        if (ok)
        {
            savesError.clear();
            savesNote = message;
            if (kind == "saves_export" && !path.empty() && share::isSheet())
            {
                const bool zip = sa_util::endsWith(sa_util::lower(path), ".zip");
                const share::Result res = share::shareFiles({path}, zip ? "application/zip" : "application/octet-stream",
                                                            trf("{0}: your saves", {core::kGame.name}));
                if (res.how == share::Result::None && !res.message.empty())
                    savesNote += " " + res.message;
            }
        }
        else
        {
            savesNote.clear();
            savesError = message.empty() ? tr("That did not work.") : message;
        }
        say(ok ? savesNote : savesError);
    }
}
