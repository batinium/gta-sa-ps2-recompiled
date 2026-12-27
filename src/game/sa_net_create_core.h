// [sa] "Create your CJ" (sa_net_create.h) without the game: what is shown for the part being picked, the next piece of a part, the body's steps.
// tests/net/create_test.cpp.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>

namespace gtasa::net::create
{
    // the body parts of the game's price list
    enum Part { Torso, Haircut, Legs, Shoes, FirstTattoo, LastTattoo = 12, Necklace, Watch, Glasses, Hat, Costume, kParts };
    constexpr int kNothing = -1, kUnknown = -2; // a piece's place in its part's list, or: none, one that is not in the list (a mod's)
    using Look = std::array<int, kParts>;
    constexpr bool tattoo(int part) { return part >= FirstTattoo && part <= LastTattoo; }

    // What the picture shows of `look` while `part` is picked (-1: none): the shirt is off for a tattoo, the hat for a haircut, and a costume,
    // which covers everything, for both. A piece nobody knows is never taken off: it could not be put back.
    inline Look shownFor(Look look, int part, int plainTorso)
    {
        const auto off = [&look](int p, int to) {
            if (look[static_cast<size_t>(p)] != kUnknown)
                look[static_cast<size_t>(p)] = to;
        };
        if (tattoo(part))
            off(Torso, plainTorso), off(Costume, kNothing);
        else if (part == Haircut)
            off(Hat, kNothing), off(Costume, kNothing);
        return look;
    }
    // `piece` picked for `part`: a shirt, trousers or shoes take a costume off, nobody would see them
    inline void pickPiece(Look &look, int part, int piece)
    {
        look[static_cast<size_t>(part)] = piece;
        if (part == Torso || part == Legs || part == Shoes)
            look[Costume] = kNothing;
    }
    // the next one of `count` in a direction, round and round; a part that has a plain piece is never bare
    inline int nextPiece(int now, int dir, int count, bool canBeBare)
    {
        const int least = canBeBare ? kNothing : 0;
        if (count <= 0)
            return now;
        if (now < least)
            return dir > 0 ? least : count - 1;
        const int next = now + (dir > 0 ? 1 : -1);
        return next >= count ? least : next < least ? count - 1 : next;
    }
    // a piece told by number: one of the list, nothing where the part may be bare, or kUnknown: leave it as it is
    constexpr bool mayWear(int piece, int count, bool canBeBare) { return piece == kUnknown || (piece == kNothing && canBeBare) || (piece >= 0 && piece < count); }
    // Nobody can be hurt on the screen, so it is no way out of a fight in the street. Asked for by hand it opens kUnderWayMs later: a hit another
    // player's game had already sent has come by then and counts.
    constexpr double kPeaceMs = 10000.0, kUnderWayMs = 600.0, kAskMostMs = 3000.0;
    enum class May { Open, Wait, No };
    inline May mayLookAway(bool byItself, bool canBeHurt, double sinceHurt, bool underWay, double sinceAsked)
    {
        if (byItself || !canBeHurt)
            return May::Open;
        if (sinceHurt < kPeaceMs || (underWay && sinceAsked >= kAskMostMs))
            return May::No;
        return underWay || sinceAsked < kUnderWayMs ? May::Wait : May::Open;
    }
    // fat and muscle: the game's 0 to 1000 in steps of 5 percent
    constexpr float kBodyMost = 1000.0f;
    inline int percentOf(float stat) { return static_cast<int>(std::lround(std::clamp(std::isfinite(stat) ? stat : 0.0f, 0.0f, kBodyMost) / 10.0f)); }
    inline float bodyStep(float stat, int dir)
    {
        const int now = percentOf(stat), next = dir > 0 ? now / 5 * 5 + 5 : (now + 4) / 5 * 5 - 5;
        return static_cast<float>(std::clamp(next, 0, 100)) * 10.0f;
    }
}
