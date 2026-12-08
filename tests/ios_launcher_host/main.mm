// A test host for the iOS launcher (tools/ios_launcher_check.py): the iOS app's start-up from src/ios/ios_main.mm
// without the game. It runs the launcher exactly as the app does (the same shim files, the same library), then reports
// what the launcher handed over and shows that SDL is still usable for a game window afterwards.
//
// SA_HOST_TAPS="x,y@seconds;..." sends fingers (0..1 of the screen) through SDL's event queue, the way a touch arrives, so a
// run in the simulator can press a button without a person (simctl has no touch). Nothing of this is in the app.
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include "ios/ios_app.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

namespace
{
    struct Tap
    {
        float x, y;
        double at;
    };

    std::vector<Tap> parseTaps(const char *text)
    {
        std::vector<Tap> taps;
        std::string s = text ? text : "";
        for (size_t at = 0; at < s.size();)
        {
            size_t end = s.find(';', at);
            if (end == std::string::npos)
                end = s.size();
            Tap t{};
            if (std::sscanf(s.substr(at, end - at).c_str(), "%f,%f@%lf", &t.x, &t.y, &t.at) == 3)
                taps.push_back(t);
            at = end + 1;
        }
        return taps;
    }

    void finger(SDL_EventType type, float x, float y)
    {
        SDL_Event e;
        SDL_zero(e);
        e.type = type;
        e.tfinger.touchID = 7;
        e.tfinger.fingerID = 7;
        e.tfinger.x = x;
        e.tfinger.y = y;
        e.tfinger.pressure = type == SDL_EVENT_FINGER_UP ? 0.0f : 1.0f;
        SDL_PushEvent(&e);
    }
}

int main(int, char **)
{
    sa_ios::startLog();
    std::fprintf(stderr, "[host] start; documents %s\n", sa_ios::documentsDir().c_str());
    setenv("SA_APP_DIR", sa_ios::documentsDir().c_str(), 1);
    sa_ios::loadEnvFile();
    setenv("SA_MODS_DIR", sa_ios::modsDir().c_str(), 0);
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
    SDL_SetHint(SDL_HINT_IOS_HIDE_HOME_INDICATOR, "2");
    if (!SDL_Init(SDL_INIT_VIDEO))
    {
        std::fprintf(stderr, "[host] SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    const std::vector<Tap> taps = parseTaps(std::getenv("SA_HOST_TAPS"));
    if (!taps.empty())
        std::thread([taps] {
            const Uint64 start = SDL_GetTicksNS();
            for (const Tap &t : taps)
            {
                while (double(SDL_GetTicksNS() - start) * 1e-9 < t.at)
                    SDL_Delay(20);
                finger(SDL_EVENT_FINGER_DOWN, t.x, t.y);
                SDL_Delay(120);
                finger(SDL_EVENT_FINGER_UP, t.x, t.y);
                std::fprintf(stderr, "[host] tap %.3f,%.3f\n", t.x, t.y);
            }
        }).detach();

    std::string disc;
    const bool play = sa_ios::runLauncher(disc);
    std::fprintf(stderr, "[host] launcher returned play=%d disc=%s\n", play ? 1 : 0, disc.c_str());
    std::fprintf(stderr, "[host] env SA_NATIVE_WORLD=%s\n", std::getenv("SA_NATIVE_WORLD") ? std::getenv("SA_NATIVE_WORLD") : "(unset)");

    // what the game does next: a window of its own, on the SDL the launcher left running
    SDL_Window *window = SDL_CreateWindow("game", 0, 0, SDL_WINDOW_FULLSCREEN | SDL_WINDOW_METAL | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    std::fprintf(stderr, "[host] the game's window after the launcher: %s\n", window ? "made" : SDL_GetError());
    if (window)
        SDL_DestroyWindow(window);
    std::fflush(stderr);
    SDL_Delay(300);
    std::exit(0);
}
