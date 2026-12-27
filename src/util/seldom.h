// A line of the log that somebody else can cause (another player, a mod's mistake in every frame): one a minute, and the next one says how many were
// left out. Header-only; one Seldom for each thing or player that is counted by itself.
#pragma once

#include <cstdint>
#include <string>

namespace sa_util
{
    struct Seldom
    {
        static constexpr double kEveryMs = 60000.0;
        double last = 0;
        uint32_t held = 0;
        bool any = false;
        // true: write it now, with `more` behind it ("" or how many were left out)
        bool say(double nowMs, std::string &more)
        {
            if (any && nowMs >= last && nowMs - last < kEveryMs)
                return ++held, false;
            more = held ? " (" + std::to_string(held) + " more like it since the last one)" : std::string();
            return any = true, last = nowMs, held = 0, true;
        }
    };
}
