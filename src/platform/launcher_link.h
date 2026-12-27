// [shared] The game's side of "one window" on a computer (docs/LAUNCHER.md "The game's way back", src/util/launcher_link.h): what it
// was told by the launcher that started it, and what it tells it. Every call does nothing without such a launcher. Main thread.
#pragma once

#include "util/launcher_link.h"

namespace platform::link
{
    bool linked();                         // a launcher waits for our first picture and our end
    bool startedAgain();                   // Restart now: the launcher is out of the way already
    launcher_link::Place launcherPlace();  // its window now; not valid(): unknown
    void tellShown(const launcher_link::Place &place);
    void tellRestart();                    // the launcher stays out of the way; the next start finds the link again
    // The player ended the game: the launcher shows its window at `place`. True once it does, false when it is gone or slow
    bool askBack(const launcher_link::Place &place);
}
