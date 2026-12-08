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

    void App::startSavesExport(const fs::path &zip)
    {
        if (busy())
            return;
        savesNote.clear();
        savesError.clear();
        fs::path dest = zip;
        if (dest.empty()) // a phone: into the folder its share sheet may hand out (files/share on Android)
        {
            dest = gameBuild() / "share";
            std::error_code ec;
            fs::create_directories(dest, ec);
        }
        runSavesNative("saves_export", tr("Exporting your saves"), {"export", pathText(dest)});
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
                const share::Result res = share::shareFiles({path}, "application/zip", tr("GTA San Andreas Recompiled: your saves"));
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
