// Plain C++ check of the shared pad navigation (src/ui/pad_nav_core.h) and the pad's menu chord (src/game/sa_padchord_core.h): the act map
// (D-pad and stick are one direction, shoulders are tabs, triggers are pages, Select / Start), the report decoding of the F5 menu's
// pad filter, auto-repeat and its dead zone, the chord's timing (tap passes Select on release, the chord hides both buttons and Start
// after it, Start alone is the game's). No game, no SDL.
#include "game/sa_padchord_core.h"
#include "game/sa_padlock.h"
#include "ui/pad_nav_core.h"

#include <cstdio>

static int g_fail = 0;
#define CHECK(c)                                             \
    do                                                       \
    {                                                        \
        if (!(c))                                            \
        {                                                    \
            std::printf("FAIL line %d: %s\n", __LINE__, #c); \
            ++g_fail;                                        \
        }                                                    \
    } while (0)

using namespace ui::padnav;
using platform::GamepadButton;

static Raw raw(std::initializer_list<GamepadButton> bs, float lx = 0, float ly = 0, float lt = 0, float rt = 0)
{
    Raw r;
    for (GamepadButton b : bs)
        r.buttons |= pbit(b);
    r.lx = lx, r.ly = ly, r.lt = lt, r.rt = rt;
    return r;
}

static void testActs()
{
    CHECK(held(raw({})) == 0);
    CHECK(held(raw({platform::GAMEPAD_DPAD_UP})) == bit(Up));
    CHECK(held(raw({platform::GAMEPAD_SOUTH})) == bit(Accept));
    CHECK(held(raw({platform::GAMEPAD_EAST})) == bit(Back));
    CHECK(held(raw({platform::GAMEPAD_WEST})) == bit(Alt));
    CHECK(held(raw({platform::GAMEPAD_NORTH})) == bit(More));
    CHECK(held(raw({platform::GAMEPAD_LEFT_SHOULDER})) == bit(TabPrev));
    CHECK(held(raw({platform::GAMEPAD_RIGHT_SHOULDER})) == bit(TabNext));
    CHECK(held(raw({platform::GAMEPAD_BACK})) == bit(Home));
    CHECK(held(raw({platform::GAMEPAD_START})) == bit(Close));
    CHECK(held(raw({}, 0, 0, 0.9f, 0)) == bit(PagePrev));
    CHECK(held(raw({}, 0, 0, 0, 0.9f)) == bit(PageNext));
    CHECK(held(raw({}, 0, 0, 0.3f, 0.3f)) == 0); // a light trigger is not a press
    // the stick: dead zone 0.5, one direction at a time, the longer axis wins, stick Y is down +
    CHECK(held(raw({}, 0.4f, 0.4f)) == 0);
    CHECK(held(raw({}, 0.0f, -0.8f)) == bit(Up));
    CHECK(held(raw({}, 0.0f, 0.8f)) == bit(Down));
    CHECK(held(raw({}, -0.9f, 0.6f)) == bit(Left));
    CHECK(held(raw({}, 0.6f, -0.9f)) == bit(Up));
    CHECK(held(raw({platform::GAMEPAD_DPAD_UP}, 0.9f, 0.0f)) == (bit(Up) | bit(Right))); // D-pad and stick do not cancel
    // L3 / R3 are not menu acts
    CHECK(held(raw({platform::GAMEPAD_LEFT_STICK, platform::GAMEPAD_RIGHT_STICK})) == 0);
}

static void testReport()
{
    using namespace gtasa::padlock;
    // the PS2 report is active low: 0xFFFF = nothing
    CHECK(held(fromReport(0xFFFFu, 0, 0)) == 0);
    CHECK(held(fromReport(static_cast<uint16_t>(~kUp), 0, 0)) == bit(Up));
    CHECK(held(fromReport(static_cast<uint16_t>(~kCross), 0, 0)) == bit(Accept));
    CHECK(held(fromReport(static_cast<uint16_t>(~kCircle), 0, 0)) == bit(Back));
    CHECK(held(fromReport(static_cast<uint16_t>(~kSquare), 0, 0)) == bit(Alt));
    CHECK(held(fromReport(static_cast<uint16_t>(~kTri), 0, 0)) == bit(More));
    CHECK(held(fromReport(static_cast<uint16_t>(~kL1), 0, 0)) == bit(TabPrev));
    CHECK(held(fromReport(static_cast<uint16_t>(~kR1), 0, 0)) == bit(TabNext));
    CHECK(held(fromReport(static_cast<uint16_t>(~kL2), 0, 0)) == bit(PagePrev));
    CHECK(held(fromReport(static_cast<uint16_t>(~kR2), 0, 0)) == bit(PageNext));
    CHECK(held(fromReport(static_cast<uint16_t>(~kSelect), 0, 0)) == bit(Home));
    CHECK(held(fromReport(static_cast<uint16_t>(~kStart), 0, 0)) == bit(Close));
    CHECK(held(fromReport(0xFFFFu, 0.0f, -1.0f)) == bit(Up)); // the left stick of the report
    // the F5 menu's filter: stick = D-pad, everything it reads is hidden from the game, with the lock the whole pad
    uint16_t b = static_cast<uint16_t>(~kL1);
    float lx = 0, ly = 0.9f, rx = 0.2f, ry = 0.2f;
    unsigned got = filter(b, lx, ly, rx, ry, false);
    CHECK(got == ((1u << 1) | (1u << 7))); // Down + L1
    CHECK((b & kMenuMask) == kMenuMask);   // nothing the menu reads reaches the game
    b = static_cast<uint16_t>(~(kL2 | kSelect | kSquare));
    got = filter(b, lx, ly, rx, ry, true);
    CHECK((got >> 10 & 15u) == 11u); // Square (10), L2 (11), Select (13)
    CHECK(b == 0xFFFFu && ly == 0.0f && rx == 0.0f);
    b = static_cast<uint16_t>(~gtasa::padchord::kR3); // R3 is not a menu button: it stays the game's unless the pad is locked
    filter(b, lx, ly, rx, ry, false);
    CHECK((b & 0x0004u) == 0);
}

static void testTracker()
{
    Tracker t;
    double now = 10.0;
    t.update(bit(Down), now);
    CHECK(t.edge(Down) && t.repeat(Down)); // the edge repeats once
    t.update(bit(Down), now += 0.1);
    CHECK(!t.edge(Down) && !t.repeat(Down)); // held, before the first repeat
    t.update(bit(Down), now += 0.35); // 0.45 s since the press
    CHECK(t.repeat(Down));
    t.update(bit(Down), now += 0.03);
    CHECK(!t.repeat(Down)); // 0.07 s between repeats
    t.update(bit(Down), now += 0.05);
    CHECK(t.repeat(Down));
    t.update(0, now += 0.1);
    CHECK(!t.down(Down));
    t.update(bit(Accept) | bit(Up), now += 0.1);
    CHECK(t.edge(Accept) && t.edge(Up) && !t.edge(Down));
    // two directions repeat on their own timers
    CHECK(std::string(actWord(TabNext)) == "tabnext" && std::string(actWord(Close)) == "close");
}

static void testChord()
{
    using namespace gtasa::padchord;
    const uint16_t none = 0xFFFFu;
    auto sel = static_cast<uint16_t>(~kSelect), st = static_cast<uint16_t>(~kStart), r3 = static_cast<uint16_t>(~kR3);
    {
        // Select, then Start: the menu opens; neither button reaches the game, Start stays hidden until it is let go
        Layer l;
        uint16_t b = none;
        l.step(b, 0.0, Mode::BackStart, true);
        CHECK(b == none);
        b = sel;
        Out o = l.step(b, 1.0, Mode::BackStart, true);
        CHECK(!o.open && (b & kSelect)); // Select withheld at once
        b = static_cast<uint16_t>(sel & st);
        o = l.step(b, 1.1, Mode::BackStart, true);
        CHECK(o.open && !o.capture);
        CHECK((b & (kSelect | kStart)) == (kSelect | kStart));
        b = sel; // Start let go first, Select still down
        o = l.step(b, 1.2, Mode::BackStart, true);
        CHECK(!o.open && (b & kSelect));
        b = none; // Select let go: a chord, no tap
        for (int i = 0; i < 5; ++i)
        {
            o = l.step(b, 1.3 + i * 0.03, Mode::BackStart, true);
            CHECK(b == none);
        }
        // a menu opened: Start still down after Select goes up stays hidden (it would close the menu again)
        b = static_cast<uint16_t>(sel & st);
        l.step(b, 2.0, Mode::BackStart, true);
        b = static_cast<uint16_t>(sel & st);
        l.step(b, 2.1, Mode::BackStart, true);
        b = st; // Select up, Start held
        l.step(b, 2.2, Mode::BackStart, false); // a menu has the pad now
        CHECK((b & kStart) && (b & kSelect));
        b = none;
        l.step(b, 2.3, Mode::BackStart, false);
        CHECK(b == none);
    }
    {
        // a short Select press is a tap: the game gets it after the release, for kTapFrames polls
        Layer l;
        uint16_t b = sel;
        l.step(b, 5.0, Mode::BackStart, true);
        CHECK(b & kSelect);
        b = none;
        l.step(b, 5.1, Mode::BackStart, true);
        CHECK(!(b & kSelect));
        int pressed = 1;
        for (int i = 1; i < 6; ++i)
        {
            b = none;
            l.step(b, 5.1 + i * 0.016, Mode::BackStart, true);
            pressed += (b & kSelect) ? 0 : 1;
        }
        CHECK(pressed == kTapFrames);
    }
    {
        // a long Select press (the layer held for nothing) is no tap; Start alone is the game's
        Layer l;
        uint16_t b = sel;
        l.step(b, 8.0, Mode::BackStart, true);
        b = sel;
        l.step(b, 8.5, Mode::BackStart, true);
        b = none;
        l.step(b, 8.6, Mode::BackStart, true);
        CHECK(b & kSelect);
        b = st;
        Out o = l.step(b, 9.0, Mode::BackStart, true);
        CHECK(!o.open && !(b & kStart));
    }
    {
        // Start first, then Select: no chord
        Layer l;
        uint16_t b = st;
        l.step(b, 1.0, Mode::BackStart, true);
        b = static_cast<uint16_t>(st & sel);
        Out o = l.step(b, 1.1, Mode::BackStart, true);
        CHECK(!o.open && !(b & kStart));
    }
    {
        // Select + R3 = capture; Select + another button is not a tap
        Layer l;
        uint16_t b = sel;
        l.step(b, 1.0, Mode::BackStart, true);
        b = static_cast<uint16_t>(sel & r3);
        Out o = l.step(b, 1.1, Mode::BackStart, true);
        CHECK(o.capture && !o.open && (b & kR3));
        Layer m;
        b = sel;
        m.step(b, 1.0, Mode::BackStart, true);
        b = static_cast<uint16_t>(sel & ~0x4000u); // Cross too
        m.step(b, 1.05, Mode::BackStart, true);
        b = none;
        m.step(b, 1.1, Mode::BackStart, true);
        CHECK(b & kSelect); // no tap after a combination
    }
    {
        // off, or a menu owns the pad: untouched
        Layer l;
        uint16_t b = static_cast<uint16_t>(sel & st);
        Out o = l.step(b, 1.0, Mode::Off, true);
        CHECK(!o.open && b == static_cast<uint16_t>(sel & st));
        b = static_cast<uint16_t>(sel & st);
        o = l.step(b, 1.1, Mode::BackStart, false);
        CHECK(!o.open && b == static_cast<uint16_t>(sel & st));
    }
}

int main()
{
    void (*const suites[])() = {testActs, testReport, testTracker, testChord};
    for (auto run : suites)
        run();
    std::printf("pad_nav_check: %s (%d failure(s))\n", g_fail ? "FAILED" : "ok", g_fail);
    return g_fail ? 1 : 0;
}
