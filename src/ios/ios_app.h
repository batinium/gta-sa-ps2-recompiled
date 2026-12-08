// [ios] The iOS app shell (docs/IOS.md): folders in the app's container, the disc the player picked, the launcher screen
// shown before the game, the log. Everything here is UIKit / Foundation behind plain C++; only src/ios includes it.
#pragma once

#include <string>

#ifdef __OBJC__
@class NSURL;
#endif

namespace sa_ios
{
    // The app's Documents folder (shown in the Files app: a disc image, env.txt, logs/) and its private data folder
    // (Library/Application Support: saves, settings cache, the disc bookmark). Created when missing.
    std::string documentsDir();
    std::string supportDir();

    // stdout and stderr copied to Documents/logs/game.log (and still to the console: tools/ios.py run --console).
    void startLog();

    // Documents/env.txt: one NAME=value a line, set before the game starts (as Android's env.txt).
    void loadEnvFile();

    // The memory the system lets this process use before it is ended (os_proc_available_memory), in MB; logged at
    // start and shown in the launcher (docs/IOS.md "Memory").
    double availableMemoryMb();
    // Free space on the device's storage (where Documents is), in GB; logged at start (a disc copy needs 4.5 GB).
    double freeDiskGb();

    // The mods folder: Documents/mods (shown in the Files app; SA_MODS_DIR from env.txt wins), created with its inbox
    // mods/_install when missing.
    std::string modsDir();

    // The picked disc, kept as a security-scoped bookmark in Library/Application Support/GTASARecomp (Objective-C++ only).
    // resolveDiscBookmark() starts access to what it points at and returns it (nil: no disc was picked, or it is gone);
    // the access stays open until the app ends, as the game reads the disc all that time.
#ifdef __OBJC__
    NSURL *resolveDiscBookmark();
    bool saveDiscBookmark(NSURL *url);
#endif
    std::string discBookmarkPath();
    void forgetDiscBookmark();

    // The launcher, shown before the game in the app's window (ios_launcher.mm: the shared C++ launcher, launcher/embed.h).
    // Returns true with the disc's path when Play was chosen, false when the app should end. SDL must be initialised
    // (video); the launcher's window is gone when this returns, and the game makes its own.
    bool runLauncher(std::string &discPath);

#if SA_IOS_LEGACY_LAUNCHER
    // RETIRED (ios_launcher_legacy.mm): the UIKit launcher, and its Mods button (ios_mods.mm): install from the document
    // picker, switch on / off, remove - through the shared installer. `viewController` / `anchorView` are a
    // UIViewController * / UIView *; `changed` runs on the main thread after a change. Objective-C++ callers only.
    std::string modsLine(); // "3 mods, 2 on" / "No mods"
    void showModsMenu(void *viewController, void *anchorView, void (^changed)(void));
#endif
}
