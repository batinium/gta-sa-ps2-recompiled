// Handing the report to the person (docs/REPORTING.md): a phone shows the system's share sheet, a computer opens the folder
// with the file selected and puts the file's path on the clipboard. The launcher only names the files; the sheet is the
// platform's (Android: LauncherBridge.shareFiles -> ShareHelper over JNI, launcher/model/android_bridge.cpp; iOS:
// sa_launcher_host.share -> UIActivityViewController, src/ios/ios_launcher.mm). Nothing is uploaded by this code.
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace launcher::share
{
    // paths: absolute paths of existing files; mime: "application/zip", or "*/*" for a mix; title: the sheet's title.
    // Returns how many files the sheet was opened for (0: it could not be). Any thread of the launcher.
    using FilesHook = std::function<int(const std::vector<std::string> &paths, const std::string &mime, const std::string &title)>;

    void setHook(FilesHook hook);
    bool isSheet(); // a hook is set: the button says "Share"; else "Show in folder"

    struct Result
    {
        enum How
        {
            None,   // nothing was done (see message)
            Sheet,  // the system's share sheet is up
            Folder, // the folder was opened and the path copied
        };
        How how = None;
        std::string message; // one line, translated, for a toast
    };
    Result shareFiles(const std::vector<std::string> &paths, const std::string &mime, const std::string &title);
}
