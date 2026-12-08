// The launcher's OS pieces on Android: the app's own folders (SDL3 asks the activity for them) and the system language.
// The rest a phone shares is in system_sdl_common.cpp. Built only for Android (the phone build, docs/LAUNCHER.md).
#include "system.h"

#include <SDL3/SDL.h>

#include <unistd.h>

namespace fs = std::filesystem;

namespace launcher
{
    fs::path exePath()
    {
        char buffer[4096];
        const ssize_t n = ::readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
        return n > 0 ? fs::path(std::string(buffer, size_t(n))) : fs::path();
    }

    // The app has two places of its own: the internal storage (private, always there) and the external one (the app's
    // folder on shared storage, which the user and a USB cable can reach). Saves and the data home go in the first; what
    // the user hands over or takes out (backups, reports) in the second; the desktop's other folders fall back to those.
    fs::path knownFolder(Folder which)
    {
        const char *internal = SDL_GetAndroidInternalStoragePath();
        const char *external = SDL_GetAndroidExternalStoragePath();
        const fs::path inner = internal ? fs::path(internal) : fs::path("/data/local/tmp");
        const fs::path outer = external ? fs::path(external) : inner;
        switch (which)
        {
        case Folder::LocalAppData: return inner;
        case Folder::Documents: return outer / "Documents";
        case Folder::Downloads: return outer / "Downloads";
        case Folder::Desktop: return outer;
        }
        return inner;
    }

    std::string systemLanguage()
    {
        int count = 0;
        SDL_Locale **locales = SDL_GetPreferredLocales(&count);
        std::string out = "en";
        if (locales && count > 0 && locales[0] && locales[0]->language)
        {
            out = locales[0]->language;
            if (locales[0]->country && *locales[0]->country)
                out += std::string("-") + locales[0]->country;
        }
        SDL_free(locales);
        return out;
    }
}
