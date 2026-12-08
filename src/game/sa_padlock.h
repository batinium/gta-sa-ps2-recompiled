// [sa] The F5 menu's hold on the pad (ui.menu_locks_input, docs/UX_MENUS.md section 3), without any game state so a headless check can
// run it (tests/toolkeys): which buttons the menu records for itself, and what the game is left with.
#pragma once

#include "ui/pad_nav_core.h"

#include <cstdint>

namespace gtasa::padlock
{
    // report bits, active low (the game reads a button as 0): the buttons the menu uses
    constexpr uint16_t kUp = 0x0010u, kRight = 0x0020u, kDown = 0x0040u, kLeft = 0x0080u, kTri = 0x1000u, kCircle = 0x2000u,
                       kCross = 0x4000u, kR1 = 0x0800u, kL1 = 0x0400u, kStart = 0x0008u;
    constexpr uint16_t kSquare = 0x8000u, kL2 = 0x0100u, kR2 = 0x0200u, kSelect = 0x0001u;
    constexpr uint16_t kMenuMask = static_cast<uint16_t>(kUp | kDown | kLeft | kRight | kCross | kCircle | kTri | kL1 | kR1 | kStart | kSquare | kL2 | kR2 | kSelect);

    // The menu is open: records the pad's pressed buttons the menu reads, as the shared pad navigation acts (ui/pad_nav_core.h: the D-pad
    // and the left stick are one direction) in this bit order: Up, Down, Left, Right, Cross (accept), Circle (back), Triangle (more), L1,
    // R1, Start, Square, L2, R2, Select; and hides from the game what the menu took. With `lockAll` the game sees every button released
    // and both sticks centred. Returns the recorded bits.
    // the menu acts (ui/pad_nav_core.h) in that bit order
    inline unsigned bitsOfActs(unsigned acts)
    {
        using namespace ui::padnav;
        const Act order[14] = {Up, Down, Left, Right, Accept, Back, More, TabPrev, TabNext, Close, Alt, PagePrev, PageNext, Home};
        unsigned out = 0;
        for (int i = 0; i < 14; ++i)
            out |= (acts & bit(order[i])) ? 1u << i : 0u;
        return out;
    }
    inline unsigned filter(uint16_t &btns, float &lx, float &ly, float &rx, float &ry, bool lockAll)
    {
        const unsigned out = bitsOfActs(ui::padnav::held(ui::padnav::fromReport(btns, lx, ly)));
        btns |= kMenuMask;
        if (lockAll)
        {
            btns = 0xFFFFu;
            lx = ly = rx = ry = 0.0f;
        }
        return out;
    }

    // Does the game get no input from the keyboard / mouse now: a menu that blocks the device (F2, the mod pages), or the F5 menu with
    // the lock on.
    inline bool inputLocked(bool deviceBlocked, bool hubLocks) { return deviceBlocked || hubLocks; }
}
