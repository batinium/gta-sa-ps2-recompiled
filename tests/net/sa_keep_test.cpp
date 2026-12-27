// [sa] Multiplayer: San Andreas' messages after a pause (src/game/sa_net_keep.h), over real sessions on 127.0.0.1 with a made-up clock. Three
// players; one stands in the pause menu for three minutes while the others say everything the game can say. Each player has a small world here that
// takes messages by the rules of sa_net.cpp, sa_net_crowd.cpp and sa_net_boom.cpp. Afterwards the worlds are the same, and nothing old has hurt
// anybody. Run by tools/net_keep_check.py.
#include "game/sa_net_keep.h"
#include "net/session.h"
#include "net/things.h"

#include <chrono>
#include <cstdio>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <vector>

using namespace sa_net;
namespace k = gtasa::net::keeping;

static int g_failed = 0;
static void check(bool ok, const std::string &what)
{
    g_failed += !ok;
    std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str());
}
static ModEvent wholeNumbers(uint32_t id, std::initializer_list<uint32_t> values, uint8_t to = kToAll)
{
    ModEvent e;
    e.id = id, e.to = to;
    for (const uint32_t v : values)
        e.value[e.count] = v, e.whole = static_cast<uint16_t>(e.whole | 1u << e.count++);
    return e;
}

constexpr uint32_t kMod = 0x4D5A1234u, kUnknown = 200;
struct Game // what a message changes, and nothing else
{
    int own = 0;
    std::map<int, uint32_t> look, stats, map, killed;
    std::map<int, std::vector<uint32_t>> mod, unknown;       // every one, in this order
    std::map<std::pair<int, uint32_t>, uint32_t> satchels;   // whose, number -> what it sticks to
    std::set<uint32_t> cars, wrecks;                         // of this player's own streets
    bool carGone = false;
    float health = 1000;
    int blows = 0, oldBlows = 0, pictures = 0, oldPictures = 0, taken = 0;

    void take(const ModEvent &e, double now)
    {
        const bool late = k::isLate(e, now);
        const uint32_t thing = e.value[0] >> 8;
        switch (e.id)
        {
        case k::kHurt:
            if (k::saysBlownUp(e))
                wrecks.insert(e.value[0]), cars.erase(e.value[0]);
            else
                ++blows, oldBlows += late;
            break;
        case k::kHit:
            if (k::saysBlownUp(e))
                carGone = true;
            if (!late)
                health -= static_cast<float>(e.value[0]); // as takeHit(): a late one costs nothing
            if (!k::saysBlownUp(e))
                ++blows, oldBlows += late;
            break;
        case k::kPush: ++blows, oldBlows += late; break;
        case k::kShot:
        case k::kPath: ++pictures, oldPictures += late; break;
        case k::kTaken: ++taken, cars.erase(e.value[0]); break;
        case k::kThrown:
            if ((e.value[0] & 0xFF) == k::kSatchelKind)
                satchels.try_emplace({e.from, thing}, 0);
            else
                ++pictures, oldPictures += late;
            break;
        case k::kStuck:
            if (const auto it = satchels.find({e.from, thing}); it != satchels.end())
                it->second = e.value[1];
            break;
        case k::kBoom:
        case k::kGone: satchels.erase({e.from, thing}); break;
        case k::kLook: look[e.from] = e.value[0]; break;
        case k::kStats: stats[e.from] = e.value[0]; break;
        case k::kMap: map[e.from] = e.value[0]; break;
        case k::kKilled: killed[e.from] = e.value[0]; break;
        case kMod: mod[e.from].push_back(e.value[0]); break;
        case kUnknown: unknown[e.from].push_back(e.value[0]); break;
        default: break;
        }
    }
};

struct Players
{
    double now = 100000;
    std::unique_ptr<Session> s[3];
    Game game[3];
    uint32_t refused = 0;
    int paused = -1;
    size_t most = 0; // messages that waited for the one who came back

