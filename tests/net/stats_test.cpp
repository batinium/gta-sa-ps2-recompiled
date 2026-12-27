// [sa] "Stats: same for everyone" without a game (src/game/sa_net_stats_core.h): what a message may say, and that whatever is lent comes back.
// Run by tools/net_stats_check.py.
#include "game/sa_net_stats_core.h"

#include "test_parts.h"

#include <limits>
#include <random>

using namespace gtasa::net::stats;

static void hostsMessage()
{
    for (bool same : {false, true})
    {
        const sa_net::ModEvent e = choiceEvent(same, 3);
        must(readChoice(e) == (same ? 1 : 0) && e.to == 3, "the host's own message is read");
        sa_net::ModEvent other = e;
        other.from = 1;
        must(readChoice(other) == -1, "a guest cannot choose for the others");
        for (uint8_t count = 0; count <= sa_net::kMaxEventValues; ++count)
            other = e, other.count = count, must((readChoice(other) >= 0) == (count == 1), "one number, not more, not less");
        other = e, other.whole = 0;
        must(readChoice(other) == -1, "a whole number");
        for (uint32_t v : {2u, 255u, 0x3F800000u, 0xFFFFFFFFu})
            other = e, other.value[0] = v, must(readChoice(other) == -1, "0 or 1");
    }
}

static void commonNumbers()
{
    for (const Common &c : kCommon)
        must(c.value >= 0.0f && c.value <= 1000.0f, "numbers the game itself can reach");
    must(std::fabs(176.0f * kHealthStat / 1000.0f - kFullHealth) < 0.5f, "full health is 100 points");
}

static void health()
{
    std::mt19937 r(4711);
    std::uniform_real_distribution<float> full(100.0f, 200.0f), part(0.01f, 1.0f);
    for (int k = 0; k < 20000; ++k)
    {
        const float own = full(r), had = own * part(r), lent = samePart(had, own, kFullHealth);
        must(lent > 0.0f && lent <= kFullHealth, "lent: alive, not more than full");
        if (had > 2.0f)
            must(std::fabs(samePart(lent, kFullHealth, own) - had) < 0.01f * own + 1.0f, "back: as it was");
    }
    must(samePart(0.0f, 176.0f, 100.0f) == 0.0f, "dead stays dead");
    must(samePart(50.0f, 0.0f, 100.0f) == 50.0f && samePart(50.0f, 100.0f, 0.0f) == 50.0f, "no full value known: left alone");
    must(samePart(300.0f, 100.0f, 176.0f) == 176.0f, "never more than full");
    const float nan = std::numeric_limits<float>::quiet_NaN();
    must(std::isnan(samePart(nan, 100.0f, 100.0f)), "not a number: not made worse");
}

static void perks()
{
    for (int own = 0; own < 256; ++own)
    {
        Lent l;
        uint8_t game = static_cast<uint8_t>(own);
        for (int frame = 0; frame < 3; ++frame)
            game = l.lend(game, 100);
        must(game == 100 && l.back(game) == own, "comes back");
        must(l.back(77) == 77, "given back once");
        game = l.lend(game = static_cast<uint8_t>(own), 0);
        game = 1; // a side mission's reward, while it is lent
        game = l.lend(game, 0);
        must(game == 0 && l.back(game) == 1, "a reward earned meanwhile is the player's");
        l.lend(static_cast<uint8_t>(own), 0);
        must(l.back(9) == 9, "also when it came in the last frame");
    }
}

int main()
{
    hostsMessage(), commonNumbers(), health(), perks();
    std::puts("ok   the message, the common numbers, health and rewards lent and given back");
    return 0;
}
