// [android] The game's entry point in libmain.so: SDL's Java activity (SAActivity) calls SDL_main with the arguments it
// chose (argv[1] = the player's disc as /proc/self/fd/N). main.cpp's main is compiled as sa_game_main on Android
// (CMakeLists.txt), so the desktop entry point stays as it is.
//
// The APK's libmain.so has no code from the disc: the recompiled game is the game pack (pack_abi.h), opened here before
// the game starts (SA_ANDROID_SPLIT). The old personal build (tools/android.py build --personal) links the recompiled
// code into libmain.so instead; such an APK is for the player's own phone only.
#include <SDL3/SDL_main.h>
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "util/kv.h" // sa_util::forEachEnvTxtLine

#include "android/android_log.h"
#include "game/sa_diag.h" // noteLogLine
#include "android/device_status.h"
#if defined(SA_ANDROID_SPLIT)
#include "android/pack_loader.h"
#endif

#include <cstdio>
#include <cstdlib>
#include <string>

int sa_game_main(int argc, char *argv[]);

namespace
{
    // Switches for A/B runs on the phone (the desktop takes them from the environment): files/env.txt, one NAME=value a
    // line (# comments), set before the game starts. A name already in the environment (SAActivity's) is kept. Logged.
    void loadEnvFile()
    {
        const char *app = sa_env::nonEmpty("SA_APP_DIR");
        const std::string path = std::string(app ? app : ".") + "/env.txt";
        sa_util::forEachEnvTxtLine(path, [](const std::string &, const std::string &name, const std::string &value) {
            if (sa_env::isSet(name.c_str()))
            {
                std::fprintf(stderr, "[android] env.txt: %s already set, kept\n", name.c_str());
                return;
            }
            setenv(name.c_str(), value.c_str(), 1);
            std::fprintf(stderr, "[android] env.txt: %s=%s\n", name.c_str(), value.c_str());
        });
    }
}

int main(int argc, char *argv[]) // SDL_main.h renames this SDL_main, the symbol the activity looks up
{
    sa_android::redirectStdioToLogcat("sa");
    sa_android::setLineHook([](const char *line, size_t n) {
        gtasa::diag::noteLogLine(line, n);  // [sa] a guest fault in the log gets its own report (sa_diag.h)
        sa_android::noteErrorLine(line, n);   // the reason, should the game give up (device_status.h)
    });
    std::fprintf(stderr, "[android] game start, %d argument(s)%s%s\n", argc - 1, argc > 1 ? ": " : "", argc > 1 ? argv[1] : "");
    loadEnvFile();
    // no frame shown for a long time: a message with what is known instead of a black screen (device_status.h)
    sa_android::startBlackScreenWatchdog();
#if defined(SA_ANDROID_SPLIT)
    {
        std::string error;
        if (!sa_android::loadGamePack(sa_android::gamePackPath(), error))
        {
            sa_android::startFailed("The game pack could not be loaded", error); // the launcher shows it
            return 2;
        }
    }
#endif
    const int code = sa_game_main(argc, argv);
    std::fprintf(stderr, "[android] game exit %d\n", code);
    sa_android::gameEnded(code);
    return code;
}