    void step()
    {
        now += 1000.0 / 60.0;
        for (int p = 0; p < 3; ++p)
        {
            PlayerState me;
            me.pos[0] = static_cast<float>(p) * 10.0f, me.pos[1] = -1666.0f, me.pos[2] = 13.5f, me.health = 100, me.fullHealth = 176;
            s[p]->poll(now, &me); // somebody else serves the session of a game that stands (pollStanding in src/core/net/play.cpp)
            size_t n = 0;
            for (ModEvent e; p != paused && s[p]->takeEvent(e); ++n)
                game[p].take(e, now);
            most = std::max(most, n);
        }
        std::this_thread::sleep_for(std::chrono::microseconds(200)); // the clock is made up, the datagrams are not
    }
    void run(double ms)
    {
        for (const double end = now + ms; now < end;)
            step();
    }
    // to all: the speaker's own world knows it as well
    void say(int p, ModEvent e)
    {
        if (!s[p]->sendEvent(e))
            return void(++refused);
        e.from = static_cast<uint8_t>(p);
        if (e.to == kToAll)
            game[p].take(e, now);
    }
};

static bool begin(Players &w, const Limits &limits)
{
    std::string why;
    for (int p = 0; p < 3; ++p)
        w.s[p] = std::make_unique<Session>(1, limits), w.game[p].own = p;
    if (!w.s[0]->host({0x7F000001u, 0}, 4, "ABCD2345", why))
        return false;
    for (int p = 1; p < 3; ++p)
        w.s[p]->join({0x7F000001u, w.s[0]->port()}, "ABCD2345", why), w.run(500);
    for (int p = 1; p < 3; ++p)
        w.s[p]->setTestLink(20, 10, 3);
    return w.s[0]->players() == 7;
}

