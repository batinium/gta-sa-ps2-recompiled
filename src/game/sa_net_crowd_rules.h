// [sa] Multiplayer: what becomes of a message about a car or person of this game's streets (kEventHurt, kEventTaken, kEventPush; sa_net_crowd.cpp's
// obey()), and how many kinds of cars and people copies are made of. A street car this player sits in is this player's car: what others do to it goes
// the way of a hit on a player (takeHit in sa_net.cpp), who asks the host's rule, a fight, god mode. No game: tests/net/parts_fuzz.cpp.
#pragma once

#include "game/sa_net_keep.h"
#include "net/protocol.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace gtasa::net::crowdrules
{
    using sa_net::ModEvent;
    constexpr uint32_t kPlayersCar = 0xFFFFFFFFu; // as in sa_net_crowd.h

    struct Target // what the number in the message stands for here
    {
        bool isCar = false;
        bool isMe = false;   // this player's own person
        bool isMine = false; // the car this player sits in
        float health = 0;
    };
    enum class Act
    {
        Nothing,
        Push,         // give it the push
        Health,       // it has `health` left
        BlowUp,       // a car
        WreckQuietly, // the same, but it happened long ago
        Kill,         // a person
        GiveAway,     // the other player drives it now
        MyCar         // for this player: `mine`, a kEventHit or a kEventPush at a player's car
    };
    struct Verdict
    {
        Act act = Act::Nothing;
        float health = 0;
        ModEvent mine;
    };

    // `late`: it came during a pause (keeping::isLate). The floats of a push are not looked at here (touch::readPush does)
    inline Verdict verdictOn(const ModEvent &e, const Target &t, bool late)
    {
        Verdict v;
        if (t.isMe || e.count < 1 || (late && e.id != keeping::kTaken && !(t.isCar && keeping::saysBlownUp(e))))
            return v;
        if (e.id == keeping::kPush && t.isCar)
        {
            v.act = t.isMine ? Act::MyCar : Act::Push;
            if (t.isMine)
                v.mine = e, v.mine.value[0] = kPlayersCar;
        }
        else if (e.id == keeping::kHurt && e.count == 2 && e.whole == 3 && e.value[1] <= keeping::kBlownUp && t.health > 0.0f)
        {
            const bool gone = t.isCar && e.value[1] >= keeping::kBlownUp;
            const float left = t.health - static_cast<float>(e.value[1]);
            if (t.isMine)
                v.act = Act::MyCar, v.mine = e, v.mine.id = keeping::kHit, v.mine.value[0] = 0;
            else if (gone)
                v.act = late ? Act::WreckQuietly : Act::BlowUp;
            else if (t.isCar) // not to 0, which says "blown up": it burns first, and the copies blow up when it does
                v.act = Act::Health, v.health = std::max(1.0f, left);
            else if (left >= 1.0f)
                v.act = Act::Health, v.health = left;
            else
                v.act = Act::Kill;
        }
        else if (e.id == keeping::kTaken && t.isCar && !t.isMine)
            v.act = Act::GiveAway;
        return v;
    }

    // What a copy was made of, which is not what its owner last said: a changed game says something else every time
    struct Shown
    {
        uint16_t model = 0, driver = 0; // 0: none
        bool car = false;
    };
    // every model in use stays in memory: of so many kinds copies are made, and no more
    inline bool roomForKind(int model, const std::vector<Shown> &made, size_t most)
    {
        std::vector<int> kinds;
        for (const Shown &s : made)
            for (const int m : {static_cast<int>(s.model), static_cast<int>(s.driver)})
                if (m && std::find(kinds.begin(), kinds.end(), m) == kinds.end())
                    kinds.push_back(m);
        return std::find(kinds.begin(), kinds.end(), model) != kinds.end() || kinds.size() < most;
    }
}
