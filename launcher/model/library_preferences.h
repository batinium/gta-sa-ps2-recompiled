// Shared launcher metadata lives outside each project's game files and backups.
#pragma once

#include "util/sa_home.h"
#include <map>

namespace launcher::library
{
    inline std::filesystem::path preferencesRoot()
    {
        const auto overrideRoot = sa_home::env("DT_SHARED_ROOT");
        const auto home = overrideRoot.empty() ? sa_home::defaultHome() : sa_home::fromUtf8(overrideRoot);
        return home.is_absolute() ? home / "metadata" / "library" : std::filesystem::path();
    }

    inline std::filesystem::path preferencesFile()
    {
#if defined(__ANDROID__) || defined(SA_IOS)
        // Standalone mobile apps have their own settings and no other launcher to synchronize.
        if (sa_home::env("DT_SHARED_ROOT").empty())
            return {};
#endif
        const auto root = preferencesRoot();
        return root.empty() ? root : root / "launcher.ini";
    }

    using Preferences = std::map<std::string, std::string>;
    std::string launcherSettings(const std::filesystem::path &build, const std::filesystem::path &file, const Preferences &keys);
    void saveLibraryValues(const std::filesystem::path &file, const Preferences &current, Preferences &snapshot,
                           const Preferences &defaults);
}
