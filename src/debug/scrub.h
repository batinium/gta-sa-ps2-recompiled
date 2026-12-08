// [sa] The scrubbing of texts that leave the game in a debug bundle (docs/DEBUGGING.md, docs/PRIVACY.md). The same rules as
// tools/bugreport.py's scrub_text (the home folder becomes ~, the user name <user>, the disc image's path <disc image>) plus
// the phone ones of DeviceReport.java (content:// links, shared-storage and app folders, e-mail addresses). Phones have no
// Python, so the bundle (src/debug/bundle.h) is made in C++; tools/debug_bundle_check.py holds the two to the same text.
//
// Standard library only (no platform, no game): the unit test builds this file alone.
#pragma once

#include <string>
#include <vector>

namespace sa_debug
{
    struct ScrubRules
    {
        std::vector<std::string> homes;    // the spellings of the home folder (see homeSpellings)
        std::string user;                  // the account's name ("" or shorter than 3 characters: not replaced)
        std::vector<std::string> isoPaths; // the disc image's path as the settings hold it
        // The phone rules (content://, /storage, /sdcard, /data/user, /data/app, e-mail addresses): on by default
        bool phoneRules = true;
    };

    // tools/bugreport.py home_dirs: `home` as given, its real path and its forward-slash form, trailing separators cut,
    // longest first (one-character ones left out).
    std::vector<std::string> homeSpellings(const std::string &home);
    // HOME / USERPROFILE and LOGNAME / USER / USERNAME of this process, the way bugreport.py finds them.
    ScrubRules rulesFromEnvironment();

    std::string scrub(const std::string &text, const ScrubRules &rules);
    // sa.ini: the iso= lines dropped, then scrubbed
    std::string scrubIni(const std::string &text, const ScrubRules &rules);
    // The disc image paths an ini names (iso=...)
    std::vector<std::string> isoPathsFromIni(const std::string &text);
    // False for anything that must never be in a bundle (the disc, programs, saves, caches): bugreport.py allowed()
    bool allowedName(const std::string &path);
}
