// The one supported disc: what identifies it (src/main.cpp). tools/sa_disc.py holds the same values for the build.
#pragma once

namespace gtasa::disc
{
    constexpr const char *kElfName = "SLUS_209.46";
    constexpr const char *kElfSha1 = "f5f1965481d93dc1ff9d25a09ccc3fab0bede3bf";
    constexpr const char *kTitle = "GTA: San Andreas - USA (SLUS-20946) v1.03";

    // sa.exe's exit codes for a start that never reached the game
    enum ExitCode : int
    {
        kExitOk = 0,
        kExitError = 1,       // anything else (an exception, the runtime stopping)
        kExitNoDisc = 2,      // no disc image given or found
        kExitDiscUnreadable = 3,
        kExitWrongDisc = 4,   // not SLUS_209.46, or another build of it
        kExitInitFailed = 5,  // the runtime (window, renderer, sound) could not start
    };
}
