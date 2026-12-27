// Host check of src/core/input/held_jobs.h (tools/held_jobs_check.py), no game.
#include "core/input/held_jobs.h"

#include <cstdio>

namespace
{
    int g_failed = 0;
    void check(bool good, const char *what)
    {
        std::printf("%-4s %s\n", good ? "ok" : "FAIL", what);
        g_failed += !good;
    }
}

int main()
{
    enum { Foot, Drive };
    core::input::HeldJob b;
    check(b.step(false, 1, Foot) == 0 && !b.down(), "up: no job");
    check(b.step(true, 1, Foot) == 1 && b.step(true, 2, Drive) == 1 && b.where() == Foot, "held into another situation: its old job");
    check(b.step(false, 2, Drive) == 0 && b.step(true, 2, Drive) == 2, "let go and pressed again: the new job");
    check(b.step(true, 1, Foot, true) == 1 && b.where() == Foot, "one that may switch: the new job at once");
    check(b.step(true, 3, Foot, true) == 1, "... and not inside one situation");
    core::input::HeldJob none;
    check(none.step(true, 0, Foot) == 0 && none.step(true, 5, Drive) == 0, "pressed without a job: none until it is let go");
    std::printf("held_jobs_check %s\n", g_failed ? "FAILED" : "ok");
    return g_failed != 0;
}
