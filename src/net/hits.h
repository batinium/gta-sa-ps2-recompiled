// [core] Multiplayer: what is said when players hurt each other, packed and checked; the numbers are San Andreas' own (src/game/sa_net_crowd.h,
// sa_net_keep.h; tests/stories_net/net_fight_test.cpp compares them), so there is one protocol. No game, no sockets.
//   hit      to one player: his body lost value 0, his car value 1 (kCarGone: it blew up). The shooter's game sees the hit, the one who was
//            hit decides what it costs him
//   killed   to all: by which player
//   shot     to all: the weapon and where the bullet went
#pragma once

#include "net/protocol.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace sa_net::hits
{
    constexpr uint32_t kHit = 4, kKilled = 5, kShot = 6; // below kAnyOrderBelow: the game's own
    constexpr uint32_t kThrown = 8, kBoom = 9, kPath = 10, kStuck = 11, kGone = 12; // what flies and blows up: net/things.h packs them
    constexpr uint32_t kCarGone = 5000, kMostBody = 1000;
    constexpr float kHitWithin = 300.0f;                 // metres between the two
    constexpr double kLateMs = 1000.0, kKilledMs = 8000.0; // a death so long after the last hit is still that player's doing

    // dup-ok: San Andreas' own (src/game/sa_net_keep.h) knows its other messages too; the test compares the two
    inline bool isLate(const ModEvent &e, double now) { return now - e.cameOr(now) > kLateMs; } // it came during a pause: the moment is over

    inline uint32_t rounded(float lost, uint32_t most) { return lost >= 0.5f ? static_cast<uint32_t>(std::lround(std::min(lost, static_cast<float>(most)))) : 0u; } // NaN: none
    inline ModEvent packHit(int to, float body, float car)
    {
        ModEvent e;
        e.to = static_cast<uint8_t>(to), e.id = kHit, e.count = 2, e.whole = 3;
        e.value[0] = rounded(body, kMostBody), e.value[1] = rounded(car, kCarGone);
        return e;
    }
    inline bool unpackHit(const ModEvent &e, uint32_t &body, uint32_t &car) // false: not one, or it says nothing
    {
        if (e.id != kHit || e.count != 2 || e.whole != 3)
            return false;
        body = std::min(e.value[0], kMostBody), car = std::min(e.value[1], kCarGone);
        return body || car;
    }
    inline ModEvent packKilled(int by)
    {
        ModEvent e;
        e.id = kKilled, e.count = 1, e.whole = 1, e.value[0] = static_cast<uint32_t>(by);
        return e;
    }
    inline bool unpackKilled(const ModEvent &e, int &by)
    {
        if (e.id != kKilled || e.count != 1 || e.whole != 1 || e.value[0] >= static_cast<uint32_t>(kMaxPlayers) || e.value[0] == e.from)
            return false;
        return by = static_cast<int>(e.value[0]), true;
    }
    inline ModEvent packShot(uint32_t weapon, const float to[3])
    {
        ModEvent e;
        e.id = kShot, e.count = 4, e.whole = 1, e.value[0] = weapon;
        std::memcpy(&e.value[1], to, 12);
        return e;
    }
    inline bool unpackShot(const ModEvent &e, uint32_t &weapon, float to[3])
    {
        if (e.id != kShot || e.count != 4 || e.whole != 1 || e.value[0] > 255)
            return false;
        weapon = e.value[0];
        std::memcpy(to, &e.value[1], 12);
        return std::all_of(to, to + 3, [](float v) { return inRange(v, -kMaxXY, kMaxXY); }); // no NaN gets through
    }

    // what becomes of a message that comes while the game takes none (Limits::keep), as San Andreas has it
    // dup-ok: the part of sa_net_keep.h's that is about these eight; the test compares them
    inline Keep keepAs(const ModEvent &e)
    {
        const uint32_t thing = e.value[0] >> 8; // the thrower's number for it
        if (e.id == kThrown)
            return (e.value[0] & 0xFFu) == 39u ? Keep{Keep::Last, thing} : Keep{Keep::Brief}; // a satchel lies there until it is blown up
        if (e.id == kPath || (e.id == kBoom && !thing))
            return {Keep::Brief};
        if (e.id == kStuck)
            return {Keep::Last, thing};
        if (e.id == kHit && e.count == 2 && e.value[1] >= kCarGone)
            return {Keep::Last, 1};
        return e.id == kHit || e.id == kShot ? Keep{Keep::Brief} : e.id == kKilled ? Keep{Keep::Last} : Keep{};
    }
}
