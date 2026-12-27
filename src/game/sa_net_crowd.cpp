// [sa] See sa_net_crowd.h.
#include "game/sa_net_crowd.h"

#include "game/sa_net_boom.h"
#include "game/sa_net_crowd_rules.h"
#include "game/sa_net_keep.h"
#include "game/sa_net_world.h"
#include "net/interp.h"
#include "util/clock.h"
#include "util/env.h"
#include "util/seldom.h"
#include "util/strfmt.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <functional>
#include <unordered_map>
#include <unordered_set>

namespace gtasa::net::crowd
{
    namespace
    {
        using namespace world;
        using sa_net::CrowdOne;
        using sa_net::ModEvent;
        using sa_net::PlayerState;
        using sa_str::fmt;

        constexpr float kShareWithin = 80.0f, kShareUntil = 110.0f; // metres between players who have one traffic
        constexpr float kTellWithin = 170.0f, kShowWithin = 180.0f; // of a car or person from another player / from this one
        constexpr size_t kTellMost = 2 * sa_net::kCrowdMax;
        constexpr double kTellEveryMs = 66.0, kForgetMs = 1000.0;
        constexpr int kMakingMost = 3; // at once
        constexpr size_t kModelsMost = 48;
        constexpr size_t kKnownMost = 300; // of one player: a game tells of kTellMost at a time, a changed one of 65536
        // A pool that is full ends the game, and several players who are near but each have a traffic of their own fill it. Copies leave some
        // slots free for the other players and what this player makes, a few less than the game's generators do (sa_population.cpp), so they get in
        // beside a full street of this game's own. With less than kAmple left above that only the nearer ones are made.
        constexpr int kFreePeople = 12, kFreeCars = 9, kAmple = 30;
        constexpr float kShowLeast = 60.0f;
        // With five players or more there is also a limit on all people and cars of this game together: in the first seconds after joining up to
        // eight crowds stand in one street. The nearest copies have the room; up to four players never need this.
        constexpr int kManyPlayers = 5, kMostPeople = 100, kMostCars = 90;
        constexpr float kNearerBy = 25.0f; // metres a waiting one has to be nearer than the farthest copy to take its place
        int g_roomPeople = 0, g_roomCars = 0; // as of this frame, less what was begun since

        // a car or person of another game
        struct Copy
        {
            sa_net::Interpolator way;
            CrowdOne is; // the newest
            double heard = 0, nextTry = 0, nextHurt = 0, deadAt = 0;
            uint32_t seq = 0;
            int32_t ped = 0, car = 0; // the person, or the one at the wheel
            bool busy = false, made = false, dead = false;
            crowdrules::Shown shown; // what it is made of, or is being made of
            float written = 0, owed = 0; // the health given to it, and what it lost here since the last event
            Gait gait;
            touch::Soft soft;
        };
        std::unordered_map<uint32_t, Copy> g_copies;     // by owner << 16 | the owner's number
        std::unordered_map<uint32_t, double> g_gone;     // taken over here: until when the owner's old news of it are ignored
        struct Adopted
        {
            int32_t ped, car;
            double until;
        };
        std::vector<Adopted> g_adopted; // ours now: the game's own care of them begins a little later
        struct Mine
        {
            uint16_t id;
            uint32_t round;
        };
        std::unordered_map<uint32_t, Mine> g_mine; // this game's, by script handle (a car's with the top bit)
        constexpr uint32_t kCarBit = 0x80000000u;
        // Cars and people here that stand for another game's. A deleted one stays in the game for a moment after its copy or ghost is
        // forgotten; told to the others as this game's own in that moment, each of them would copy the copy, and so on.
        std::unordered_set<int32_t> g_foreignPeds, g_foreignCars;
        uint32_t g_world = 0, g_round = 0;
        uint16_t g_nextId = 1;
        int g_making = 0;
        size_t g_told = 0;
        double g_nextTell = 0;
        std::atomic<bool> g_makesOwn{true}, g_empty{false};
        std::array<int32_t, 8> g_drove{}; // the cars this player drove last: theirs, also when they got out

