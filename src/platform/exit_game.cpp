// [exit] Leaving the game from its own menus (platform.h: exitKind / exitGame / afterShutdown). The loop ends the way a
// closed window ends it, so the normal shutdown flushes the run log, a recording and the settings; what differs is only
// what comes after, per platform:
//   Android  once everything is closed, SAActivity (message 0x8002) starts LauncherActivity and finishes; the game's own process ends with it.
//   iOS      the launcher shares the process and cannot be entered twice, so the app ends (reopen it for the launcher).
//   desktop  the launcher started the game (SA_LAUNCHER_EXE / SA_LAUNCHER_PID in its environment): if it is still running
//            (minimized, or visible) it takes the window back itself when the game ends; if it quit when the game started
//            (Settings > After Play: Close) it is started again here.
#include "platform/platform.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include <SDL3/SDL.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#elif !defined(__ANDROID__) && !defined(SA_IOS)
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace platform
{
    namespace
    {
        std::atomic<bool> g_exitAsked{false};
        std::atomic<bool> g_handedOver{false};
        std::atomic<void (*)()> g_exitHook{nullptr};
        std::vector<std::string> g_restart; // restartInPlace

        [[maybe_unused]] bool processAlive(long pid)
        {
            if (pid <= 0)
                return false;
#if defined(_WIN32)
            HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
            if (!h)
                return false;
            DWORD code = 0;
            const bool alive = GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
            CloseHandle(h);
            return alive;
#elif defined(__ANDROID__) || defined(SA_IOS)
            return false;
#else
            return kill(static_cast<pid_t>(pid), 0) == 0;
#endif
        }
    }

    ExitKind exitKind()
    {
#if defined(__ANDROID__)
        return ExitKind::Launcher;
#elif defined(SA_IOS)
        return ExitKind::Quit;
#else
        return sa_env::strOr("SA_LAUNCHER_EXE").empty() ? ExitKind::Quit : ExitKind::Launcher;
#endif
    }

    bool launcherAlive() { return processAlive(std::atol(sa_env::strOr("SA_LAUNCHER_PID").c_str())); }
    bool restarting() { return !g_restart.empty(); }

    void exitGame(const char *why)
    {
        if (g_exitAsked.exchange(true))
            return;
        std::fprintf(stderr, "[exit] %s (%s)\n", why ? why : "leaving the game", exitKind() == ExitKind::Launcher ? "to the launcher" : "quit");
        requestQuit("exit from the menu"); // the loop ends; afterShutdown() hands over once the run log and the rest are closed
    }

    bool exitGameRequested() { return g_exitAsked.load(); }

    bool restartInPlace(std::vector<std::string> argv)
    {
#if defined(_WIN32) || defined(__ANDROID__) || defined(SA_IOS)
        (void)argv;
        return false;
#else
        if (sa_env::off("SA_RESTART_IN_PLACE") || !processAlive(std::atol(sa_env::strOr("SA_LAUNCHER_PID").c_str())))
            return false;
        g_restart = std::move(argv);
        return true;
#endif
    }

    void setExitHook(void (*hook)()) { g_exitHook.store(hook); }

    void endWithoutHandover(int code)
    {
        std::fflush(nullptr);
        if (auto hook = g_exitHook.load())
            hook();
#if defined(_WIN32)
        TerminateProcess(GetCurrentProcess(), static_cast<unsigned>(code));
        for (;;)
            Sleep(1000);
#else
        std::_Exit(code);
#endif
    }

    void exitNow(int code)
    {
        if (code == 0)
            afterShutdown();
        endWithoutHandover(code);
    }

    void afterShutdown()
    {
        if (g_handedOver.exchange(true))
            return;
#if !defined(_WIN32) && !defined(__ANDROID__) && !defined(SA_IOS)
        if (!g_restart.empty())
        {
            std::fprintf(stderr, "[exit] restarting in this process\n");
            std::fflush(nullptr);
            for (int fd = 3; fd < 1024; ++fd)
                if (const int flags = fcntl(fd, F_GETFD); flags >= 0)
                    fcntl(fd, F_SETFD, flags | FD_CLOEXEC);
            std::vector<char *> argv;
            for (std::string &a : g_restart)
                argv.push_back(a.data());
            argv.push_back(nullptr);
            execv(argv[0], argv.data());
            std::fprintf(stderr, "[exit] restart failed: %s\n", std::strerror(errno));
            return;
        }
#endif
        if (!g_exitAsked.load())
            return;
#if defined(__ANDROID__)
        // last, so the run log is closed first (SAActivity ends the process shortly after it gets this)
        SDL_SendAndroidMessage(0x8002, 0); // SAActivity.MSG_EXIT_TO_LAUNCHER
        std::this_thread::sleep_for(std::chrono::milliseconds(250)); // handled before the process ends
#elif !defined(SA_IOS)
        const std::string exe = sa_env::strOr("SA_LAUNCHER_EXE");
        if (exe.empty() || processAlive(std::atol(sa_env::strOr("SA_LAUNCHER_PID").c_str())))
            return; // no launcher started us, or it is still there and brings its window back
        const char *argv[] = {exe.c_str(), "--return-to-launcher", nullptr}; // [sa] [bully] [stories] never auto-start again on return
        SDL_PropertiesID props = SDL_CreateProperties();
        SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, const_cast<char **>(argv));
        SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN, true);
        SDL_Process *p = SDL_CreateProcessWithProperties(props);
        SDL_DestroyProperties(props);
        std::fprintf(stderr, "[exit] launcher %s: %s\n", p ? "started again" : "could not be started", exe.c_str());
        if (p)
            SDL_DestroyProcess(p); // not waited for: it outlives us
#endif
    }
}
