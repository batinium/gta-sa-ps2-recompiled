// [sa] PADLAYOUT: the Modern gamepad layout (controls.pad_layout, docs/CONTROLS.md "Gamepad layout"): which PS2 button each button of the
// pad presses, by what the player does. The game, its scripts and CLEO mods see the PS2 button, the prompts name the pad's
// (buttonFor). Plain C++ (no game, no SDL): tests/pad_nav/pad_nav_check.cpp.
#pragma once

#include <cstdint>
#include <cstring>
#include <initializer_list>

namespace gtasa::padlayout
{
    // The pad report's bits (active low).
    constexpr uint16_t kL2 = 0x0100u, kR2 = 0x0200u, kL1 = 0x0400u, kR1 = 0x0800u, kCircle = 0x2000u, kCross = 0x4000u, kSquare = 0x8000u;

    enum class Kind : uint8_t
    {
        Classic,   // the PS2's buttons: menus, bicycles, while a script holds the controls
        Foot,      // aim, fire, the weapon before and after on LT, RT, LB, RB
        GettingIn, // on foot, on the way into a vehicle: Foot, but the triggers drive already (Circle would call the getting in off)
        Drive,     // car, motorbike, boat: gas and brake on the triggers, Cross and Square look right and left
        Fly,       // plane, helicopter, jetpack: thrust and brake on the triggers, LB and RB turn (rudder, strafe)
    };

    // The PS2 button that `pad` presses. On foot L1 and L2 share LB (Layout): here it is L2.
    constexpr uint16_t jobOf(Kind kind, uint16_t pad)
    {
        const bool foot = kind == Kind::Foot, wheel = kind == Kind::GettingIn || kind == Kind::Drive || kind == Kind::Fly;
        const bool bumpers = foot || kind == Kind::GettingIn || kind == Kind::Fly;
        switch (pad)
        {
        case kR2: return foot ? kCircle : wheel ? kCross : pad;
        case kL2: return foot ? kR1 : wheel ? kSquare : pad;
        case kR1: return bumpers ? kR2 : pad;
        case kL1: return bumpers ? kL2 : pad;
        case kCross: return kind == Kind::Drive ? kR2 : kind == Kind::Fly ? kR1 : pad; // Fly: beside Circle and Square, so lock-on is held while firing
        case kSquare: return kind == Kind::Drive ? kL2 : kind == Kind::Fly ? kL1 : pad;
        default: return pad;
        }
    }

    // The button of the pad that a prompt for the PS2 button `ps2` names.
    constexpr uint16_t buttonFor(Kind kind, uint16_t ps2)
    {
        if (kind == Kind::GettingIn) // a second or two: the names stay
            kind = Kind::Foot;
        for (const uint16_t pad : {kR2, kL2, kR1, kL1, kCross, kSquare}) // the triggers first: Circle fires as well
            if (jobOf(kind, pad) == ps2)
                return pad;
        return kind == Kind::Foot && ps2 == kL1 ? kL1 : ps2;
    }

    // The pause menu's controls picture (0x2400B0): the names beside the buttons, 19 rows of up to four GXT keys that take turns (an empty one:
    // the first). Moves the PS2's names to the buttons Modern has them on. In a vehicle the game names driving and flying in one picture.
    using PageRow = char[4][8];
    constexpr int kPageRows = 19;
    inline void renamePage(PageRow *rows, bool foot)
    {
        enum { L2, L1, R2 = 9, R1, Square = 13, Circle = 15, Cross, Both = 18 }; // Both: L2 + R2, look behind
        PageRow was[kPageRows];
        std::memcpy(was, rows, sizeof(was));
        auto put = [&](int row, int turn, int from, int fromTurn) { std::memcpy(rows[row][turn], was[from][fromTurn], 8); };
        auto all = [&](int row, int from) { std::memcpy(rows[row], was[from], sizeof(PageRow)); };
        all(L2, foot ? int{R1} : int{Square});
        all(R2, foot ? int{Circle} : int{Cross});
        if (foot)
        {
            all(R1, R2);
            put(L1, 0, L2, 0), put(L1, 2, L2, 1); // weapon, stats, scope, phone: the tap and the hold of LB
            return;
        }
        put(L1, 1, L2, 1), put(L1, 2, L1, 0);     // the weapon; rotate left (flying)
        put(R1, 1, R2, 1), put(R1, 2, R1, 0);
        for (int turn = 0; turn < 4; ++turn)      // look left and right
            put(Square, turn, L2, 0), put(Cross, turn, R2, 0);
    }

    class Layout
    {
    public:
        static constexpr int64_t kHoldMs = 250, kTapMs = 60;

        // `btns`: the report; `keep`: bits (active high) the touch controls press, which show the PS2 buttons and keep them;
        // `asked`: L1, L2 when a text on screen names them.
        // A button keeps the job it had when it went down until it is let go: getting out with the gas held does not shoot. Only the
        // triggers held on foot become gas and brake at once when CJ sits.
        // LB on foot has two jobs. A text that names one of them decides, or the aim (L2: the target before, the scope's zoom; what L1 does then,
        // firing, RT does). Else a tap is the weapon before and holding is L1: the stats, the camera behind CJ.
        uint16_t apply(uint16_t btns, Kind kind, uint16_t keep = 0, int64_t nowMs = 0, uint16_t asked = 0)
        {
            constexpr uint16_t kAll[] = {kL2, kR2, kR1, kCross, kSquare, kCircle, kL1}; // L1 last: it asks for the aim
            const bool onFoot = kind == Kind::Foot || kind == Kind::GettingIn;
            const bool drives = kind == Kind::GettingIn || kind == Kind::Drive || kind == Kind::Fly;
            uint16_t out = btns | (kL2 | kR2 | kR1 | kCross | kSquare | kCircle | kL1);
            for (int i = 0; i < 7; ++i)
            {
                const uint16_t mask = kAll[i];
                const bool down = (btns & mask) == 0 && (keep & mask) == 0, was = m_job[i] != 0;
                if (down && (!was || (i < 2 && m_onFoot[i] && drives)))
                {
                    m_job[i] = jobOf(kind, mask);
                    m_onFoot[i] = kind == Kind::Foot;
                    if (mask == kL1 && onFoot)
                    {
                        const uint16_t only = asked & (kL1 | kL2);
                        m_job[i] = only == kL1 || only == kL2 ? only : (out & kR1) == 0 ? kL2 : kWaits;
                        m_since = nowMs;
                    }
                }
                if (mask == kL1 && m_job[i] == kWaits)
                {
                    if (!down && onFoot)
                        m_tapUntil = nowMs + kTapMs;
                    else if (down && nowMs - m_since >= kHoldMs)
                        m_job[i] = kL1;
                }
                if (!down)
                    m_job[i] = 0;
                else if (m_job[i] != kWaits)
                    out &= static_cast<uint16_t>(~m_job[i]);
                if (keep & mask)
                    out &= static_cast<uint16_t>(btns | ~mask);
            }
            if (nowMs < m_tapUntil)
                out &= static_cast<uint16_t>(~kL2);
            return out;
        }

    private:
        static constexpr uint16_t kWaits = 1; // LB is down, a tap or a hold is not known yet
        uint16_t m_job[7] = {};               // what each one presses; 0: up
        bool m_onFoot[7] = {};
        int64_t m_since = 0, m_tapUntil = 0;
    };
}
