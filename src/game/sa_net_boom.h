// [sa] Multiplayer's thrown and fired things: rockets, grenades, satchels, and what they blow up. Whoever throws one has the real thing; the
// others get a copy that flies the same way and never blows up by itself. Where and when it blows up is told by the thrower's game, and shown
// here without doing harm: what a blast costs is worked out once, in the thrower's game, like a bullet (sa_net_crowd.h, hurtGhost). Game thread.
#pragma once

#include "net/things.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

class PS2Runtime;

namespace gtasa::net::boom
{
    struct Thrower // another player as this game has them
    {
        bool here = false;
        int32_t ped = 0; // the script handle of their person here, 0: none now
        float pos[3] = {};
    };
    struct Names // what a satchel sticks to has another address in every game
    {
        std::function<bool(uint32_t entity, sa_net::things::Thing &)> of; // sets `what` and `which`; false: part of the world
        std::function<uint32_t(const sa_net::things::Thing &)> find;      // the address here, 0: not (yet) there
    };

    void install(PS2Runtime &runtime);
    // what this player (`ped`: the address) has thrown and blown up since the last frame, for everybody
    std::vector<sa_net::ModEvent> newsOfOwn(uint32_t ped, const Names &names, double now);
    void showTheirs(const Thrower from[sa_net::kMaxPlayers], const std::vector<sa_net::ModEvent> &events, const Names &names, const float me[3], double now);
    // This car is a wreck from now on: it blew up while this player stood in the pause menu. No explosion; this player stands beside it if they sat in it
    void wreckQuietly(int32_t car, double now);
    // Another player says so who may not hurt this one: the game's own explosion, seen and heard, but nobody near it is hurt and nothing is thrown about
    void blowUpHarmlessly(int32_t car, double now);
    void spare(uint32_t car, double now); // the address of a street car that such a player has hit: if it blows up beside this player soon, it does so harmlessly
    bool tooMany(int from, double now);   // asked for each car that player `from` blows up here: true: more than a game can have, not this one
    bool wreckedQuietly(uint32_t car); // the address; a moment ago, or about to be. The others are told at once: they would blow it up again, for real
    bool anyCopies();
    void forgetThings(); // also the end of a session
    // tests (`net trace`): every thing in flight or lying there, and every explosion, as this game has them
    std::string report();
}
