// [sa] Run reports (docs/REPORTING.md): the run log, crash and freeze bundles, the plugin health table, safe mode.
//
// Run log: every stderr / stdout line (C stdio and std::cerr / std::cout) still reaches the terminal or the launcher's
// file as before and is also copied into a fixed in-memory ring. One writer thread drains the ring into
// logs/game-<YYYYmmdd-HHMMSS>.log next to sa.ini; the thread that logs never waits for the disk (when the writer falls
// behind, the oldest unwritten lines are dropped and counted). Repeats are collapsed, a flooding tag is rate-limited,
// one file stops at 8 MB with its head and a rolling tail, 5 logs and 64 MB are kept.
//
// Bundles: a fatal signal (SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT), a guest fault the runtime reports (a branch to
// no code, the game's main thread ending) or a game thread that makes no frame for 8 s outside a loading screen writes
// crashes/crash-<YYYYmmdd-HHMMSS>/ with the log's last lines, the guest registers known, the health table, the bug
// capture's state.txt and, while the window still draws, its last frames. 5 crash folders and 10 captures are kept,
// at most 100 MB for both.
//
// Health: each optional plugin registers a row (name, what it does, on / off) and counts errors, refusals and notes.
// A plugin that reaches the error limit (Expert > Reports, SA_HEALTH_LIMIT) is switched off for the session where it
// has a switch. `report` control command, F10 page, state.txt and crash bundles show the table.
//
// Safe mode: SA_SAFE=1 or Shift held while the game starts (macOS / Windows) starts without the optional plugins.
#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

class PS2Runtime;

namespace gtasa::diag
{
    // main(), first: the log sink (stdio and iostreams) and the fatal-signal hook. SA_RUNLOG=0: neither.
    void installSink();
    // main(), right after installSink: SA_SAFE=1 or a held Shift turn the optional plugins off through their own
    // environment switches (before anything reads them).
    void applySafeMode();
    bool safeMode();
    // main(), once the settings are loaded and the game will really start: the reports folder (next to sa.ini, or
    // the app's files folder on Android), the old logs / bundles pruned, the abnormal-end check, the writer thread.
    void startRunLog();
    // main(), after the plugins are installed and before the game runs: the log header (plugins, mods), the commands
    // (report, crashtest, freezetest, runlog), the watchdog.
    void ready(PS2Runtime &runtime);
    // main(), on a normal exit: the log is drained and the run marked as ended normally.
    void shutdown();
    // [sa] the game thread ended with nobody asking for a stop (SA_UNEXPECTED_EXIT=0: off): a crash bundle, written before the exit
    void reportUnexpectedExit(const char *why);
    // Main thread, each host frame in the UI callback: toasts, auto-off switches, the F10 page.
    void frame();
    void registerSettings();
    bool pageOpen(); // the report page (Report a problem) has the mouse and keyboard
    std::string reportPageName(); // where the page is for the device in use: its key ("Ctrl+Shift+F10"), "F5 > Tools", or "the menu's Tools tab"
    void openPage(bool open); // [sa] the unified menu's Tools tab opens it
    bool gameStalled(); // [sa] the freeze watchdog saw the game thread stop (no game frame for diag.freeze_s seconds)
    // [sa] FREEZE: text a module adds to every crash / freeze report (crash.txt, after the EE threads). Called on the watchdog's thread
    // while the game thread may be stuck: read atomics only, take no lock the game thread can hold. Register at install.
    void addFreezeInfo(std::function<std::string()> fn);

    // the sink is in place (the bug capture's log tail comes from it)
    bool sinkActive();
    // [sa] a platform's own log pump (Android, no sink) passes each finished line: the guest-fault check the sink does on desktops
    void noteLogLine(const char *line, size_t n);
    // the last `n` log lines (oldest first), repeats collapsed
    std::vector<std::string> tailLines(size_t n);
    // reports folder (sa.ini's folder or the app's files folder)
    std::string reportsRoot();

    // src/debug/crash.cpp, inside the fatal-signal / abort handler: async-signal-safe (no allocation, no locks taken,
    // write(2) only). Writes the crash bundle.
    void onFatalSignal(int sig, const void *hostPc, const void *faultAddress);

    namespace health
    {
        // A plugin's row. `off` (optional) switches it off for the session; it runs on the main thread.
        void add(const char *name, const char *description, bool enabled, std::function<void()> off = {});
        void setEnabled(const char *name, bool enabled);
        // Counters (any thread). error: something failed that should not have; refusal: a mod file or request the
        // plugin declined on purpose (unsupported); note: worth knowing. `message` becomes the row's last message.
        void error(const char *name, const std::string &message);
        void refusal(const char *name, const std::string &message);
        void note(const char *name, const std::string &message);
        std::string table(); // the text table (report command, state.txt)
    }
}
