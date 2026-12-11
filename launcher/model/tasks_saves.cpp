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

    void App::runSavesNative(const std::string &kind, const std::string &title, const std::vector<std::string> &args)
    {
        const fs::path data = savesFolder();
        runNativeJob(kind, title, "(in the launcher, no tool) saves " + sa_util::join(args, " "), [data, args] { return savesnative::run(data, args); });
    }

    void App::startSavesImport(const fs::path &source)
    {
        if (busy())
            return;
        savesNote.clear();
        savesError.clear();
        runSavesNative("saves_import", tr("Importing a save"), {"import", pathText(source)});
    }

    // An export job: the "{dest}" in `args` becomes the folder or file chosen, or on a phone (nothing chosen) its share folder
    // (files/share on Android) for the share sheet.
    void App::startSavesExportJob(const std::string &title, std::vector<std::string> args, const fs::path &chosen)
    {
        if (busy())
            return;
        savesNote.clear();
        savesError.clear();
        fs::path dest = chosen;
        if (dest.empty())
        {
            dest = gameBuild() / "share";
            std::error_code ec;
            fs::create_directories(dest, ec);
        }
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
                                                            tr("GTA San Andreas Recompiled: your saves"));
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
