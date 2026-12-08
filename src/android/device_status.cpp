// [android] See device_status.h. The report the launcher reads (LauncherActivity / DeviceCheck.java), one "key: value"
// a line in files/logs/last_failure.txt:
//
//   what: <the problem, one line>      why: <the exact reason>      step: <the renderer's last step>
//   gpu: <device (driver)>             degraded: <optional features worked around>
//   frames: <presented>                seconds: <since the game started>       share: yes   (the player asked to share)
//
// and files/logs/launch_state, the start's progress for the launcher's safe mode: the launcher writes "starting ..."
// before Play; the first presented frame here makes it "shown ...", a report "failed ...".
#include "android/device_status.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "android/gpu_driver.h"
#include "disc/sa_disc_id.h"
#include "platform/platform.h"

#include <SDL3/SDL_messagebox.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <unistd.h>

extern "C" __attribute__((weak)) void sa_android_log_drain(); // android_log.cpp (the game and the graphics test)
// src/debug/device_info.cpp (the game only; the graphics test has no device report): files/logs/device.json
extern "C" __attribute__((weak)) bool sa_debug_write_device_json(const char *path);

namespace sa_android
{
    namespace
    {
        std::atomic<const char *> g_step{"starting"};
        std::atomic<uint64_t> g_presented{0};
        std::mutex g_mutex; // g_gpu, g_degraded, the report
        std::string g_gpu, g_degraded;
        std::atomic<bool> g_failing{false};
        std::atomic<bool> g_reported{false}; // last_failure.txt was written by this run
        std::mutex g_lineMutex;
        std::string g_lastError; // the last log line that reads like an error
        const auto g_start = std::chrono::steady_clock::now();

        std::string logsDir()
        {
            const char *app = sa_env::nonEmpty("SA_APP_DIR");
            return std::string(app ? app : ".") + "/logs";
        }

        std::string oneLine(std::string s)
        {
            for (char &c : s)
                if (c == '\n' || c == '\r')
                    c = ' ';
            return s;
        }

        // "starting system" / "shown custom:<id>" ...: the first word changed, what the launcher wrote after it kept
        void setLaunchState(const char *state)
        {
            const std::string path = logsDir() + "/launch_state";
            std::string rest;
            if (std::FILE *f = std::fopen(path.c_str(), "r"))
            {
                char line[256] = {};
                if (std::fgets(line, sizeof(line), f))
                {
                    rest = line;
                    const size_t space = rest.find(' ');
                    rest = space == std::string::npos ? std::string() : rest.substr(space + 1);
                    while (!rest.empty() && (rest.back() == '\n' || rest.back() == '\r'))
                        rest.pop_back();
                }
                std::fclose(f);
            }
            if (std::FILE *f = std::fopen(path.c_str(), "w"))
            {
                std::fprintf(f, "%s %s\n", state, rest.empty() ? "unknown" : rest.c_str());
                std::fclose(f);
            }
        }

        double secondsSinceStart()
        {
            return std::chrono::duration<double>(std::chrono::steady_clock::now() - g_start).count();
        }

        void writeReport(const std::string &what, const std::string &why, bool share)
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            const std::string path = logsDir() + "/last_failure.txt";
            std::FILE *f = std::fopen(path.c_str(), "w");
            if (!f)
                return;
            std::fprintf(f, "what: %s\nwhy: %s\nstep: %s\ngpu: %s\ndegraded: %s\nframes: %llu\nseconds: %.0f\n",
                         oneLine(what).c_str(), oneLine(why).c_str(), g_step.load(), g_gpu.empty() ? "unknown" : oneLine(g_gpu).c_str(),
                         g_degraded.empty() ? "none" : oneLine(g_degraded).c_str(),
                         static_cast<unsigned long long>(g_presented.load()), secondsSinceStart());
            std::fprintf(f, "driver: %s\n", oneLine(driverDescription()).c_str());
            if (share)
                std::fprintf(f, "share: yes\n");
            std::fclose(f);
            g_reported = true;
            // the whole device report next to it (the launcher's report and the share sheet take both)
            if (sa_debug_write_device_json)
                sa_debug_write_device_json((logsDir() + "/device.json").c_str());
        }

