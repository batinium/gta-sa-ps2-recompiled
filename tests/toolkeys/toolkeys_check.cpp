// Plain C++ check of the tool keys and the menu's input lock (src/game/sa_toolkeys_core.h, sa_padlock.h, ui/key_repeat.h):
// the mode x chord x key matrix of the dispatcher, what a mod script must not see, the pad filter of the F5 menu and the
// numpad aliases of the menus. No game, no SDL (key names are not needed).
#include "game/sa_padlock.h"
#include "game/sa_toolkeys_core.h"
#include "ui/key_repeat.h"

#include <cstdio>
#include <string>

static int g_fail = 0;
#define CHECK(c)                                                       \
    do                                                                 \
    {                                                                  \
        if (!(c))                                                      \
        {                                                              \
            std::printf("FAIL line %d: %s\n", __LINE__, #c);           \
            ++g_fail;                                                  \
        }                                                              \
    } while (0)

using namespace gtasa::toolkeys;

static void testDispatcher()
{
    const Mods none{}, cs{true, true, false}, as{false, true, true}, ca{true, false, true}, shiftOnly{false, true, false}, all{true, true, true};
    // Plain: the key alone, any modifiers
    CHECK(fires(Mode::Plain, Chord::CtrlShift, none, true, true));
    CHECK(fires(Mode::Plain, Chord::CtrlShift, cs, true, true));
    CHECK(!fires(Mode::Plain, Chord::CtrlShift, none, true, false)); // no edge: no press
    CHECK(!fires(Mode::Plain, Chord::CtrlShift, none, false, true)); // no key bound ("clear key = off")
    // Chord: needs the chord's modifiers
    CHECK(!fires(Mode::Chord, Chord::CtrlShift, none, true, true));
    CHECK(!fires(Mode::Chord, Chord::CtrlShift, shiftOnly, true, true));
    CHECK(fires(Mode::Chord, Chord::CtrlShift, cs, true, true));
    CHECK(fires(Mode::Chord, Chord::CtrlShift, all, true, true)); // extra modifiers do not stop it
    CHECK(!fires(Mode::Chord, Chord::CtrlShift, cs, true, false));
    CHECK(!fires(Mode::Chord, Chord::CtrlShift, cs, false, true));
    CHECK(fires(Mode::Chord, Chord::AltShift, as, true, true));
    CHECK(!fires(Mode::Chord, Chord::AltShift, cs, true, true));
    CHECK(fires(Mode::Chord, Chord::CtrlAlt, ca, true, true));
    CHECK(!fires(Mode::Chord, Chord::CtrlAlt, as, true, true));
    // Off: never
    CHECK(!fires(Mode::Off, Chord::CtrlShift, cs, true, true));
    CHECK(!fires(Mode::Off, Chord::CtrlShift, none, true, true));
    // the table: six tools, the documented defaults, no two settings alike
    CHECK(kToolCount == 6);
    CHECK(toolInfo(Tool::Screenshot).defaultKey == platform::KEY_F8);
    CHECK(toolInfo(Tool::BugCapture).defaultKey == platform::KEY_F9);
    CHECK(toolInfo(Tool::Record).defaultKey == platform::KEY_F12);
    CHECK(toolInfo(Tool::Report).defaultKey == platform::KEY_F10);
    CHECK(toolInfo(Tool::DebugOverlay).defaultKey == platform::KEY_F3);
    CHECK(toolInfo(Tool::PerfLog).defaultKey == platform::KEY_F4);
    for (int i = 0; i < kToolCount; ++i)
        for (int j = i + 1; j < kToolCount; ++j)
            CHECK(std::string(toolInfo(static_cast<Tool>(i)).setting) != toolInfo(static_cast<Tool>(j)).setting);
    // the mode / chord values stored in sa.ini
    CHECK(toolModeFrom(0) == Mode::Off && toolModeFrom(1) == Mode::Chord && toolModeFrom(2) == Mode::Plain);
    CHECK(chordFrom(0) == Chord::CtrlShift && chordFrom(1) == Chord::AltShift && chordFrom(2) == Chord::CtrlAlt);
    // labels
    CHECK(chordLabel(Mode::Chord, Chord::CtrlShift, "F9") == "Ctrl+Shift+F9");
    CHECK(chordLabel(Mode::Chord, Chord::AltShift, "F9") == "Alt+Shift+F9");
    CHECK(chordLabel(Mode::Plain, Chord::CtrlShift, "F9") == "F9");
    CHECK(chordLabel(Mode::Off, Chord::CtrlShift, "F9").empty());
    CHECK(chordLabel(Mode::Chord, Chord::CtrlShift, "").empty());
}

static void testModsAndPortKeys()
{
    const Mods none{}, cs{true, true, false};
    const int keys[] = {platform::KEY_F8, platform::KEY_F9, platform::KEY_F12, platform::KEY_F3, platform::KEY_F4};
    const size_t n = sizeof keys / sizeof keys[0];
    // Chord mode: F9 with the chord is the tool's, plain F9 is the mods'
    CHECK(swallowedForMods(Mode::Chord, Chord::CtrlShift, cs, platform::KEY_F9, keys, n));
    CHECK(!swallowedForMods(Mode::Chord, Chord::CtrlShift, none, platform::KEY_F9, keys, n));
    CHECK(!swallowedForMods(Mode::Chord, Chord::CtrlShift, cs, platform::KEY_F7, keys, n)); // F7 is free
    CHECK(!swallowedForMods(Mode::Chord, Chord::CtrlShift, cs, platform::KEY_F10, keys, n)); // F10 has no key here (new install)
    CHECK(!swallowedForMods(Mode::Chord, Chord::CtrlShift, cs, 0, keys, n));
    // Plain and Off: both react (Plain) / the key is the mods' (Off)
    CHECK(!swallowedForMods(Mode::Plain, Chord::CtrlShift, cs, platform::KEY_F9, keys, n));
    CHECK(!swallowedForMods(Mode::Off, Chord::CtrlShift, cs, platform::KEY_F9, keys, n));
    // the port's own keys, every mode: Esc, the menu key, F5, Insert; F6 / F7 / F10 are not
    const int menuKey = platform::KEY_F2;
    CHECK(portKey(platform::KEY_ESCAPE, menuKey));
    CHECK(portKey(platform::KEY_F2, menuKey));
    CHECK(portKey(platform::KEY_F5, menuKey));
    CHECK(portKey(platform::KEY_INSERT, menuKey));
    CHECK(!portKey(platform::KEY_F6, menuKey));
    CHECK(!portKey(platform::KEY_F7, menuKey));
    CHECK(!portKey(platform::KEY_F10, menuKey));
    CHECK(!portKey(platform::KEY_K, menuKey));
    CHECK(!portKey(0, 0)); // an unbound menu key reserves nothing
    CHECK(portKey(platform::KEY_F11, platform::KEY_F11)); // a rebound menu key is reserved
    CHECK(!portKey(platform::KEY_F2, platform::KEY_F11));
    CHECK(portKey(platform::KEY_F7, menuKey, platform::KEY_F7)); // a rebound trainer key is reserved
    CHECK(!portKey(platform::KEY_F5, menuKey, platform::KEY_F7));
}

static void testPadLock()
{
    using namespace gtasa::padlock;
    // all buttons released (1 = released), sticks centred
    uint16_t b = 0xFFFFu;
    float lx = 0.0f, ly = 0.0f, rx = 0.0f, ry = 0.0f;
    CHECK(filter(b, lx, ly, rx, ry, true) == 0 && b == 0xFFFFu);
    // Cross + Square + L2 + the left stick held: the menu records Cross; with the lock the game sees nothing
    constexpr uint16_t kSquare = 0x8000u, kL2 = 0x0100u, kSelect = 0x0001u, kL3 = 0x0002u;
    b = static_cast<uint16_t>(0xFFFFu & ~(kCross | kSquare | kL2));
    lx = 1.0f, ly = -0.8f, rx = 0.4f, ry = 0.2f;
    unsigned held = filter(b, lx, ly, rx, ry, true);
    CHECK(held == ((1u << 4) | (1u << 3) | (1u << 10) | (1u << 11))); // Cross (4), the stick's Right (3), Square (10), L2 (11)
    CHECK(b == 0xFFFFu);
    CHECK(lx == 0.0f && ly == 0.0f && rx == 0.0f && ry == 0.0f);
    // the partial filter (lock off): the buttons the menu reads are hidden (the pad navigation reads Square, L2 / R2 and Select too); L3, R3 and
    // the sticks still reach the game
    b = static_cast<uint16_t>(0xFFFFu & ~(kCross | kSquare | kL2 | kSelect | kL3));
    lx = 1.0f, ly = -0.8f;
    held = filter(b, lx, ly, rx, ry, false);
    CHECK(held == ((1u << 4) | (1u << 3) | (1u << 10) | (1u << 11) | (1u << 13)));
    CHECK((b & (kCross | kSquare | kL2 | kSelect)) == (kCross | kSquare | kL2 | kSelect)); // hidden
    CHECK((b & kL3) == 0); // still pressed for the game
    CHECK(lx == 1.0f && ly == -0.8f);
    // every menu button is recorded in its bit
    lx = ly = 0.0f;
    const uint16_t order[14] = {kUp, kDown, kLeft, kRight, kCross, kCircle, kTri, kL1, kR1, kStart, kSquare, kL2, kR2, kSelect};
    for (int i = 0; i < 14; ++i)
    {
        b = static_cast<uint16_t>(0xFFFFu & ~order[i]);
        CHECK(filter(b, lx, ly, rx, ry, true) == (1u << i));
        CHECK(b == 0xFFFFu);
    }
    // keyboard / mouse: locked when the device is blocked (F2) or the F5 menu locks
    CHECK(inputLocked(true, false) && inputLocked(false, true) && inputLocked(true, true) && !inputLocked(false, false));
}

static void testNumpad()
{
    ui::KeyRepeat k;
    auto press = [&](int key) { k.now[key] = true; };
    auto clear = [&] {
        for (bool &b : k.now)
            b = false;
    };
    struct Case
    {
        int pad, nav;
    } cases[] = {{platform::KEY_KP_8, platform::KEY_UP},    {platform::KEY_KP_2, platform::KEY_DOWN},
                 {platform::KEY_KP_4, platform::KEY_LEFT},  {platform::KEY_KP_6, platform::KEY_RIGHT},
                 {platform::KEY_KP_5, platform::KEY_ENTER}, {platform::KEY_KP_0, platform::KEY_BACKSPACE},
                 {platform::KEY_KP_ADD, platform::KEY_PAGE_DOWN}, {platform::KEY_KP_SUBTRACT, platform::KEY_PAGE_UP}};
    for (const Case &c : cases)
    {
        clear();
        press(c.pad);
        k.applyNumpad();
        CHECK(k.now[c.nav]);
        CHECK(ui::isNumpadNavKey(c.pad));
        int count = 0;
        for (int i = 0; i < ui::KeyRepeat::kKeys; ++i)
            count += k.now[i];
        CHECK(count == 2); // the keypad key and the key it stands for, nothing else
    }
    clear();
    press(platform::KEY_KP_1);
    k.applyNumpad();
    CHECK(!k.now[platform::KEY_UP] && !ui::isNumpadNavKey(platform::KEY_KP_1)); // 1 / 3 / 7 / 9 are not nav keys
    CHECK(!ui::isNumpadNavKey(platform::KEY_UP));
    // an edge of the alias works like the arrow key's edge
    clear();
    k.applyNumpad();
    for (int i = 0; i < ui::KeyRepeat::kKeys; ++i)
        k.prev[i] = k.now[i];
    press(platform::KEY_KP_8);
    k.applyNumpad();
    CHECK(k.edge(platform::KEY_UP));
}

int main()
{
    testDispatcher();
    testModsAndPortKeys();
    testPadLock();
    testNumpad();
    if (g_fail)
    {
        std::printf("toolkeys check: %d failure(s)\n", g_fail);
        return 1;
    }
    std::printf("toolkeys check: ok\n");
    return 0;
}
