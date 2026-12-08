// [ios] The app's entry point (docs/IOS.md). SDL's UIKit app delegate calls SDL_main (this file's main, renamed by
// SDL_main.h) on the main thread once the app has launched. main.cpp's main is compiled as sa_game_main on iOS
// (src/ios/ios.cmake), so the desktop entry point stays as it is.
//
// Order: folders and the log, env.txt, the launcher (disc, Play), then the game with the disc as argv[1]. The game's
// sa.ini, logs and reports go to Documents (SA_APP_DIR, main.cpp's exeDirectory: the bundle itself is read-only); its
// saves and caches to Library/Application Support (HOME is the app's container).
#include <SDL3/SDL.h>
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include <SDL3/SDL_main.h>

#include "ios/ios_app.h"

#import <UIKit/UIKit.h>

#include <cstdio>
#include <cstdlib>
#include <string>

int sa_game_main(int argc, char *argv[]);

namespace
{
    // The launcher and the game turn every way (docs/IOS.md "Orientations"): the game's renderer, HUD, menus and touch
    // controls follow the window live (docs/CONTROLS.md "Turning the device"), and so do iPad Split View / Stage Manager.
    constexpr const char *kOrientations = "LandscapeLeft LandscapeRight Portrait PortraitUpsideDown";
}

int main(int argc, char *argv[])
{
    (void)argc;
    sa_ios::startLog();
    std::fprintf(stderr, "[ios] app start; documents %s\n", sa_ios::documentsDir().c_str());
    setenv("SA_APP_DIR", sa_ios::documentsDir().c_str(), 1);
    sa_ios::loadEnvFile();
    setenv("SA_MODS_DIR", sa_ios::modsDir().c_str(), 0); // Documents/mods: the Files app shows it (docs/MODS.md)
    std::fprintf(stderr, "[ios] memory available to the app: %.0f MB; free storage %.1f GB\n", sa_ios::availableMemoryMb(),
                 sa_ios::freeDiskGb());

    // SDL's iOS behaviour: every orientation, for the launcher and the game, the home
    // indicator hidden (a first swipe only shows it), no idle sleep while playing, sound plays with the silent switch on
    SDL_SetHint(SDL_HINT_ORIENTATIONS, kOrientations);
    SDL_SetHint(SDL_HINT_IOS_HIDE_HOME_INDICATOR, "2");
    SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "0");
    SDL_SetHint(SDL_HINT_AUDIO_CATEGORY, "playback");

    std::string disc;
    if (const char *forced = sa_env::nonEmpty("SA_IOS_DISC")) // env.txt: skip the launcher (tests)
        disc = forced[0] == '/' ? std::string(forced) : sa_ios::documentsDir() + "/" + forced; // a name: in Documents
    else
    {
        if (!SDL_Init(SDL_INIT_VIDEO))
        {
            std::fprintf(stderr, "[ios] SDL_Init: %s\n", SDL_GetError());
            return 1;
        }
        const bool play = sa_ios::runLauncher(disc);
        if (!play)
        {
            std::fprintf(stderr, "[ios] launcher closed\n");
            SDL_Quit();
            return 0;
        }
    }
    std::fprintf(stderr, "[ios] disc: %s\n", disc.c_str());
    if (sa_env::nonZero("SA_IOS_KBD_SELFTEST")) // [sa] IPADKBD test (env.txt): keyboard notifications as a key press makes them
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 8 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
            std::fprintf(stderr, "[ios] keyboard self-test: posting keyboard show / hide notifications\n");
            NSDictionary *info = @{UIKeyboardFrameEndUserInfoKey : [NSValue valueWithCGRect:CGRectMake(0, 600, 1000, 400)]};
            for (NSNotificationName name in @[ UIKeyboardWillShowNotification, UIKeyboardDidShowNotification,
                                              UIKeyboardWillHideNotification, UIKeyboardDidHideNotification ])
                [NSNotificationCenter.defaultCenter postNotificationName:name object:nil userInfo:info];
            std::fprintf(stderr, "[ios] keyboard self-test: done, no crash\n");
        });
    SDL_SetHint(SDL_HINT_ORIENTATIONS, kOrientations); // the game's window is made next, free to turn

    std::string exe = argv && argv[0] ? argv[0] : "GTASARecompiled";
    char *gameArgv[] = {exe.data(), disc.data(), nullptr};
    const int code = sa_game_main(2, gameArgv);
    std::fprintf(stderr, "[ios] game exit %d\n", code);
    // iOS apps don't quit themselves; the game ending (Quit in its menu) ends the process, as the user asked for it
    std::exit(code);
}
