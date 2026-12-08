// MOUSESTUCK: the mouse capture state machine (src/game/sa_mousecap.h), headless. Built and run by tools/mousecap_check.py.
#include "game/sa_mousecap.h"

#include <cstdio>

using namespace gtasa::mousecap;

namespace
{
    int g_fails = 0;
    void check(bool ok, const char *what)
    {
        std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
        if (!ok)
            ++g_fails;
    }

    In gameInput(bool recapture)
    {
        In in;
        in.focused = true;
        in.allowed = true;
        in.recapture = recapture;
        return in;
    }

    // a few frames of the same input
    void run(State &s, In in, int frames = 3)
    {
        for (int i = 0; i < frames; ++i)
        {
            in.nowMs += 16;
            captureStep(s, in);
            in.leftPressed = in.escPressed = false; // edges last one frame
        }
    }

    void click(State &s, bool recapture)
    {
        In in = gameInput(recapture);
        in.leftPressed = true;
        run(s, in, 1);
    }
}

int main()
{
    for (const bool recapture : {false, true})
    {
        std::printf("recapture=%d\n", recapture ? 1 : 0);
        State s;
        run(s, gameInput(recapture));
        check(!s.want, "a new game: no capture before the first click");
        click(s, recapture);
        check(s.want, "a click captures");

        // the pause menu / F2 / an overlay, then back to the game (the user's case: the wheel did nothing until a shot)
        In m = gameInput(recapture);
        m.menu = true;
        run(s, m);
        check(!s.want, "a menu lets go");
        run(s, gameInput(recapture));
        check(s.want == recapture, recapture ? "back in the game: captured again without a click" : "old: still let go after the menu");
        if (!s.want)
            click(s, recapture);
        check(s.want, "captured");

        // Alt+Tab / Cmd+Tab and back
        In f = gameInput(recapture);
        f.focused = false;
        run(s, f);
        check(!s.want, "a lost focus lets go");
        run(s, gameInput(recapture));
        check(s.want == recapture, recapture ? "focus back: captured again" : "old: still let go after the focus came back");
        if (!s.want)
            click(s, recapture);

        // Esc that opens nothing: the cursor stays free until a click
        In e = gameInput(recapture);
        e.escPressed = true;
        run(s, e, 1);
        check(!s.want, "Esc lets go");
        run(s, gameInput(recapture), 10);
        check(!s.want, "Esc without a menu: stays let go");
        // Esc then the pause menu then back
        click(s, recapture);
        run(s, e, 1);
        run(s, m);
        run(s, gameInput(recapture));
        check(s.want == recapture, recapture ? "Esc, pause menu, resume: captured again" : "old: Esc, pause menu, resume: let go");
        if (!s.want)
            click(s, recapture);

        // a menu closed by a click: the button is still down when the menu goes; no capture (no shot) until it is up
        run(s, m);
        In held = gameInput(recapture);
        held.buttonsHeld = true;
        run(s, held);
        check(!s.want, "the closing click still held: not captured yet");
        run(s, gameInput(recapture));
        check(s.want == recapture, recapture ? "button up: captured" : "old: button up, still let go");

        // a hidden run never captures, nor with the mouse look off
        State h;
        In hid = gameInput(recapture);
        hid.hidden = true;
        hid.leftPressed = true;
        run(h, hid);
        check(!h.want, "hidden: never captured");
        State o;
        In off = gameInput(recapture);
        off.allowed = false;
        off.leftPressed = true;
        run(o, off);
        check(!o.want, "mouse look off / legacy keys: never captured");
        std::printf("  %s\n", captureLine(s, s.want, true, false, recapture, 100000).c_str());
    }
    std::printf("%d failure(s)\n", g_fails);
    return g_fails ? 1 : 0;
}
