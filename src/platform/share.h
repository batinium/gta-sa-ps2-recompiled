// [sa] Handing files to the person (docs/DEBUGGING.md): a debug capture's zip goes out through the system's own way, never
// through the game. The game only names files.
//
//   Android  the share sheet (ACTION_SEND / SEND_MULTIPLE with a read grant on content:// links of ShareProvider; Java:
//            ShareHelper, native: src/android/share.cpp). Files must be under files/share/ or files/captures/.
//   iOS      UIActivityViewController (src/ios/ios_share.mm); a popover on an iPad.
//   desktop  the folder opens with the file in it (Finder / Explorer / the file manager) and the file's path is put on the
//            clipboard, so it can be pasted into a message or an upload form.
//
// Nothing is uploaded by this code. Main thread or any thread: the platform part is queued to the UI thread.
#pragma once

#include <string>
#include <vector>

namespace platform
{
    struct ShareResult
    {
        enum How
        {
            None,      // nothing was done (see message)
            Sheet,     // the system's share sheet is up (a phone)
            Folder,    // the folder was opened and the path copied (a computer)
        };
        How how = None;
        std::string message; // one line for a toast: where the files are, or why nothing happened
    };

    // `paths`: absolute paths of existing files; `mime`: "application/zip" ... (a hint for the sheet; "*/*" when mixed);
    // `title`: the sheet's title / the mail subject.
    ShareResult shareFiles(const std::vector<std::string> &paths, const char *mime, const char *title);

    // The system share sheet exists here (a phone), so the button says "Share"; else it says "Show in folder".
    bool shareIsSheet();
}
