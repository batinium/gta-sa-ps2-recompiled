// See launcher_link.h.
#include "platform/launcher_link.h"

#include "platform/platform.h"
#include "util/env.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <unistd.h>
#endif
#if defined(__APPLE__) && !defined(SA_IOS)
#include <objc/message.h>
#include <objc/runtime.h>
#endif

namespace platform::link
{
    namespace
    {
        constexpr int kBackMs = 1000; // the longest wait for the launcher's window: the shutdown guard (quitWatchdog) runs meanwhile

        void putEnv(const char *name, const std::string &value) // "": gone
        {
#if defined(_WIN32)
            _putenv_s(name, value.c_str());
#else
            value.empty() ? unsetenv(name) : setenv(name, value.c_str(), 1);
#endif
        }

        long self()
        {
#if defined(_WIN32)
            return static_cast<long>(GetCurrentProcessId());
#else
            return static_cast<long>(getpid());
#endif
        }

        // The launcher may take the focus from us: only the program in front can allow it (Windows; macOS 14 and later)
        void letLauncherForward()
        {
#if defined(_WIN32)
            AllowSetForegroundWindow(ASFW_ANY);
#elif defined(__APPLE__) && !defined(SA_IOS)
            const auto send = reinterpret_cast<id (*)(id, SEL)>(objc_msgSend);
            const auto running = reinterpret_cast<id (*)(id, SEL, int)>(objc_msgSend);
            const auto yield = reinterpret_cast<void (*)(id, SEL, id)>(objc_msgSend);
            const id app = send(reinterpret_cast<id>(objc_getClass("NSApplication")), sel_registerName("sharedApplication"));
            const SEL give = sel_registerName("yieldActivationToApplication:");
            const id launcher = running(reinterpret_cast<id>(objc_getClass("NSRunningApplication")),
                                        sel_registerName("runningApplicationWithProcessIdentifier:"), std::atoi(sa_env::strOr("SA_LAUNCHER_PID").c_str()));
            if (launcher && class_respondsToSelector(object_getClass(app), give))
                yield(app, give, launcher);
#endif
        }

        struct Link
        {
            launcher_link::End end;
            std::string name;
            launcher_link::Place place;
            bool again = false, back = false, over = false;

            // before main: the launcher hears of us at once, and nothing we start inherits the link
            Link()
            {
#if !defined(__ANDROID__) && !defined(SA_IOS)
                name = sa_env::strOr(launcher_link::kEnv);
                again = sa_env::is1(launcher_link::kRestartEnv);
                if (name.empty())
                    return;
                putEnv(launcher_link::kEnv, "");
                putEnv(launcher_link::kRestartEnv, "");
                end.open(name, false);
                end.tell("hello 1 " + std::to_string(self()));
#endif
            }

            void hear()
            {
                end.hear([&](const std::string &word, const std::string &rest) {
                    if (word == "place")
                        place = launcher_link::placeFrom(rest);
                    else if (word == "back")
                        back = true;
                });
            }
        } g_link;
    }

    bool linked() { return g_link.end.active() && !g_link.over; }
    bool startedAgain() { return g_link.again; }

    launcher_link::Place launcherPlace()
    {
        if (linked())
            g_link.hear();
        return g_link.place;
    }

    void tellShown(const launcher_link::Place &place)
    {
        if (!linked())
            return;
        g_link.end.tell("shown " + launcher_link::frameWords(place));
        launcher_link::logStep("game", "shown " + launcher_link::frameWords(place));
    }

    void tellRestart()
    {
        if (!linked())
            return;
        g_link.over = true;
        g_link.end.tell("restarting");
        putEnv(launcher_link::kEnv, g_link.name);
        putEnv(launcher_link::kRestartEnv, "1");
        launcher_link::logStep("game", "restarting");
    }

    bool askBack(const launcher_link::Place &place)
    {
        if (!linked())
            return false;
        g_link.over = true;
        if (!launcherAlive()) // closed at our start (its setting), or ended: nobody reads or removes the files any more
        {
            g_link.end.remove();
            return false;
        }
        letLauncherForward();
        g_link.hear();
        g_link.back = false; // an answer to an earlier start of ours (Restart now)
        g_link.end.tell("closing " + launcher_link::frameWords(place));
        launcher_link::logStep("game", "closing " + launcher_link::frameWords(place));
        for (int waited = 0; waited < kBackMs && !g_link.back; waited += 5)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            g_link.hear();
        }
        launcher_link::logStep("game", g_link.back ? "the launcher is back" : "no answer from the launcher");
        return g_link.back;
    }
}
