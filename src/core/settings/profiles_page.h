// The settings profiles for both games (src/settings/profiles.h, docs/SETTINGS.md "Profiles and updates"): the Profiles page of the
// settings menu and the control channel's `profile` command. Every platform; the logic is in settings::profiles, this file only
// connects it to the settings registry, the touch layout and the menu. What differs per game is handed in: which files a profile
// holds (settings::profiles::useMembers; San Andreas' list when never called) and how the settings are read again after a profile
// was loaded (Hooks).
#pragma once

#include "settings/profiles.h"

#include <filesystem>
#include <functional>
#include <string>

namespace core::profiles
{
    struct Hooks
    {
        // Main thread. A profile was loaded or a backup restored: the settings files hold new values; read them and apply them
        // (San Andreas: settings::reload, which reads sa.ini again; Bully: reads settings.json again). The touch layout is reloaded
        // by the page itself.
        std::function<void()> reloadSettings;
        // Not empty: the game does not fill its settings from the default profile at start (start() with migrate false): the "Make selected the
        // default" row is locked and shows this text.
        std::string noDefaultNote;
        // A line of the settings file that says which version wrote it: loading a profile without it takes it out of the file, so that
        // reloadSettings can see that the profile is older. Empty: the file keeps such a line, like every other that is no setting.
        std::string versionLine;
    };
    // Main thread, before settings::load(): the Profiles page.
    void registerSettings(Hooks hooks);
    // Main thread, before settings::load(): versioned settings. Backs up and migrates when this build is newer, fills a
    // missing sa.ini from the default profile (a reinstall), and remembers where the files are for the page.
    // `readOnly`: a test run (hidden): nothing is written, the page refuses changes (SA_PROFILES_ALLOW=1 allows them).
    // `migrate` false: no start-up work (backup at an update, migration, the default profile filled in): that is for sa.ini; the page and
    // the command still work (Bully keeps its own settings.json migration, bully/settings_file.h).
    settings::profiles::Report start(const std::filesystem::path &settingsDir, const std::filesystem::path &dataDir,
                                     const std::string &version, bool readOnly, bool migrate = true);
    // Main thread, before runtime.run(): the `profile` command.
    void install();
}