        // ---- who fills the streets ----
        void chooseOwner(const Around &at)
        {
            static int with = -1; // whose traffic this game shares
            bool leads[sa_net::kMaxPlayers] = {};
            const auto where = [&](int p) { return p == at.own ? &at.me : &at.others[p]; };
            const auto near = [&](int p, int q, float within) { return where(p)->area == where(q)->area && metresApart(where(p)->pos, where(q)->pos) < within; };
            int now = -1;
            for (int p = 0; at.connected && p <= at.own; ++p)
            {
                if (p != at.own && (!at.seen[p] || at.others[p].flags & (PlayerState::Paused | PlayerState::NoStreets))) // a game that stands still makes nobody, nor does one in a race
                    continue;
                leads[p] = true;
                for (int q = 0; q < p && leads[p]; ++q)
                    if (leads[q] && near(p, q, p == at.own && q == with ? kShareUntil : kShareWithin))
                    {
                        leads[p] = false;
                        if (p == at.own)
                            now = q;
                    }
            }
            with = now;
            g_makesOwn = with < 0 && !g_empty;
        }
        // a race: what the game made for the streets goes. Not what a script or a mission made, no player's car, nothing of another game
        void sweep(double now)
        {
            const uint32_t me = rd32(a::kPlayersPed), mine = vehicleOf(me);
            if (mine && rd32(mine + n::kVehDriver) == me)
                if (const int32_t h = scriptHandleOf(a::kVehPoolPtr, a::kVehPoolStride, mine); g_drove[0] != h)
                {
                    const auto at = std::find(g_drove.begin(), g_drove.end() - 1, h);
                    std::rotate(g_drove.begin(), at, at + 1);
                    g_drove[0] = h;
                }
            static double next = 0;
            if (!g_empty || (now < next && next < now + 1000.0))
                return;
            next = now + 100.0;
            int room = 12; // commands at once
            eachOf(a::kVehPoolPtr, a::kVehPoolStride, [&](uint32_t car, int32_t h) {
                if (room <= 0 || car == mine || std::find(g_drove.begin(), g_drove.end(), h) != g_drove.end() || g_foreignCars.count(h) || !plainVehicle(static_cast<int>(sa_guest::rd16(car + a::kEntModelIndex))))
                    return;
                if (const uint8_t by = sa_guest::rd8(car + a::kVehMadeBy); by != 1 && by != 3)
                    return;
                int32_t inside[9] = {};
                for (uint32_t s = 0; s < 9; ++s)
                    if (const uint32_t who = rd32(car + n::kVehDriver + 4 * s); sa_guest::inRam(who, n::kPedPoolStride))
                        if (inside[s] = scriptHandleOf(a::kPedPoolPtr, n::kPedPoolStride, who); who == me || g_foreignPeds.count(inside[s]) || sa_guest::rd8(who + a::kPedMadeBy) != 1)
                            return;
                for (const int32_t who : inside)
                    if (who && !tryRun(kDeleteChar, {i(who)}))
                        return void(room = 0);
                room -= tryRun(kDeleteCar, {i(h)}) ? 2 : room;
            });
            eachOf(a::kPedPoolPtr, n::kPedPoolStride, [&](uint32_t ped, int32_t h) {
                if (room > 0 && ped != me && !vehicleOf(ped) && !g_foreignPeds.count(h) && sa_guest::rd8(ped + a::kPedMadeBy) == 1)
                    room -= tryRun(kDeleteChar, {i(h)}) ? 1 : room;
            });
        }

