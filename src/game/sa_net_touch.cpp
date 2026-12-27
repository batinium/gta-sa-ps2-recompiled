// [sa] See sa_net_touch.h.
#include "game/sa_net_touch.h"

#include "game/sa_net_crowd.h"
#include "net/things.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>

namespace gtasa::net::touch
{
    namespace
    {
        using namespace world;

        constexpr float kTold = 0.25f, kStill = 0.1f, kMoves = 1.0f, kPushAlong = 1.5f, kKnocked = 3.0f;       // metres a second: less is the ground's and the wheels' own work; a person who is only jostled stays
        constexpr float kMostApart = 6.0f, kJump = 12.0f;   // metres from the owner's word: further it is not let; it does not glide there either
        constexpr float kMostSpeed = 45.0f;  // a push never gives more
        constexpr double kPushEveryMs = 50.0, kPersonMs = 900.0;
        constexpr double kChainMs = 1000.0; // so long after the player's own touch what was hit still passes it on: two copies that lie against each other would do so for ever

        uint32_t g_me = 0, g_car = 0;
        bool g_moves = false; // this player does
        double g_movedAt = -1e9; // when it last did: who stands still pushes nothing
        struct Hit
        {
            double until = 0, by = 0; // `by`: when this player itself last touched it, or what touched it, and so on
        };
        std::unordered_map<uint32_t, Hit> g_loose; // what this player has hit: what that hits moves at once too

        std::unordered_map<uint32_t, uint32_t> g_led; // what the others' news have placed, when (the game's own ms)
        std::unordered_map<uint32_t, double> g_byGhost; // what another player's car has touched here, when

