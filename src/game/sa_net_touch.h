// [sa] What this player bumps into (docs/MULTIPLAYER.md). The cars and people of the other games are moved by what those games say, every
// frame: for a crash here that made them walls, and the crash came back only after it had been seen over there. So:
//  - what this player (or something this player has just hit) touches is let go: for a moment this game's own physics moves it, at once;
//  - its owner's game is told of the push (kEventPush) and gives it to the real one in the next frame;
//  - when the owner's news can know of it, the copy glides to where the owner has it.
// The copy of the player who pushed does not touch the real one meanwhile: it would be hit a second time. Game thread.
#pragma once

#include "game/sa_net_world.h"

namespace gtasa::net::touch
{
    struct Push // metres a second; the turns as the game keeps them, radians per 1/50 s
    {
        float move[3] = {}, turn[3] = {};     // what the crash has changed: for a car somebody drives
        float moves[3] = {}, turns[3] = {};   // how it moves now: for one that only rolls, whose brakes would eat up many small changes
    };

    // one copy
    struct Soft
    {
        uint32_t entity = 0; // 0: not shown yet
        bool loose = false;
        double until = 0, hitAt = -1e9, nextPush = 0;
        float move[3] = {}, turn[3] = {}; // its speeds as they were left at the end of the last frame
        Push owed;                        // not told yet
        bool owing = false;
        double blendAt = 0, blendFor = 0; // the way back
        float off[3] = {}, offTurn[4] = {0, 0, 0, 1};
    };

    void lookAtPlayer(double now); // before the first guide() of a frame: who this player is

    // `to`: where the owner's news put it; changed while it glides back. `lagMs`: how long a push takes until those news show it. True: it
    // is loose, the caller leaves its place and speed alone. `push` is filled and `told` set when the owner has to hear of something.
    bool guide(Soft &s, uint32_t entity, sa_net::PlayerState &to, double now, double lagMs, bool person, Push &push, bool &told);
    void wasPlaced(Soft &s, uint32_t entity); // after the caller wrote it
    // Did another game's news say in the last 0.1 s where this is? Then this game's own physics has no say in how it moves (sa_timing_physics.cpp)
    bool isLed(uint32_t entity);

    // the owner: a push from another game. False: that player's copy has hit it here too, once is enough
    bool give(uint32_t entity, const Push &p, bool driven, double now);
    void noteGhost(uint32_t car, double now); // once a frame for every other player's car: what it touched here

    sa_net::ModEvent message(uint8_t to, uint32_t number, const Push &p);
    bool readPush(const sa_net::ModEvent &e, Push &out);

    // the copy of a player whose push was taken here: nothing touches it until `until`, and while it is inside something
    struct Passing
    {
        double until = 0, last = 0;
        bool on = false;
    };
    void pass(Passing &p, uint32_t entity, double now, bool through); // through: not at all now
    bool inMe(uint32_t entity, bool person); // it and this player's car or person are in one another
}
