// How Play starts the game. The desktop launcher starts it as a process of its own and steps aside (the game plays on
// when the launcher closes); a phone's launcher cannot spawn anything: on iOS the game runs in the same process (control
// goes to the game's entry point once Play is chosen), on Android Play starts the game's activity, which lives in a
// process of its own. App::play builds one GameLaunch and hands it to the GameLauncher the caps pick, so the launcher's
// own logic (the checks before, the mods boot log, "Playing" and Stop game) is the same on every platform.
//
//   spawn      a child process (model/process.h), its output in a log file: what the desktop launcher has always done
//   handover   the platform's hook enters the game; there is no child to watch unless the platform says so
//
// caps().spawnsGame picks (model/caps.h). SA_LAUNCHER_GAME=spawn|handover overrides it (a desktop test of the phone's set
// that wants a real game, or none).
#pragma once

#include "caps.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace launcher
{
    // Everything a game start needs, as data a hook can read (an Intent's extras, setenv before the game's entry).
    struct GameLaunch
    {
        std::filesystem::path exe;                    // spawn: the game's program; handover: not used
        std::vector<std::string> args;                // after the program: the disc image
        std::filesystem::path cwd;                    // the build / data folder
        std::vector<std::pair<std::string, std::string>> env; // added to the game's environment (the data home, the native paths)
        std::filesystem::path outputFile;             // the game's stdout and stderr (spawn)
        std::filesystem::path disc;                   // the disc image
        bool inOurGroup = false;                      // spawn: stays in our process group (model/recomp_play.h)
        std::filesystem::path packDir;                // the imported game pack's folder (a phone), empty on a desktop
    };

    class GameLauncher
    {
    public:
        virtual ~GameLauncher() = default;
        virtual const char *name() const = 0; // "spawn", "handover"
        virtual bool start(const GameLaunch &launch, std::string &error) = 0;
        // false once the game has ended; a handover without a way to know says true until the process ends
        virtual bool running() = 0;
        virtual int exitCode() = 0;      // valid once running() is false
        virtual void requestClose() = 0; // Stop game: asks as a player's Cmd+Q does
        virtual void kill() = 0;         // what follows when it did not close
        // the game's window to the front, from a launcher that is shown while it runs (Android's app icon after Home)
        virtual bool canShow() const { return false; }
        virtual void show() {}
    };

    std::unique_ptr<GameLauncher> makeSpawnLauncher();    // game_launcher.cpp: the desktop's way (Process)
    std::unique_ptr<GameLauncher> makeHandoverLauncher(); // the phone's way, through the platform's hooks below
    // the one these caps use (SA_LAUNCHER_GAME overrides)
    std::unique_ptr<GameLauncher> makeGameLauncher(const Caps &caps);

    // What the platform supplies to a handover. iOS: `enter` stores the launch for the game's entry (ios_main.mm) and
    // the launcher's loop ends; the game then runs in this process. Android: `enter` starts SAActivity with the
    // launch as its Intent extras; `alive` asks whether its process still is, `close` and `kill` end it, `show` goes back to it.
    struct HandoverHooks
    {
        std::function<bool(const GameLaunch &, std::string &error)> enter;
        std::function<bool()> alive;  // absent: the game runs until this process ends
        std::function<void()> close;  // absent: nothing to ask
        std::function<void()> kill;
        std::function<void()> show;   // absent: the launcher has no way to it
    };
    void setHandoverHooks(HandoverHooks hooks);
    bool hasHandoverHooks();
    bool handoverGameAlive(); // the game's own process runs, also one that an earlier launcher started (Android); false where nobody can say
}
