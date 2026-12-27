// [sa] The clothes builder of CLOTHES.NM (0x88FF40) in parts small enough for a frame each: the same calls it makes itself, one picture and one shape
// after another, and between two of them the game goes on (sa_net_look.cpp). At the end the builder runs with everything there: it joins the shapes and
// packs the body. Own disassembly 2026-12-24 of 0x88FF40, 0x890740 (the ten pictures), 0x890520 (one laid on another), 0x891C00 (the ten shapes).
#pragma once

#include "game/sa_trainer.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

class PS2Runtime;

namespace gtasa::net::look::parts
{
    constexpr int kShapes = 10, kWords = 30; // of a CPedClothesDesc: ten shapes, 18 pictures, fat, muscle
    struct Work
    {
        uint32_t base = 0, dictionary = 0; // the clump with CJ's bones; the texture dictionary, empty at the start
        uint32_t desc[kWords] = {};
        float muscle = 0;
        std::string bad;    // why it cannot be
        uint32_t clump = 0; // the result

        uint32_t ready[kWords] = {}; // the description after the game's own rules (which piece hides which)
        float weight[3] = {};        // thin, fat, muscular
        int slot = -1;               // the texture slot of the piece just read
        bool held = false;           // and it has a reference of ours, so that it is still there in the next frame
        bool alone = false;          // the next call takes long: a frame of its own
        bool loose = false;          // the piece has no reference of ours: no rest here
        uint32_t pieces = 0;         // how many names the list of PLAYER.IMG has
        uint32_t picture[3] = {}, tattoos = 0, body = 0, shape[kShapes] = {}; // in the game's memory and ours until they are handed on
    };
    // true: `s` has the next call, whose answer the next one gets. An empty one: here the game may go on for a frame, no piece is loaded
    using Op = std::function<bool(Work &, uint32_t scratch, uint32_t v0, trainer::GuestStep &s)>;

    void install(PS2Runtime &runtime);       // at the start of the game
    void clothesLoaded(PS2Runtime &runtime); // CLOTHES.NM is there: the hook for the shapes. Without it: inOneGo()
    bool canSplit();
    void dropShapes(); // a build that never came back: its shapes are nobody's
    // `muscle`: where the look's muscle has to stand while the game's code asks for the stat, below 0 otherwise
    std::vector<Op> inParts(float &muscle);
    std::vector<Op> inOneGo(float &muscle);
    // what a build that ends early leaves behind, one call each; needs no overlay
    std::vector<Op> releaseLookParts();
    struct Sums
    {
        uint64_t asked = 0, body = 0;
        std::string pictures; // name:width x height:sum of each, by name
    };
    Sums lookSum(const Work &w); // of the description, the pictures and the packed body, right after the last part (to compare the two ways)
}
