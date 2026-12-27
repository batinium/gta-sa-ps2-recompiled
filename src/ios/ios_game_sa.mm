// [ios] San Andreas' side of the shared app shell (ios_game.h).
#include "android/pack_loader.h"
#include "disc/known_games.h"
#include "ios/game_pack.h"
#include "ios/ios_app.h"
#include "ios/ios_game.h"
#include "util/env.h"

#import <UIKit/UIKit.h>

#include <cstdio>
#include <cstdlib>

int sa_game_main(int argc, char *argv[]);

namespace
{
    void keyboardSelfTest() // [sa] IPADKBD test (env.txt): keyboard notifications as a key press makes them
    {
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 8 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
            std::fprintf(stderr, "[ios] keyboard self-test: posting keyboard show / hide notifications\n");
            NSDictionary *info = @{UIKeyboardFrameEndUserInfoKey : [NSValue valueWithCGRect:CGRectMake(0, 600, 1000, 400)]};
            for (NSNotificationName name in @[ UIKeyboardWillShowNotification, UIKeyboardDidShowNotification,
                                              UIKeyboardWillHideNotification, UIKeyboardDidHideNotification ])
                [NSNotificationCenter.defaultCenter postNotificationName:name object:nil userInfo:info];
            std::fprintf(stderr, "[ios] keyboard self-test: done, no crash\n");
        });
    }

    void prepareModsAndHttps()
    {
        sa_ios::installAchievementsHttps(); // the achievements' HTTPS through NSURLSession (nothing is sent by this)
        setenv("SA_MODS_DIR", sa_ios::modsDir().c_str(), 0); // Documents/mods: the Files app shows it (docs/MODS.md)
    }

    // The code overlays: the pack has the same entry point as Android's (android/pack_abi.h), and the same loader reads it
    bool openPackOverlays(std::string &error)
    {
        if (sa_env::nonZero("SA_IOS_KBD_SELFTEST"))
            keyboardSelfTest();
        const auto &sa = gtasa::disc::kGameSa;
        if (!sa_ios::validatePack("sa", error)) // [sa] check the iOS stamp before the Android-format overlay entry
            return false;
        return sa_android::loadGamePack(sa_ios::packLibraryPath("sa"), {sa.id, sa.elfSha1, gtasa::disc::kTitle}, error);
    }
}

namespace host
{
    const sa_ios::Game &iosApp()
    {
        static const sa_ios::Game sa = {"sa", "GTA SA Recomp", "SA_ISO", &sa_game_main, &prepareModsAndHttps, &openPackOverlays};
        return sa;
    }
}
