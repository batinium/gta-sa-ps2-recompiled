// [bully] The parts of playing together that run without a game, against a player with a changed game: races and fights (core/net/match.h), the question
// "NAME wants to start X" (net/gather.h), the host's world on its way to a guest (games/bully/net_world_block.h) and how each CJ looks (src/game/sa_net_look_wire.h). Messages of the right form with some
// values wrong, twice, out of order, from anybody. The build has the address and undefined behaviour checks on. Run by tools/net_parts_fuzz_check.py;
// the session below them has its own (net_fuzz.cpp).
#include "../../games/bully/net_people_rules.h"
#include "../../games/bully/net_traffic_rules.h"
#include "../../games/bully/net_world_block.h"
#include "../../src/game/sa_net_crowd_rules.h"
#include "../../src/game/sa_net_look_wire.h"
#include "core/net/match.h"
#include "net/gather.h"
#include "test_parts.h"

#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <random>

using namespace sa_net;
using core::net::Match;

static std::mt19937 g_dice;
static unsigned g_reached[2][9]; // how often a match was in each phase: a fight, a race
static uint32_t rollBelow(uint32_t n) { return static_cast<uint32_t>(g_dice() % n); }

// what the build makes of the rules' folder (core.cmake), read here
namespace core::net
{
    extern const RuleFile kRuleFiles[] = TEST_RULE_FILES;
}

static uint32_t odd() // a number at the edge of something
{
    constexpr uint32_t all[] = {0u, 1u, 2u, 7u, 8u, 9u, 255u, 256u, 0x7FFFFFFFu, 0x80000000u, 0xFFFFFFFFu, 0x7F800000u, 0xFF800000u, 0x7FC00000u, 0x3F800000u, 0xBF800000u, 0x501502F9u};
    return rollBelow(3) ? all[rollBelow(std::size(all))] : static_cast<uint32_t>(g_dice());
}
static void damage(ModEvent &e)
{
    for (uint32_t k = rollBelow(3); k > 0 && e.count; --k)
        e.value[rollBelow(e.count)] = odd();
    if (!rollBelow(12))
        e.whole = static_cast<uint16_t>(e.whole ^ 1u << rollBelow(16));
    if (!rollBelow(12))
        e.count = static_cast<uint8_t>(rollBelow(17));
    e.whole = static_cast<uint16_t>(e.whole & ((1u << e.count) - 1u));
}