        // ---- telling the others ----
        uint16_t numberFor(uint32_t key)
        {
            auto [it, fresh] = g_mine.try_emplace(key, Mine{g_nextId, g_round});
            if (fresh && ++g_nextId == 0)
                g_nextId = 1;
            it->second.round = g_round;
            return it->second.id;
        }
        void describeState(CrowdOne &e, uint32_t entity, float health)
        {
            // a car without health burns for some seconds before it blows up: the copies wait for that
            const uint8_t kind = sa_guest::rd8(entity + n::kEntType);
            const bool isCar = (kind & n::kEntTypeMask) == n::kEntVehicle, dead = isCar ? (kind & n::kEntStateMask) == n::kEntWrecked || boom::wreckedQuietly(entity) : !(health > 0.0f);
            e.health = static_cast<uint16_t>(std::clamp(health, isCar && !dead ? 1.0f : 0.0f, 2000.0f));
            if (dead)
                e.flags |= CrowdOne::Dead;
            readVec(entity + n::kMoveSpeed, e.vel);
            for (float &v : e.vel)
                v = std::clamp(v * kSpeedUnit, -100.0f, 100.0f);
        }
        void markForeign(const Around &at)
        {
            for (size_t k = 0; k < at.ghostCount; ++k)
                (k % 2 ? g_foreignCars : g_foreignPeds).insert(at.ghosts[k]);
            for (const auto &[key, c] : g_copies)
                g_foreignPeds.insert(c.ped), g_foreignCars.insert(c.car);
            std::erase_if(g_foreignPeds, [](int32_t h) { return !pedOf(h); });
            std::erase_if(g_foreignCars, [](int32_t h) { return !carOf(h); });
        }
        void tellOthers(const Around &at, std::vector<CrowdOne> &send)
        {
            g_nextTell = at.now + kTellEveryMs;
            ++g_round;
            const uint32_t me = rd32(a::kPlayersPed), myCar = rd32(me + n::kPedFlags) & n::kPedInVehicle ? rd32(me + n::kPedVehicle) : 0;
            struct Near
            {
                float away;
                uint32_t entity;
                int32_t handle;
                bool car;
            };
            std::vector<Near> near;
            const auto consider = [&](uint32_t entity, int32_t handle, bool car) {
                if (!sa_guest::inRam(rd32(entity + n::kEntMatrix), 0x40u))
                    return;
                float pos[3], best = kTellWithin;
                entityPosition(entity, pos);
                for (int p = 0; p < sa_net::kMaxPlayers; ++p)
                    if (p != at.own && at.seen[p] && at.others[p].area == at.me.area)
                        best = std::min(best, metresApart(pos, at.others[p].pos));
                if (best < kTellWithin)
                    near.push_back({best, entity, handle, car});
            };
            eachOf(a::kPedPoolPtr, n::kPedPoolStride, [&](uint32_t ped, int32_t h) {
                if (ped != me && !(rd32(ped + n::kPedFlags) & n::kPedInVehicle) && knownPerson(static_cast<int>(sa_guest::rd16(ped + a::kEntModelIndex))) && !g_foreignPeds.count(h))
                    consider(ped, h, false);
            });
            eachOf(a::kVehPoolPtr, a::kVehPoolStride, [&](uint32_t car, int32_t h) {
                if (car != myCar && plainVehicle(static_cast<int>(sa_guest::rd16(car + a::kEntModelIndex))) && !g_foreignCars.count(h))
                    consider(car, h, true);
            });
            const size_t count = std::min(near.size(), kTellMost);
            std::partial_sort(near.begin(), near.begin() + static_cast<std::ptrdiff_t>(count), near.end(), [](const Near &x, const Near &y) { return x.away < y.away; });
            near.resize(count);
            for (const Near &w : near)
            {
                CrowdOne e;
                e.id = numberFor(static_cast<uint32_t>(w.handle) | (w.car ? kCarBit : 0));
                e.model = static_cast<uint16_t>(sa_guest::rd16(w.entity + a::kEntModelIndex));
                if (w.car)
                {
                    e.flags = CrowdOne::Car;
                    readPose(w.entity, e.pos, e.quat);
                    e.colour[0] = static_cast<uint8_t>(sa_guest::rd8(w.entity + a::kVehColours)), e.colour[1] = static_cast<uint8_t>(sa_guest::rd8(w.entity + a::kVehColours + 1));
                    if (const uint32_t d = rd32(w.entity + n::kVehDriver); sa_guest::inRam(d, n::kPedPoolStride) && rdf(d + n::kPedHealth) > 0.0f)
                        if (const int m = static_cast<int>(sa_guest::rd16(d + a::kEntModelIndex)); knownPerson(m))
                            e.driver = static_cast<uint16_t>(m);
                    describeState(e, w.entity, rdf(w.entity + n::kVehHealth));
                }
                else
                {
                    const float half = facingOf(w.entity) * 0.5f;
                    entityPosition(w.entity, e.pos);
                    e.quat[2] = std::sin(half), e.quat[3] = std::cos(half);
                    describeState(e, w.entity, rdf(w.entity + n::kPedHealth));
                }
                send.push_back(e);
            }
            g_told = send.size();
            for (auto it = g_mine.begin(); it != g_mine.end();) // the far ones keep their number for a while
                it = g_round - it->second.round > 300 ? g_mine.erase(it) : std::next(it);
        }

