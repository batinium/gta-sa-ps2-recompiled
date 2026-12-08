// Checks the pack groups of the mod lists (src/game/sa_modmgr_group.cpp): which cards form a pack, on / off counts, the category of a
// group, conflicts split inside / outside, the list layout with a filter ("N of M match"), open / closed and the group switch.
// No game, no files: a pure function of the cards.
#include "game/sa_modmgr_group.h"

#include <cstdio>

using namespace gtasa::modmgr;
namespace gm = gtasa::modmgr::group;
using Disc = gtasa::mods::ModDisc;

static int g_fail = 0;
#define CHECK(c)                                                     \
    do                                                               \
    {                                                                \
        if (!(c))                                                    \
        {                                                            \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            ++g_fail;                                                \
        }                                                            \
    } while (0)

static Card mkCard(const std::string &folder, const std::string &pack, bool on, meta::Category cat)
{
    Card c;
    c.folder = c.name = folder;
    c.pack = pack;
    c.enabled = on;
    c.cats.primary = cat;
    return c;
}

int main()
{
    gm::clearPackOpen();
    std::vector<Card> cards = {
        mkCard("Solo", "", true, meta::Category::Vehicles),
        mkCard("Big - Cars A", "Big Pack", true, meta::Category::Vehicles),
        mkCard("Big - Cars B", "big pack ", false, meta::Category::Vehicles),
        mkCard("Other", "", true, meta::Category::Audio),
        mkCard("Big - Skin", "Big Pack", true, meta::Category::Peds),
        mkCard("Lonely", "One Part Pack", true, meta::Category::Weapons),
        mkCard("Two - A", "Two", false, meta::Category::Audio),
        mkCard("Two - B", "Two", false, meta::Category::Audio),
    };
    const std::vector<gm::Pack> ps = gm::packs(cards);
    CHECK(ps.size() == 2);                       // "One Part Pack" has one mod: not a pack
    CHECK(ps[0].name == "Big Pack");             // the first part's spelling; "big pack " is the same pack
    CHECK(ps[0].parts.size() == 3 && ps[0].parts[0] == 1 && ps[0].parts[2] == 4);
    CHECK(ps[0].on == 2 && ps[0].off == 1);
    CHECK(ps[0].category == static_cast<int>(meta::Category::Vehicles)); // most common part category
    CHECK(gm::onOffText(ps[0]) == "2 on, 1 off");
    CHECK(gm::onOffText(ps[1]) == "all 2 off");
    CHECK(!gm::groupOn(ps[0]) && gm::flipTarget(ps[0]));  // mixed: the switch turns everything on
    CHECK(!gm::groupOn(ps[1]) && gm::flipTarget(ps[1]));
    CHECK(gm::packOf(ps, 4) == 0 && gm::packOf(ps, 0) == -1 && gm::packOf(ps, 5) == -1 && gm::packOf(ps, 7) == 1);
    CHECK(gm::packSubLine(ps[0]).find("3 parts") == 0 && gm::packSubLine(ps[0]).find("2 on, 1 off") != std::string::npos);

    // tie in categories goes to the earlier category
    {
        std::vector<Card> t = {mkCard("a", "T", true, meta::Category::Peds), mkCard("b", "T", true, meta::Category::Vehicles)};
        const auto tp = gm::packs(t);
        CHECK(tp.size() == 1);
        CHECK(tp[0].category == std::min(static_cast<int>(meta::Category::Peds), static_cast<int>(meta::Category::Vehicles)));
    }

    // conflicts: a-b inside the pack, a vs Solo outside (Solo wins: a loses), b-vs-Other merged (ignored)
    {
        std::vector<Disc::Conflict> cf;
        Disc::Conflict a;
        a.target = "x.dff", a.winner = "Big - Cars B", a.losers = {"Big - Cars A"};
        Disc::Conflict b;
        b.target = "y.dff", b.winner = "Solo", b.losers = {"Big - Cars A"};
        Disc::Conflict c;
        c.target = "z.dat", c.winner = "Other", c.losers = {"Big - Skin"}, c.merged = true;
        Disc::Conflict d;
        d.target = "q.dff", d.winner = "Big - Skin", d.losers = {"Other"};
        cf = {a, b, c, d};
        const gm::Conflicts k = gm::conflictsOf(ps[0], cf);
        CHECK(k.inside == 1);
        CHECK(k.outside == 2); // y.dff (loses to Solo) and q.dff (wins over Other)
        CHECK(k.losing == 1);  // only Cars A loses one to a mod outside
        const auto mk = gm::packMarks(ps[0], k);
        CHECK(mk.size() == 2 && mk[0].text == "CONFLICT 2" && mk[0].tone == view::Tone::Amber && mk[1].text == "INSIDE 1");
        const gm::Conflicts none = gm::conflictsOf(ps[1], cf);
        CHECK(none.inside == 0 && none.outside == 0 && gm::packMarks(ps[1], none).empty());
        CHECK(gm::packHelp(ps[0], k, 3).find("shared with mods outside it") != std::string::npos);
    }

    // the list: closed, then open, then filtered
    {
        const auto closed = gm::groupLayout(cards, ps, nullptr, [](const std::string &k) { return gm::isPackOpen(k); });
        // Solo, [Big Pack], Other, Lonely, [Two]  (the group stands where its first part stands)
        CHECK(closed.size() == 5);
        CHECK(closed[0].card == 0 && closed[1].header() && closed[1].pack == 0 && closed[1].matching == 3 && !closed[1].open);
        CHECK(closed[2].card == 3 && closed[3].card == 5 && closed[4].header() && closed[4].pack == 1);
        gm::togglePackOpen("Big Pack");
        CHECK(gm::isPackOpen("big pack"));
        const auto open = gm::groupLayout(cards, ps, nullptr, [](const std::string &k) { return gm::isPackOpen(k); });
        CHECK(open.size() == 8 && open[1].header() && open[1].open && open[2].card == 1 && open[3].card == 2 && open[4].card == 4 && open[2].pack == 0);
        // a filter: only the vehicles
        const auto vf = [](const Card &c) { return c.cats.primary == meta::Category::Vehicles; };
        const auto f = gm::groupLayout(cards, ps, vf, [](const std::string &k) { return gm::isPackOpen(k); });
        CHECK(f.size() == 4); // Solo, group (2 of 3), its two parts; the rest is filtered out
        CHECK(f[1].header() && f[1].matching == 2 && f[2].card == 1 && f[3].card == 2);
        CHECK(gm::packHelp(ps[0], {}, 2).find("2 of 3 match the filter") != std::string::npos);
        // a filter nobody matches: nothing, no empty group
        const auto none = gm::groupLayout(cards, ps, [](const Card &) { return false; }, nullptr);
        CHECK(none.empty());
        // the group shows when only a later part matches, where that part is
        const auto later = gm::groupLayout(cards, ps, [](const Card &c) { return c.cats.primary == meta::Category::Peds; }, nullptr, true);
        CHECK(later.size() == 2 && later[0].header() && later[0].matching == 1 && later[1].card == 4);
        // a search in progress opens every group
        const auto s = gm::groupLayout(cards, ps, [](const Card &c) { return c.folder.find("Two") == 0; }, nullptr, true);
        CHECK(s.size() == 3 && s[0].header() && s[0].matching == 2 && s[1].card == 6 && s[2].card == 7);
    }
    gm::clearPackOpen();
    CHECK(!gm::isPackOpen("Big Pack"));

    std::printf(g_fail ? "modmgr_group_check: %d FAILED\n" : "modmgr_group_check: all ok\n", g_fail);
    return g_fail ? 1 : 0;
}