// ---- races and fights ----
static void playMatches()
{
    int64_t clock = 1000;
    std::vector<ModEvent> sent;
    uint8_t people = 0xFF;
    Match::Host h;
    h.firstEvent = 0x10;
    h.ms = [&] { return clock; };
    const int own = 1 + static_cast<int>(rollBelow(8));
    bool in = true, busy = false;
    h.own = [&] { return in ? own : 0; };
    h.name = [&](int p) { return in && p >= 1 && p <= 8 && people >> (p - 1) & 1 ? "P%s%d" + std::to_string(p) : std::string(); };
    h.place = [&](int p, float &x, float &y) { return x = static_cast<float>(p), y = 5.0f, p % 3 != 0; };
    h.send = [&](ModEvent e) { return e.from = static_cast<uint8_t>(own - 1), must(validEvent(e), "a match sends what no session takes"), sent.push_back(e), rollBelow(20) != 0; };
    h.text = [](const std::string &t) { return t; };
    h.say = [](const std::string &t) { must(t.size() < 400, "a notice without an end"); };
    h.busy = [&] { return busy; };
    Match::Setup s;
    s.vehicles = {{250, "BMX"}, {258, "Racing"}, {265, "Kart"}};
    s.fixed = {{40, 265}, {41, 265}};
    s.goals = {2, 3, 5, 10, 20};
    s.arms = {"Fists", "Snow", "Eggs"};
    Match m(std::move(h), s);
    must(m.error().empty(), "the rules do not load");
    m.connected();

    const auto look = [&] {
        const std::string before = m.error();
        m.tick();
        const Match::View &v = m.view();
        ++g_reached[v.race][static_cast<int>(v.phase)];
        must(m.error() == before, "a match that a message has broken for good");
        must(v.people.size() <= 8, "more than eight in a match");
        for (const Match::Person &p : v.people)
            must(p.id >= 1 && p.id <= 8 && p.slot >= 0 && p.slot <= 8 && p.passed >= 0 && p.passed <= 540 && p.kills >= 0 && p.deaths >= 0 && std::isfinite(p.time), "a person outside the range");
        for (const Match::Point *p : {&v.place, &v.next, &v.behind, &v.after})
            must(std::fabs(p->x) <= 3700.0f && std::fabs(p->y) <= 3700.0f && std::fabs(p->z) <= 1501.0f, "a place outside the map");
        must(std::fabs(v.heading) <= 360.0f && v.laps >= 1 && v.laps <= 9 && v.code >= 0 && v.code <= 999 && v.total <= 540, "a race outside its limits");
        must(v.phase == Match::Phase::Free || !v.race || v.vehicle == 250 || v.vehicle == 258 || v.vehicle == 265, "a vehicle that is not in the list");
        must(v.phase == Match::Phase::Free || v.race || (v.arms >= 1 && v.arms <= 3 && v.rounds >= 2 && v.rounds <= 20), "a fight outside its limits");
        return v;
    };
    // a hostile maker's race: right in itself or not
    const auto message = [&](uint32_t channel, std::initializer_list<uint32_t> v, uint32_t whole, int from, bool harm) {
        ModEvent e;
        e.id = 0x10u + channel, e.from = static_cast<uint8_t>(from), e.count = static_cast<uint8_t>(v.size()), e.whole = static_cast<uint16_t>(whole);
        std::copy(v.begin(), v.end(), e.value);
        if (harm)
            damage(e);
        if (!rollBelow(4)) // in any order, twice
            sent.push_back(e);
        if (in && from != own - 1) // (the session lets nothing through that says it is from this player)
            m.receive(e);
    };
    Match::Course c;
    c.code = rollBelow(2) ? 1 : 41, c.laps = 1 + static_cast<int>(rollBelow(3)), c.heading = 90.0f;
    for (uint32_t i = 0; i < 1 + rollBelow(20); ++i)
        c.points.push_back({static_cast<float>(100 * (i + 1)), 0.0f, 5.0f});
    const int other = (own + static_cast<int>(rollBelow(7))) % 8; // a seat, not this one's
    for (int step = 0; step < 150; ++step)
    {
        clock += rollBelow(4) ? rollBelow(200) : rollBelow(9000);
        const Match::View v = look();
        const uint32_t id = v.id && rollBelow(8) ? static_cast<uint32_t>(v.id) : 77u;
        const int from = v.owner && v.owner != own && rollBelow(4) ? v.owner - 1 : rollBelow(3) ? other : static_cast<int>(rollBelow(8));
        const bool harm = rollBelow(3) == 0;
        switch (rollBelow(22))
        {
        case 0: m.race(c); break;
        case 1: m.fight(1 + static_cast<int>(rollBelow(5)), 1 + static_cast<int>(rollBelow(3)), {1.0f, 2.0f, 3.0f}); break;
        case 2: m.answer(rollBelow(4) != 0); break;
        case 3: m.startNow(); break;
        case 4: m.inPlace(); break;
        case 5: m.passed(); break;
        case 6: m.down(static_cast<int>(rollBelow(9))); break;
        case 7: rollBelow(5) ? void() : m.giveUp(); break;
        case 8: rollBelow(5) ? void() : m.leave(); break;
        case 9: busy = !rollBelow(5); break;
        case 10: m.left(1 + static_cast<int>((static_cast<uint32_t>(own) + rollBelow(7)) % 8u)); break;
        case 11:
            if (!rollBelow(4))
                in ? (in = false, m.disconnected(own)) : (in = true, m.connected());
            break;
        case 12: message(rollBelow(2), {1u, rollBelow(2)}, 3u, from, harm); break;                                      // hi
        case 13: case 14: // a race with one checkpoint: the sum is the sum of rules/track.lua
        {
            const int64_t mod = 2147483647;
            int64_t sum = 1;
            for (const int64_t x : {int64_t{0}, int64_t{0}, int64_t{50}, int64_t{900}, int64_t{1000}, int64_t{0}, int64_t{50}})
                sum = (sum * 31 + x) % mod;
            message(0, {2u, 77u, 1u, 1u + rollBelow(9), static_cast<uint32_t>(sum), rollBelow(2) ? 41u : rollBelow(1200), 0u, 0u, std::bit_cast<uint32_t>(5.0f), std::bit_cast<uint32_t>(90.0f)}, 0x3Fu, from, harm);
            message(0, {3u, 77u, 1u, std::bit_cast<uint32_t>(100.0f), 0u, std::bit_cast<uint32_t>(5.0f)}, 7u, from, rollBelow(5) == 0);
            message(0, {4u, 77u, rollBelow(3) ? 258u : rollBelow(600)}, 7u, from, harm);
            break;
        }
        case 15: message(1, {2u, 77u, 1u + rollBelow(5), 1u + rollBelow(3), 0u, std::bit_cast<uint32_t>(10.0f), std::bit_cast<uint32_t>(20.0f), std::bit_cast<uint32_t>(3.0f)}, 0x1Fu, from, harm); break; // a fight
        case 16: message(v.race ? 0 : 1, {v.race ? 5u : 4u, id, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u}, 0x3FFu, from, harm); break; // lineup
        case 17: message(v.race ? 0 : 1, {v.race ? 7u : 6u, id}, 3u, from, harm); break;                                      // go
        case 18: message(v.race ? 0 : 1, {10u, id, rollBelow(6), rollBelow(30000)}, 0xFu, from, harm); break;                          // passed, enter
        case 19: message(1, {8u, id, rollBelow(6), rollBelow(9)}, 0xFu, from, harm); break;                                            // died
        case 20: message(rollBelow(2), {1u + rollBelow(14), id, odd(), odd(), odd()}, 0x1Fu, from, harm); break;
        case 21:
            if (!sent.empty()) // what somebody sent, again and from somebody else
            {
                ModEvent e = sent[rollBelow(static_cast<uint32_t>(sent.size()))];
                e.from = static_cast<uint8_t>(from), e.to = kToAll;
                damage(e);
                if (in && from != own - 1)
                    m.receive(e);
            }
            break;
        }
        if (sent.size() > 400)
            sent.erase(sent.begin(), sent.begin() + 200);
    }
    // whatever was said: it ends
    for (int i = 0; i < 400; ++i)
    {
        clock += 1000;
        const Match::Phase at = look().phase;
        if (at == Match::Phase::Placing) // the game brings its player there or gives up
            m.inPlace();
        else if (at == Match::Phase::Playing && i >= 300) // a fight goes by hits: only a player ends it
            m.giveUp();
    }
    const Match::Phase end = look().phase;
    must(end == Match::Phase::Free || end == Match::Phase::Over, "a match that never ends");
}

