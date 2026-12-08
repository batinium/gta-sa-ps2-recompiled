// Mouse wheel decode (src/platform/wheel_decode.h): Shift + notched wheel as a horizontal event (macOS), touchpad
// fractional deltas, the old decode with the switches off. Run: python3 tools/wheel_decode_check.py
#include "platform/wheel_decode.h"

#include <cstdio>

namespace
{
    int g_fail = 0;
    void expectNotches(const char *what, int got, int want)
    {
        std::printf("%-58s got %3d want %3d %s\n", what, got, want, got == want ? "ok" : "FAIL");
        g_fail += got != want;
    }
    constexpr uint64_t kMs = 1000000ull;
}

int main()
{
    using wheeldecode::Decoder;
    {
        Decoder d;
        // a notched wheel, no Shift: y = +-1 per notch
        expectNotches("notch up", d.decode(0, 1, false, false, 0, true, true), 1);
        expectNotches("notch down", d.decode(0, -1, false, false, 10 * kMs, true, true), -1);
        expectNotches("two notches in one event", d.decode(0, 2, false, false, 20 * kMs, true, true), 2);
        // macOS natural scrolling: SDL flags FLIPPED, y comes negated
        expectNotches("notch up, natural scrolling", d.decode(0, -1, true, false, 30 * kMs, true, true), 1);
        // Shift + notched wheel on macOS: deltaY moves to deltaX, SDL x = -deltaX, y = 0
        expectNotches("Shift + notch up (x = -1, y = 0)", d.decode(-1, 0, false, true, 40 * kMs, true, true), 1);
        expectNotches("Shift + notch down (x = +1, y = 0)", d.decode(1, 0, false, true, 50 * kMs, true, true), -1);
        expectNotches("Shift + notch up, natural scrolling (x = +1)", d.decode(1, 0, true, true, 60 * kMs, true, true), 1);
        expectNotches("Shift held, wheel still on y (Windows / Linux)", d.decode(0, 1, false, true, 70 * kMs, true, true), 1);
        expectNotches("no Shift: horizontal scroll ignored", d.decode(-1, 0, false, false, 80 * kMs, true, true), 0);
        expectNotches("old decode: Shift + notch (x only) does nothing", d.decode(-1, 0, false, true, 90 * kMs, false, false), 0);
    }
    {
        // touchpad swipe up: 10 events of 0.3 (SDL: scrollingDelta * 0.1), 16 ms apart = 3.0 of travel
        Decoder d;
        int total = 0, first = 0;
        for (int i = 0; i < 10; ++i)
        {
            const int n = d.decode(0, 0.3f, false, false, uint64_t(i) * 16 * kMs, true, true);
            if (i == 0)
                first = n;
            total += n;
        }
        expectNotches("touchpad: first delta of a swipe = 1 notch at once", first, 1);
        expectNotches("touchpad: 3.0 of travel = 3 notches (1 + 2 whole)", total, 3);
        Decoder old;
        int oldTotal = 0;
        for (int i = 0; i < 10; ++i)
            oldTotal += old.decode(0, 0.3f, false, false, uint64_t(i) * 16 * kMs, true, false);
        expectNotches("touchpad, old decode: every event a notch", oldTotal, 10);
        // a light touch after a pause: one notch again
        expectNotches("touchpad: new gesture after a pause", d.decode(0, 0.1f, false, false, 2000 * kMs, true, true), 1);
        expectNotches("touchpad: direction change = new gesture", d.decode(0, -0.1f, false, false, 2010 * kMs, true, true), -1);
        // touchpad + Shift: macOS keeps y (the user's working case)
        expectNotches("touchpad + Shift (y kept)", d.decode(0.02f, 0.4f, false, true, 3000 * kMs, true, true), 1);
    }
    std::printf("%s\n", g_fail ? "FAILED" : "all passed");
    return g_fail ? 1 : 0;
}
