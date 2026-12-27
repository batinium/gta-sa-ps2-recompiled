// [bully] Races and fights between players without a game (src/core/net/match.h, the rules in src/core/net/rules): two to four made-up games
// that send each other the real packets, late, ride along the checkpoints, knock each other down, leave and send nonsense. Run by tools/net_match_check.py.
#include "core/net/match.h"

#include "test_parts.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <limits>
#include <regex>
#include <set>

using core::net::Match;
using Phase = Match::Phase;

static const std::string g_root = std::getenv("MATCH_ROOT") ? std::getenv("MATCH_ROOT") : ".";
static std::string rule(const char *name)
{
    std::string text;
    if (!sa_util::readFile(g_root + "/src/core/net/rules/" + name + ".lua", text))
        std::exit(2);
    return text;
}
// what the build makes of the folder (core.cmake), read here: before main(), which has the folder
namespace core::net
{
    extern const RuleFile kRuleFiles[] = TEST_RULE_FILES;
}

static int g_failed = 0, g_checks = 0;
static void check(bool ok, const std::string &what)
{
    ++g_checks, g_failed += !ok;
    std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str());
}

static int64_t g_clock = 1000;
struct Game;
static std::vector<Game *> g_line(sa_net::kMaxPlayers, nullptr);
struct Game
{
    std::string name;
    int seat = -1;
    float x = 0.0f, y = 0.0f, speed = 0.0f;
    bool busy = false, paused = false; // paused: stands in its menu, everything waits (net/session.cpp says when it came)
    std::vector<std::string> said;
    std::deque<std::pair<int64_t, std::vector<uint8_t>>> inbox;
    Match match;

    static Match::Setup setup()
    {
        Match::Setup s;
        s.vehicles = {{250, "BMX"}, {258, "Racing bicycle"}, {265, "Go-kart"}};
        s.fixed = {{40, 265}};
        s.goals = {2, 3, 5};
        s.arms = {"Fists", "Snowballs", "Eggs"};
        return s;
    }
    explicit Game(std::string n)
        : name(std::move(n)), match({0x10, [] { return g_clock; }, [this] { return seat + 1; },
                                     [this](int p) { Game *g = seat >= 0 ? g_line[static_cast<size_t>(p - 1)] : p == 1 ? this : nullptr; return g ? g->name : std::string(); },
                                     [](int p, float &px, float &py) { Game *g = g_line[static_cast<size_t>(p - 1)]; return g ? (px = g->x, py = g->y, true) : false; },
                                     [this](const sa_net::ModEvent &e) { return send(e); }, [](const std::string &english) { return english; }, [this](const std::string &s) { said.push_back(s); }, [this] { return busy; }},
                                    setup())
    {
    }
    bool send(sa_net::ModEvent e)
    {
        if (seat < 0)
            return false;
        e.from = static_cast<uint8_t>(seat);
        sa_net::Message m;
        m.type = sa_net::Type::Event, m.event = e, m.seq = 1, m.token = 7;
        const std::vector<uint8_t> data = sa_net::encodeMessage(m); // as on the wire
        for (Game *g : g_line)
            if (g && g != this && (e.to == sa_net::kToAll || e.to == g->seat))
                g->inbox.push_back({g_clock + 90, data});
        return true;
    }
    bool told(const char *text) const
    {
        for (const std::string &s : said)
            if (s.find(text) != std::string::npos)
                return true;
        return false;
    }
    const Match::View &v() { return match.view(); }
    void step()
    {
        if (paused)
            return;
        for (; !inbox.empty() && inbox.front().first <= g_clock; inbox.pop_front())
        {
            sa_net::Message m;
            if (sa_net::decodeMessage(inbox.front().second.data(), inbox.front().second.size(), m) == sa_net::Decoded::Ok)
                m.event.came = static_cast<double>(inbox.front().first), match.receive(m.event);
            else
                check(false, "a packet that cannot be read");
        }
        match.tick();
        const Match::View &w = v();
        if (w.phase == Phase::Placing)
            x = w.place.x, y = w.place.y, match.inPlace();
        if (w.phase == Phase::Playing && w.race && w.hasNext && speed > 0.0f)
        {
            const float dx = w.next.x - x, dy = w.next.y - y, far = std::hypot(dx, dy), go = std::min(far, speed * 0.033f);
            if (far > 0.0f)
                x += dx / far * go, y += dy / far * go;
            if (far < 4.0f)
                match.passed();
        }
    }
};
static void seatAll(std::vector<Game *> all)
{
    std::fill(g_line.begin(), g_line.end(), nullptr);
    for (size_t i = 0; i < all.size(); ++i)
        g_line[i] = all[i], all[i]->seat = static_cast<int>(i);
    for (Game *g : all)
        g->match.connected();
}
static void leaves(Game &g)
{
    const int seat = g.seat;
    g_line[static_cast<size_t>(seat)] = nullptr, g.seat = -1, g.inbox.clear();
    g.match.disconnected(seat + 1);
    for (Game *o : g_line)
        if (o)
            o->match.left(seat + 1);
}
static void run(double seconds, std::vector<Game *> also = {})
{
    for (int64_t end = g_clock + static_cast<int64_t>(seconds * 1000); g_clock < end;)
    {
        g_clock += 33;
        for (Game *g : g_line)
            if (g)
                g->step();
        for (Game *g : also)
            g->step();
    }
}
template <typename F>
static bool until(F what, double seconds, std::vector<Game *> also = {})
{
    for (double t = 0; t < seconds; t += 0.1)
    {
        if (what())
            return true;
        run(0.1, also);
    }
    return what();
}
static Match::Course course(int code = 5, int laps = 1)
{
    Match::Course c;
    c.code = code, c.laps = laps, c.start = {100.0f, -200.0f, 6.0f}, c.heading = 270.0f;
    for (int i = 1; i <= 9; ++i)
        c.points.push_back({100.0f + 25.0f * static_cast<float>(i), -200.0f + (i % 2 ? 10.0f : 0.0f), 6.0f});
    return c;
}

