// Plain C++ check of the Mods page's load order changes (launcher/model/mod_order.h): who wins, what else moves, rings, a dragged block.
#include "model/mod_order.h"
#include "core/mods/mod_rank.h"

#include <cstdio>
#include <random>
#include <sstream>

using namespace launcher::modorder;

static int g_fail = 0;
#define CHECK(c)                                                       \
    do                                                                 \
    {                                                                  \
        if (!(c))                                                      \
        {                                                              \
            std::printf("FAIL line %d: %s\n", __LINE__, #c);          \
            ++g_fail;                                                  \
        }                                                              \
    } while (0)

static Names namesIn(const std::string &s)
{
    std::istringstream in(s);
    Names v;
    for (std::string w; in >> w;)
        v.push_back(w);
    return v;
}
static Shared pairs(const std::string &s) // "ab bc": a with b, b with c
{
    Shared v;
    for (const std::string &p : namesIn(s))
        v.insert({p.substr(0, 1), p.substr(1)}), v.insert({p.substr(1), p.substr(0, 1)});
    return v;
}
static long rankIn(const Names &o, const std::string &n) { return std::find(o.begin(), o.end(), n) - o.begin(); }

// a single file against one in a whole game archive (src/core/mods/mod_rank.h)
static void checkRank()
{
    using namespace core::modrank;
    CHECK(inGameArchive("_unpacked_gta3/cheetah.dff"));
    CHECK(inGameArchive("models/_unpacked_GTA_INT/x.txd"));
    CHECK(!inGameArchive("cheetah.dff"));
    CHECK(!inGameArchive("/cheetah.dff"));
    CHECK(!inGameArchive("gta3.img/cheetah.dff"));         // a folder of that name holds single files
    CHECK(!inGameArchive("_unpacked_rosa_a/cheetah.txd")); // a mod's own archive
    CHECK(!inGameArchive("_unpacked_gta3/more/cheetah.dff"));
    std::vector<std::pair<std::string, std::string>> lines;
    CHECK(looseWins("R8", "Proper Fixes", choicesOf(lines)));
    setWinner(lines, "Proper Fixes", "R8");
    setWinner(lines, "Proper Fixes", "405");
    CHECK(!looseWins("r8", "PROPER FIXES", choicesOf(lines)));
    CHECK(looseWins("R9", "Proper Fixes", choicesOf(lines)));
    setWinner(lines, "r8", "proper fixes");
    CHECK(lines.size() == 2 && looseWins("R8", "Proper Fixes", choicesOf(lines)) && !looseWins("405", "Proper Fixes", choicesOf(lines)));
    CHECK(choicesOf({{"a", "b"}, {"b", "a"}, {"c", "c"}, {"", "d"}}) == Choices({{"b", "a"}})); // written by hand: the later line counts
    dropMod(lines, "R8");
    CHECK(lines.size() == 1);
    // who is next in line: a single file before an archive's, of one kind the later mod, the player's pair before both
    CHECK(firstInLine({{"A", false}, {"Fixes", true}}, {}) == 0);
    CHECK(firstInLine({{"Fixes", true}, {"A", false}}, {}) == 1);
    CHECK(firstInLine({{"A", false}, {"B", false}, {"Fixes", true}, {"Other", true}}, {}) == 1);
    CHECK(firstInLine({{"Fixes", true}, {"Other", true}}, {}) == 1);
    CHECK(firstInLine({{"A", false}, {"Fixes", true}}, choicesOf({{"fixes", "a"}})) == 1);
    CHECK(firstInLine({{"A", false}}, {}) == 0);
}

int main()
{
    checkRank();
    Names also;
    CHECK(withWinner(namesIn("a b c d"), pairs("ad"), "a", "d") == namesIn("b c d a"));        // the others keep their order
    CHECK(withWinner(namesIn("a b c d"), pairs("ad"), "d", "a") == namesIn("a b c d"));        // it wins already
    CHECK(withWinner(namesIn("a b"), pairs("ab"), "a", "x") == namesIn("a b"));                // not there
    CHECK(withWinner(namesIn("a b c d"), pairs("ad ab bc"), "a", "d", &also) == namesIn("d a b c")); // b beats a, c beats b: they come along
    CHECK(also.empty());
    CHECK(withWinner(namesIn("a b c"), pairs("ab bc ac"), "a", "c", &also) == namesIn("b c a")); // a ring: a now wins over b too
    CHECK(also == namesIn("b"));
    also.clear();
    CHECK(withWinner(namesIn("a b c d"), pairs("ad ab ac cd"), "a", "d", &also) == namesIn("c d a b")); // only the one in the ring turns
    CHECK(also == namesIn("c"));
    // any list: the winner wins, the only pairs that turn are the winner's with what is reported
    std::mt19937 rnd(7);
    for (int round = 0; round < 3000; ++round)
    {
        Names order = namesIn("a b c d e f g h");
        std::shuffle(order.begin(), order.end(), rnd);
        Shared s;
        for (size_t i = 0; i < order.size(); ++i)
            for (size_t j = i + 1; j < order.size(); ++j)
                if (rnd() % 3 == 0)
                    s.insert({order[i], order[j]}), s.insert({order[j], order[i]});
        const std::string w = order[rnd() % 8], l = order[rnd() % 8];
        if (w == l)
            continue;
        also.clear();
        const Names now = withWinner(order, s, w, l, &also);
        CHECK(now.size() == order.size() && rankIn(now, w) > rankIn(now, l));
        for (const auto &[x, y] : s)
            if ((rankIn(order, x) < rankIn(order, y)) != (rankIn(now, x) < rankIn(now, y)))
                CHECK((x == w && (y == l || rankIn(also, y) < long(also.size()))) || (y == w && (x == l || rankIn(also, x) < long(also.size()))));
    }
    CHECK(movedBefore(namesIn("a b c d e"), namesIn("b d"), "a") == namesIn("b d a c e")); // a pack's mods together
    CHECK(movedBefore(namesIn("a b c"), namesIn("a"), "") == namesIn("b c a"));
    CHECK(movedBefore(namesIn("a b c"), namesIn("c"), "b") == namesIn("a c b"));
    std::printf(g_fail ? "mod-order-check: %d FAILED\n" : "mod-order-check: all ok\n", g_fail);
    return g_fail ? 1 : 0;
}
