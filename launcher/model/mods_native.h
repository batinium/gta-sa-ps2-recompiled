// The mods folder without Python: the same operations as tools/mods.py (list, install, install-inbox, enable, disable,
// enable-all, disable-all, earlier, later, remove), in plain C++17 and the standard library, so a launcher that cannot
// start a process (a phone: model/caps.h runsTools off) has a working Mods page. The installing is
// src/game/sa_mod_install.cpp (the phone installer); the folder layout, modmanager.ini, the load order and the answers'
// JSON are tools/mods.py's. tools/mods_parity_check.py runs both on the same folders and compares.
//
// Nothing here uses the launcher's types, so the parity test builds it on its own (tests/mods_native/).
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace launcher::modsnative
{
    struct Outcome
    {
        bool ok = false;
        std::string json;        // the answer, as tools/mods.py prints it in its `@sa {...}` event (ok: result/command/..., else empty)
        std::string errorCode;   // a failure's code (tools/mods.py's: not_found, no_mod, mod_empty ...)
        std::string errorMessage;
    };

    // The folder the game reads (src/game/sa_mods.cpp rootDirectory, tools/mods.py mods_root): SA_MODS_DIR, else mods_dir= in
    // `settingsIni` (sa.ini; SA_SETTINGS_INI replaces it), else `fallback`.
    std::filesystem::path root(const std::filesystem::path &settingsIni, const std::filesystem::path &fallback);

    // One command with tools/mods.py's arguments: {"list"}, {"install", PATH..., ["--one"]}, {"install-inbox"}, {"enable-all"},
    // {"disable-all"}, {"enable", NAME}, {"disable", NAME}, {"earlier", NAME}, {"later", NAME}, {"allow", NAME}, {"revoke", NAME}, {"remove", NAME}, {"remove-inbox", NAME} (not in tools/mods.py: phones).
    // Blocking: call it off the UI thread. Never throws.
    Outcome run(const std::filesystem::path &modsRoot, const std::vector<std::string> &args);
}
