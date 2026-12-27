// [sa] "Create your CJ" without a game (src/game/sa_net_create_core.h): the next piece, what is taken off to see something, the body's steps.
// Run by tools/net_create_check.py.
#include "game/sa_net_create_core.h"

#include "test_parts.h"

#include <limits>

using namespace gtasa::net::create;

static void pieceSteps()
{
    for (const bool bare : {false, true})
        for (int count = 1; count < 60; ++count)
        {
            const int kinds = count + (bare ? 1 : 0), least = bare ? kNothing : 0;
            for (const int dir : {1, -1})
            {
                int now = least, seen = 0;
                do
                {
                    now = nextPiece(now, dir, count, bare), ++seen;
                    must(now >= least && now < count, "a piece of the list");
                } while (now != least && seen <= kinds);
                must(seen == kinds, "every piece once, then the first again");
            }
            must(nextPiece(kUnknown, 1, count, bare) == least && nextPiece(kUnknown, -1, count, bare) == count - 1, "from a piece that is not in the list");
        }
    must(nextPiece(kNothing, 1, 0, true) == kNothing, "a part without pieces");
    must(mayWear(kUnknown, 0, false) && mayWear(kNothing, 0, true) && !mayWear(kNothing, 5, false) && mayWear(0, 1, false) && mayWear(4, 5, true), "a piece told by number");
    must(!mayWear(5, 5, true) && !mayWear(-3, 5, true) && !mayWear(100000, 5, true) && !mayWear(0, 0, true), "a number that is no piece");
}

static void whatIsShown()
{
    Look look;
    look.fill(3);
    for (int part = -1; part < kParts; ++part)
    {
        const Look s = shownFor(look, part, 7);
        for (int p = 0; p < kParts; ++p)
        {
            const bool shirt = p == Torso && tattoo(part), hat = p == Hat && part == Haircut, costume = p == Costume && (tattoo(part) || part == Haircut);
            must(s[static_cast<size_t>(p)] == (shirt ? 7 : hat || costume ? kNothing : 3), "only what is in the way comes off");
        }
    }
    Look odd = look;
    odd[Torso] = odd[Hat] = odd[Costume] = kUnknown;
    must(shownFor(odd, FirstTattoo, 7) == odd && shownFor(odd, Haircut, 7) == odd, "a piece nobody knows stays on");
    for (int part = 0; part < kParts; ++part)
    {
        Look l = look;
        pickPiece(l, part, 5);
        must(l[static_cast<size_t>(part)] == 5, "picked");
        must(l[Costume] == (part == Costume ? 5 : part == Torso || part == Legs || part == Shoes ? kNothing : 3), "clothes take a costume off, a hat does not");
    }
}

static void body()
{
    float v = 0;
    for (int k = 1; k <= 20; ++k)
        v = bodyStep(v, 1), must(percentOf(v) == 5 * k, "up in steps of 5");
    must(bodyStep(v, 1) == kBodyMost, "1000 is the most");
    for (int k = 19; k >= 0; --k)
        v = bodyStep(v, -1), must(percentOf(v) == 5 * k, "down again");
    must(bodyStep(v, -1) == 0.0f, "0 is the least");
    must(bodyStep(212.0f, 1) == 250.0f && bodyStep(212.0f, -1) == 200.0f && bodyStep(230.0f, -1) == 200.0f, "to the next step from between");
    must(bodyStep(1e9f, 1) == kBodyMost && bodyStep(-5.0f, -1) == 0.0f && bodyStep(std::numeric_limits<float>::quiet_NaN(), 1) == 50.0f, "nonsense in memory stays inside");
}

static void notInAFight()
{
    constexpr double kLong = 1e12;
    must(mayLookAway(true, true, 0, true, 0) == May::Open, "a new free roam always begins with it");
    must(mayLookAway(false, false, 0, true, 0) == May::Open, "nobody can be hurt: at once");
    must(mayLookAway(false, true, 0, false, kLong) == May::No && mayLookAway(false, true, kPeaceMs - 1, false, 0) == May::No, "not within ten seconds of a hit");
    must(mayLookAway(false, true, kPeaceMs, false, 0) == May::Wait && mayLookAway(false, true, kLong, false, kUnderWayMs - 1) == May::Wait, "a hit may be on its way");
    must(mayLookAway(false, true, kLong, false, kUnderWayMs) == May::Open && mayLookAway(false, true, 100, false, kUnderWayMs) == May::No, "then it opens, or the hit has come");
    must(mayLookAway(false, true, kLong, true, kUnderWayMs) == May::Wait && mayLookAway(false, true, kLong, true, kAskMostMs) == May::No, "a hit of this player's own is waited for, not for ever");
}

int main()
{
    pieceSteps(), whatIsShown(), body(), notInAFight();
    std::puts("ok   the next piece, what comes off to see something, the body's steps");
    return 0;
}