// ---- "NAME wants to start X" ----
static void questions()
{
    Gather g;
    Gather::Players who{};
    for (int p = 0; p < kMaxPlayers; ++p)
        who[p] = rollBelow(3) ? 100u + static_cast<uint32_t>(p) : 0u;
    who[0] = 1;
    double now = 1000, since = 0;
    for (int step = 0; step < 300; ++step)
    {
        now += rollBelow(3000);
        ModEvent e;
        e.from = static_cast<uint8_t>(rollBelow(8)), e.id = 0x20;
        GatherWord w;
        w.kind = static_cast<GatherWord::Kind>(rollBelow(14));
        for (uint32_t &v : w.v)
            v = rollBelow(3) ? rollBelow(4) : odd();
        if (rollBelow(2))
            w.v[0] = g.running();
        const uint8_t from = e.from;
        if (gatherCount(w.kind))
            e = gatherEvent(0x20, kToAll, w), e.from = from;
        damage(e);
        GatherWord out;
        const bool host = rollBelow(4) != 0;
        if (readGather(e, host, out))
        {
            must(e.from < kMaxPlayers && gatherCount(out.kind) > 0, "a word from nobody");
            if (out.kind != GatherWord::Doing)
                must(host ? e.from != 0 : e.from == 0, "a word of the host's from a guest, or the other way round");
            if (out.kind == GatherWord::Over || out.kind == GatherWord::Runs)
                must(out.v[out.kind == GatherWord::Runs ? 5 : 4] < static_cast<uint32_t>(kMaxPlayers), "a seat that is none");
            if (host)
                switch (out.kind)
                {
                case GatherWord::Ask:
                    if (g.start(e.from, {out.v[1], out.v[2]}, who, static_cast<uint8_t>(rollBelow(256)), !rollBelow(5), now) == Gather::Answer::Ok)
                        since = now;
                    break;
                case GatherWord::TakeBack: g.cancel(e.from, out.v[0]); break;
                case GatherWord::Say: g.say(e.from, out.v[0], out.v[1] != 0, who); break;
                case GatherWord::Now: g.startNow(e.from, out.v[0]); break;
                default: break;
                }
        }
        if (!rollBelow(6))
            who[1 + rollBelow(7)] = rollBelow(2) ? 0u : 200u + rollBelow(50);
        const bool asked = g.running() != 0, hostSaid = g.by() == 0 || g.yes() & 1u;
        const Gather::End end = g.look(who, now);
        must(end != Gather::End::Go || (asked && hostSaid), "a guest's question goes on without the host's yes");
        must(!((g.yes() | g.no()) & ~g.asked()) && !(g.yes() & g.no()), "an answer of somebody who was not asked");
        must(!g.running() || now - since < kGatherMs, "a question that never ends");
    }
}

