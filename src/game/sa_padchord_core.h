// [sa] The pad's menu chord, the decisions only (docs/CONTROLS.md "Opening the menus with a pad", docs/UX_MENUS.md section 3): hold
// Select (Back / View / Create / Minus), then press Start (Menu / Options / Plus) = open the F5 menu; Select + R3 = Capture now.
// Select is the modifier of a small layer: the game does not see it while it is down. A short press with nothing else (under
// 0.25 s) is a Select tap and is handed to the game when it is released (camera view, the map screen's button), so the layer costs
// one tap of latency on that one button; Start alone is the game's pause. Plain C++ over the PS2 pad report (active low), so
// tests/padchord builds it alone (tools/padchord_check.py).
#pragma once

#include <cstdint>

namespace gtasa::padchord
{
    enum class Mode
    {
        Off = 0,
        BackStart = 1, // hold Select, press Start (default)
    };

    constexpr uint16_t kSelect = 0x0001u, kR3 = 0x0004u, kStart = 0x0008u;
    constexpr double kTapSeconds = 0.25;
    constexpr int kTapFrames = 3; // the delayed Select tap lasts this many polls

    struct Out
    {
        bool open = false;    // Select held, Start pressed
        bool capture = false; // Select held, R3 pressed
    };

    class Layer
    {
    public:
        // `btns`: the report, active low: edited in place. `t`: seconds. `allowed`: no menu has the pad (F5 open / F2 / a page).
        // [sa] PADCHORD2: the three buttons of the layer are the player's choice (controls.pad_chord_hold / _open); the defaults
        // are the ones above. `cap` 0: no capture button (it was the same as one of the other two).
        void setMasks(uint16_t hold, uint16_t open, uint16_t cap)
        {
            hold_ = hold ? hold : kSelect;
            open_ = open ? open : kStart;
            cap_ = (cap == hold_ || cap == open_) ? 0 : cap;
        }
        Out step(uint16_t &btns, double t, Mode mode, bool allowed)
        {
            Out out;
            const uint16_t kSelect = hold_, kStart = open_, kR3 = cap_; // the layer's buttons (names kept from the default chord)
            const bool back = (btns & kSelect) == 0, start = (btns & kStart) == 0, r3 = kR3 != 0 && (btns & kR3) == 0;
            // any other button down while the hold button is held makes the press a layer press, not a tap
            const bool other = (static_cast<uint16_t>(~btns) & static_cast<uint16_t>(~(kSelect | kStart | kR3))) != 0;
            if (mode == Mode::Off)
            {
                reset();
                prevBack_ = back, prevStart_ = start, prevR3_ = r3;
                return out;
            }
            if (!allowed) // a menu has the pad (the chord just opened it): its buttons stay hidden until all are let go, else Start would close it again
            {
                if ((used_ || after_) && (back || start || r3))
                {
                    btns = static_cast<uint16_t>(btns | kSelect | kStart | kR3);
                    after_ = true;
                    used_ = false;
                }
                else
                    reset();
                prevBack_ = back, prevStart_ = start, prevR3_ = r3;
                return out;
            }
            if (back && !prevBack_)
            {
                since_ = t;
                used_ = false;
                tap_ = 0;
            }
            if (back)
            {
                if (start && !prevStart_)
                    out.open = used_ = true;
                else if (r3 && !prevR3_)
                    out.capture = used_ = true;
                if (other)
                    used_ = true;
                btns = static_cast<uint16_t>(btns | kSelect); // withheld
                if (used_)
                    btns = static_cast<uint16_t>(btns | kStart | kR3);
            }
            else if (prevBack_)
            {
                if (!used_ && t - since_ < kTapSeconds)
                    tap_ = kTapFrames; // a tap: the game gets it now
                else if (used_)
                    after_ = true; // Start / R3 stay hidden until they are let go too (Start alone would pause the game)
            }
            if (!back && after_)
            {
                if (start || r3)
                    btns = static_cast<uint16_t>(btns | kStart | kR3);
                else
                    after_ = false;
            }
            if (!back && tap_ > 0)
            {
                btns = static_cast<uint16_t>(btns & ~kSelect);
                --tap_;
            }
            prevBack_ = back, prevStart_ = start, prevR3_ = r3;
            return out;
        }
        void reset() { used_ = after_ = false, tap_ = 0; }

    private:
        uint16_t hold_ = 0x0001u, open_ = 0x0008u, cap_ = 0x0004u;
        bool prevBack_ = false, prevStart_ = false, prevR3_ = false, used_ = false, after_ = false;
        double since_ = 0.0;
        int tap_ = 0;
    };
}
