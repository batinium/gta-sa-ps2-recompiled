// [stories] Clears of the depth buffer that do nothing (gs_hw.cpp fillDepthPages). The Stories games clear it with 40 column strips, and
// each strip is recorded as a clear of its whole rows: the same two full-width clears 40 times a frame. One of each is enough.
#pragma once

#include <cstdint>

namespace depthfills
{
    // Is `now` already done by the clears `at(0)` (the newest) .. `at(count - 1)`, which came right before it with no drawing in between?
    // Yes when one of them is the same and none after it set other values in its rows.
    template <class Fill, class At>
    bool repeats(const Fill &now, uint32_t count, At at)
    {
        for (uint32_t i = 0; i < count; ++i)
        {
            const Fill &f = at(i);
            if (f.zbp != now.zbp || f.y1 <= now.y0 || now.y1 <= f.y0)
                continue;
            if (f.value == now.value && f.width >= now.width && f.y0 <= now.y0 && f.y1 >= now.y1)
                return true;
            if (f.value != now.value)
                return false;
        }
        return false;
    }
}
