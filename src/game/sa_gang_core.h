// [sa] GANGKEYS: how long the button of a gang command is held, counted as on the PS2 (no game state: tests/engine_tick/check.cpp).
#pragma once

#include <cstdint>
#include <algorithm>
#include <string_view>

namespace gtasa::gang
{
    // The game's gang help names D-pad up/down. Only these contextual prompts
    // describe the independently bound gang actions on the modern keyboard.
    inline bool isGangPrompt(std::string_view text)
    {
        const auto has = [text](std::string_view word) {
            const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? char(c + ('a' - 'A')) : c; };
            return std::search(text.begin(), text.end(), word.begin(), word.end(),
                               [&](char a, char b) { return lower(a) == lower(b); }) != text.end();
        };
        return has("gang") && (has("recruit") || has("follow") || has("wait") || has("your group") || has("disband"));
    }

    inline const char *promptAction(char token)
    {
        if (token == 'u' || token == 'U')
            return "group_forward";
        if (token == 'd' || token == 'D')
            return "group_back";
        return nullptr;
    }

    constexpr uint32_t kDisbandAt = 30u; // the game's: one second of the PS2's 30 frames

    // The game adds one a frame, so at 150 fps a tap of 0.2 s was a hold: the gang left instead of joining. Outside the 30 fps frames (`due`,
    // sa_timing_engine_core.h Ps2FrameTick) the step is taken back. The first frame always counts (the shortest tap is one).
    // givenCount: what the game's function gets for `count`; its step to 30 disbands the group in that call, so it may only come when due.
    inline uint32_t givenCount(uint32_t count, bool due) { return !due && count == kDisbandAt - 1u ? count - 1u : count; }
    // keptCount: what stays of `now`, after it. Behind 30 the count stands still, where a byte that ran round disbanded again.
    inline uint32_t keptCount(uint32_t count, uint32_t given, uint32_t now, bool due)
    {
        if (now != given + 1u) // let go (0), or not this button's turn
            return now == given ? count : now;
        if (count > kDisbandAt)
            return count;
        return !due && count >= 1u && count < kDisbandAt ? count : now;
    }
}
