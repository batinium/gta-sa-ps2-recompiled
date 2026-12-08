// [sa] The game's side of the settings profiles (src/settings/profiles.h, docs/SETTINGS.md "Profiles and updates"): the
// Profiles page of the settings menu and the control channel's `profile` command. Every platform; the logic is in
// settings::profiles, this file only connects it to the settings registry, the touch layout and the menu.
#pragma once

#include "settings/profiles.h"

#include <filesystem>
#include <string>

namespace gtasa::profiles
{
    // Main thread, before settings::load(): the Profiles page.
    void registerSettings();
    // Main thread, before settings::load(): versioned settings. Backs up and migrates when this build is newer, fills a
    // missing sa.ini from the default profile (a reinstall), and remembers where the files are for the page.
    // `readOnly`: a test run (hidden): nothing is written, the page refuses changes (SA_PROFILES_ALLOW=1 allows them).
    settings::profiles::Report start(const std::filesystem::path &settingsDir, const std::filesystem::path &dataDir,
                                     const std::string &version, bool readOnly);
    // Main thread, before runtime.run(): the `profile` command.
    void install();
}