        // ---- what the others did to this game's ----
        void obey(const ModEvent &e, const Around &at)
        {
            if (e.count < 1 || e.from >= sa_net::kMaxPlayers || !at.seen[e.from])
                return;
            const auto it = std::find_if(g_mine.begin(), g_mine.end(), [&](const auto &m) { return m.second.id == e.value[0]; });
            if (it == g_mine.end())
                return;
            const bool isCar = it->first & kCarBit;
            const int32_t handle = static_cast<int32_t>(it->first & ~kCarBit);
            const uint32_t entity = isCar ? carOf(handle) : pedOf(handle), me = rd32(a::kPlayersPed);
            float pos[3];
            entityPosition(entity, pos);
            const bool late = keeping::isLate(e, at.now); // it came during a pause: whoever took the car may be far away with it by now
            if (!entity || (!late && metresApart(pos, at.others[e.from].pos) > 2 * kTellWithin))
                return;
            const bool mine = isCar && rd32(me + n::kPedFlags) & n::kPedInVehicle && rd32(me + n::kPedVehicle) == entity;
            const crowdrules::Verdict v = crowdrules::verdictOn(e, {isCar, entity == me, mine && (guards() || e.id == kEventTaken), rdf(entity + (isCar ? n::kVehHealth : n::kPedHealth))}, late);
            using crowdrules::Act;
            if (isCar && at.spares && at.spares[e.from] && (v.act == Act::BlowUp || v.act == Act::Health))
                boom::spare(entity, at.now);
            switch (v.act)
            {
            case Act::Nothing: return;
            case Act::MyCar:
                if (at.aboutMyCar)
                    at.aboutMyCar->push_back(v.mine);
                return;
            case Act::Push:
                if (touch::Push push; touch::readPush(e, push) && touch::give(entity, push, false, at.now))
                    at.passing[e.from].until = at.now + kPassMs;
                return;
            case Act::BlowUp: return boom::tooMany(e.from, at.now) ? void() : run(kExplodeCar, {i(handle)});
            case Act::WreckQuietly: return boom::wreckQuietly(handle, at.now);
            case Act::Kill: return killPerson(handle);
            case Act::Health: return isCar ? wrf(entity + n::kVehHealth, v.health) : run(kCharHealth, {i(handle), i(static_cast<int32_t>(v.health))});
            case Act::GiveAway:
                // the other player sits in it now: theirs. Whoever sat in it here goes with it.
                for (uint32_t s = 0; s < 9; ++s)
                    if (const int32_t who = scriptHandleOf(a::kPedPoolPtr, n::kPedPoolStride, rd32(entity + n::kVehDriver + 4 * s)))
                        run(kDeleteChar, {i(who)});
                run(kDeleteCar, {i(handle)});
                g_mine.erase(it);
                return;
            }
        }

