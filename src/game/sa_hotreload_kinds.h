// [sa] Which data files a running game can read again (docs/MODS.md "Changing mods while playing"). Pure C++ (no game, no runtime): the
// mods layer asks `isLive(discPath)` to decide whether a data mod still needs a restart, the runtime half (sa_hotreload.cpp) does the
// reloading and reports a failure here, and tools/hotreload_check.py tests this file headless.
//
// A kind is one disc file whose loader (a function of the INIT.NM overlay, sa_addr.h) can be called again on the live game. `verified`
// is set only for loaders a hidden run showed to work (reloading an unchanged file left the tables as they were, a changed file
// changed them, no crash); the others are listed so the probe can test them, and only run with SA_HOTRELOAD_ALL=1.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace gtasa::hotreload
{
    struct Kind
    {
        const char *name;     // control channel / log name ("handling")
        const char *discPath; // normalized disc path ("DATA/HANDLING.CFG")
        const char *label;    // plain words for the Mods page ("handling")
        uint32_t fn;          // loader address (INIT.NM)
        uint32_t arg;         // a0 of the loader (0 = none)
        bool verified;        // checked live: on by default
    };
    const std::vector<Kind> &kinds();
    const Kind *byName(const std::string &name);
    const Kind *byPath(const std::string &discPath); // case-insensitive, either slash

    // The setting mods.hot_reload_world (default on). Off: every data file asks for a restart, as before.
    void setLiveEnabled(bool on);
    bool liveEnabled();
    // The file is read again while the game runs: the setting is on, the kind is verified (or SA_HOTRELOAD_ALL=1), and its last
    // reload did not fail.
    bool isLive(const std::string &discPath);
    // A reload reloadFailed (the guest call did not return, the overlay could not be laid in): the file needs a restart from now on.
    void markFailed(const std::string &discPath, const std::string &why);
    void clearFailed(const std::string &discPath); // a new attempt (the file changed again)
    bool reloadFailed(const std::string &discPath);
    std::string failedWhy(const std::string &discPath);
    // The safety net turned the whole feature off for this run (a reload hung): every file needs a restart.
    void disableForRun(const std::string &why);
    bool disabledForRun();
    std::string disabledWhy();
}
