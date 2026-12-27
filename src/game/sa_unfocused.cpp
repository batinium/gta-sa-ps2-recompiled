// [sa] See sa_unfocused.h.
#include "game/sa_unfocused.h"

#include "game/sa_net.h"
#include "platform/platform.h"
#include "ps2_runtime.h"
#include "runtime/ps2_audio_out.h"
#include "runtime/ps2_control.h"
#include "runtime/ps2_game_held.h"
#include "util/clock.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

namespace gtasa::unfocused
{
    namespace
    {
        enum Mode { Run, Mute, Pause };
        const char *const kNames[] = {"running", "muted", "paused"};

        std::atomic<int> g_choice{Run};
        std::atomic<bool> g_hold{false};
        std::atomic<uint64_t> g_heldMs{0};
        int g_mode = Run;    // main thread: what is in force
        int g_testAway = -1; // main thread: `focus lost` 1, `focus back` 0, -1 the real window

        std::atomic<bool> g_sceneMuted{false}; // muteScene

        bool anotherInFront()
        {
            if (g_testAway >= 0)
                return g_testAway == 1;
            if (platform::windowHidden() || platform::handheld())
                return false;
            static bool had = false; // some systems never give a window the focus: there it cannot be lost
            static int64_t since = 0;
            if (platform::windowFocused())
            {
                had = true;
                since = 0;
                return false;
            }
            if (!had)
                return false;
            const int64_t now = sa_clock::nowMs();
            if (since == 0)
                since = now;
            return now - since > 300; // going full screen takes the focus away for a moment
        }
    }

    void setBehaviour(int choice) { g_choice = choice; }
    void muteScene(bool on) { g_sceneMuted.store(on, std::memory_order_relaxed); }

    void frame()
    {
        int mode = anotherInFront() && !platform::quitRequested() ? g_choice.load() : Run;
        if (mode == Pause && net::sessionOn())
            mode = Mute;
        static bool scene = false;
        const bool nowScene = g_sceneMuted.load(std::memory_order_relaxed);
        if (mode == g_mode && nowScene == scene)
            return;
        scene = nowScene;
        ps2AudioSetMuted(mode != Run || scene);
        if (mode == g_mode)
            return;
        g_mode = mode;
        g_hold = mode == Pause;
        std::fprintf(stderr, "[focus] the game is %s\n", kNames[mode]);
    }

    bool holdWanted() { return g_hold.load(std::memory_order_relaxed); }
    bool holding() { return g_ps2GameHeld.load(std::memory_order_relaxed); }

    uint64_t hold(PS2Runtime &runtime)
    {
        if (!holdWanted())
            return 0;
        const int64_t from = sa_clock::nowNs();
        g_ps2GameHeld = true;
        platform::gamepadRumble(0.0f, 0.0f); // the main thread would renew what the pad does now; the game sets it again
        while (holdWanted() && !runtime.isStopRequested())
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        g_ps2GameHeld = false;
        const uint64_t held = static_cast<uint64_t>(sa_clock::nowNs() - from);
        g_heldMs += held / 1000000u;
        return held;
    }

    void install()
    {
        // focus [lost|back|auto]: as if the window had lost the focus, had it, or the real thing again (a hidden run's window has none)
        ps2control::addCommand("focus", [](const std::string &args, ps2control::Reply reply) {
            if (args == "lost" || args == "back" || args == "auto")
                g_testAway = args == "lost" ? 1 : args == "back" ? 0 : -1;
            else if (!args.empty())
                return reply("error usage: focus [lost|back|auto]");
            frame();
            reply("ok " + std::string(kNames[g_mode]) + " holding=" + (holding() ? "1" : "0") + " muted=" + (ps2AudioMuted() ? "1" : "0") +
                  " held_ms=" + std::to_string(g_heldMs.load()));
        });
    }
}