        uint32_t touching(uint32_t entity) { return rd32(entity + n::kPhysTouched); }
        // when this player touched `other`, or what `other` was hit by; below 0: never, or too long ago
        double byPlayer(uint32_t other, double now)
        {
            if (!other)
                return -1.0;
            if (other == g_me || other == g_car)
                return now - g_movedAt < kChainMs ? g_movedAt : -1.0;
            const auto it = g_loose.find(other);
            return it != g_loose.end() && now < it->second.until && now - it->second.by < kChainMs ? it->second.by : -1.0;
        }
        // a * b: first b, then a
        void mulQuat(const float a[4], const float b[4], float out[4])
        {
            const float r[4] = {a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1], a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
                                a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3], a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
            std::copy(r, r + 4, out);
        }
    }

    void lookAtPlayer(double now)
    {
        g_me = rd32(a::kPlayersPed);
        g_car = g_me && rd32(g_me + n::kPedFlags) & n::kPedInVehicle ? rd32(g_me + n::kPedVehicle) : 0;
        float v[3] = {};
        if (const uint32_t mine = g_car ? g_car : g_me)
            readVec(mine + n::kMoveSpeed, v);
        g_moves = std::hypot(v[0], v[1]) * kSpeedUnit > kMoves;
        if (g_moves)
            g_movedAt = now;
        std::erase_if(g_loose, [&](const auto &e) { return now >= e.second.until; });
        std::erase_if(g_byGhost, [&](const auto &e) { return now - e.second > 300.0; });
        std::erase_if(g_led, [](const auto &e) { return !isLed(e.first); });
    }
    bool isLed(uint32_t entity)
    {
        if (g_led.empty())
            return false;
        const auto it = g_led.find(entity);
        return it != g_led.end() && rd32(a::kTimerMs) - it->second <= 100u;
    }

    bool guide(Soft &s, uint32_t entity, sa_net::PlayerState &to, double now, double lagMs, bool person, Push &push, bool &told)
    {
        if (s.entity != entity)
        {
            s = {};
            s.entity = entity;
            return false;
        }
        float move[3], turn[3], at[3], quat[4];
        readVec(entity + n::kMoveSpeed, move), readVec(entity + n::kTurnSpeed, turn);
        readPose(entity, at, quat);
        const uint32_t by = touching(entity);
        bool touched = false;
        const double since = byPlayer((g_car && touching(g_car) == entity) || (g_me && touching(g_me) == entity) ? g_me : by, now);
        const float apart = std::hypot(at[0] - to.pos[0], at[1] - to.pos[1], at[2] - to.pos[2]);
        if (apart > kJump) // its owner is somewhere else at once (a door, a teleport)
            s.loose = false, s.blendFor = 0;
        if (by != entity && since >= 0.0 && apart < kMostApart) // further off it goes home first, whatever it touches: else it would begin its way back again in every frame
        {
            float d[3], spin = 0;
            for (int k = 0; k < 3; ++k)
                d[k] = (move[k] - s.move[k]) * kSpeedUnit, spin += std::fabs(turn[k] - s.turn[k]) * kSpeedUnit;
            // up and down the springs work all the time; what is pushed along changes little from one frame to the next;
            // what stands bumper to bumper is not pushed
            const float least = person ? kKnocked : !g_moves && std::hypot(move[0], move[1]) * kSpeedUnit < kMoves ? kMoves : s.loose ? kStill : kTold;
            if (std::hypot(d[0], d[1], std::fabs(d[2]) > 1.5f ? d[2] : 0.0f) + spin > least)
            {
                touched = true;
                for (int k = 0; k < 3; ++k)
                    s.owed.move[k] += d[k], s.owed.turn[k] += (turn[k] - s.turn[k]);
                if (!s.loose)
                    s.loose = true, s.blendFor = 0;
                s.hitAt = now, s.until = now + (person ? std::fmax(kPersonMs, lagMs) : lagMs);
                Hit &h = g_loose[entity];
                h.until = now + 500.0, h.by = std::max(h.by, since);
            }
        }
        s.owing = s.owing || touched;
        if (s.owing && now >= s.nextPush)
        {
            push = s.owed, told = true, s.owed = {}, s.owing = false, s.nextPush = now + kPushEveryMs;
            for (int k = 0; k < 3; ++k)
                push.moves[k] = move[k] * kSpeedUnit, push.turns[k] = turn[k];
        }
        std::copy(move, move + 3, s.move), std::copy(turn, turn + 3, s.turn);
        if (s.loose)
        {
            if (now < s.until && apart < kMostApart)
                return true;
            s.loose = false;
            const float back[4] = {-to.quat[0], -to.quat[1], -to.quat[2], to.quat[3]};
            for (int k = 0; k < 3; ++k)
                s.off[k] = at[k] - to.pos[k];
            mulQuat(quat, back, s.offTurn);
            if (s.offTurn[3] < 0)
                for (float &q : s.offTurn)
                    q = -q;
            s.blendAt = now, s.blendFor = std::clamp(200.0 + 150.0 * static_cast<double>(apart), 250.0, 900.0);
        }
        if (s.blendFor > 0)
        {
            const float t = static_cast<float>((now - s.blendAt) / s.blendFor);
            if (t >= 1.0f)
                return s.blendFor = 0, false;
            const float left = 1.0f - t * t * (3.0f - 2.0f * t), rate = -6.0f * t * (1.0f - t) / static_cast<float>(s.blendFor) * 1000.0f;
            float q[4], len = 0;
            for (int k = 0; k < 3; ++k)
                to.pos[k] += s.off[k] * left, to.vel[k] += s.off[k] * rate;
            for (int k = 0; k < 4; ++k)
                q[k] = s.offTurn[k] * left + (k == 3 ? 1.0f - left : 0.0f), len += q[k] * q[k];
            for (float &v : q)
                v /= std::sqrt(len);
            mulQuat(q, to.quat, to.quat);
        }
        return false;
    }
    void wasPlaced(Soft &s, uint32_t entity)
    {
        readVec(entity + n::kMoveSpeed, s.move), readVec(entity + n::kTurnSpeed, s.turn);
        g_led[entity] = rd32(a::kTimerMs);
    }

    sa_net::ModEvent message(uint8_t to, uint32_t number, const Push &p)
    {
        sa_net::ModEvent e;
        e.to = to, e.id = crowd::kEventPush, e.count = 13, e.whole = 1, e.value[0] = number;
        static_assert(sizeof p == 12 * sizeof(uint32_t));
        std::memcpy(&e.value[1], &p, sizeof p);
        return e;
    }
    bool readPush(const sa_net::ModEvent &e, Push &out)
    {
        if (e.count != 13 || e.whole != 1)
            return false;
        float v[12];
        std::memcpy(v, &e.value[1], sizeof v), std::memcpy(&out, v, sizeof out);
        return sa_net::things::fairPush(v, 12);
    }
    void noteGhost(uint32_t car, double now)
    {
        if (const uint32_t other = touching(car))
            g_byGhost[other] = now;
        if (g_car && touching(g_car) == car)
            g_byGhost[g_car] = now;
    }
    bool give(uint32_t entity, const Push &p, bool driven, double now)
    {
        if (const auto it = g_byGhost.find(entity); it != g_byGhost.end() && now - it->second < 300.0)
            return false;
        float move[3], turn[3];
        readVec(entity + n::kMoveSpeed, move), readVec(entity + n::kTurnSpeed, turn);
        const float(&by)[3] = driven ? p.move : p.moves;
        const float most = std::hypot(by[0], by[1], by[2]), part = most > kMostSpeed ? kMostSpeed / most : 1.0f;
        for (int k = 0; k < 3; ++k)
            move[k] = (driven ? move[k] : 0.0f) + by[k] * part / kSpeedUnit, turn[k] = std::clamp(driven ? turn[k] + p.turn[k] : p.turns[k], -0.2f, 0.2f);
        if (const float fast = std::hypot(p.moves[0], p.moves[1]); driven && fast > kMoves) // pushed along: not slower than over there, a little at a time
        {
            const float has = (move[0] * p.moves[0] + move[1] * p.moves[1]) / fast * kSpeedUnit, more = std::clamp(std::fmin(fast, kMostSpeed) - has, 0.0f, kPushAlong);
            for (int k = 0; k < 2; ++k)
                move[k] += p.moves[k] / fast * more / kSpeedUnit;
        }
        writeVec(entity + n::kMoveSpeed, move), writeVec(entity + n::kTurnSpeed, turn);
        return true;
    }

    bool inMe(uint32_t entity, bool person)
    {
        const uint32_t mine = g_car ? g_car : g_me;
        if (!mine || !entity)
            return false;
        struct Box // on the ground: the middle, the axes, half as wide and half as long
        {
            float at[3], side[2], ahead[2], wide, far;
        };
        const auto boxOf = [](uint32_t e, bool body) {
            Box b;
            float quat[4], r[3][3];
            readPose(e, b.at, quat);
            quatToMatrix(quat, r);
            const float length = std::fmax(0.1f, std::hypot(r[1][0], r[1][1]));
            b.ahead[0] = r[1][0] / length, b.ahead[1] = r[1][1] / length, b.side[0] = b.ahead[1], b.side[1] = -b.ahead[0];
            b.wide = body ? 0.3f : 1.25f, b.far = body ? 0.3f : 3.0f;
            return b;
        };
        const Box x = boxOf(entity, person), y = boxOf(mine, !g_car);
        const float d[2] = {y.at[0] - x.at[0], y.at[1] - x.at[1]};
        if (std::fabs(x.at[2] - y.at[2]) > 1.8f)
            return false;
        const auto reach = [](const Box &b, const float axis[2]) { return b.wide * std::fabs(b.side[0] * axis[0] + b.side[1] * axis[1]) + b.far * std::fabs(b.ahead[0] * axis[0] + b.ahead[1] * axis[1]); };
        for (const float *axis : {x.side, x.ahead, y.side, y.ahead}) // apart when a line fits between them
            if (std::fabs(d[0] * axis[0] + d[1] * axis[1]) > reach(x, axis) + reach(y, axis))
                return false;
        return true;
    }

    void pass(Passing &p, uint32_t entity, double now, bool through)
    {
        bool on = through || now < p.until;
        if (!on && p.on && now < p.until + 2000.0) // still inside this player's car or person: apart first
        {
            float at[3], quat[4], mine[3], r[3][3];
            readPose(entity, at, quat);
            quatToMatrix(quat, r);
            entityPosition(g_car ? g_car : g_me, mine);
            float d[3] = {};
            for (int i = 0; i < 3; ++i)
                for (int k = 0; k < 3; ++k)
                    d[i] += (mine[k] - at[k]) * r[i][k];
            on = std::fabs(d[0]) < (g_car ? 2.1f : 1.4f) && std::fabs(d[1]) < (g_car ? 5.0f : 3.0f) && std::fabs(d[2]) < 1.8f;
        }
        if (on != p.on || on)
        {
            const uint8_t flags = sa_guest::rd8(entity + n::kEntFlags);
            sa_guest::wr8(entity + n::kEntFlags, static_cast<uint8_t>(on ? flags & ~n::kEntCollides : flags | n::kEntCollides));
        }
        p.on = on;
    }
}
