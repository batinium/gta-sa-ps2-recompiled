// [sa] MOUSESTUCK (2026-11-28): the keyboard / mouse capture wish as a small state machine, apart from sa_controls.cpp so a
// headless test can drive it (tools/mousecap_check.py).
//
// The bug: the capture is let go on a lost focus, a menu (the pause menu, F2, the trainer, the mod manager, any overlay and
// the moment after one closes) or Esc, and only a left click took it back. Until then the mouse does not turn the camera and
// the mouse buttons and the WHEEL are ignored (sa_controls.cpp mapper: they count only while captured), so the wheel did not
// change the weapon until the player clicked (a shot). The cursor hides itself after 2 s without motion, so nothing showed
// that the mouse was free.
//
// Now (controls.mouse_recapture, SA_MOUSE_RECAPTURE, default 1): a capture let go by the focus or a menu comes back by itself
// as soon as the window has the focus again and no menu is up (no mouse button held at that moment, so nothing fires by
// itself). Esc gives it back only after a menu showed (the pause menu Esc opens): an Esc that opened nothing keeps the
// cursor free until a click, as before. 0: the old behaviour (a click every time).
#pragma once

#include <cstdint>
#include <cstdio>
#include <string>

namespace gtasa::mousecap
{
    enum class Why : uint8_t
    {
        None,
        Click,  // taken: a left click in the focused window
        Auto,   // taken: the release's cause ended (recapture)
        Focus,  // let go: the window lost the focus
        Menu,   // let go: a menu / overlay / the pause menu
        Escape, // let go: Esc
    };

    inline const char *whyName(Why w)
    {
        switch (w)
        {
        case Why::Click: return "click";
        case Why::Auto: return "auto";
        case Why::Focus: return "focus";
        case Why::Menu: return "menu";
        case Why::Escape: return "esc";
        default: return "none";
        }
    }

    // What frame() sees this host frame.
    struct In
    {
        bool focused = false;     // the window has the keyboard focus
        bool menu = false;        // a menu, an overlay or the pause menu has the input
        bool hidden = false;      // hidden test run: never captured
        bool allowed = false;     // modern key layout and mouse look on
        bool escPressed = false;  // Esc went down this frame
        bool leftPressed = false; // the left button went down this frame
        bool buttonsHeld = false; // a mouse button is down now
        bool touchCamera = false; // [android] no click needed
        bool recapture = true;    // controls.mouse_recapture
        int64_t nowMs = 0;
    };

    struct Event
    {
        int64_t ms = 0;
        Why why = Why::None;
    };

    struct State
    {
        bool want = false;
        bool resume = false;   // let go by a cause that ends: take it back when it has
        bool needMenu = false; // (Esc) only after a menu showed
        uint32_t clicks = 0, autos = 0, releases = 0;
        uint32_t wheelIgnored = 0; // wheel notches while not captured (they do nothing in the game)
        Event ring[16];
        uint32_t n = 0;
    };

    inline void noteTransition(State &s, Why w, int64_t ms) { s.ring[s.n++ % 16] = {ms, w}; }

    // One host frame. s.want afterwards is what the platform should do (setMouseCaptured).
    inline void captureStep(State &s, const In &in)
    {
        if (s.want)
        {
            const Why w = !in.focused ? Why::Focus : in.menu ? Why::Menu : in.escPressed ? Why::Escape : Why::None;
            if (w == Why::None)
                return;
            s.want = false;
            s.resume = in.recapture;
            s.needMenu = w == Why::Escape;
            ++s.releases;
            noteTransition(s, w, in.nowMs);
            return;
        }
        if (in.menu)
            s.needMenu = false;
        if (!in.focused || in.menu || in.hidden || !in.allowed)
            return;
        if (in.touchCamera || in.leftPressed)
        {
            s.want = true;
            s.resume = false;
            ++s.clicks;
            noteTransition(s, Why::Click, in.nowMs);
        }
        else if (s.resume && in.recapture && !s.needMenu && !in.buttonsHeld)
        {
            s.want = true;
            s.resume = false;
            ++s.autos;
            noteTransition(s, Why::Auto, in.nowMs);
        }
    }

    // One line for `mouse capture` / F9 state.txt: the wish, the platform's state and the last transitions (newest last,
    // ms before nowMs).
    inline std::string captureLine(const State &s, bool captured, bool focused, bool menu, bool recapture, int64_t nowMs)
    {
        char buf[160];
        std::snprintf(buf, sizeof(buf), "want=%d captured=%d focused=%d menu=%d recapture=%d resume=%d need_menu=%d clicks=%u autos=%u "
                                        "releases=%u wheel_ignored=%u last=",
                      s.want ? 1 : 0, captured ? 1 : 0, focused ? 1 : 0, menu ? 1 : 0, recapture ? 1 : 0, s.resume ? 1 : 0,
                      s.needMenu ? 1 : 0, s.clicks, s.autos, s.releases, s.wheelIgnored);
        std::string out = buf;
        const uint32_t count = s.n < 16 ? s.n : 16;
        for (uint32_t i = 0; i < count; ++i)
        {
            const Event &e = s.ring[(s.n - count + i) % 16];
            std::snprintf(buf, sizeof(buf), "%s%s@-%lldms", i ? "," : "", whyName(e.why), static_cast<long long>(nowMs - e.ms));
            out += buf;
        }
        if (!count)
            out += "-";
        return out;
    }
}
