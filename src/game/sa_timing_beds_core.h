// [sa] The whole steps of a moving vehicle part (sa_timing_beds.cpp), without the game: tests/engine_tick/check.cpp.
//
// The dumper's bed, the dozer's blade, the forklift's fork and the like turn by trunc(rate * stick * step / 128) units per frame, kept as a
// whole number: what is behind the point is lost in every frame. At 30 fps that is little (16.5 units: 16), at 144 fps 3.5 become 3,
// at 360 fps 1.4 become 1, and with a stick held a little nothing moves. Here the lost part is added to the next frame.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace gtasa::timing
{
    struct WholeSteps
    {
        double left = 0.0; // the part of a unit not moved yet, 0 .. 1
        int units = 0;     // of the last frame

        // `rate` units per 128 of the stick and per 1.0 of the game's step (20 ms); `stick` its size, 0 .. 228
        int next(double rate, int stick, double step)
        {
            left += rate * std::abs(stick) * step / 128.0;
            units = static_cast<int>(left);
            left -= units;
            return units;
        }
    };

    // The smallest stick that the game's own sum turns into `units` (it cuts the sum off, so a little more than exactly that)
    inline int stickForUnits(double rate, int units, double step)
    {
        return units <= 0 ? 0 : static_cast<int>(std::floor(units * 128.0 / (rate * step))) + 1;
    }
}
