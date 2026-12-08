// The "30 fps when the phone is hot" decision (src/game/sa_cooling_core.h): when it engages, releases and gives way
// to the player. Run: python3 tools/cooling_check.py
#include "game/sa_cooling_core.h"

#include <cstdio>

using gtasa::cooling::Action;
using gtasa::cooling::Hold;
using gtasa::cooling::Input;

namespace
{
    int g_failed = 0;

    // dup-ok: a headless check's own assert, no shared test header
    void expect(bool ok, const char *what)
    {
        if (!ok)
        {
            std::printf("FAIL: %s\n", what);
            ++g_failed;
        }
    }

    Input at(int64_t seconds, int status, int saved = 60, int running = 60, bool enabled = true)
    {
        Input in;
        in.nowMs = seconds * 1000;
        in.status = status;
        in.enabled = enabled;
        in.savedCap = saved;
        in.runningCap = running;
        return in;
    }
}

int main()
{
    {
        Hold h;
        expect(h.step(at(0, -1)) == Action::None, "unknown status does nothing");
        expect(h.step(at(1, 2)) == Action::None && !h.held(), "moderate does not engage");
        expect(h.step(at(2, 3)) == Action::Engage && h.held(), "severe engages");
        expect(h.step(at(3, 4, 60, 30)) == Action::None && h.held(), "critical keeps holding");
        expect(h.step(at(10, 2, 60, 30)) == Action::None, "just cooled: still held");
        expect(h.step(at(69, 1, 60, 30)) == Action::None, "59 s below severe: still held");
        expect(h.step(at(70, 2, 60, 30)) == Action::Release && !h.held(), "a minute below severe releases");
        expect(h.step(at(71, 3)) == Action::Engage, "hot again engages again");
    }
    {
        Hold h;
        h.step(at(0, 3));
        h.step(at(10, 2, 60, 30));
        h.step(at(50, 3, 60, 30)); // hot again: the minute starts over
        h.step(at(60, 2, 60, 30));
        expect(h.step(at(119, 2, 60, 30)) == Action::None, "the minute starts over after a hot spell");
        expect(h.step(at(120, 2, 60, 30)) == Action::Release, "then releases");
    }
    {
        Hold h;
        h.step(at(0, 3));
        h.step(at(10, 2, 60, 30));
        expect(h.step(at(40, -1, 60, 30)) == Action::None, "an unknown reading keeps the hold");
        expect(h.step(at(80, 2, 60, 30)) == Action::None, "and restarts the minute");
    }
    {
        Hold h;
        h.step(at(0, 3));
        expect(h.step(at(5, 3, 90, 90)) == Action::PlayerChose && !h.held(), "a rate the player picks wins");
        expect(h.step(at(6, 3, 90, 90)) == Action::None, "and stays while hot");
        expect(h.step(at(7, 3, 0, 0)) == Action::None, "so does the next one");
        h.step(at(8, 2, 0, 0));
        expect(h.step(at(40, 3, 0, 0)) == Action::None, "a short cool spell does not arm it again");
        h.step(at(50, 2, 0, 0));
        h.step(at(110, 2, 0, 0));
        expect(h.step(at(111, 3, 0, 0)) == Action::Engage, "after a cool minute it acts again");
    }
    {
        Hold h;
        h.step(at(0, 3));
        expect(h.step(at(5, 3, 30, 30)) == Action::PlayerChose, "picking 30 while held is the player's choice too");
    }
    {
        Hold h;
        expect(h.step(at(0, 3, 30, 30)) == Action::None && !h.held(), "a 30 fps player: nothing to hold");
    }
    {
        Hold h;
        expect(h.step(at(0, 3, 0, 0)) == Action::Engage, "Unlimited is held too");
        Hold m;
        expect(m.step(at(0, 3, 1, 116)) == Action::Engage, "Match display is held too");
    }
    {
        Hold h;
        expect(h.step(at(0, 5, 60, 60, false)) == Action::None, "setting off: never engages");
        h.step(at(1, 3));
        expect(h.step(at(2, 3, 60, 30, false)) == Action::Release && !h.held(), "turned off while held: releases");
        expect(h.step(at(3, 3)) == Action::Engage, "turned on again while hot: engages");
    }
    std::printf(g_failed ? "cooling check: %d failed\n" : "cooling check: ok\n", g_failed);
    return g_failed ? 1 : 0;
}
