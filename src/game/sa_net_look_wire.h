// [sa] Multiplayer: how a player's CJ looks, as one message (docs/MULTIPLAYER.md "How each player's CJ looks"). A look is a number for the piece on
// each of the 18 body parts and CJ's fat and muscle. The number comes from the game's own keys of the piece's names; who gets it looks it up in the
// list of pieces of their own game, so nothing but known pieces can come out of it. Here: the message, that list, and who has to be told or asked
// (Book). No game: tests/net/net_test.cpp, tests/net/parts_fuzz.cpp.
#pragma once

#include "sa_net_create_core.h" // mayWear
#include "net/protocol.h"
#include "net/things.h" // Budget

#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>
#include <vector>

namespace gtasa::net::lookwire
{
    using sa_net::ModEvent;
    constexpr uint32_t kEventLook = 13, kEventLookAsk = 15; // as in sa_net_crowd.h, which has all of them
    constexpr uint32_t kVersion = 1;                         // another one is not read: that player looks like this one's CJ
    constexpr int kParts = 18;                               // 0 torso, 1 hair, 2 legs, 3 shoes, 4 to 12 tattoos, 13 necklace, 14 watch, 15 glasses, 16 hat, 17 costume
    constexpr uint32_t kMostBuild = 1000;                    // fat and muscle, as the game counts them
    constexpr int kModelKeys = 10;                           // the ten shapes CJ is put together from, 2 are the hands
    constexpr int kShapeOf[kParts] = {0, 1, 3, 4, -1, -1, -1, -1, -1, -1, -1, -1, -1, 5, 6, 7, 8, 9}; // a tattoo is only a texture
    constexpr bool alwaysWorn(int part) { return part < 4; }

    constexpr uint32_t kCodeBits = (1u << 24) - 1u; // of a piece's number
    struct Look
    {
        uint16_t fat = 0, muscle = 0;
        std::array<uint32_t, kParts> piece{}; // kCodeBits of it, 0: nothing
        bool operator==(const Look &o) const { return fat == o.fat && muscle == o.muscle && piece == o.piece; }
        bool operator!=(const Look &o) const { return !(*this == o); }
    };

    // the number of a piece; `shape` 0: a tattoo. 0 only for nothing
    inline uint32_t pieceCode(uint32_t texture, uint32_t shape)
    {
        if (!texture)
            return 0;
        uint32_t x = texture * 0x9E3779B1u ^ shape * 0x85EBCA6Bu;
        x ^= x >> 15, x *= 0x2C1B3C6Du, x ^= x >> 12;
        return (x &= kCodeBits) ? x : 1u;
    }

    // The message, 16 whole numbers: version | fat << 8 | muscle << 18; the sender's session number << 16 | count; the pieces, 24 bits each
    inline ModEvent writeLook(const Look &l, uint32_t stamp)
    {
        ModEvent e;
        e.id = kEventLook, e.count = 16, e.whole = 0xFFFF;
        e.value[0] = kVersion | std::min<uint32_t>(l.fat, kMostBuild) << 8 | std::min<uint32_t>(l.muscle, kMostBuild) << 18;
        e.value[1] = stamp;
        for (uint32_t bit = 0, p = 0; p < kParts; ++p, bit += 24)
        {
            const uint64_t v = static_cast<uint64_t>(l.piece[p] & kCodeBits) << (bit % 32);
            e.value[2 + bit / 32] |= static_cast<uint32_t>(v);
            if (bit % 32 > 8)
                e.value[3 + bit / 32] |= static_cast<uint32_t>(v >> 32);
        }
        return e;
    }
    inline bool readLook(const ModEvent &e, Look &l, uint32_t &stamp)
    {
        if (e.id != kEventLook || e.count != 16 || e.whole != 0xFFFF || (e.value[0] & 0xFFu) != kVersion || e.value[0] >> 28 || e.value[15] >> 16)
            return false;
        const uint32_t fat = e.value[0] >> 8 & 0x3FFu, muscle = e.value[0] >> 18 & 0x3FFu;
        if (fat > kMostBuild || muscle > kMostBuild)
            return false;
        l.fat = static_cast<uint16_t>(fat), l.muscle = static_cast<uint16_t>(muscle), stamp = e.value[1];
        for (uint32_t bit = 0, p = 0; p < kParts; ++p, bit += 24)
        {
            uint64_t v = e.value[2 + bit / 32];
            if (bit % 32 > 8)
                v |= static_cast<uint64_t>(e.value[3 + bit / 32]) << 32;
            l.piece[p] = static_cast<uint32_t>(v >> (bit % 32)) & kCodeBits;
        }
        return true;
    }

