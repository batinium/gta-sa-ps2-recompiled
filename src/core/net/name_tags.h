// [core] Playing together: the names over the others' heads, in every game that has it (San Andreas: sa_net.cpp drawNames, Bully:
// net_places.cpp). The game says who is where in the picture; here is how it is written: the player's colour on a dark edge, a little
// smaller with the distance, the metres from 15 m on, one name above the other when two stand together, no shaking and no hopping while
// it moves, and in frame generation's pictures between two real ones as well. Main thread, a Dear ImGui frame open.
#pragma once

#include <cstdint>
#include <string>

namespace core::net::nametags
{
    struct Tag
    {
        int player;
        std::string name;
        float x, y;           // where its lower edge is, in the picture: 0..1, y down
        float away;           // metres
        float alpha;          // 0..1
        uint8_t colour[3];
        bool guarded = false; // cannot be hurt just now: grey, with a shield
    };
    void begin();             // every picture, before the first draw(), also when there is none
    void draw(const Tag &t);  // the lowest player first: who comes later is written above
}