        std::string describe()
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            return "GPU: " + (g_gpu.empty() ? std::string("not chosen yet") : g_gpu) + "\nLast step: " + g_step.load() +
                   (g_degraded.empty() ? std::string() : "\nWorked around: " + g_degraded);
        }

        // 1: Share report, 0: the other button (Close / Keep waiting), -1: no box could be shown
        int ask(const char *title, const std::string &message, const char *other)
        {
            const SDL_MessageBoxButtonData buttons[] = {
                {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Share report"},
                {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, other},
            };
            SDL_MessageBoxData box{};
            box.flags = SDL_MESSAGEBOX_ERROR;
            box.title = title;
            box.message = message.c_str();
            box.numbuttons = 2;
            box.buttons = buttons;
            int chosen = -1;
            if (!SDL_ShowMessageBox(&box, &chosen))
                return -1;
            return chosen;
        }

        [[noreturn]] void endProcess(int code)
        {
            if (sa_android_log_drain)
                sa_android_log_drain();
            _exit(code); // no static destructors while the game's threads still run: the launcher takes over
        }
    }

    void noteRendererStep(const char *step) { g_step.store(step ? step : "?", std::memory_order_relaxed); }

    const char *rendererStep() { return g_step.load(std::memory_order_relaxed); }

    void noteGpu(const std::string &description)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_gpu = description;
    }

    void noteDegraded(const std::string &what)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_degraded += (g_degraded.empty() ? "" : "; ") + what;
    }

    void notePresented()
    {
        if (g_presented.fetch_add(1, std::memory_order_relaxed) == 0)
        {
            g_step.store("frames shown", std::memory_order_relaxed);
            std::fprintf(stderr, "[android] first frame shown after %.1f s\n", secondsSinceStart());
            setLaunchState("shown");
        }
    }

    uint64_t presentedFrames() { return g_presented.load(std::memory_order_relaxed); }

    void rendererFailed(const std::string &what, const std::string &why)
    {
        if (g_failing.exchange(true))
        {
            // a second failure (another thread) while the first one's box is up: wait for that one to end the process
            for (;;)
                std::this_thread::sleep_for(std::chrono::seconds(1));
        }
        std::fprintf(stderr, "[android] %s: %s (step: %s)\n", what.c_str(), why.c_str(), rendererStep());
        writeReport(what, why, false);
        setLaunchState("failed");
        const std::string message = what + ".\n\n" + why + "\n\n" + describe() +
                                    "\n\nThe launcher's Device check says what this phone supports. Share report sends these details "
                                    "(no personal data) so the problem can be looked at.";
        if (ask("GTA San Andreas Recompiled: graphics", message, "Close") == 1)
            writeReport(what, why, true);
        endProcess(3);
    }

    void noteErrorLine(const char *line, size_t n)
    {
        const std::string s(line, n);
        for (const char *word : {"rror", "ailed", "not usable", "can't", "cannot", "could not"})
            if (s.find(word) != std::string::npos)
            {
                std::lock_guard<std::mutex> lock(g_lineMutex);
                g_lastError = s.substr(0, 300);
                return;
            }
    }

    void startFailed(const std::string &what, const std::string &why)
    {
        std::fprintf(stderr, "[android] %s: %s\n", what.c_str(), why.c_str());
        writeReport(what, why, false);
        setLaunchState("failed");
    }

    void gameEnded(int code)
    {
        if (code == 0 || g_reported.load())
            return;
        if (sa_android_log_drain)
            sa_android_log_drain(); // the lines that say why
        std::string why;
        {
            std::lock_guard<std::mutex> lock(g_lineMutex);
            why = g_lastError;
        }
        std::string what = "The game stopped with an error (code " + std::to_string(code) + ")";
        namespace disc = gtasa::disc;
        if (code == disc::kExitNoDisc || code == disc::kExitDiscUnreadable)
            what = "The disc image could not be read. Choose your disc again";
        else if (code == disc::kExitWrongDisc)
            what = "This disc is not the supported one (GTA: San Andreas, USA, v1.03). Choose your disc again";
        else if (code == disc::kExitInitFailed)
            what = "The game could not start. The Device check says what this phone supports";
        startFailed(what, why.empty() ? std::string("it gave no reason: Share report has the log") : why);
    }

    void pipelineRefused(const std::string &name, const char *result)
    {
        static std::atomic<bool> told{false};
        if (told.exchange(true))
            return;
        noteDegraded("the GPU driver refused pipeline '" + name + "' (" + result + ")");
        writeReport("The GPU driver refused part of the drawing",
                    "pipeline '" + name + "' (" + result + "): parts of the picture may be missing. A system update may help", false);
    }

    void startBlackScreenWatchdog()
    {
        const int limit = sa_env::intOr("SA_BLACK_SCREEN_WATCHDOG", 45);
        if (limit <= 0)
            return;
        std::thread([limit] {
            double waited = 0.0; // seconds in the foreground without a frame
            for (;;)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
                if (g_presented.load(std::memory_order_relaxed) || g_failing.load())
                    return;
                if (!platform::inBackground())
                    waited += 0.5;
                if (waited < limit)
                    continue;
                const std::string what = "Nothing was shown for " + std::to_string(limit) + " seconds";
                const std::string why = "the game started but no picture reached the screen";
                std::fprintf(stderr, "[android] black-screen watchdog: %s (step: %s)\n", what.c_str(), rendererStep());
                writeReport(what, why, false);
                const std::string message = what + ": " + why + ".\n\n" + describe() +
                                            "\n\nShare report ends the game and opens the report in the launcher (no personal "
                                            "data). Keep waiting leaves it running.";
                const int choice = ask("GTA San Andreas Recompiled: black screen", message, "Keep waiting");
                if (g_presented.load())
                    return; // it came while the box was up
                if (choice == 1)
                {
                    g_failing = true;
                    writeReport(what, why, true);
                    setLaunchState("failed");
                    endProcess(4);
                }
                std::remove((logsDir() + "/last_failure.txt").c_str()); // kept running: no report left behind
                return;
            }
        }).detach();
    }
}
