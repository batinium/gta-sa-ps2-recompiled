// [shared] The one place where the launcher and the game change places on the screen, so that they look like one window: the launcher shows
// until the game has its first picture, goes, and comes back where the game was, or ends, when the game has ended
// (docs/LAUNCHER.md "The game's way back"). The game's side is src/platform/launcher_link.cpp and exit_game.cpp.
#pragma once

#include <functional>
#include <string>

namespace launcher
{
    class App;
}

namespace screens::gamewindow
{
    inline bool noWindow = false;                // a hidden test run: every step is taken and logged, no window is shown, hidden or raised
    inline std::function<bool(bool on)> graphics; // main.cpp: the launcher's graphics let go, or made again with a frame drawn

    void offerLink(launcher::App &app); // the game about to start is told where our window is
    void notPlayed(launcher::App &app, const std::string &why);                    // it could not be started
    void stepAside(launcher::App &app);  // Play has started the game: make way at its first picture, minimize, close or stay
    // every turn of the main loop, also while we are away: hears the game, sees it end. The launcher comes back; started by
    // RecompLauncher it comes back after a normal end and leaves with the game's exit code after any other
    void followGame(launcher::App &app);
    double lookEvery(); // seconds between two looks at what the game says; 1e9: nothing to hear
    bool starting();    // the game has shown no picture yet
    bool oneWindow();       // SA_ONE_WINDOW=1; off by default until it was looked at on a real screen
    bool gameClosing();     // the player has ended it: our window is back, the game writes its last files
    void drawStarting(launcher::App &app); // "Starting" over the page
    // the launcher's window was closed. While the game starts: the game ends too. By RecompLauncher's rules this process lives as long
    // as its game: waits for the end
    void windowGone(launcher::App &app);
    void pressPlay(launcher::App &app); // Play, for a hidden test run (SA_PLAY_SCRIPT "play")
    int exitCode(); // what this process ends with
}