static void races()
{
    std::printf("a race for three\n");
    Game a("Ann"), b("Bob"), c("Cem");
    seatAll({&a, &b, &c});
    run(1);
    check(a.match.race(course(5, 2)).empty() && a.v().phase == Phase::Asking && a.v().mine, "Ann asks");
    run(0.5);
    check(b.v().phase == Phase::Asked && c.v().phase == Phase::Asked && b.v().code == 5 && b.v().total == 18 && b.v().vehicle == 250 && b.v().left > 20000, "both are asked, with the course, the laps and the bicycle");
    a.match.chooseVehicle(258), run(0.3);
    check(b.v().vehicle == 258, "another bicycle for everybody");
    b.match.answer(true), c.match.answer(false), run(0.5);
    check(b.v().phase == Phase::Joined && c.v().phase == Phase::Free && a.told("Cem does not join"), "Bob joins, Cem does not");
    a.match.startNow(), run(0.5);
    check(a.v().phase == Phase::Countdown && b.v().phase == Phase::Countdown, "both stand at the start: the countdown");
    const float apart = std::hypot(a.x - b.x, a.y - b.y);
    check(apart > 1.5f && apart < 4.0f, "side by side, " + std::to_string(apart) + " m");
    a.speed = 9.0f, b.speed = 11.0f;
    check(until([&] { return a.v().phase == Phase::Playing && b.v().phase == Phase::Playing; }, 5), "GO");
    run(6);
    check(b.v().people[0].name == "You" && a.v().people[0].name == "Bob" && a.v().people[0].passed >= 1, "the order on the way is the same in both games");
    check(until([&] { return b.v().phase == Phase::Over; }, 90) && b.v().bound && !b.v().over && a.told("Bob finished"), "Bob is home, Ann still races");
    check(until([&] { return a.v().over && b.v().over; }, 60), "over for both");
    const auto &pa = a.v().people;
    check(pa[0].name == "Bob" && pa[1].name == "You" && pa[0].time > 0 && pa[1].time > pa[0].time && b.v().people[0].time == pa[0].time, "the table: the same places and times");
    std::printf("another round\n");
    check(a.match.race(course(40)).empty(), "Ann asks again over the table");
    run(0.4);
    check(b.v().phase == Phase::Asked && b.v().vehicle == 265 && c.v().phase == Phase::Asked, "both are asked, the table is no reason; a kart course is a kart course");
    b.match.answer(true), c.match.answer(true), run(2);
    a.match.startNow(), run(0.5);
    check(c.v().people.size() == 3 && c.v().phase == Phase::Countdown, "all three");
    leaves(a);
    check(until([&] { return b.v().phase == Phase::Playing; }, 5) && b.v().people.size() == 3, "its maker leaves in the countdown: it goes on");
    b.speed = 9.0f, c.speed = 0.0f;
    check(until([&] { return b.v().phase == Phase::Over; }, 60), "Bob finishes");
    c.match.giveUp(), run(0.5);
    check(b.v().over && c.v().over && b.v().people[0].name == "You" && b.told("Cem is out"), "Cem gives up: over");
    b.match.leave();
    check(b.v().phase == Phase::Free, "the table goes away");

    std::printf("nobody comes, or not now\n");
    Game d("Dee"), e("Eve");
    seatAll({&d, &e});
    run(1);
    e.busy = true;
    d.match.race(course()), run(0.5);
    check(e.v().phase == Phase::Free && d.told("Eve does not join"), "who is in a mission is not asked");
    check(until([&] { return d.v().phase == Phase::Countdown; }, 8) && d.v().people.size() == 1, "Dee rides alone");
    d.match.giveUp(), run(0.2), d.match.leave();
    e.busy = false;
    d.match.race(course()), run(0.3), d.match.giveUp(), run(0.3);
    check(d.v().phase == Phase::Free && e.v().phase == Phase::Free && e.told("Dee stopped the race"), "taken back: off for both");
    d.match.race(course()), run(0.3), leaves(d), run(0.2);
    check(e.v().phase == Phase::Free && d.v().phase == Phase::Free && e.told("Whoever made the race has left"), "gone before the start: off");
    Match::Course bad = course();
    bad.points.clear();
    check(!e.match.race(bad).empty() && e.v().phase == Phase::Free, "a course without checkpoints is refused");
}

