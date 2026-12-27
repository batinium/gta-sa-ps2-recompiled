// [sa] Multiplayer: the arithmetic of "Stats: same for everyone" (sa_net_stats.h), without the game: what the common numbers are, what a message
// may say, and how a value is lent and given back. tests/net/stats_test.cpp.
#pragma once

#include "net/protocol.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace gtasa::net::stats
{
    // The message: one number, 0 (own) or 1 (same), and only from the host. Anything else is not listened to: -1.
    inline int readChoice(const sa_net::ModEvent &e) { return e.from == 0 && e.count == 1 && (e.whole & 1u) && e.value[0] <= 1u ? static_cast<int>(e.value[0]) : -1; }
    inline sa_net::ModEvent choiceEvent(bool same, uint8_t to = sa_net::kToAll)
    {
        sa_net::ModEvent e;
        e.to = to, e.count = 1, e.whole = 1, e.value[0] = same ? 1u : 0u;
        return e;
    }

    // The common set (the game's stats go from 0 to 1000). Health as a new game has it, 100 points, which is also what a fight gives.
    // The rest is half trained: nobody has less than somebody who has played for a while, and nobody gains by hours in the gym.
    struct Common
    {
        uint16_t id;
        bool whole; // a whole number, else a float
        float value;
    };
    constexpr float kHealthStat = 569.0f; // 176 * 569 / 1000 = 100
    constexpr Common kCommon[] = {
        {21, false, 200.0f}, // fat, as a new game: no weight to carry
        {22, false, 500.0f}, // stamina: how long a sprint lasts
        {23, false, 500.0f}, // muscle: the blow of a fist, jumping, climbing, pedalling
        {24, false, kHealthStat}, // full health
        {160, true, 500.0f}, // driving
        {225, true, 500.0f}, // breath under water
        {229, true, 500.0f}, // motorbikes
        {230, true, 500.0f}, // bicycles
    };
    constexpr uint32_t kGunLevel = 1;   // 0 poor, 1 gangster, 2 hitman (faster, farther, two guns)
    constexpr float kBikeSkill = 0.5f;  // 0 to 1: staying on it
    constexpr uint32_t kGangSize = 3;   // people of the gang who follow (respect decides it: 0 to 7)
    constexpr float kFullHealth = 100.0f, kFullArmour = 100.0f; // points

    // `now` of `from` points as the same part of `to`; never dead by it, never more than full
    inline float samePart(float now, float from, float to)
    {
        if (!(now > 0.0f) || !(from > 0.0f) || !(to > 0.0f) || !std::isfinite(now) || !std::isfinite(from))
            return now;
        return std::clamp(now * to / from, std::min(1.0f, now), to);
    }

    // One number of the game's memory with another value for a while. When the game changes it meanwhile (a reward), that is the player's own from
    // then on.
    struct Lent
    {
        bool out = false;
        uint8_t own = 0, given = 0;
        uint8_t lend(uint8_t now, uint8_t common) // what to write; call it every frame
        {
            if (!out || now != given)
                own = now;
            out = true, given = common;
            return common;
        }
        uint8_t back(uint8_t now) // what to write
        {
            if (!out)
                return now;
            out = false;
            return now == given ? own : now;
        }
    };
}
