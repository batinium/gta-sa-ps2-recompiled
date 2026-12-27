// [sa] Multiplayer: what is said about thrown and fired things (src/game/sa_net_boom.h), packed and checked. No game, no sockets:
// tests/net/net_test.cpp includes it alone. Value 0 is always the thrower's number for the thing << 8 | a small number:
//   thrown   the weapon; the place, the speed
//   boom     the explosion's kind; the place. Number 0: something that blew up in the hand
//   path     the place, the speed: a rocket that follows somebody
//   stuck    to what (Stuck); whose and which, the place on it, the turn on it
//   gone     the thing is no more, without an explosion
#pragma once

#include "net/protocol.h"

#include <algorithm>
#include <utility>
#include <vector>

namespace sa_net::things
{
    enum : uint32_t { kGrenade = 16, kTearGas = 17, kMolotov = 18, kRocket = 19, kSeeker = 20, kSatchel = 39 }; // the things' own types
    enum class Stuck : uint32_t { World, PlayersCar, Player, Crowd, Count }; // the place is in the world, or on a player's car or body, or on a car or person of a player's streets
    constexpr uint32_t kLastKind = 3;        // grenade, Molotov, rocket, a weak rocket
    constexpr float kMostSpeed = 150.0f, kMostOffset = 20.0f;
    constexpr float kFromHand = 25.0f, kMostAway = 400.0f; // metres: from the thrower to where it is thrown; to where it can be later
    inline bool isThrown(uint32_t type) { return (type >= kGrenade && type <= kSeeker) || type == kSatchel; }

    struct Thing
    {
        uint32_t number = 0, what = 0;
        float at[3] = {}, speed[3] = {};
        uint32_t which = 0; // stuck: the player << 16 | their number for it
        float turn[4] = {0, 0, 0, 1};
    };
    enum class Say { Thrown, Boom, Path, Stuck, Gone };

    inline ModEvent packThing(Say say, const Thing &t)
    {
        ModEvent e;
        const auto put = [&e](const float *v, int n) {
            std::memcpy(&e.value[e.count], v, 4 * static_cast<size_t>(n));
            e.count = static_cast<uint8_t>(e.count + n);
        };
        e.value[0] = t.number << 8 | t.what, e.count = 1, e.whole = 1;
        if (say == Say::Stuck)
            e.value[1] = t.which, e.count = 2, e.whole = 3;
        if (say != Say::Gone)
            put(t.at, 3);
        if (say == Say::Thrown || say == Say::Path)
            put(t.speed, 3);
        if (say == Say::Stuck)
            put(t.turn, 4);
        return e;
    }
    // false: not a message of this kind, or a value that no game would send
    inline bool unpackThing(Say say, const ModEvent &e, Thing &t)
    {
        static constexpr uint8_t kCount[] = {7, 4, 7, 9, 1};
        if (e.count != kCount[static_cast<int>(say)] || e.whole != (say == Say::Stuck ? 3 : 1))
            return false;
        t = {};
        t.number = e.value[0] >> 8, t.what = e.value[0] & 0xFFu;
        if (!t.number && say != Say::Boom)
            return false;
        const int first = say == Say::Stuck ? 2 : 1;
        if (say != Say::Gone)
            std::memcpy(t.at, &e.value[first], 12);
        if (say == Say::Thrown || say == Say::Path)
            std::memcpy(t.speed, &e.value[4], 12);
        for (float v : t.at)
            if (!inRange(v, -kMaxXY, kMaxXY))
                return false;
        for (float v : t.speed) // each by itself first: hypot of three with a NaN between two zeros is 0 in libstdc++ (Linux)
            if (!inRange(v, -kMostSpeed, kMostSpeed))
                return false;
        if (!inRange(std::hypot(t.speed[0], t.speed[1], t.speed[2]), 0.0f, kMostSpeed))
            return false;
        if (say == Say::Stuck)
        {
            t.which = e.value[1];
            std::memcpy(t.turn, &e.value[5], 16);
            float len = 0;
            for (float v : t.turn)
            {
                if (!inRange(v, -1.01f, 1.01f))
                    return false;
                len += v * v;
            }
            if (!inRange(len, 0.9f, 1.1f) || t.what >= static_cast<uint32_t>(Stuck::Count))
                return false;
            if (t.what != static_cast<uint32_t>(Stuck::World) && ((t.which >> 16) >= static_cast<uint32_t>(kMaxPlayers) || !inRange(std::hypot(t.at[0], t.at[1], t.at[2]), 0.0f, kMostOffset)))
                return false;
        }
        return say == Say::Thrown ? isThrown(t.what) : say == Say::Boom ? t.what <= kLastKind : true;
    }

    // `away`: from the thrower to the place that is told
    inline bool inReach(Say say, uint32_t what, float away) { return away < (say == Say::Thrown && what != kSatchel ? kFromHand : kMostAway); }

    // The numbers of a push between two cars (src/game/sa_net_touch.cpp). That they are finite is not enough: two huge ones times a speed are
    // infinity, and the car's speed would be no number.
    inline bool fairPush(const float *v, size_t n)
    {
        return std::all_of(v, v + n, [](float f) { return inRange(f, -1000.0f, 1000.0f); });
    }

    // The models asked for to show the others with. The game keeps such a model in memory until it is told that it is no longer needed. Who asked
    // may want another one before it is there, and a changed game can make that happen with every model of the disc: the memory was full then
    // and the game stood still. So each is written down, and given back when nobody has asked for it for a while.
    class ModelsWanted
    {
    public:
        static constexpr size_t kMost = 32;
        static constexpr int kKeepFrames = 240;
        bool want(int model) // false: too many are on their way
        {
            const auto it = std::find_if(m_all.begin(), m_all.end(), [model](const auto &w) { return w.first == model; });
            if (it == m_all.end() && m_all.size() >= kMost)
                return false;
            return it == m_all.end() ? (void)m_all.emplace_back(model, 0) : (void)(it->second = 0), true;
        }
        void done(int model)
        {
            m_all.erase(std::remove_if(m_all.begin(), m_all.end(), [model](const auto &w) { return w.first == model; }), m_all.end());
        }
        // once a frame; giveBack(model): false: not now, ask again
        template <class Fn>
        void frame(Fn giveBack)
        {
            m_all.erase(std::remove_if(m_all.begin(), m_all.end(), [&giveBack](auto &w) { return ++w.second > kKeepFrames && giveBack(w.first); }), m_all.end());
        }
        size_t size() const { return m_all.size(); }
        bool has(int model) const
        {
            return std::any_of(m_all.begin(), m_all.end(), [model](const auto &w) { return w.first == model; });
        }

    private:
        std::vector<std::pair<int, int>> m_all; // the model, frames since it was asked for
    };

    struct Budget // things a second: a changed game must not flood this one
    {
        double left = 0, at = -1e9;
        bool take(double nowMs, double most, double perSecond)
        {
            left = std::min(most, left + std::max(0.0, nowMs - at) * perSecond / 1000.0), at = nowMs;
            if (left < 1.0)
                return false;
            left -= 1.0;
            return true;
        }
    };
}