// ---- [sa] the cars and people of the streets ----
static void streetMessages()
{
    using namespace gtasa::net;
    using crowdrules::Act;
    for (int k = 0; k < 200; ++k)
    {
        ModEvent e;
        e.id = 1 + rollBelow(12), e.from = static_cast<uint8_t>(rollBelow(8)), e.came = 1.0 + rollBelow(9000);
        if (rollBelow(2))
            e.id = rollBelow(2) ? keeping::kHurt : keeping::kPush;
        e.count = e.id == keeping::kHurt ? 2 : e.id == keeping::kPush ? 13 : 1, e.whole = e.id == keeping::kHurt ? 3 : 1;
        e.value[0] = rollBelow(300), e.value[1] = rollBelow(3) ? rollBelow(6000) : keeping::kBlownUp;
        if (!rollBelow(3))
            damage(e);
        const crowdrules::Target t{rollBelow(3) != 0, !rollBelow(6), rollBelow(2) != 0, rollBelow(5) ? static_cast<float>(rollBelow(2001)) : std::bit_cast<float>(odd())};
        const bool late = !rollBelow(4);
        const crowdrules::Verdict v = crowdrules::verdictOn(e, t, late);
        must(!t.isMe || v.act == Act::Nothing, "a street message reaches the player");
        must(!t.isMine || v.act == Act::Nothing || v.act == Act::MyCar || !t.isCar, "a street message reaches the car the player sits in");
        must(v.act != Act::MyCar || t.isMine, "a street car taken for the player's");
        if (v.act == Act::MyCar)
        {
            must(v.mine.from == e.from && v.mine.came == e.came && v.mine.count == e.count && v.mine.whole == e.whole, "a hit that lost whose it is, or when");
            must(v.mine.id == keeping::kHit ? v.mine.value[0] == 0 && v.mine.value[1] == e.value[1] && e.value[1] <= keeping::kBlownUp : v.mine.id == keeping::kPush && v.mine.value[0] == crowdrules::kPlayersCar, "a hit that is another one now");
        }
        if (v.act == Act::Health)
            must(v.health >= 1.0f && v.health <= std::max(1.0f, t.health), "a health that no blow leaves");
        must(!late || v.act == Act::Nothing || v.act == Act::WreckQuietly || v.act == Act::GiveAway || v.act == Act::MyCar, "an old blow that still hurts");
    }
    // an owner who says another model each time: copies are made of `most` kinds at once, whatever is said
    const size_t most = 1 + rollBelow(48);
    std::vector<crowdrules::Shown> made;
    for (int k = 0; k < 400; ++k)
    {
        const int model = 1 + static_cast<int>(rollBelow(611));
        if (made.size() < 150 && crowdrules::roomForKind(model, made, most))
            made.push_back({static_cast<uint16_t>(model), 0, true});
        else if (const int driver = 1 + static_cast<int>(rollBelow(300)); !made.empty() && crowdrules::roomForKind(driver, made, most))
            made[rollBelow(static_cast<uint32_t>(made.size()))].driver = static_cast<uint16_t>(driver);
        if (!made.empty() && !rollBelow(5))
            made.erase(made.begin() + rollBelow(static_cast<uint32_t>(made.size())));
        std::vector<int> kinds;
        for (const crowdrules::Shown &s : made)
            for (const int m : {static_cast<int>(s.model), static_cast<int>(s.driver)})
                if (m)
                    kinds.push_back(m);
        std::sort(kinds.begin(), kinds.end());
        must(static_cast<size_t>(std::unique(kinds.begin(), kinds.end()) - kinds.begin()) <= most, "copies of too many kinds");
    }
}

