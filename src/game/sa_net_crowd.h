// [sa] Multiplayer: the same cars and people in the streets (docs/MULTIPLAYER.md "The streets").
//
// Every car and person belongs to the one game that made it: that game drives it, walks it and decides when it dies. It tells the others
// where it is (a Crowd message, about 15 a second), and they show a copy. Of players who are near each other only the one with the lowest
// number lets its game make new ones (makesOwn), so there is one traffic and not two on top of each other; who is alone has his own.
// What a player does to a copy - shoots it, gets into it - goes to the owner as an event: damage, or "I have taken it".
// Game thread, called by sa_net.cpp once a frame; makesOwn() from the game's own population code (sa_population.cpp).
#pragma once

#include "game/sa_net_touch.h"
#include "net/protocol.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace gtasa::net::crowd
{
    constexpr uint32_t kOwnEvents = sa_net::kAnyOrderBelow; // event numbers below this are the game's own, a mod cannot send or see them
    enum : uint32_t { kEventHurt = 1, kEventTaken = 2, kEventMap = 3, kEventHit = 4, kEventKilled = 5, kEventShot = 6, kEventPush = 7, kEventThrown = 8, kEventBoom = 9, kEventPath = 10, kEventStuck = 11, kEventGone = 12, kEventLook = 13, kEventStats = 14, kEventLookAsk = 15 }; // value 0: the owner's number for it (hurt: value 1 how much); map: mapmods::mapSum(), value 1 the other mods' (modSum() in sa_net.cpp);
    // hit: this player's own body lost value 0 and their car value 1 (kCarGone: it blew up); killed: to all, by player value 0
    // push: value 0 the owner's number for a car or kPlayersCar, then the twelve floats of a touch::Push
    // thrown, boom, path, stuck, gone: in the order of sa_net::things::Say (src/net/things.h)
    // stats: from the host, value 0: 1 everybody has the same ones (sa_net_stats.h)
    // look, look ask: sa_net_look_wire.h
    // shot: to all, the weapon and the three floats of where the bullet ended
    constexpr double kPassMs = 400.0; // so long the copy of a player who pushed something touches nothing: it does it again otherwise
    constexpr uint32_t kCarGone = 5000, kPlayersCar = 0xFFFFFFFFu;

    struct Around
    {
        int own;                           // this player's number
        bool connected;
        const sa_net::PlayerState &me;
        const bool *seen;                  // per player
        const sa_net::PlayerState *others; // per player
        const int32_t *ghosts;             // the script handles of the people and cars that stand for players
        size_t ghostCount;
        touch::Passing *passing;           // per player: their copy here
        const double *answerMs;            // per player
        bool enterPressed;                 // the "enter a car" button went down
        bool back;                         // from the pause menu, a moment ago: a car that is found blown up did so long ago
        double now;
        std::vector<sa_net::ModEvent> *aboutMyCar = nullptr; // what others did to a street car that this player sits in by now: a kEventHit or a push at a player's car, for sa_net.cpp's takeHit and takePush. Null: it counts for nothing
        const bool *spares = nullptr; // per player: they may not hurt this one (the host's rule, a fight): what they blow up beside this player does no harm
    };
    // One frame: takes what arrived, shows it; `send`: this game's cars and people when it is time for them. Returns the events to send.
    std::vector<sa_net::ModEvent> update(const Around &at, const std::vector<sa_net::CrowdPart> &parts, const std::vector<sa_net::ModEvent> &events,
                                         std::vector<sa_net::CrowdOne> &send);
    void emptyStreets(bool on); // no traffic and nobody on foot here, ours or copies, until it is switched off (a race): what is there goes, nothing new comes
    bool emptied();
    bool guards();        // SA_NET_GUARD=0: as before 0.1.3, another player's word about a street car counts for the one this player sits in too, and what others blow up hurts whatever the rule says
    bool makesOwn();      // false: another player's game fills the streets here
    bool copiesLeft();          // copies are still in the world or being made
    // a car or person of the streets, ours or a copy: the player who looks after it << 16 | that player's number for it; false: none of them
    bool sharedName(uint32_t entity, int own, uint32_t &which);
    uint32_t entityNamed(uint32_t which, int own); // its address here, 0: not (yet) there
    void worldGone();        // the world they stood in is gone
    std::string report(); // for `net`: " streets=own|shared mine=N copies=N"
}