static void fights()
{
    std::printf("a fight for two, first to two rounds\n");
    Game a("Ann"), b("Bob");
    seatAll({&a, &b});
    run(1);
    check(a.match.fight(1, 1, {10.0f, 20.0f, 5.0f}).empty(), "Ann asks");
    run(0.3);
    check(b.v().phase == Phase::Asked && !b.v().race && b.v().rounds == 2 && b.v().arms == 1 && std::fabs(b.v().place.x - 10.0f) < 0.01f, "Bob is asked: the rounds, the arms, the place");
    b.match.answer(true), run(0.5);
    check(until([&] { return a.v().phase == Phase::Playing && b.v().phase == Phase::Playing; }, 8), "it begins");
    b.match.down(1), run(0.5);
    check(a.v().own()->kills == 1 && b.v().people[0].id == 1 && b.v().people[0].kills == 1 && b.v().own()->deaths == 1, "Bob is down: a round for Ann in both games");
    run(3), a.match.down(2), run(2), a.match.down(2), run(0.5);
    check(a.v().over && b.v().over && b.v().people[0].id == 2 && b.v().people[0].kills == 2 && a.v().people[0].kills == 2, "Bob wins two rounds: over, the same table");
    check(b.match.race(course()).empty() && b.v().race, "a race can follow");
    run(0.3), leaves(a), run(0.3);
}

