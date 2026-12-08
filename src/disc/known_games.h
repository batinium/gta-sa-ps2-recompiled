// The one game this code base runs: what identifies its disc (the boot executable SYSTEM.CNF names and that file's
// sha1) and the short id the build uses. The same values are in tools/sa_disc.py (KNOWN_GAMES).
#pragma once

#include "disc/sa_disc_id.h"

namespace gtasa::disc
{
    struct KnownGame
    {
        const char *id;      // "sa"
        const char *elfName; // the boot executable on the disc
        const char *elfSha1; // the one build of it the recompiled code matches
        const char *title;   // for the window / messages
    };

    // GTA: San Andreas (USA), SYSTEM.CNF "BOOT2 = cdrom0:\SLUS_209.46;1", VER 1.03
    inline constexpr KnownGame kGameSa{"sa", kElfName, kElfSha1, "GTA: San Andreas"};
}