    // The pieces this game has, by body part, and the plain one of each part
    struct Shelf
    {
        struct Piece
        {
            uint32_t code = 0, texture = 0, shape = 0; // the game's keys
        };
        std::array<std::vector<Piece>, kParts> part;
        std::array<Piece, kParts> plain{}; // code 0: nothing is worn there
        void add(int p, uint32_t texture, uint32_t shape, bool isPlain)
        {
            if (p < 0 || p >= kParts || !texture)
                return;
            const Piece one{pieceCode(texture, kShapeOf[p] < 0 ? 0 : shape), texture, kShapeOf[p] < 0 ? 0 : shape};
            part[static_cast<size_t>(p)].push_back(one);
            if (isPlain)
                plain[static_cast<size_t>(p)] = one;
        }
        bool usable() const
        {
            return std::all_of(plain.begin(), plain.begin() + 4, [](const Piece &p) { return p.code != 0; });
        }
        int placeOf(int p, uint32_t code) const // in the part's list, as "Create your CJ" counts them
        {
            const auto &v = part[static_cast<size_t>(p)];
            const auto it = std::find_if(v.begin(), v.end(), [code](const Piece &one) { return one.code == code; });
            return !code ? create::kNothing : it == v.end() ? create::kUnknown : static_cast<int>(it - v.begin());
        }
        const Piece &find(int p, uint32_t code) const // not to be worn here: the plain one
        {
            const auto &v = part[static_cast<size_t>(p)];
            const int at = placeOf(p, code);
            return at >= 0 && create::mayWear(at, static_cast<int>(v.size()), !alwaysWorn(p)) ? v[static_cast<size_t>(at)] : plain[static_cast<size_t>(p)];
        }
        // what this game can show of it: afterwards every piece is on the shelf, or 0
        Look known(Look l) const
        {
            for (int p = 0; p < kParts; ++p)
                l.piece[static_cast<size_t>(p)] = find(p, l.piece[static_cast<size_t>(p)]).code;
            return l;
        }
        // the game's own description of the clothes: ten shapes, then eighteen textures
        void keys(const Look &l, uint32_t shapes[kModelKeys], uint32_t textures[kParts]) const
        {
            std::fill(shapes, shapes + kModelKeys, 0u);
            for (int p = 0; p < kParts; ++p)
            {
                const Piece &one = find(p, l.piece[static_cast<size_t>(p)]);
                textures[p] = one.texture;
                if (kShapeOf[p] >= 0)
                    shapes[kShapeOf[p]] = one.shape;
            }
        }
    };

    // How often one player's changes are built. Each build doubles the pause up to a minute; a minute without a change or a build begins anew. The last of
    // many changes in a row is not kept waiting: a look that has stayed so for a moment is built at once, six times, and once more for every minute.
    class Pace
    {
    public:
        static constexpr double kFirstMs = 3000.0, kMostMs = 60000.0, kStaysMs = 4000.0, kQuietMs = 60000.0;
        static constexpr int kMostSettled = 6;

        void wants(const Look &l, double now) // the look that is not built yet, as often as one likes
        {
            if (!m_has || l != m_look)
                rest(now), m_look = l, m_has = true, m_since = m_last = now;
        }
        bool may(double now) const
        {
            return now - m_at >= pause() || (m_settled > 0 && now - m_since >= kStaysMs && now - m_at >= kFirstMs);
        }
        void built(double now) // or tried
        {
            rest(now);
            if (now - m_at < pause() && m_settled > 0)
                --m_settled;
            ++m_built, m_at = m_last = now;
        }

    private:
        double pause() const { return m_built ? std::min(kMostMs, kFirstMs * static_cast<double>(1 << std::min(m_built - 1, 5))) : 0.0; }
        void rest(double now)
        {
            if (now - m_last >= kQuietMs)
                m_built = 0;
            for (; m_settled < kMostSettled && now - m_filled >= kQuietMs; ++m_settled)
                m_filled += kQuietMs;
            if (m_settled >= kMostSettled)
                m_filled = now;
        }
        Look m_look;
        bool m_has = false;
        int m_built = 0, m_settled = kMostSettled;
        double m_since = 0, m_last = -1e9, m_at = -1e9, m_filled = 0;
    };

