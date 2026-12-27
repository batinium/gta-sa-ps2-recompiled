// The launcher's OS pieces a phone shares (Android: system_android.cpp, iOS: system_ios.mm hold the rest): what SDL3 and
// POSIX answer the same on both. A phone has no file manager to open, no shortcut to make and no terminal; keeping the
// screen awake, opening a link and the clipboard are SDL's (docs/LAUNCHER.md, "SDL3 backend").
#include "system.h"
// attachParentConsole / lastErrorText / redirectOutput / freeBytes / processCpuSeconds / processId /
// closeInheritedFdsOnExec (the launcher starts no children on a phone; marking the descriptors is still right when
// something does). A phone's redirectOutput leaves stdio's buffers alone: SA_SYSTEM_POSIX_PHONE
#define SA_SYSTEM_POSIX_PHONE 1
#include "system_posix.h"

#include <SDL3/SDL.h>

#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/statvfs.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace launcher
{
    // a phone has no file manager the launcher can open at a folder (caps().hasFileManager is off: no such button)
    void openFolder(const fs::path &) {}
    void revealFile(const fs::path &) {}
    void openFile(const fs::path &) {}

    std::string packagedText(const std::string &name)
    {
        size_t n = 0;
        void *data = SDL_LoadFile(name.c_str(), &n);
        std::string out(static_cast<const char *>(data), data ? n : 0);
        SDL_free(data);
        return out;
    }

    void openUrl(const std::string &url) { SDL_OpenURL(url.c_str()); }

    bool copyText(const std::string &utf8) { return SDL_SetClipboardText(utf8.c_str()); }

    // dup-ok: one definition per platform of the declaration in model/system.h
    std::string pasteText()
    {
        char *t = SDL_GetClipboardText();
        std::string out = t ? t : "";
        SDL_free(t);
        return out;
    }

    bool createShortcut(const fs::path &, const fs::path &, const fs::path &, const std::string &, std::string &error)
    {
        error = "a phone has no shortcuts to make";
        return false;
    }

    void keepAwake(bool on)
    {
        if (on)
            SDL_DisableScreenSaver();
        else
            SDL_EnableScreenSaver();
    }

    void openTerminal(const std::string &) {}

    // a phone's launcher never restarts itself after an update (a store updates it): this only polls, for completeness
    void waitForProcessExit(unsigned long pid, double seconds)
    {
        for (double waited = 0; waited < seconds; waited += 0.05)
        {
            if (::kill(pid_t(pid), 0) != 0 && errno == ESRCH)
                return;
            ::usleep(50 * 1000);
        }
    }
}