        // ---- the copies ----
        // false: the game's command list is full (many go at once when a session ends), ask again next frame
        bool takeOut(Copy &c)
        {
            if (pedOf(c.ped) && !tryRun(kDeleteChar, {i(c.ped)}))
                return false;
            c.ped = 0;
            if (carOf(c.car) && !tryRun(kDeleteCar, {i(c.car)}))
                return false;
            c.car = 0, c.made = false, c.shown = {};
            return true;
        }
        void copyStep(uint32_t key, uint16_t op, std::vector<Arg> args, std::function<void(Copy &, const script::Result &)> next)
        {
            const uint32_t world = g_world;
            ++g_making;
            g_copies[key].busy = true;
            const bool queued = script::call(op, std::move(args), [key, op, world, next](const script::Result &r) {
                if (world != g_world)
                    return;
                --g_making;
                const auto it = g_copies.find(key); // a busy one is never erased
                if (it == g_copies.end())
                    return;
                it->second.busy = false;
                if (!r.ok)
                {
                    it->second.nextTry += 3000.0;
                    static sa_util::Seldom log[sa_net::kMaxPlayers]; // another player's game can bring this about as often as it likes
                    if (std::string more; log[(key >> 16) % sa_net::kMaxPlayers].say(sa_clock::nowMsF(), more))
                        std::fprintf(stderr, "[net] a copy of player %u's street, command %04X: %s%s\n", key >> 16, op, r.error.c_str(), more.c_str());
                    return;
                }
                next(it->second, r);
            });
            if (!queued)
                --g_making, g_copies[key].busy = false;
        }
        // how many more copies may be made; below 0: too many are there
        int roomIn(uint32_t poolPtr, int keepFree, int most, bool many)
        {
            const uint32_t pool = rd32(poolPtr), flags = rd32(pool + 4), size = std::min(rd32(pool + 8), 2000u);
            int n = 0;
            for (uint32_t s = 0; s < size; ++s)
                n += sa_guest::rd8(flags + s) >> 7 & 1;
            return many ? std::min(n - keepFree, most - (static_cast<int>(size) - n)) : n - keepFree;
        }
        // many players and no room: the farthest copy goes when there are too many, or for one that waits much nearer
        void giveWay(const Around &at, bool cars)
        {
            Copy *far = nullptr;
            float farthest = 0, nearest = kShowWithin;
            for (auto &[key, c] : g_copies)
            {
                const bool isCar = c.is.flags & CrowdOne::Car;
                const float away = metresApart(c.is.pos, at.me.pos);
                if (c.made && !c.busy && !c.dead && isCar == cars && away > farthest)
                    far = &c, farthest = away;
                else if (!c.made && !(c.is.flags & CrowdOne::Dead) && (isCar == cars || (isCar && c.is.driver)))
                    nearest = std::min(nearest, away);
            }
            if (far && ((cars ? g_roomCars : g_roomPeople) < 0 || nearest + kNearerBy < farthest) && takeOut(*far))
                far->nextTry = at.now + 1000.0;
        }
        // how near a car or person has to be for a new copy of it; 0: none is made
        float reachFor(const CrowdOne &e)
        {
            const int room = e.flags & CrowdOne::Car ? (e.driver ? std::min(g_roomCars, g_roomPeople) : g_roomCars) : g_roomPeople;
            return room <= 0 ? 0.0f : room >= kAmple ? kShowWithin : kShowLeast + (kShowWithin - kShowLeast) * static_cast<float>(room) / kAmple;
        }
        bool roomForModel(int model)
        {
            std::vector<crowdrules::Shown> made;
            for (const auto &[key, c] : g_copies)
                if (c.made || c.busy)
                    made.push_back(c.busy || pedOf(c.ped) ? c.shown : crowdrules::Shown{c.shown.model, 0, c.shown.car});
            return crowdrules::roomForKind(model, made, kModelsMost);
        }
        void makeCopy(uint32_t key, Copy &c, const PlayerState &s, double now)
        {
            if (now < c.nextTry || g_making >= kMakingMost || c.is.flags & CrowdOne::Dead)
                return;
            c.nextTry = now + 150.0;
            const CrowdOne e = c.is;
            --(e.flags & CrowdOne::Car ? g_roomCars : g_roomPeople);
            if (!roomForModel(e.model) || !askForModel(e.model))
                return;
            c.shown = {e.model, 0, (e.flags & CrowdOne::Car) != 0};
            copyStep(key, kModelLoaded, {i(e.model)}, [key, e, s](Copy &, const script::Result &r) {
                if (r.cond != 1)
                    return;
                if (!(e.flags & CrowdOne::Car))
                    return copyStep(key, kCreateChar, {i(kPedTypeCivilian), i(e.model), f(s.pos[0]), f(s.pos[1]), f(s.pos[2]), Arg::out()}, [e](Copy &c2, const script::Result &r2) {
                        c2.ped = r2.out[0].asInt(), c2.made = true, c2.written = 0, c2.gait = {};
                        modelUsed(e.model);
                    });
                copyStep(key, kCreateCar, {i(e.model), f(s.pos[0]), f(s.pos[1]), f(s.pos[2]), Arg::out()}, [e](Copy &c2, const script::Result &r2) {
                    c2.car = r2.out[0].asInt(), c2.made = true, c2.written = 0;
                    run(kCarColour, {i(c2.car), paintOf(e.colour[0]), paintOf(e.colour[1])});
                    modelUsed(e.model);
                });
            });
        }
        // somebody at the wheel, once the model is there
        void seatDriver(uint32_t key, Copy &c, double now)
        {
            if (!c.is.driver || pedOf(c.ped) || now < c.nextTry || g_making >= kMakingMost || g_roomPeople <= 0)
                return;
            c.nextTry = now + 150.0;
            --g_roomPeople;
            const int model = c.is.driver;
            if (!roomForModel(model) || !askForModel(model))
                return;
            c.shown.driver = c.is.driver;
            copyStep(key, kModelLoaded, {i(model)}, [key, model](Copy &c2, const script::Result &r) {
                if (r.cond == 1 && carOf(c2.car))
                    copyStep(key, kCreateCharInCar, {i(c2.car), i(kPedTypeCivilian), i(model), Arg::out()}, [model](Copy &c3, const script::Result &r2) {
                        c3.ped = r2.out[0].asInt();
                        modelUsed(model);
                    });
            });
        }
        // its owner sits in it: the car that player is shown in is this one
        bool drivenByOwner(uint32_t key, Copy &c, const Around &at)
        {
            PlayerState s;
            const size_t k = 2 * (key >> 16) + 1;
            const uint32_t theirs = c.is.flags & CrowdOne::Car && k < at.ghostCount ? carOf(at.ghosts[k]) : 0;
            if (!theirs || sa_guest::rd16(theirs + a::kEntModelIndex) != c.is.model || !c.way.sample(at.now, s))
                return false;
            float pos[3];
            entityPosition(theirs, pos);
            return metresApart(pos, s.pos) < 2.0f; // two cars never stand that close
        }
        void showCopy(uint32_t key, Copy &c, const Around &at, std::vector<ModEvent> &out)
        {
            PlayerState s;
            if (c.busy || !c.way.sample(at.now, s))
                return;
            const bool isCar = c.is.flags & CrowdOne::Car, dead = c.is.flags & CrowdOne::Dead;
            const bool near = metresApart(s.pos, at.me.pos) < kShowWithin;
            const uint32_t entity = isCar ? carOf(c.car) : pedOf(c.ped);
            if (c.made && (!near || !entity) && !takeOut(c))
                return;
            if (!c.made)
            {
                c.dead = false;
                if (near && metresApart(s.pos, at.me.pos) < reachFor(c.is))
                    makeCopy(key, c, s, at.now);
                return;
            }
            const uint32_t healthAt = entity + (isCar ? n::kVehHealth : n::kPedHealth);
            const float health = rdf(healthAt);
            if (c.written > 0 && !c.dead && health < c.written - 0.5f) // hurt here: the owner decides what comes of it
                c.owed += isCar && !(health > 0.0f) ? static_cast<float>(kCarGone) : c.written - std::fmax(0.0f, health); // blown up here at once
            if (c.owed >= 1.0f && at.now >= c.nextHurt)
            {
                c.nextHurt = at.now + 200.0;
                ModEvent e;
                e.to = static_cast<uint8_t>(key >> 16), e.id = kEventHurt, e.count = 2, e.whole = 3;
                e.value[0] = key & 0xFFFFu, e.value[1] = static_cast<uint32_t>(std::fmin(static_cast<float>(kCarGone), c.owed));
                out.push_back(e);
                c.owed = 0;
            }
            // a direct hit wrecks a copy here at once; its owner's word follows a moment later and must not blow the wreck up again
            static const bool once = sa_env::defaultOn("SA_NET_WRECK_ONCE"); // 0: as before
            const bool wrecked = once && isCar && (sa_guest::rd8(entity + n::kEntType) & n::kEntStateMask) == n::kEntWrecked;
            if (dead || wrecked || (!isCar && !(health > 0.0f)))
            {
                if (!c.dead)
                {
                    if (isCar && !wrecked && boom::tooMany(static_cast<int>(key >> 16), at.now))
                        return static_cast<void>(takeOut(c)); // gone without a bang
                    c.dead = true, c.deadAt = at.now;
                    if (isCar && !wrecked)
                        at.back ? boom::wreckQuietly(c.car, at.now) : at.spares && at.spares[key >> 16] ? boom::blowUpHarmlessly(c.car, at.now) : run(kExplodeCar, {i(c.car)});
                    else if (!isCar && health > 0.0f)
                        killPerson(c.ped);
                }
                else if (!dead && at.now - c.deadAt > 3000.0)
                    takeOut(c); // its owner says it lives
                return;         // the game's own fall
            }
            c.written = isCar ? std::fmax(kCarHealthFloor, c.is.health) : std::fmax(1.0f, c.is.health);
            wrf(healthAt, c.written);
            touch::Push push;
            bool told = false;
            const uint8_t owner = static_cast<uint8_t>(key >> 16);
            const bool loose = touch::guide(c.soft, entity, s, at.now, at.answerMs[owner] + c.way.delay() + kTellEveryMs + 50.0, !isCar, push, told);
            if (told && isCar)
                out.push_back(touch::message(owner, key & 0xFFFFu, push));
            if (isCar)
            {
                if (!loose)
                    placeCar(entity, s.pos, s.vel, s.quat), touch::wasPlaced(c.soft, entity);
                return seatDriver(key, c, at.now);
            }
            if (loose)
                return;
            const float heading = 2.0f * std::atan2(s.quat[2], s.quat[3]);
            turnPerson(entity, sa_net::Interpolator::wrapAngle(heading));
            placeEntity(entity, s.pos, s.vel), touch::wasPlaced(c.soft, entity);
            c.gait.fit(c.ped, s.pos, s.vel, at.now);
        }