// `paused` stands for `seconds`, the two others play on as hard as anybody can
static void pause(Players &w, int paused, int seconds, bool rules)
{
    const std::string who = paused == 0 ? "the host" : "a guest";
    std::printf("%s stands in the pause menu for %d s\n", who.c_str(), seconds);
    Game &g = w.game[paused];
    for (uint32_t c = 1; c <= 60; ++c)
        g.cars.insert(c);
    g.wrecks.clear(), g.carGone = false, g.health = 1000, g.blows = g.oldBlows = g.pictures = g.oldPictures = g.taken = 0;
    w.most = 0, w.refused = 0;
    const uint32_t line[3] = {w.s[0]->connection(), w.s[1]->connection(), w.s[2]->connection()};
    static uint32_t count = 0, thing = 0;
    const uint8_t to = static_cast<uint8_t>(paused);
    std::map<int, uint32_t> last;
    std::set<uint32_t> taken, gone;
    w.paused = paused;
    for (int f = 0; f < seconds * 60; ++f)
    {
        for (int p = 0; p < 3; ++p)
        {
            if (p == paused)
                continue;
            const int at = f + p * 7;
            ++count;
            if (at % 6 == 0) // ten a second: a machine gun and what it hits
                w.say(p, wholeNumbers(k::kShot, {30, 0, 0, 0})), w.say(p, wholeNumbers(k::kHit, {5, 20}, to));
            if (at % 12 == 0)
                w.say(p, wholeNumbers(k::kPush, {0xFFFFFFFFu, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, to)), w.say(p, wholeNumbers(k::kHurt, {60, 30}, to));
            if (at % 20 == 0)
                w.say(p, wholeNumbers(kMod, {count})), w.say(p, wholeNumbers(kUnknown, {count}));
            if (at % 120 == 0) // a grenade, and a satchel that sticks to one thing after another; every second one is blown up again
            {
                w.say(p, wholeNumbers(k::kThrown, {++thing << 8 | 16, 0, 0, 0, 0, 0, 0}));
                w.say(p, wholeNumbers(k::kBoom, {thing << 8, 0, 0, 0}));
                w.say(p, wholeNumbers(k::kThrown, {++thing << 8 | k::kSatchelKind, 0, 0, 0, 0, 0, 0}));
                last[p] = thing;
            }
            if (at % 120 >= 30 && at % 30 == 0 && last[p])
                w.say(p, wholeNumbers(k::kStuck, {last[p] << 8 | 1, count, 0, 0, 0, 0, 0, 0, 0}));
            if (at % 240 == 110 && last[p])
                w.say(p, wholeNumbers((at / 240) % 2 ? k::kBoom : k::kGone, {last[p] << 8, 0, 0, 0}));
            if (at % 300 == 0)
                w.say(p, wholeNumbers(k::kLook, {count})), w.say(p, wholeNumbers(k::kStats, {count})), w.say(p, wholeNumbers(k::kMap, {count, 1})), w.say(p, wholeNumbers(k::kKilled, {static_cast<uint32_t>(p)}));
            if (at % 900 == 0) // cars of the player who is away
            {
                const uint32_t car = static_cast<uint32_t>(at / 900 % 12 * 2 + p) % 40 + 1;
                if (!gone.count(car) && taken.insert(car).second)
                    w.say(p, wholeNumbers(k::kTaken, {car}, to));
                const uint32_t other = car + 20;
                if (!taken.count(other) && gone.insert(other).second)
                    w.say(p, wholeNumbers(k::kHurt, {other, k::kBlownUp}, to));
                w.say(p, wholeNumbers(k::kHit, {900, k::kBlownUp}, to)); // the car this player sits in, with what the blast costs a body
            }
        }
        w.step();
    }
    w.run(2500); // nobody says anything any more: all that is still on its way arrives, and what is brief is over
    w.paused = -1, w.most = 0;
    w.step(); // back in the game: one frame
    const size_t atOnce = w.most;
    const Game before = g;
    w.run(1000);
    bool line_ = w.s[0]->players() == 7;
    for (int p = 0; p < 3; ++p)
        line_ = line_ && w.s[p]->connection() == line[p];
    std::printf("       %zu messages waited, %u refused; %d old blows, %d old pictures\n", atOnce, w.refused, g.oldBlows, g.oldPictures);
    if (!rules)
        return check(g.oldBlows > 100 && g.oldPictures > 100, "without the rules: old blows and shots come, so this test would see them");
    check(line_ && w.refused == 0, who + ": nobody is dropped, no message is refused");
    check(g.blows == 0 && g.pictures == 0 && g.health == 1000, "no old blow, push or shot, and nobody's health has changed");
    bool same = true, lists = true;
    for (int p = 0; p < 3; ++p)
    {
        const Game &o = w.game[p];
        same = same && o.look == w.game[0].look && o.stats == w.game[0].stats && o.map == w.game[0].map && o.killed == w.game[0].killed && o.satchels == w.game[0].satchels;
        for (int q = 0; q < 3; ++q) // each player's own messages come in their order
            lists = lists && o.mod.count(q) == w.game[0].mod.count(q) && (!o.mod.count(q) || o.mod.at(q) == w.game[0].mod.at(q)) && o.unknown.count(q) == w.game[0].unknown.count(q) &&
                    (!o.unknown.count(q) || std::multiset<uint32_t>(o.unknown.at(q).begin(), o.unknown.at(q).end()) == std::multiset<uint32_t>(w.game[0].unknown.at(q).begin(), w.game[0].unknown.at(q).end()));
    }
    check(same && !g.look.empty() && !g.satchels.empty(), "looks, stats, maps and satchels are the same in all three games");
    check(lists, "every message of a mod, a race or a fight has come once and in its order; an unknown number as well");
    std::set<uint32_t> left;
    for (uint32_t c = 1; c <= 60; ++c)
        if (!taken.count(c) && !gone.count(c))
            left.insert(c);
    check(!taken.empty() && !gone.empty() && g.cars == left && g.wrecks == gone && g.taken == static_cast<int>(taken.size()), "who owns which car, and which ones are wrecks");
    check(g.carGone, "the car they sat in is a wreck, and it has cost them nothing");
    check(before.mod == g.mod && before.cars == g.cars && before.satchels == g.satchels, "all of it in the first frame");
    // and afterwards a blow counts again
    w.say(paused ? 0 : 1, wholeNumbers(k::kHit, {5, 0}, to));
    w.run(500);
    check(g.health == 995 && g.oldBlows == 0, "a blow of now counts");
}

int main()
{
    Limits rules;
    rules.keep = k::keepAs;
    Players w, all;
    if (!begin(w, rules) || !begin(all, Limits{}))
        return std::printf("  FAIL no session\n"), 1;
    pause(w, 2, 180, true);
    pause(w, 0, 180, true);
    std::printf("the same without sa_net_keep.h\n");
    pause(all, 2, 20, false);
    std::printf(g_failed ? "%d FAILED\n" : "all ok\n", g_failed);
    return g_failed ? 1 : 0;
}