    // Who has been told how this player looks, and whose look is known. The newest one counts; messages can come twice or late, or not at all,
    // so whoever is not sure asks again.
    class Book
    {
    public:
        static constexpr int kPlayers = sa_net::kMaxPlayers;
        static constexpr double kSettleMs = 1000.0, kAgainMs = 1000.0, kFirstAskMs = 3000.0;
        static constexpr int kMostAsks = 5; // an older version of the game never answers
        static constexpr double kHeardAtOnce = 6.0, kHeardPerSecond = 1.0; // of one player's messages, as many as an honest game sends; the rest is not read

        // another session, or the line was cut: everything said before is void
        void begin(uint16_t session)
        {
            for (Of &o : m_of)
                o = {};
            m_stamp = static_cast<uint32_t>(session) << 16 | (m_stamp & 0xFFFFu);
            m_has = m_told = false; // he may have been dressed again since: the others get only what he wears now
        }
        void players(uint8_t here, int own, double now)
        {
            for (int p = 0; p < kPlayers; ++p)
            {
                Of &o = m_of[p];
                const bool is = p != own && own >= 0 && here >> p & 1;
                if (is && !o.here)
                    o = {}, o.here = true, o.tell = true, o.askAt = now + kFirstAskMs;
                else if (!is)
                    o = {};
            }
        }
        // how this player looks now, once a frame: told when it has stayed so for a moment
        void mine(const Look &l, double now)
        {
            if (!m_has || l != m_next)
                m_next = l, m_since = now, m_has = true;
            if ((m_told && m_next == m_mine) || now - m_since < kSettleMs)
                return;
            m_mine = m_next, m_told = true;
            m_stamp = (m_stamp & 0xFFFF0000u) | ((m_stamp + 1u) & 0xFFFFu);
            for (Of &o : m_of)
                o.tell = o.here;
        }
        // true: it was one of these two messages
        bool receive(const ModEvent &e, double now)
        {
            if (e.id != kEventLook && e.id != kEventLookAsk)
                return false;
            if (e.from >= kPlayers || !m_of[e.from].here)
                return true;
            Of &o = m_of[e.from];
            if (!o.heard.take(now, kHeardAtOnce, kHeardPerSecond))
            {
                if (e.id == kEventLook && !o.unsure) // the last one of them counts: asked for once it is quiet again
                    o.unsure = true, o.asks = 0, o.askAt = now + kFirstAskMs;
                return true;
            }
            Look l;
            uint32_t stamp = 0;
            if (e.id == kEventLookAsk)
                o.tell = o.tell || (e.count == 1 && e.whole == 1);
            else if (readLook(e, l, stamp) && (!o.known || (stamp >> 16) != (o.stamp >> 16) || static_cast<int16_t>(stamp - o.stamp) >= 0))
                o.look = l, o.stamp = stamp, o.known = true, o.unsure = false, o.asks = 0;
            return true;
        }
        // this game took no messages for a while: some may be lost
        void unsure(double now)
        {
            for (Of &o : m_of)
                o.unsure = o.here, o.asks = 0, o.askAt = now + 500.0;
        }
        // send(event) -> false: not now
        template <class Send>
        void send(double now, Send &&send)
        {
            for (int p = 0; p < kPlayers; ++p)
            {
                Of &o = m_of[p];
                if (!o.here)
                    continue;
                if (o.tell && m_told && now - o.toldAt >= kAgainMs)
                {
                    ModEvent e = writeLook(m_mine, m_stamp);
                    e.to = static_cast<uint8_t>(p);
                    o.toldAt = now, o.tell = !send(e);
                }
                if ((!o.known || o.unsure) && o.asks < kMostAsks && now >= o.askAt)
                {
                    ModEvent e;
                    e.id = kEventLookAsk, e.count = 1, e.whole = 1, e.value[0] = kVersion, e.to = static_cast<uint8_t>(p);
                    if (send(e))
                        ++o.asks;
                    o.askAt = now + 4000.0 * (1 << o.asks);
                }
            }
        }
        const Look *of(int p) const { return p >= 0 && p < kPlayers && m_of[p].known ? &m_of[p].look : nullptr; }
        uint32_t stampOf(int p) const { return of(p) ? m_of[p].stamp : 0; }
        const Look *own() const { return m_told ? &m_mine : nullptr; }
        uint32_t ownStamp() const { return m_stamp; }

    private:
        struct Of
        {
            bool here = false, known = false, unsure = false, tell = false;
            Look look;
            uint32_t stamp = 0;
            int asks = 0;
            double askAt = 0, toldAt = -1e9;
            sa_net::things::Budget heard;
        };
        Of m_of[kPlayers];
        Look m_mine, m_next;
        bool m_has = false, m_told = false;
        double m_since = 0;
        uint32_t m_stamp = 0;
    };
}