        void becomesOurs(std::unordered_map<uint32_t, Copy>::iterator it, const Around &at, std::vector<ModEvent> &out)
        {
            ModEvent e;
            e.to = static_cast<uint8_t>(it->first >> 16), e.id = kEventTaken, e.count = 1, e.whole = 1;
            e.value[0] = it->first & 0xFFFFu;
            out.push_back(e);
            g_foreignPeds.erase(it->second.ped), g_foreignCars.erase(it->second.car);
            g_adopted.push_back({it->second.ped, it->second.car, at.now + 15000.0});
            g_gone[it->first] = at.now + 5000.0;
            g_copies.erase(it);
        }
        // This player sits in a copy, or the game takes them to one: it looks for a car farther away than takeOver does. It is this game's then:
        // taken out like the other copies, the car would take the player out of the world with it. Also when the session is over
        void keepWhatIsUsed(const Around &at, std::vector<ModEvent> &out)
        {
            static const bool on = sa_env::defaultOn("SA_NET_KEEP_USED"); // 0: as before
            const uint32_t me = rd32(a::kPlayersPed);
            if (!on || g_copies.empty() || !me)
                return;
            uint32_t used = vehicleOf(me);
            for (const uint32_t vtable : {n::kEnterAsDriverVtbl, n::kEnterAsPassengerVtbl})
                if (const uint32_t task = used ? 0 : taskOf(me, vtable))
                    used = rd32(task + n::kEnterVehicle);
            if (!used)
                return;
            for (auto it = g_copies.begin(); it != g_copies.end(); ++it)
                if (!it->second.busy && carOf(it->second.car) == used)
                    return becomesOurs(it, at, out);
        }

