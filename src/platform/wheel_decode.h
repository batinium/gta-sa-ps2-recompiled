// [sa] Mouse wheel events -> whole wheel notches (header-only, no SDL: tests/wheel_decode, tools/wheel_decode_check.py).
//
// Two things the plain "round y away from zero" decode got wrong:
//  1. Shift + a notched mouse wheel on macOS arrives as a HORIZONTAL scroll: AppKit moves the wheel's deltaY into deltaX
//     while Shift is held (for wheels without precise deltas; a touchpad keeps its y), and SDL reports x = -deltaX, y = 0.
//     So Shift + wheel did nothing in the game (the in-car weapon change), while a touchpad with Shift worked.
//     shiftX: with Shift held and y == 0 the x delta is the wheel (y = -x).
//  2. A touchpad / precise wheel sends many small fractional deltas per swipe; each one rounded up to a whole notch, so
//     a swipe gave up to 8 notches. accumulate: the first delta of a gesture is still one notch at once (a light touch
//     does something), the rest of the gesture adds up and gives a notch per whole 1.0 of travel. Whole deltas (a notched
//     wheel) are notches as they come.
#pragma once

#include <cmath>
#include <cstdint>

namespace wheeldecode
{
    constexpr uint64_t kGestureGapNs = 250000000ull; // a pause this long (or a direction change) starts a new gesture

    struct Decoder
    {
        float acc = 0.0f;    // fractional travel not yet given out as a notch (sign of the gesture)
        int lastSign = 0;    // direction of the last fractional delta
        uint64_t lastNs = 0; // time of the last fractional delta

        // Notches for one wheel event: positive = wheel up (away from the user), negative = down. x / y as SDL gives them,
        // flipped = SDL_MOUSEWHEEL_FLIPPED (macOS natural scrolling), shiftHeld = a Shift key down now.
        int decode(float x, float y, bool flipped, bool shiftHeld, uint64_t nowNs, bool shiftX, bool accumulate)
        {
            float v = y;
            if (shiftX && shiftHeld && std::fabs(y) < 1e-6f && std::fabs(x) > 1e-6f)
                v = -x;
            if (flipped)
                v = -v;
            if (!accumulate) // the old decode: every event at least one notch
                return static_cast<int>(v > 0.0f ? std::ceil(v - 0.01f) : std::floor(v + 0.01f));
            if (std::fabs(v) < 1e-6f)
                return 0;
            const float whole = std::round(v);
            if (std::fabs(v - whole) < 0.01f) // a notched wheel: whole notches, no gesture state
            {
                acc = 0.0f;
                lastSign = 0;
                return static_cast<int>(whole);
            }
            const int s = v > 0.0f ? 1 : -1;
            int out = 0;
            if (s != lastSign || nowNs - lastNs > kGestureGapNs)
            {
                out = s; // a new gesture: one notch at once, the next after a whole 1.0 more
                acc = v - static_cast<float>(s);
            }
            else
                acc += v;
            while (acc * static_cast<float>(s) >= 1.0f)
            {
                out += s;
                acc -= static_cast<float>(s);
            }
            lastSign = s;
            lastNs = nowNs;
            return out;
        }
    };
}
