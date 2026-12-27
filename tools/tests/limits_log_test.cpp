// Full-pool reports (src/core/limits/limits.h): how many of a flood are written, and when a toast is due.
#include "../../src/core/limits/limits.h"

#include <cstdio>

int main()
{
    using namespace core::limits;
    int bad = 0;
    auto check = [&bad](bool ok, const char *what) {
        std::printf("%s: %s\n", what, ok ? "ok" : "FAILED");
        bad += ok ? 0 : 1;
    };
    // the flood of issue 49: one load, no game frame in between
    uint64_t lines = 0, toasts = 0, last = 0;
    for (uint32_t hit = 1; hit <= 194000u; ++hit)
    {
        lines += fullHitLogged(hit) ? 1 : 0;
        if (fullToastDue(0u, last))
            ++toasts, last = 1u;
    }
    check(lines == kFullLogLines, "194000 refusals: the first few lines only");
    check(toasts == 1, "194000 refusals before the first frame: one toast");
    check(!fullToastDue(900u, last) && fullToastDue(901u, last), "the next toast after 900 frames");
    return bad ? 1 : 0;
}