// ---- the host's world ----
static void worlds()
{
    using namespace bully::networld;
    World w;
    w.chapter = static_cast<uint8_t>(rollBelow(6)), w.days = rollBelow(100001);
    std::vector<uint32_t> names;
    for (uint32_t i = rollBelow(501); i > 0; --i)
        names.push_back(rollBelow(3) ? static_cast<uint32_t>(g_dice()) : rollBelow(5)), w.missions.push_back({names.back(), static_cast<uint16_t>(rollBelow(10000)), static_cast<uint16_t>(rollBelow(10000)), static_cast<uint8_t>(rollBelow(64) << 1)});
    for (uint32_t i = rollBelow(401); i > 0; --i)
        w.doors.push_back({static_cast<uint32_t>(g_dice()), static_cast<uint8_t>(rollBelow(8))});
    std::string bytes = encode(w);
    World back;
    must(decode(bytes, back) && back == w, "a world does not arrive as it left");
    if (rollBelow(4)) // a changed game: other bytes, with the right sum
    {
        for (uint32_t k = 1 + rollBelow(6); k > 0; --k)
            bytes[4 + rollBelow(static_cast<uint32_t>(bytes.size()) - 4)] = static_cast<char>(odd());
        if (!rollBelow(4))
            bytes.resize(5 + rollBelow(static_cast<uint32_t>(kMostBytes) + 50));
        bully::networld::detail::put(bytes, 0, bully::networld::detail::sum(bytes, 4));
    }
    Pieces in;
    std::string own(kBlockSize, '\0');
    bully::networld::detail::put(own, 4, kBlockVersion), bully::networld::detail::put(own, 8, kBlockSize), bully::networld::detail::put(own, 0, blockSum(own));
    must(goodBlock(own), "an empty block is a good one");
    bool whole = false;
    const size_t pieces = pieceCount(bytes);
    for (size_t round = 0; round < 3 && !whole; ++round)
        for (size_t i = 0; i < pieces; ++i)
        {
            uint32_t v[kPieceWords + 2];
            piece(bytes, 1u, round ? i : rollBelow(static_cast<uint32_t>(pieces)), v);
            if (!rollBelow(200))
                v[rollBelow(2)] = odd();
            if (!in.take(v, rollBelow(300) ? kPieceWords + 2 : rollBelow(17)))
                continue;
            whole = true;
            must(in.data.size() == in.bytes && in.bytes <= kMostBytes, "a world that is too long");
            if (!decode(in.data, back))
                continue;
            must(back.chapter < kChapters && back.missions.size() <= kMostMissions && back.doors.size() <= kMostDoors && back.words[kChores] == 0, "a world outside its limits");
            if (!rollBelow(3))
                std::shuffle(names.begin(), names.end(), g_dice);
            const std::string block = putWorld(back, own, names);
            World again;
            must(block.size() == kBlockSize && goodBlock(block) && readWorld(block, names, again), "a lent world that is no good block");
        }
}