        // "Enter a car" next to a copy: it is this game's from now on, so the game's own way into it - and the driver's out of it - works
        void takeOver(const Around &at, std::vector<ModEvent> &out)
        {
            const uint32_t me = rd32(a::kPlayersPed);
            if (!at.enterPressed || rd32(me + n::kPedFlags) & n::kPedInVehicle)
                return;
            auto best = g_copies.end();
            float near = 7.0f;
            for (auto it = g_copies.begin(); it != g_copies.end(); ++it)
                if (const uint32_t car = it->second.busy || it->second.dead ? 0 : carOf(it->second.car))
                {
                    float pos[3];
                    entityPosition(car, pos);
                    if (const float d = metresApart(pos, at.me.pos); d < near)
                        near = d, best = it;
                }
            if (best != g_copies.end())
                becomesOurs(best, at, out);
        }
        void releaseAdopted(double now)
        {
            for (auto it = g_adopted.begin(); it != g_adopted.end();)
            {
                if (now < it->until || (pedOf(it->ped) && !tryRun(kPedDone, {i(it->ped)})))
                {
                    ++it;
                    continue;
                }
                it->ped = 0;
                if (carOf(it->car) && !tryRun(kCarDone, {i(it->car)}))
                    ++it;
                else
                    it = g_adopted.erase(it);
            }
        }
    }

