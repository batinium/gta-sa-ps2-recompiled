// Plain C++ check of the shared pad navigation (src/ui/pad_nav_core.h) and the pad's menu chord (src/core/input/pad_chord_core.h): the act map
// (D-pad and stick are one direction, shoulders are tabs, triggers are pages, Select / Start), the report decoding of the F5 menu's
// pad filter, auto-repeat and its dead zone, the chord's timing (tap passes Select on release, the chord hides both buttons and Start
// after it, Start alone is the game's). No game, no SDL.
#include "game/sa_stickwalk_core.h"
#include "core/input/pad_chord_core.h"
#include "core/input/hold_toggle.h"
#include "core/input/stick_sprint.h"
#include "game/sa_bikestick_core.h"
#include "game/sa_padlayout_core.h"
#include "game/sa_sceneskip_core.h"
#include "game/sa_sprint_core.h"
#include "core/input/pad_lock.h"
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
    using namespace core::padlock;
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
    b = static_cast<uint16_t>(~core::padchord::kR3); // R3 is not a menu button: it stays the game's unless the pad is locked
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
    using namespace core::padchord;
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
        // a script has asked for Select + D-pad (pad.chord): the game sees neither, until both are up; the D-pad alone stays the game's
        for (const Mode mode : {Mode::BackStart, Mode::Off})
        {
            Layer l;
            l.setDpad(true);
            const uint16_t up = static_cast<uint16_t>(~0x0010u);
            uint16_t b = up;
            Out o = l.step(b, 0.9, mode, true);
            CHECK(o.dpad == 0 && b == up);
            b = none;
            l.step(b, 0.95, mode, true);
            b = sel;
            l.step(b, 1.0, mode, true);
            b = static_cast<uint16_t>(sel & up);
            o = l.step(b, 1.1, mode, true);
            CHECK(o.dpad == 0x0010u && b == none && !o.open);
            b = up; // Select let go first
            o = l.step(b, 1.15, mode, true);
            CHECK(o.dpad == 0 && b == none);
            b = none;
            l.step(b, 1.2, mode, true);
            CHECK(b == none); // no tap of Select
            b = up;
            l.step(b, 1.3, mode, true);
            CHECK(b == up);
            b = sel; // a tap of Select is still one
            l.step(b, 1.4, mode, true);
            b = none;
            l.step(b, 1.5, mode, true);
            CHECK((b & kSelect) == 0);
        }
        Layer l; // nobody asked: as ever
        uint16_t b = static_cast<uint16_t>(sel & ~0x0010u);
        CHECK(l.step(b, 1.0, Mode::BackStart, true).dpad == 0 && (b & 0x0010u) == 0);
    }
    {
        // Select + L3 = quick save, once; L3 never reaches the game, also when it is let go last; alone it is the game's
        Layer l;
        const auto l3 = static_cast<uint16_t>(~kL3), both = static_cast<uint16_t>(sel & l3);
        uint16_t b = sel;
        l.step(b, 1.0, Mode::BackStart, true);
        b = both;
        Out o = l.step(b, 1.1, Mode::BackStart, true);
        CHECK(o.save && !o.open && !o.capture && (b & kL3));
        b = both;
        CHECK(!l.step(b, 1.2, Mode::BackStart, true).save);
        b = l3;
        l.step(b, 1.3, Mode::BackStart, true);
        CHECK((b & kL3) && (b & kSelect));
        b = none;
        l.step(b, 1.4, Mode::BackStart, true);
        b = l3;
        CHECK(!l.step(b, 1.5, Mode::BackStart, true).save && !(b & kL3));
        l.setMasks(kL3, kStart, kR3); // L3 chosen as the button to hold: no quick save on it
        b = l3;
        CHECK(!l.step(b, 1.6, Mode::BackStart, true).save);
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

static void testLayout()
{
    using namespace gtasa::padlayout;
    constexpr uint16_t kAll[] = {kL1, kR1, kL2, kR2, kCross, kCircle, kSquare};
    auto down = [](unsigned mask) { return static_cast<uint16_t>(~mask); };
    auto job = [&down](Kind k, uint16_t pad) { Layout l; return static_cast<uint16_t>(~l.apply(down(pad), k)); }; // pressed fresh
    // Classic (menus, bicycles, a script holds the controls): every report as it is
    {
        Layout l;
        for (unsigned v = 0; v <= 0xFFFFu; ++v)
            CHECK(l.apply(static_cast<uint16_t>(v), Kind::Classic, static_cast<uint16_t>(v * 7u), v) == v);
        CHECK(buttonFor(Kind::Classic, kR1) == kR1 && buttonFor(Kind::Classic, kCross) == kCross);
    }
    // every situation: the whole table. On foot a fresh LB waits (below).
    struct Row { Kind kind; uint16_t l1, r1, l2, r2, cross, circle, square; };
    for (const Row &r : {Row{Kind::Foot, 0, kR2, kR1, kCircle, kCross, kCircle, kSquare}, Row{Kind::GettingIn, 0, kR2, kSquare, kCross, kCross, kCircle, kSquare},
                         Row{Kind::Drive, kL1, kR1, kSquare, kCross, kR2, kCircle, kL2}, Row{Kind::Fly, kL2, kR2, kSquare, kCross, kR1, kCircle, kL1}})
        CHECK(job(r.kind, kL1) == r.l1 && job(r.kind, kR1) == r.r1 && job(r.kind, kL2) == r.l2 && job(r.kind, kR2) == r.r2 && job(r.kind, kCross) == r.cross &&
              job(r.kind, kCircle) == r.circle && job(r.kind, kSquare) == r.square);
    // every PS2 button stays within reach, and the button a prompt names presses it, also when both bumpers' texts are up
    for (const Kind k : {Kind::Foot, Kind::Drive, Kind::Fly})
        for (const uint16_t ps2 : kAll)
        {
            Layout l;
            CHECK(l.apply(down(buttonFor(k, ps2)), k, 0, 0, static_cast<uint16_t>(ps2 & (kL1 | kL2))) == down(ps2));
        }
    CHECK(buttonFor(Kind::Foot, kCircle) == kR2 && buttonFor(Kind::Foot, kR1) == kL2 && buttonFor(Kind::Foot, kL1) == kL1 && buttonFor(Kind::Foot, 0x1000u) == 0x1000u);
    // the pause menu's picture: the names go where the jobs are
    for (const bool foot : {true, false})
    {
        PageRow rows[kPageRows] = {};
        const char *foots[][4] = {{"CWL", "ZSO", "CWL", "ZSO"}, {"LOF", "VST", "FWT", "ANP"}}, *cars[][4] = {{"LL", "RL"}, {"CAW"}};
        const struct { int row; const char *foot, *car; } names[] = {{9, "CWR", "LR"}, {10, "TAR", "HAB"}, {13, "JUM", "BRA"}, {15, "ATT", "CAW"}, {16, "RUN", "ACC"}, {18, "", "LBA"}};
        for (int r = 0; r < 2; ++r)
            for (int t = 0; t < 4; ++t)
                if (const char *n = foot ? foots[r][t] : cars[r][t])
                    std::strcpy(rows[r][t], n);
        for (const auto &n : names)
            std::strcpy(rows[n.row][0], foot ? n.foot : n.car);
        renamePage(rows, foot);
        auto is = [&rows](int r, int t, const char *n) { return std::strcmp(rows[r][t], n) == 0; };
        if (foot)
            CHECK(is(0, 0, "TAR") && is(9, 0, "ATT") && is(10, 0, "CWR") && is(15, 0, "ATT") && is(16, 0, "RUN") && is(13, 0, "JUM") && is(1, 0, "CWL") &&
                  is(1, 1, "VST") && is(1, 2, "ZSO") && is(1, 3, "ANP"));
        else
            CHECK(is(0, 0, "BRA") && is(9, 0, "ACC") && is(10, 0, "HAB") && is(15, 0, "CAW") && is(16, 0, "LR") && is(13, 2, "LL") && is(1, 0, "CAW") && is(1, 1, "RL"));
    }
    Layout l;
    for (const uint16_t pad : {kCross, kCircle, kSquare, kL1, kR1, kL2, kR2}) // every button in turn, then the gas (tools/pad_layout_check.py, the boat)
        CHECK(l.apply(down(pad), Kind::Drive) == down(job(Kind::Drive, pad)) && l.apply(down(0), Kind::Drive) == down(0));
    CHECK(l.apply(down(kR2), Kind::Drive) == down(kCross) && l.apply(down(kR2), Kind::Drive) == down(kCross) && l.apply(down(0), Kind::Drive) == down(0));
    CHECK(l.apply(down(kR2 | kL2 | 0x0810u), Kind::Drive) == down(kCross | kSquare | 0x0810u)); // the others stay
    CHECK(l.apply(down(kR2), Kind::Foot) == down(kCross)); // out of the car with the gas held: no shot
    CHECK(l.apply(down(0), Kind::Foot) == down(0) && l.apply(down(kR2), Kind::Foot) == down(kCircle)); // pressed again: fire
    CHECK(l.apply(down(kR2 | kL2), Kind::Foot) == down(kCircle | kR1));                                // aim and fire
    CHECK(l.apply(down(kR2 | kL2), Kind::Drive) == down(kCross | kSquare)); // held while he sits down: gas and brake at once
    CHECK(l.apply(down(0), Kind::Drive) == down(0) && l.apply(down(kCross | kSquare), Kind::Drive) == down(kR2 | kL2)); // look behind
    CHECK(l.apply(down(kCross), Kind::Classic) == down(kR2) && l.apply(down(0), Kind::Classic) == down(0)); // a scene begins: kept until let go
    CHECK(l.apply(down(kCross), Kind::Foot) == down(kCross) && l.apply(down(kCross), Kind::Drive) == down(kCross)); // in with sprint held: drives off
    l.apply(down(0), Kind::Drive);
    for (const Kind k : {Kind::Foot, Kind::GettingIn, Kind::Drive, Kind::Fly}) // the touch controls' own buttons
        for (const uint16_t mask : kAll)
            CHECK(l.apply(down(mask), k, mask) == down(mask) && l.apply(down(0), k) == down(0));
    // LB on foot: a tap is the weapon before, holding is L1
    int64_t t = 1000;
    auto step = [&l, &t, &down](unsigned pad, uint16_t asked = 0, Kind k = Kind::Foot) { return static_cast<uint16_t>(~l.apply(down(pad), k, 0, t += 33, asked)); };
    CHECK(step(kL1) == 0 && step(kL1) == 0 && step(0) == kL2 && step(0) == kL2 && step(0) == 0 && step(0) == 0);
    for (int i = 0; i < 8; ++i)
        CHECK(step(kL1) == 0);
    CHECK(step(kL1) == kL1 && step(kL1) == kL1 && step(0) == 0 && step(0) == 0);
    CHECK(step(kL1, kL1) == kL1 && step(kL1) == kL1 && step(0) == 0);             // "Press L1 to answer your phone"
    CHECK(step(kL1, kL2) == kL2 && step(kL1) == kL2 && step(0) == 0);             // "Press L2 or R2 to cycle"
    CHECK(step(kL1, kL1 | kL2) == 0 && step(0, kL1 | kL2) == kL2);                // both named: tap or hold
    step(0), step(0);
    CHECK(step(kL2) == kR1 && step(kL2 | kL1) == (kR1 | kL2) && step(kL2 | kL1) == (kR1 | kL2) && step(0) == 0); // aiming: at once, held for the scope's zoom
    CHECK(step(kL1) == 0 && step(0, 0, Kind::Drive) == 0);                        // let go in the car: no look to the left
}

static void testBikeStick()
{
    gtasa::bikestick::Stick b;
    CHECK(b.step(-1.0f, true, false, false, 0) == -1.0f);        // never pedalled: the game's
    CHECK(b.step(-1.0f, true, true, false, 1000) == -0.5f);      // Cross held, fully forward
    CHECK(b.step(-0.3f, true, true, false, 1010) == -0.3f && b.step(0.0f, true, true, false, 1020) == 0.0f);
    CHECK(b.step(1.0f, true, true, false, 1030) == 1.0f);        // back: a wheelie
    CHECK(b.step(-1.0f, true, false, false, 1200) == -0.5f);     // between two taps
    CHECK(b.step(-1.0f, true, false, false, 1500) == -1.0f);     // rolls on without pedalling
    CHECK(b.step(-1.0f, false, true, false, 1600) == -1.0f);     // in the air, on one wheel, a motorbike, switched off
    CHECK(b.step(-1.0f, true, true, true, 1700) == -1.0f);       // braking (the stoppie), hopping
}

static void testStickSprint()
{
    core::input::StickSprint s;
    constexpr uint16_t none = 0xFFFFu, l3 = 0xFFFDu, l3cross = 0xBFFDu;
    auto step = [&s](uint16_t in, float push, bool usable = true, uint16_t keep = 0, bool hidden = false) {
        uint16_t b = in;
        const bool on = s.step(b, 0.0f, -push, usable, keep);
        CHECK(b == (hidden ? static_cast<uint16_t>(in | 2u) : in));
        return on;
    };
    CHECK(!step(l3, 0.0f)); // standing: the game's crouch
    CHECK(!step(l3, 1.0f)); // held on into a run: still that press
    CHECK(!step(none, 1.0f));
    CHECK(step(l3, 1.0f, true, 0, true)); // a click on the move
    CHECK(step(none, 1.0f));
    CHECK(step(none, 0.4f));  // a dip of the stick
    CHECK(!step(none, 0.1f)); // let go
    CHECK(!step(none, 1.0f)); // and pushed again: a run
    CHECK(step(l3, 1.0f, true, 0, true) && step(none, 1.0f));
    CHECK(!step(l3, 1.0f, true, 0, true)); // the second click
    CHECK(!step(none, 1.0f));
    CHECK(!step(l3cross, 1.0f)); // Cross + L3: a mod's combination
    CHECK(!step(none, 1.0f));
    CHECK(!step(l3, 1.0f, false)); // in a car: the horn
    CHECK(!step(none, 1.0f));
    CHECK(!step(l3, 1.0f, true, 2)); // the touch controls' crouch
    CHECK(!step(none, 1.0f));
    CHECK(step(l3, 1.0f, true, 0, true) && !step(l3, 1.0f, false, 0, true)); // aiming ends it, the click stays hidden until let go
}

// the game's own count of one frame (docs/CONTROLS.md "Sprinting"): the speed, 0 = no sprint
static float gameSprint(const gtasa::sprint::Kind &k, float &count, float &energy, bool held, bool press, float step)
{
    const bool may = count > 0.0f || energy > 0.0f;
    if (press && may)
        count = std::min(k.most, count + k.tap);
    else if (held && may)
        count = std::max(1.0f, count - k.held * step);
    else if (count > 0.0f)
        count = std::max(0.0f, count - k.loose * step);
    const float ratio = count > k.full ? count / k.full : count > 0.0f && may ? 1.0f : 0.0f;
    if (ratio <= 0.0f)
        return 0.0f;
    const float cost = (count > k.full ? k.fastCost : k.slowCost) * step;
    if (cost != 0.0f)
    {
        if (energy <= -150.0f)
            return count = 0.0f;
        energy = std::max(-150.0f, energy - cost);
    }
    return 1.0f + k.extra * std::max(0.0f, ratio - 1.0f);
}

static void testSprintHold()
{
    using namespace gtasa::sprint;
    const Kind foot{4, 0.7f, 0.2f, 5, 10, 1, 0.5f, 0.3f}, bicycle{4, 0.7f, 0.2f, 5, 10, 0, 0.4f, 1};
    auto near = [](float a, float b) { return std::fabs(a - b) < 0.02f; };
    for (const float step : {1.6667f, 0.8333f, 0.1f}) // 30, 60, 500 frames a second
    {
        const int second = static_cast<int>(50.0f / step);
        auto run = [&](const Kind &k, bool on, int seconds, float &energy, float &last) {
            Hold h;
            float count = 0.0f;
            for (int i = 0; i < seconds * second; ++i)
            {
                count = h.before(k, count, energy, true, i == 0, false, on, step);
                last = gameSprint(k, count, energy, true, i == 0, step);
            }
            return h.before(k, count, energy, false, false, false, on, step); // let go: what is left
        };
        float energy = 500.0f, speed = 0.0f;
        const float left = run(foot, false, 5, energy, speed);
        CHECK(near(speed, 1.0f) && std::fabs(energy - 250.0f) < 12.0f && near(left, 1.0f)); // the PS2's hold
        energy = 500.0f;
        const float after = run(foot, true, 5, energy, speed);
        CHECK(near(speed, 1.3f) && std::fabs(energy - 375.0f) < 12.0f); // the speed and the cost of tapping
        CHECK(near(after, 1.0f)); // let go: he slows down as after the PS2's hold
        energy = 20.0f;
        run(foot, true, 20, energy, speed);
        CHECK(speed == 0.0f); // tired out
        energy = 20.0f;
        run(bicycle, true, 20, energy, speed);
        CHECK(near(speed, 1.0f)); // tired out on a bicycle: pedals on
    }
}

static void testHoldToggle()
{
    core::input::HoldToggle k;
    CHECK(!k.step(false, false) && k.step(true, false) && !k.step(false, false)); // hold
    CHECK(k.step(true, true) && k.step(true, true) && k.step(false, true));       // one press on, kept after it
    CHECK(!k.step(true, true) && !k.step(false, true));                           // the next off
    CHECK(k.step(true, true) && !k.step(false, false) && !k.step(false, true));   // forgotten in a menu or a vehicle
}

// "Easier walking" (src/game/sa_stickwalk_core.h): the same pace in every direction, a walk up to 70 % of the way, full speed at 95 %
static void testStickWalk()
{
    {
        gtasa::stickwalk::SoftLanding land;
        const auto way = [&land](float y, int64_t ms) {
            float x = 0.0f;
            land.step(x, y, ms);
            return y;
        };
        CHECK(way(0.8f, 0) < 0.61f && way(0.8f, 299) < 0.61f && way(0.8f, 300) > 0.79f); // came down off the middle: a walk at first
        way(0.0f, 5000);
        CHECK(way(0.8f, 5050) < 0.61f);
        CHECK(way(0.96f, 5100) > 0.95f && way(0.8f, 5200) > 0.79f); // moved: as it is, until it is let go
        way(0.0f, 5300);
        CHECK(way(1.0f, 5400) < 0.61f && way(1.0f, 5750) > 0.99f); // came down at the end
        way(0.0f, 5900);
        CHECK(way(0.3f, 6000) == 0.3f && way(0.6f, 6016) == 0.6f && way(1.0f, 6032) == 1.0f); // dragged from the middle
    }
    using gtasa::stickwalk::shape;
    for (int deg = 0; deg < 360; deg += 15)
    {
        const float dx = std::cos(deg * 3.14159265f / 180.0f), dy = std::sin(deg * 3.14159265f / 180.0f);
        float before = 0.0f;
        for (int p = 1; p <= 100; ++p)
        {
            const float way = p / 100.0f;
            const auto s = shape(dx * way, dy * way);
            const float pace = std::hypot(static_cast<float>(s.x), static_cast<float>(s.y)) / 60.0f;
            CHECK(p < 12 ? pace == 0.0f : pace > 0.0f || p == 12);
            CHECK(p < 13 || p > 69 || pace < 1.0f);
            CHECK(p < 72 || pace > 1.0f);
            CHECK(p < 95 || pace > 2.08f);
            CHECK(pace + 0.03f >= before);
            CHECK(p < 13 || std::fabs(std::remainder(std::atan2(static_cast<float>(s.y), static_cast<float>(s.x)) - std::atan2(dy, dx), 6.2831853f)) < 0.13f);
            const auto fast = shape(dx * way, dy * way, true);
            CHECK(p < 13 || std::hypot(static_cast<float>(fast.x), static_cast<float>(fast.y)) > 0.58f * 60.0f);
            before = pace;
        }
    }
}

// [sa] Fast forward in a scene (src/game/sa_sceneskip_core.h)
static void testSceneSkip()
{
    using namespace gtasa::sceneskip;
    Machine m;
    Now n{.on = true, .scene = true};
    const auto at = [&](uint32_t ms, bool cross) { n.gameMs = ms, n.cross = cross, m.step(n); return m.fast(); };
    n.scene = false;
    CHECK(!at(0, true) && m.kind() == Kind::None);
    n.scene = true;
    CHECK(!at(100, true) && m.kind() == Kind::Fast);  // still held from before the scene
    CHECK(!at(600, true) && !at(700, false));
    CHECK(at(800, true) && at(900, false) && !at(1000, true) && !at(1100, true) &&
          !at(1150, false) && at(1160, true)); // each fresh press toggles; holding does not repeat
    n.scene = false;
    CHECK(!at(1200, false) && m.kind() == Kind::None);
    n.scene = true;
    CHECK(!at(1300, false) && !at(1500, true) && !at(1600, false)); // tapped as he ran in
    CHECK(at(1800, true));
    n.skippable = true;
    CHECK(!at(1850, false) && m.kind() == Kind::Skip); // the next scene has its own skip
    n.on = false; // somebody joins
    CHECK(!at(1900, true) && m.kind() == Kind::None);
    n.on = true, n.skippable = true; // the game's own skip
    CHECK(!at(2000, false) && !at(2600, true) && m.kind() == Kind::Skip);
    CHECK(!lineOver(500, 0.0, 400, 1.0f) && !lineOver(500, 900.0, 1500, 1.0f) && lineOver(500, 1000.0, 1500, 1.0f) && !lineOver(500, 1000.0, -1, 1.0f));
}

int main()
{
    void (*const suites[])() = {testActs, testReport, testTracker, testChord, testLayout, testBikeStick, testStickSprint, testSprintHold, testHoldToggle, testStickWalk, testSceneSkip};
    for (auto run : suites)
        run();
    std::printf("pad_nav_check: %s (%d failure(s))\n", g_fail ? "FAILED" : "ok", g_fail);
    return g_fail ? 1 : 0;
}