// ---- the people of the street (games/bully/net_people.cpp) ----
static void people()
{
    namespace rules = bully::netpeople::rules;
    // what is told arrives as it left, and nothing that is believed is outside its limits
    const rules::Told t{.id = 1u + rollBelow(0xFFFFu), .nth = rollBelow(256), .move = odd(), .foe = static_cast<int>(rollBelow(9)) - 1, .gone = !rollBelow(9), .weapon = rollBelow(2) ? 0 : 248 + static_cast<int>(rollBelow(264)), .model = 1 + static_cast<int>(rollBelow(247)), .full = static_cast<int>(rollBelow(2048))};
    uint32_t words[rules::kWordsEach];
    rules::pack(t, words);
    rules::Told back;
    must(rules::unpack(words, back) && back == t, "a person of the street does not arrive as he left");
    words[rollBelow(3)] = odd();
    if (rules::unpack(words, back))
        must(back.id > 0 && back.foe >= -1 && back.foe < kMaxPlayers && back.model > 0 && back.model < 248 && (!back.weapon || (back.weapon >= 248 && back.weapon < 512)), "a person outside the limits");
    ModEvent e;
    e.id = rules::First + rollBelow(rules::Last - rules::First + 1), e.from = static_cast<uint8_t>(rollBelow(10)), e.count = static_cast<uint8_t>(rollBelow(17));
    for (uint32_t &v : e.value)
        v = odd();
    e.whole = static_cast<uint16_t>(rollBelow(2) ? (1u << e.count) - 1u : odd());
    if (rules::good(e))
    {
        must(e.from < kMaxPlayers && e.count > 0 && e.count <= 16, "a wrong message is believed");
        if (e.id == rules::Give)
            must(e.real(2) >= 1.0f && e.real(2) <= 2000.0f && e.real(3) >= 1.0f && e.real(3) <= 2000.0f, "a health that is none");
    }
    // of any crowd of players each has one who makes the people, and he makes them himself
    std::array<rules::Player, kMaxPlayers> all;
    for (rules::Player &p : all)
        p = {rollBelow(4) != 0, true, static_cast<int>(rollBelow(2)), static_cast<float>(rollBelow(300)), 0.0f};
    for (int round = 0; round < kMaxPlayers + 1; ++round) // each hears what the others decided
        for (int p = 0; p < kMaxPlayers; ++p)
            all[static_cast<size_t>(p)].makes = rules::makerFor(all, p, p) == p;
    for (int p = 0; p < kMaxPlayers; ++p)
    {
        const int maker = rules::makerFor(all, p, p);
        must(maker == p || (maker < p && all[static_cast<size_t>(maker)].makes && rules::makerFor(all, maker, maker) == maker), "nobody makes the people");
    }
    // who stands long and then walks does not glide, however the line is
    rules::Line line;
    PlayerState s, shown;
    s.quat[3] = 1.0f;
    double now = 1000.0;
    line.push(s, now);
    for (int i = 0; i < 40; ++i)
    {
        now += 16.0;
        line.sample(now, shown);
    }
    s.time += 1000, s.pos[0] = 0.2f, s.vel[0] = 2.0f, now += 360.0;
    must(line.push(s, now) && !line.push(s, now), "a place that came twice");
    must(line.sample(now, shown) && shown.pos[0] > -0.01f && shown.pos[0] < 0.7f, "a jump at the first step");
}

// ---- its cars and bicycles (games/bully/net_traffic.cpp) ----
static void traffic()
{
    namespace rules = bully::nettraffic::rules;
    rules::Told t{.id = 1u + rollBelow(0xFFFFu), .model = 248 + static_cast<int>(rollBelow(26)), .parked = !rollBelow(3), .gone = !rollBelow(9), .engine = !rollBelow(2)};
    if (!t.parked)
        for (uint16_t &who : t.who)
            who = static_cast<uint16_t>(rollBelow(2) ? odd() : 0u);
    t.mission = !t.empty() && !rollBelow(3);
    uint32_t words[rules::kWordsEach];
    rules::pack(t, words);
    rules::Told back;
    must(rules::unpack(words, back) && back == t, "a vehicle of the street does not arrive as it left");
    words[rollBelow(3)] = odd();
    if (rules::unpack(words, back))
        must(back.id > 0 && rules::isModel(back.model) && !(back.parked && !back.empty()) && !(back.mission && back.empty()), "a vehicle outside the limits");
    ModEvent e;
    e.id = rules::First + rollBelow(rules::Last - rules::First + 1), e.from = static_cast<uint8_t>(rollBelow(10)), e.count = static_cast<uint8_t>(rollBelow(17));
    for (uint32_t &v : e.value)
        v = rollBelow(2) ? rollBelow(9) : odd();
    e.whole = static_cast<uint16_t>(rollBelow(2) ? (1u << e.count) - 1u : odd());
    if (rules::good(e))
    {
        must(e.from < kMaxPlayers && e.count > 0 && e.count <= rules::kWordsEach * rules::kInOne, "a wrong message is believed");
        if (e.id == rules::Took)
            must(e.value[0] < kMaxPlayers && e.value[0] != e.from && e.value[1] > 0 && e.value[1] <= 0xFFFFu, "a vehicle of nobody is taken");
    }
}