    std::vector<ModEvent> update(const Around &at, const std::vector<sa_net::CrowdPart> &parts, const std::vector<ModEvent> &events, std::vector<CrowdOne> &send)
    {
        std::vector<ModEvent> out;
        chooseOwner(at);
        markForeign(at); // before anything below forgets one
        sweep(at.now);
        for (const ModEvent &e : events)
            obey(e, at);
        for (auto it = g_gone.begin(); it != g_gone.end();)
            it = at.now > it->second ? g_gone.erase(it) : std::next(it);
        size_t known[sa_net::kMaxPlayers] = {};
        if (!parts.empty())
            for (const auto &[key, c] : g_copies)
                ++known[(key >> 16) % sa_net::kMaxPlayers];
        for (const sa_net::CrowdPart &part : parts)
            for (const CrowdOne &e : part.all)
            {
                const uint32_t key = static_cast<uint32_t>(part.from) << 16 | e.id;
                if (g_empty || g_gone.count(key) || !at.connected || part.from == at.own || !(e.flags & CrowdOne::Car ? plainVehicle(e.model) : knownPerson(e.model)) ||
                    (e.driver && !knownPerson(e.driver)))
                    continue;
                if (!g_copies.count(key) && ++known[part.from % sa_net::kMaxPlayers] > kKnownMost)
                    continue;
                Copy &c = g_copies[key];
                if (c.made && (c.shown.model != e.model || c.shown.car != ((e.flags & CrowdOne::Car) != 0)))
                {
                    if (c.busy || !takeOut(c))
                        continue;
                    c.way.reset();
                }
                PlayerState s;
                s.seq = ++c.seq, s.time = part.time;
                std::copy(e.pos, e.pos + 3, s.pos), std::copy(e.vel, e.vel + 3, s.vel), std::copy(e.quat, e.quat + 4, s.quat);
                c.way.push(s, at.now);
                c.is = e, c.heard = at.now;
            }
        if (at.connected)
            takeOver(at, out);
        keepWhatIsUsed(at, out);
        if (!g_copies.empty())
        {
            const bool many = 1 + std::count(at.seen, at.seen + sa_net::kMaxPlayers, true) >= kManyPlayers;
            g_roomPeople = roomIn(a::kPedPoolPtr, kFreePeople, kMostPeople, many), g_roomCars = roomIn(a::kVehPoolPtr, kFreeCars, kMostCars, many);
            static double nextWay = 0;
            if (many && at.connected && (at.now >= nextWay || at.now + 1000.0 < nextWay)) // one of each at a time: the game deletes it in a later frame
            {
                nextWay = at.now + 150.0;
                for (const bool cars : {false, true})
                    if ((cars ? g_roomCars : g_roomPeople) <= 0)
                        giveWay(at, cars);
            }
        }
        for (auto it = g_copies.begin(); it != g_copies.end();)
        {
            Copy &c = it->second;
            if (!c.busy && (g_empty || !at.connected || at.now - c.heard > kForgetMs))
            {
                it = takeOut(c) ? g_copies.erase(it) : std::next(it);
                continue;
            }
            if (!c.busy && drivenByOwner(it->first, c, at))
            {
                if (c.made) // the owner got in: what is still said of it on the street is old. Not made: the owner is getting out.
                {
                    const bool removed = takeOut(c);
                    g_gone[it->first] = at.now + 500.0;
                    it = removed ? g_copies.erase(it) : std::next(it);
                    continue;
                }
            }
            else
                showCopy(it->first, c, at, out);
            ++it;
        }
        releaseAdopted(at.connected ? at.now : 1e300);
        if (at.connected && at.now >= g_nextTell)
            tellOthers(at, send);
        return out;
    }

    bool guards()
    {
        static const bool on = sa_env::defaultOn("SA_NET_GUARD");
        return on;
    }
    void emptyStreets(bool on) { g_empty = on; }
    bool emptied() { return g_empty; }
    bool makesOwn() { return g_makesOwn.load(std::memory_order_relaxed); }
    bool copiesLeft() { return !g_copies.empty() || !g_adopted.empty(); }
    bool sharedName(uint32_t entity, int own, uint32_t &which)
    {
        for (const auto &[key, c] : g_copies)
            if (c.made && entity == (c.is.flags & CrowdOne::Car ? carOf(c.car) : pedOf(c.ped)))
                return which = key, true;
        const int32_t car = scriptHandleOf(a::kVehPoolPtr, a::kVehPoolStride, entity), ped = car ? 0 : scriptHandleOf(a::kPedPoolPtr, n::kPedPoolStride, entity);
        if ((!car && !ped) || g_foreignCars.count(car) || g_foreignPeds.count(ped))
            return false;
        which = static_cast<uint32_t>(own) << 16 | numberFor(static_cast<uint32_t>(car ? car : ped) | (car ? kCarBit : 0));
        return true;
    }
    uint32_t entityNamed(uint32_t which, int own)
    {
        if (static_cast<int>(which >> 16) != own)
        {
            const auto it = g_copies.find(which);
            return it == g_copies.end() || !it->second.made ? 0 : it->second.is.flags & CrowdOne::Car ? carOf(it->second.car) : pedOf(it->second.ped);
        }
        for (const auto &[key, m] : g_mine)
            if (m.id == (which & 0xFFFFu))
                return key & kCarBit ? carOf(static_cast<int32_t>(key & ~kCarBit)) : pedOf(static_cast<int32_t>(key));
        return 0;
    }
    void worldGone()
    {
        ++g_world;
        g_copies.clear(), g_gone.clear(), g_adopted.clear(), g_mine.clear(), g_foreignPeds.clear(), g_foreignCars.clear();
        g_making = 0, g_told = 0;
        g_makesOwn = true;
    }
    std::string report()
    {
        size_t cars = 0, people = 0;
        for (const auto &[key, c] : g_copies)
            c.made ? (c.is.flags & CrowdOne::Car ? ++cars : ++people) : 0;
        return fmt<192>(" streets=%s told=%zu copycars=%zu copypeople=%zu roomcars=%d roompeople=%d", makesOwn() ? "own" : "shared", g_told, cars, people, g_roomCars, g_roomPeople);
    }
}
