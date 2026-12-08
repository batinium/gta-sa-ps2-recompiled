// [sa] One gamepad navigation map for every menu (docs/UX_MENUS.md section 3 "Pad navigation", docs/CONTROLS.md "Leaving a screen"):
// the pad's raw buttons and sticks become the same fourteen menu acts everywhere - the F5 menu, F2, the keyboard map, the report page,
// the Mod Bay, the text form. Plain standard C++ (the platform header's button names only), so tests/pad_nav builds it alone
// (tools/pad_nav_check.py): no SDL, no game, no clock of its own.
//
//   D-pad / left stick   Up Down Left Right (the stick past 0.5, the longer axis wins; repeat 0.38 s, then every 0.07 s)
//   Cross  (A)           Accept          Circle (B)   Back (one level up; from the top level: close)
//   Square (X)           Alt             Triangle (Y) More (the help card, the page's context list)
//   L1 / R1              TabPrev / TabNext  (previous / next top-level tab or page, from anywhere)
//   L2 / R2              PagePrev / PageNext (page up / down in a long list, previous / next category chip)
//   Select (Back)        Home (the tab list / cancel a prompt)     Start  Close (the whole menu)
// SA_PAD_NAV=0 (ui.pad_nav 0) keeps every menu's old per-menu pad map.
#pragma once

#include "platform/platform.h"

#include <cmath>
#include <cstdint>

namespace ui::padnav
{
    enum Act
    {
        Up,
        Down,
        Left,
        Right,
        Accept,
        Back,
        Alt,
        More,
        TabPrev,
        TabNext,
        PagePrev,
        PageNext,
        Home,
        Close,
        kActCount,
    };
    constexpr unsigned bit(Act a) { return 1u << a; }
    constexpr float kStickOn = 0.5f; // the dead zone: a stick past this moves the cursor
    constexpr double kFirstRepeat = 0.38, kRepeatEvery = 0.07; // seconds

    // The pad as the platform layer reads it: a bit per platform::GamepadButton, the sticks (-1..1, down / right +) and triggers (0..1).
    struct Raw
    {
        unsigned buttons = 0;
        float lx = 0.0f, ly = 0.0f, lt = 0.0f, rt = 0.0f;
    };
    constexpr unsigned pbit(platform::GamepadButton b) { return 1u << b; }

    // The acts held by this pad state (bit per Act).
    inline unsigned held(const Raw &r)
    {
        auto has = [&](platform::GamepadButton b) { return (r.buttons & pbit(b)) != 0; };
        unsigned h = 0;
        if (has(platform::GAMEPAD_DPAD_UP)) h |= bit(Up);
        if (has(platform::GAMEPAD_DPAD_DOWN)) h |= bit(Down);
        if (has(platform::GAMEPAD_DPAD_LEFT)) h |= bit(Left);
        if (has(platform::GAMEPAD_DPAD_RIGHT)) h |= bit(Right);
        const float ax = std::fabs(r.lx), ay = std::fabs(r.ly);
        if (ax >= kStickOn || ay >= kStickOn) // one direction at a time: the longer axis
        {
            if (ay >= ax)
                h |= r.ly < 0.0f ? bit(Up) : bit(Down);
            else
                h |= r.lx < 0.0f ? bit(Left) : bit(Right);
        }
        if (has(platform::GAMEPAD_SOUTH)) h |= bit(Accept);
        if (has(platform::GAMEPAD_EAST)) h |= bit(Back);
        if (has(platform::GAMEPAD_WEST)) h |= bit(Alt);
        if (has(platform::GAMEPAD_NORTH)) h |= bit(More);
        if (has(platform::GAMEPAD_LEFT_SHOULDER)) h |= bit(TabPrev);
        if (has(platform::GAMEPAD_RIGHT_SHOULDER)) h |= bit(TabNext);
        if (r.lt >= kStickOn) h |= bit(PagePrev);
        if (r.rt >= kStickOn) h |= bit(PageNext);
        if (has(platform::GAMEPAD_BACK)) h |= bit(Home);
        if (has(platform::GAMEPAD_START)) h |= bit(Close);
        return h;
    }

    // The game's report (active low, as scePadRead delivers it: Select 0x0001 ... Square 0x8000) and its sticks, as a Raw. The F5 menu reads the pad
    // there, so the touch controls' virtual pad and the control channel navigate it as well.
    inline Raw fromReport(uint16_t activeLow, float lx, float ly)
    {
        const uint16_t p = static_cast<uint16_t>(~activeLow);
        Raw r;
        auto set = [&](uint16_t mask, platform::GamepadButton b) {
            if (p & mask)
                r.buttons |= pbit(b);
        };
        set(0x0001, platform::GAMEPAD_BACK);
        set(0x0002, platform::GAMEPAD_LEFT_STICK);
        set(0x0004, platform::GAMEPAD_RIGHT_STICK);
        set(0x0008, platform::GAMEPAD_START);
        set(0x0010, platform::GAMEPAD_DPAD_UP);
        set(0x0020, platform::GAMEPAD_DPAD_RIGHT);
        set(0x0040, platform::GAMEPAD_DPAD_DOWN);
        set(0x0080, platform::GAMEPAD_DPAD_LEFT);
        set(0x0400, platform::GAMEPAD_LEFT_SHOULDER);
        set(0x0800, platform::GAMEPAD_RIGHT_SHOULDER);
        set(0x1000, platform::GAMEPAD_NORTH);
        set(0x2000, platform::GAMEPAD_EAST);
        set(0x4000, platform::GAMEPAD_SOUTH);
        set(0x8000, platform::GAMEPAD_WEST);
        r.lt = (p & 0x0100) ? 1.0f : 0.0f;
        r.rt = (p & 0x0200) ? 1.0f : 0.0f;
        r.lx = lx;
        r.ly = ly;
        return r;
    }

    // Edges and auto-repeat of the held acts, one update per UI frame (the time is the caller's: a clock or ImGui's).
    struct Tracker
    {
        unsigned now = 0, prev = 0;
        double next[kActCount] = {};
        void update(unsigned heldActs, double t)
        {
            prev = now;
            now = heldActs;
            for (int a = 0; a < kActCount; ++a)
                if ((now & bit(static_cast<Act>(a))) && !(prev & bit(static_cast<Act>(a))))
                    next[a] = t + kFirstRepeat;
            t_ = t;
        }
        bool down(Act a) const { return (now & bit(a)) != 0; }
        bool edge(Act a) const { return (now & bit(a)) != 0 && (prev & bit(a)) == 0; }
        // an edge, then every kRepeatEvery once held kFirstRepeat (the cursor acts)
        bool repeat(Act a)
        {
            if (edge(a))
                return true;
            if (down(a) && t_ >= next[a])
            {
                next[a] = t_ + kRepeatEvery;
                return true;
            }
            return false;
        }

    private:
        double t_ = 0.0;
    };

    inline const char *actWord(Act a)
    {
        static const char *n[kActCount] = {"up", "down", "left", "right", "accept", "back", "alt", "more", "tabprev", "tabnext", "pageprev", "pagenext", "home", "close"};
        return n[a];
    }
}
