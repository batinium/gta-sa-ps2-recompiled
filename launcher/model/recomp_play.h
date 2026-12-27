// [shared] Our launcher as the program RecompLauncher's Play starts (docs/LAUNCHER.md "Started by RecompLauncher"):
// `--play-window`, or `--play` with RECOMPLAUNCHER=1. This process then lives until the game has ended, ends with it and passes its
// exit code on. The game stays in our process group: RecompLauncher's Close Game ends that group (Windows: its job), and a game in
// a session of its own went on without it. Header-only, standard C++ (tests/tools/test_recomplauncher.py).
#pragma once

#include "recomp_link.h"

#include <atomic>
#include <csignal>

namespace recomp_play
{
    namespace fs = std::filesystem;
    // The older RecompLauncher preference, read only to migrate an explicit choice
    // to the launcher's per-title setting.
    inline constexpr const char *kFile = "recomplauncher-play.ini";
    inline constexpr const char *kKey = "play_opens"; // launcher (also without the file), game
    inline constexpr int kExitNotBuilt = 64;          // recomplauncher.json exit_codes

    inline bool active = false;             // started by RecompLauncher's Play
    inline bool windowless = false;         // an explicit --play command has no launcher window
    inline std::atomic<bool> asked{false};  // SIGTERM, SIGINT or SIGHUP: the game is closed, then we end

    // where the choice is: the data folder of this run, else the one noted in the source folder. Empty: no RecompLauncher here
    inline fs::path choiceFile(const fs::path &root)
    {
        fs::path data = recomp_link::given();
        if (data.empty() && !root.empty())
            data = recomp_link::notedData(root);
        return data.empty() ? data : data / kFile;
    }

    inline bool gameAtOnce(const fs::path &file)
    {
        std::ifstream in(file, std::ios::binary);
        std::string line, value;
        while (!file.empty() && std::getline(in, line))
            if (const size_t eq = line.find('='); eq != std::string::npos && sa_util::trimBlank(line.substr(0, eq)) == kKey)
                value = sa_util::trimBlank(line.substr(eq + 1));
        return value == "game";
    }

    // What tools/recomplauncher.py waits for (SA_PLAY_NOTE names the file): "open" once the window shows, "played" once a game was
    // started. Nothing written when this process ends or hangs: it starts the game itself.
    inline void noteWindow(const char *what)
    {
#ifdef _WIN32
        const wchar_t *v = _wgetenv(L"SA_PLAY_NOTE");
        const fs::path file = v ? fs::path(v) : fs::path();
#else
        const fs::path file = launcher::pathFrom(sa_env::strOr("SA_PLAY_NOTE"));
#endif
        if (!file.empty())
            std::ofstream(file, std::ios::binary | std::ios::app) << what << '\n';
    }

    inline void catchSignals()
    {
#ifndef _WIN32
        for (const int s : {SIGTERM, SIGINT, SIGHUP})
            std::signal(s, [](int) { asked = true; });
#endif
    }
}
