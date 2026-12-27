// The freeze watch's count (src/debug/still_time.h): only time in front of the player counts. Run by tools/still_time_check.py.
#include "debug/still_time.h"

#include <cstdio>

int main()
{
    int bad = 0, n = 0;
    const auto check = [&](bool ok, const char *what) {
        ++n;
        if (!ok)
            ++bad, std::printf("FAIL %s\n", what);
    };
    sa_debug::StillTime t;
    double now = 1000.0, still = 0.0;
    const auto run = [&](int seconds, bool frames, bool away) {
        static uint64_t frame = 5;
        for (int i = 0; i < seconds; ++i)
            still = t.step(frames ? ++frame : frame, away, now += 1.0);
        return still;
    };
    check(run(10, true, false) == 0.0, "frames come: 0");
    check(run(19, false, false) == 19.0, "still in front: every second counts");
    check(run(1, true, false) == 0.0, "a frame: from 0 again");
    check(run(60, false, true) == 0.0, "a minute in the background: 0");
    check(run(7, false, false) == 7.0, "back, no frame yet: counted from the return");
    check(run(3, true, false) == 0.0, "the game goes on");
    run(15, false, false);
    check(run(5, false, true) == 0.0 && run(15, false, false) == 15.0, "still before and after a while away: not added up");
    check(run(10, false, false) == 25.0, "a real freeze after the return is found");
    now += 3600.0;
    check(run(1, false, false) < 27.0, "an hour asleep is not counted");
    check(run(5, false, false) >= 30.0, "awake again: it goes on");
    std::printf("still_time_check: %d checks, %d failed\n", n, bad);
    return bad ? 1 : 0;
}