// one of them stands in the pause menu while the start is given, while the others finish, while rounds are won
static void paused()
{
    std::printf("one in the pause menu\n");
    Game a("Ann"), b("Bob"), c("Cem");
    seatAll({&a, &b, &c});
    run(1), (void)a.match.race(course(5, 2)), run(0.3);
    b.match.answer(true), c.match.answer(true), run(0.3), a.match.startNow();
    c.paused = true, run(1); // Cem is not at the start yet
    check(b.v().phase == Phase::Ready, "Bob is at the start");
    b.paused = true, c.paused = false, a.speed = 10.0f, c.speed = 9.0f;
    check(until([&] { return a.v().phase == Phase::Playing && c.v().phase == Phase::Playing; }, 20), "the race starts while Bob pauses");
    run(10), b.paused = false, run(0.2);
    check(b.v().phase == Phase::Playing && std::llabs(b.v().goAt - a.v().goAt) < 400, "Bob is back: his clock runs since the same GO");
    b.speed = 9.0f, run(2), b.paused = true;
    check(until([&] { return a.v().phase == Phase::Over && c.v().phase == Phase::Over; }, 90), "the others finish while he pauses again");
    b.paused = false, run(0.2);
    const auto place = [&](int id) { for (const auto &p : b.v().people) if (p.id == id) return p.time; return -1.0; };
    check(b.v().phase == Phase::Playing && place(1) > 0 && place(3) > place(1), "Bob knows both their times");
    b.paused = true, run(150), b.paused = false, run(0.5);
    check(a.v().over && b.v().over && c.v().over, "too long: over for all, nobody waits for ever");

    Game d("Dee"), e("Eve"), f("Fay");
    seatAll({&d, &e, &f});
    run(1), (void)d.match.fight(2, 1, {10.0f, 20.0f, 5.0f}), run(0.3), e.match.answer(true), f.match.answer(true), run(0.3), d.match.startNow();
    check(until([&] { return d.v().phase == Phase::Playing && f.v().phase == Phase::Playing; }, 8), "a fight for three");
    run(4), f.paused = true, e.match.down(1), run(8), d.match.down(2), run(8), e.match.down(1), run(8), f.paused = false, run(0.3);
    const auto kills = [](Game &g, int id) { for (const auto &p : g.v().people) if (p.id == id) return p.kills * 10 + p.deaths; return -1; };
    check(kills(d, 1) == 21 && kills(f, 1) == 21 && kills(f, 2) == 12, "Fay comes back and knows every round");
}

static void nonsense()
{
    std::printf("messages from anybody\n");
    Game a("Ann"), b("Bob");
    seatAll({&a, &b});
    run(1);
    std::srand(20261223);
    const auto noise = [&](int count) {
        for (int i = 0; i < count; ++i)
        {
            sa_net::ModEvent e;
            e.id = 0x10u + static_cast<uint32_t>(std::rand() % 3), e.from = 1, e.to = 0, e.count = static_cast<uint8_t>(std::rand() % 17);
            for (int k = 0; k < e.count; ++k)
            {
                const bool whole = std::rand() % 4 != 0;
                const float f = std::rand() % 9 ? static_cast<float>(std::rand() % 9000 - 4500) : 3e38f;
                if (whole)
                    e.whole = static_cast<uint16_t>(e.whole | 1u << k), e.value[k] = static_cast<uint32_t>(std::rand() % 5 ? std::rand() % 14 : std::rand() * 7);
                else
                    std::memcpy(&e.value[k], &f, 4);
            }
            a.match.receive(e);
            if (i % 50 == 0)
                a.match.tick(), a.v();
        }
    };
    noise(20000);
    check(a.v().phase == Phase::Free || a.v().phase == Phase::Asked, "20000 of them: nothing begins without a yes");
    a.match.answer(false), a.match.leave();
    a.match.race(course()), run(0.3), b.match.answer(true), run(5.6);
    const int id = a.v().id;
    check(until([&] { return a.v().phase == Phase::Playing; }, 6), "a race begins after that");
    sa_net::ModEvent cheat;
    cheat.id = 0x10, cheat.from = 1, cheat.to = 0, cheat.count = 4, cheat.whole = 15;
    cheat.value[0] = 10, cheat.value[1] = static_cast<uint32_t>(id), cheat.value[2] = 9, cheat.value[3] = 10;
    a.match.receive(cheat);
    bool none = true;
    for (const Match::Person &p : a.v().people)
        none = none && p.time < 0;
    check(none, "the finish without the way is not taken");
    noise(5000);
    check(a.v().phase == Phase::Playing && a.v().people.size() == 2, "nonsense in the middle of a race changes nobody's race");
}