// ---- [sa] how each player's CJ looks ----
static void lookFuzz()
{
    using namespace gtasa::net::lookwire;
    Shelf shelf;
    for (int p = 0; p < kParts; ++p)
        for (uint32_t k = 0; k < 1 + rollBelow(6); ++k)
            shelf.add(p, odd(), odd(), alwaysWorn(p) && k == 0);
    Book book;
    book.begin(static_cast<uint16_t>(g_dice()));
    double now = 0;
    size_t sent = 0;
    for (int step = 0; step < 120; ++step)
    {
        now += rollBelow(3000);
        if (!rollBelow(3))
            book.players(static_cast<uint8_t>(g_dice()), static_cast<int>(rollBelow(9)) - 1, now);
        Look l;
        l.fat = static_cast<uint16_t>(odd()), l.muscle = static_cast<uint16_t>(odd());
        for (uint32_t &piece : l.piece)
            piece = odd();
        ModEvent e = writeLook(l, odd());
        must(e.count == 16 && e.whole == 0xFFFF, "a look of its own that is not a look");
        if (rollBelow(4) == 0)
            e.id = kEventLookAsk, e.count = 1, e.whole = 1, std::fill(e.value + 1, e.value + 16, 0u);
        if (rollBelow(2))
            damage(e);
        e.from = static_cast<uint8_t>(rollBelow(2) ? rollBelow(8) : odd());
        book.receive(e, now);
        book.mine(l, now);
        if (!rollBelow(9))
            book.unsure(now);
        book.send(now, [&](ModEvent m) { return m.from = static_cast<uint8_t>((m.to + 1) % 8), must(validEvent(m), "a look that no session takes"), ++sent, rollBelow(3) != 0; });
        for (int p = -1; p < 9; ++p)
            if (const Look *his = book.of(p))
            {
                must(his->fat <= kMostBuild && his->muscle <= kMostBuild, "a build outside the range");
                uint32_t shapes[kModelKeys], textures[kParts];
                const Look known = shelf.known(*his);
                must(known == shelf.known(known), "a known look that is not known");
                shelf.keys(*his, shapes, textures);
                for (int part = 0; part < kParts; ++part)
                {
                    const auto &all = shelf.part[static_cast<size_t>(part)];
                    must((!textures[part] && !shelf.plain[static_cast<size_t>(part)].code) || std::any_of(all.begin(), all.end(), [&](const Shelf::Piece &one) { return one.texture == textures[part] && (kShapeOf[part] < 0 || one.shape == shapes[kShapeOf[part]]); }),
                         "a piece this game does not have");
                }
            }
    }
    must(sent <= 120 * 14, "more messages than players");
}

int main(int argc, char **argv) // SECONDS [SEED]
{
    const double seconds = argc > 1 ? std::atof(argv[1]) : 60.0;
    const unsigned first = argc > 2 ? static_cast<unsigned>(std::atoi(argv[2])) : 1u;
    if (!std::freopen("/dev/null", "w", stdout))
        return 2;
    const auto begin = std::chrono::steady_clock::now();
    unsigned runs = 0;
    for (; std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count() < seconds; ++runs)
    {
        g_dice.seed(g_seed = first + runs); // this number alone plays it again: 0.001 SEED
        playMatches(), questions(), streetMessages(), worlds(), people(), traffic(), lookFuzz();
    }
    for (const auto &one : g_reached)
        for (int phase = 1; phase < 9; ++phase)
            must(one[phase] || runs < 500, "a part of a match that these messages do not reach");
    std::fprintf(stderr, "%u rounds from seed %u: nothing broken\n", runs, first);
    return 0;
}
