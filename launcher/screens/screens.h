// The launcher's window: a title bar, then one of three modes - Setup (a guided sequence until everything is ready),
// Home (Play) and Task (a build or another long tool running) - with Mods, Saves, Settings and Logs as sheets over
// them, dialogs and toasts on top. docs/LAUNCHER.md, "The player's flow".
#pragma once

#include "core/math.h"

#include <string>

namespace launcher
{
    class App;
}

namespace screens
{
    // what --screenshot shows: "" (what's next), setup:folder|disc|tools|game, home, task, sheet:saves|settings|logs|
    // folder|game[:display|graphics|audio|controls|game], mods[:cleo|conflicts|inbox|log|selected], dialog:restore|quit|
    // cancel, gallery; demo: running|count|link|firstlink|error|done|playing|stale|gameerror|mods (fake mods and boot logs)
    struct Options
    {
        std::string screen, demo;
        bool screenshot = false; // no window: a fixed size, nothing outside the window
        double clock = 0;        // where Home's moving scene starts, seconds (--clock: a picture of a given moment)
    };

    void startLauncherCheck(launcher::App &app);
    void init(launcher::App &app, const Options &options);
    // pixels per logical unit for this window and the player's interface size; sets theme::factor
    float interfaceScale(const launcher::App &app);
    void frame(launcher::App &app);           // the whole window, every frame
    void show(launcher::App &app, const std::string &screen); // as --screen (and --then)
    void openLibraryCard(const std::string &id);
    bool libraryDownloadsPending();
    bool multiplayerAsking();                 // Windows' firewall question is open and the game waits for it (a screenshot waits too)
    bool gameSettingsLoading();               // the game is still being asked for its settings (a screenshot waits)
    void requestQuit(launcher::App &app);     // the close button, Alt+F4: asks first while a task runs
    bool closing();                           // leave the frame loop
    void runPending();                        // file dialogs asked for during the frame: between frames only
    core::Color clearColor();
    std::string state();                      // where the window is, in one line (--state): sheet, mode, the page's step, the last task's result
}