// a changed game that asks without end: few answers, few questions on the screen, and the others are heard as before
static void nagging()
{
    std::printf("invitations without end\n");
    Game a("Ann"), b("Bob"), c("Cem");
    seatAll({&a, &b, &c});
    run(1);
    std::vector<sa_net::ModEvent> race, fight; // what a real invitation and its end look like
    for (int k = 0; k < 2; ++k)
    {
        const size_t had = b.inbox.size();
        k ? (void)c.match.fight(1, 1, {10.0f, 20.0f, 5.0f}) : (void)c.match.race(course());
        c.match.giveUp();
        for (size_t i = had; i < b.inbox.size(); ++i)
        {
            sa_net::Message m;
            if (sa_net::decodeMessage(b.inbox[i].second.data(), b.inbox[i].second.size(), m) == sa_net::Decoded::Ok)
                (k ? fight : race).push_back(m.event);
        }
        b.inbox.resize(had);
        a.inbox.clear();
    }
    run(60);
    int asked = 0;
    size_t answers = 0;
    for (int64_t end = g_clock + 120000; g_clock < end; c.inbox.clear())
    {
        for (const auto *kind : {&race, &fight})
            for (int often = 0; often < 5; ++often)
                for (const sa_net::ModEvent &e : *kind)
                {
                    const bool free = b.v().phase != Phase::Asked;
                    b.match.receive(e), asked += free && b.v().phase == Phase::Asked;
                }
        sa_net::ModEvent hello;
        hello.from = 2, hello.to = 1, hello.count = 2, hello.whole = 3, hello.value[0] = 1, hello.value[1] = 1;
        for (uint32_t k = 0; k < 20; ++k)
            hello.id = 0x10u + k % 2, b.match.receive(hello);
        run(0.033);
        answers += c.inbox.size();
    }
    std::printf("       asked %d times, %zu messages back\n", asked, answers);
    check(race.size() > 2 && fight.size() == 2 && asked >= 2 && asked <= 12, "asked and called off for two minutes: a race and a fight a few times each");
    check(answers <= 300, "and few answers");
    b.match.leave(), run(0.3);
    check(a.match.race(course()).empty() && (run(0.4), b.v().phase == Phase::Asked && b.v().owner == 1), "another player is heard as before");
}

static void everyTextNamed()
{
    std::printf("texts\n");
    std::string cpp;
    (void)sa_util::readFile(g_root + "/src/core/net/match.cpp", cpp);
    const std::set<std::string> sanAndreas = {"First to %d kills", "%d minutes", "Pistols", "Mixed weapons", "Heavy weapons", "Fists"}; // its goals and arms (Setup has the game's own)
    const std::regex marked("[^a-zA-Z_][TK]\\(?\"([^\"]*)\"|_tr\\(\"([^\"]*)\"\\)");
    for (const char *file : {"race", "fight", "track", "host"})
    {
        const std::string text = rule(file);
        for (std::sregex_iterator i(text.begin(), text.end(), marked), end; i != end; ++i)
        {
            const std::string s = (*i)[1].matched ? (*i)[1].str() : (*i)[2].str();
            if (!sanAndreas.count(s) && cpp.find("TR_NOOP(\"" + s + "\")") == std::string::npos)
                check(false, std::string(file) + ".lua has a text that match.cpp does not name for the translations: " + s);
        }
    }
    check(cpp.size() > 1000, "read");
}

int main()
{
    races();
    fights();
    paused();
    nonsense();
    nagging();
    everyTextNamed();
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
