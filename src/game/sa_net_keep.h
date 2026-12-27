// [sa] Multiplayer: what becomes of a message that comes while this game takes none (its pause menu, a loading screen; docs/MULTIPLAYER.md "The
// pause menu"). The session keeps them (sa_net::Limits::keep), and they are taken all at once afterwards, minutes late maybe. Three kinds:
//   every one   what changes something for good: who owns a car, that it blew up, that a thing is gone, all that mods, races and fights say
//   the newest  what only says how something is now
//   brief       what is over after a moment: a blow, a shot, a push, a picture. Older than a second it is worth nothing and would only do harm
// A number that is not in the list: every one. No game: tests/net/sa_keep_test.cpp.
#pragma once

#include "net/protocol.h"

#include <cstdint>

namespace gtasa::net::keeping
{
    // the numbers of sa_net_crowd.h (sa_net.cpp compares them). 13 to 15: how a player looks, the host's choice of stats, a question for a look
    constexpr uint32_t kHurt = 1, kTaken = 2, kMap = 3, kHit = 4, kKilled = 5, kShot = 6, kPush = 7, kThrown = 8, kBoom = 9, kPath = 10, kStuck = 11, kGone = 12, kLook = 13, kStats = 14, kLookAsk = 15;
    constexpr uint32_t kBlownUp = 5000; // crowd::kCarGone
    constexpr uint32_t kSatchelKind = 39;
    constexpr double kLateMs = 1000.0;  // as long as the session keeps a brief one

    // it came while this game stood still: what it says is true, but the moment is over
    inline bool isLate(const sa_net::ModEvent &e, double now) { return now - e.cameOr(now) > kLateMs; }
    // hurt, hit: not damage but the end of a car
    inline bool saysBlownUp(const sa_net::ModEvent &e) { return (e.id == kHurt || e.id == kHit) && e.count == 2 && e.value[1] >= kBlownUp; }

    // any thread; the values are not checked yet
    inline sa_net::Keep keepAs(const sa_net::ModEvent &e)
    {
        using sa_net::Keep;
        const uint32_t thing = e.value[0] >> 8; // the thrower's number for it
        switch (e.id)
        {
        case kHurt: return saysBlownUp(e) ? Keep{} : Keep{Keep::Brief};
        case kHit: return saysBlownUp(e) ? Keep{Keep::Last, 1} : Keep{Keep::Brief}; // this player has one car
        case kShot:
        case kPush:
        case kPath: return {Keep::Brief};
        case kThrown: return (e.value[0] & 0xFFu) == kSatchelKind ? Keep{Keep::Last, thing} : Keep{Keep::Brief}; // a satchel lies there until it is blown up
        case kStuck: return {Keep::Last, thing};
        case kBoom: return thing ? Keep{} : Keep{Keep::Brief}; // it also ends the copy of the thing; number 0 has none
        case kMap:
        case kKilled:
        case kLook:
        case kStats:
        case kLookAsk: return {Keep::Last};
        default: return {}; // taken, gone; the mods' messages; what nobody has thought of here
        }
    }
}
