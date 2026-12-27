// [shared] "NAME wants to start X": the host's side of a question to everybody who plays together (docs/MULTIPLAYER.md "Starting something together").
// Plain rules and no network, like net/vote.h: who is asked, who has answered, when it starts, and how often somebody may ask. What it is about is a
// kind and a number; only the game knows what they mean (Bully: a mission, games/bully/net_ask.cpp). The host's game runs what is started, so a
// guest's question needs the host's yes. Players are known by a number that stays theirs when somebody else sits down in their seat.
#pragma once

#include "net/protocol.h"

#include <algorithm>
#include <cstdint>
#include <deque>
#include <iterator>
#include <map>

namespace sa_net
{
    // how long a question runs; a guest's next one after one that led to nothing; the same thing again after the host's no; at most kGatherMost in kGatherSpanMs
    inline constexpr double kGatherMs = 20000.0, kGatherAgainMs = 6000.0, kGatherNoMs = 45000.0, kGatherSpanMs = 120000.0;
    inline constexpr size_t kGatherMost = 5;

    class Gather
    {
    public:
        enum class Answer : uint8_t { Ok = 0, Running, NotHere, TooSoon, HostBusy, Unknown, NotOpen, Off, NotYet, Count }; // why nobody is asked. From Unknown on: the game's own reasons
        enum class End : uint8_t { None = 0, Go, HostNo, HostSilent, Cancelled, Left, Count };
        using Players = uint64_t[kMaxPlayers]; // seat -> the player's number, 0: an empty seat. The host has one too
        struct What
        {
            uint32_t kind = 0, thing = 0;
            bool operator<(const What &o) const { return kind != o.kind ? kind < o.kind : thing < o.thing; }
        };

        // `busy`: who is in a mission, a film or a loading screen: not asked. `everybody`: nobody is asked, all who are free take part
        Answer start(int by, What what, const Players &who, uint8_t busy, bool everybody, double now)
        {
            if (by < 0 || by >= kMaxPlayers || !who[by])
                return Answer::NotHere;
            if (m_id)
                return Answer::Running;
            if (by != 0 && busy & 1u)
                return Answer::HostBusy;
            if (by != 0 && !mayAsk(who[by], what, now)) // the host may always: it is his game
                return Answer::TooSoon;
            m_id = ++m_last ? m_last : ++m_last;
            m_by = by, m_what = what, m_until = now + kGatherMs, m_now = false, m_cancelled = false;
            m_asked = m_yes = m_no = 0;
            for (int p = 0; p < kMaxPlayers; ++p)
            {
                m_who[p] = who[p];
                if (who[p] && p != by && !(busy >> p & 1u))
                    m_asked = static_cast<uint8_t>(m_asked | 1u << p);
            }
            if (everybody)
                m_yes = m_asked;
            return Answer::Ok;
        }
        // false: it does not count (another question, not asked, somebody who came later, a second answer)
        bool say(int from, uint32_t id, bool yes, const Players &who)
        {
            if (!m_id || id != m_id || from < 0 || from >= kMaxPlayers || !(m_asked >> from & 1u) || m_who[from] != who[from] || ((m_yes | m_no) >> from & 1u))
                return false;
            uint8_t &said = yes ? m_yes : m_no;
            said = static_cast<uint8_t>(said | 1u << from);
            return true;
        }
        // "Start now" and "Cancel": only who asked
        bool startNow(int from, uint32_t id) { return mine(from, id) && (m_now = true); }
        bool cancel(int from, uint32_t id) { return mine(from, id) && (m_cancelled = true); }

        // Over? Call it after every word and every frame. After Go: joined()
        End look(const Players &who, double now)
        {
            if (!m_id)
                return End::None;
            if (who[m_by] != m_who[m_by])
                return over(End::Left, now);
            if (m_cancelled)
                return over(End::Cancelled, now);
            for (int p = 0; p < kMaxPlayers; ++p)
                if (who[p] != m_who[p]) // who leaves is not waited for, and who sits down in that seat was not asked
                {
                    const auto rest = static_cast<uint8_t>(~(1u << p));
                    m_asked &= rest, m_yes &= rest, m_no &= rest;
                }
            const bool needsHost = m_by != 0;
            if (needsHost && m_no & 1u)
                return over(End::HostNo, now);
            const bool late = now >= m_until;
            if (needsHost && !(m_yes & 1u))
                return late ? over(End::HostSilent, now) : End::None;
            return late || m_now || !(m_asked & ~(m_yes | m_no)) ? over(End::Go, now) : End::None;
        }

        uint32_t running() const { return m_id; } // 0: none
        uint32_t last() const { return m_last; }  // also the one that has just ended
        int by() const { return m_by; }
        What what() const { return m_what; }
        uint8_t asked() const { return m_asked; }
        uint8_t yes() const { return m_yes; }
        uint8_t no() const { return m_no; }
        uint8_t joined() const { return static_cast<uint8_t>(m_yes | 1u << m_by); } // who takes part; bit n = player n
        double leftMs(double now) const { return m_id && m_until > now ? m_until - now : 0; }

    private:
        struct Asker
        {
            double again = 0;
            std::deque<double> when;
            std::map<What, double> no; // what the host said no to, until when
        };
        static constexpr size_t kMostKept = 64;
        bool mine(int from, uint32_t id) const { return m_id && id == m_id && from == m_by; }
        bool mayAsk(uint64_t who, What what, double now)
        {
            if (m_askers.size() >= kMostKept && !m_askers.count(who))
                for (auto it = m_askers.begin(); it != m_askers.end();)
                    it = (it->second.when.empty() || now - it->second.when.back() > kGatherSpanMs) ? m_askers.erase(it) : std::next(it);
            if (m_askers.size() >= kMostKept && !m_askers.count(who))
                return false;
            Asker &a = m_askers[who];
            while (!a.when.empty() && now - a.when.front() > kGatherSpanMs)
                a.when.pop_front();
            for (auto it = a.no.begin(); it != a.no.end();)
                it = it->second <= now ? a.no.erase(it) : std::next(it);
            if (now < a.again || a.when.size() >= kGatherMost || a.no.count(what))
                return false;
            a.when.push_back(now);
            return true;
        }
        End over(End how, double now)
        {
            if (m_by != 0 && how != End::Go)
            {
                Asker &a = m_askers[m_who[m_by]];
                a.again = now + kGatherAgainMs;
                if (how == End::HostNo)
                    a.no[m_what] = now + kGatherNoMs;
            }
            m_id = 0;
            return how;
        }
        uint32_t m_id = 0, m_last = 0;
        int m_by = 0;
        What m_what;
        uint64_t m_who[kMaxPlayers] = {};
        uint8_t m_asked = 0, m_yes = 0, m_no = 0;
        bool m_now = false, m_cancelled = false;
        double m_until = 0;
        std::map<uint64_t, Asker> m_askers;
    };

    // What travels: whole numbers, the first is the kind of word. A guest's own number for its question (`nonce`) lets it take back one that has no id yet.
    //   from a guest   Ask nonce, kind, thing | TakeBack nonce | Say id, 1 yes / 0 no | Now id | Join kind, thing (it runs already)
    //   from the host  Runs id, stamp, nonce, kind, thing, by, asked, yes, no, seconds left | Over id, nonce, kind, thing, by, End, joined |
    //                  Refused nonce, Answer | Mode what the host has chosen | Joined kind, thing, 1 yes / 0 no
    //   from both sides Lacks id, 0 / 1: a guest's game does not have the thing; the host's answer, 1: it belongs to content that is added to the game
    //   from anybody   Doing kind, thing, Does: "NAME is in class"
    struct GatherWord
    {
        enum Kind : uint32_t { Ask = 1, TakeBack, Say, Now, Join, Runs, Over, Refused, Mode, Joined, Doing, Lacks } kind = Ask;
        enum Does : uint32_t { Nothing = 0, Alone };
        static constexpr int kMost = 10;
        uint32_t v[kMost] = {};
    };
    inline constexpr uint32_t kGatherModes = 3, kGatherKinds = 8; // "ask", "everybody", "never"; how many kinds of things
    inline int gatherCount(uint32_t kind)
    {
        constexpr int counts[] = {0, 3, 1, 2, 1, 2, 10, 7, 2, 1, 3, 3, 2};
        return kind < std::size(counts) ? counts[kind] : 0;
    }
    inline ModEvent gatherEvent(uint32_t id, uint8_t to, const GatherWord &w)
    {
        ModEvent e;
        const int n = gatherCount(w.kind);
        e.id = id, e.to = to, e.count = static_cast<uint8_t>(n + 1), e.whole = static_cast<uint16_t>((1u << (n + 1)) - 1u);
        e.value[0] = w.kind;
        std::copy(w.v, w.v + n, e.value + 1);
        return e;
    }
    // false: not a word this side (`host`) may get from that player, or a number that cannot be. Whether the thing exists only the game knows
    inline bool readGather(const ModEvent &e, bool host, GatherWord &out)
    {
        const int n = e.count ? gatherCount(e.value[0]) : 0;
        if (!n || e.count != n + 1 || e.whole != (1u << (n + 1)) - 1u || e.from >= kMaxPlayers)
            return false;
        out = {};
        out.kind = static_cast<GatherWord::Kind>(e.value[0]);
        std::copy(e.value + 1, e.value + 1 + n, out.v);
        const uint32_t *v = out.v;
        constexpr uint32_t seats = kMaxPlayers, masks = 1u << kMaxPlayers;
        const bool fromHost = !host && e.from == 0, fromGuest = host && e.from != 0;
        switch (out.kind)
        {
        case GatherWord::Ask: return fromGuest && v[0] && v[1] < kGatherKinds && v[2];
        case GatherWord::TakeBack: return fromGuest && v[0];
        case GatherWord::Say: return fromGuest && v[0] && v[1] <= 1;
        case GatherWord::Now: return fromGuest && v[0];
        case GatherWord::Join: return fromGuest && v[0] < kGatherKinds && v[1];
        case GatherWord::Runs:
            return fromHost && v[0] && v[1] && v[3] < kGatherKinds && v[4] && v[5] < seats && v[6] < masks && !(v[6] >> v[5] & 1u) && !((v[7] | v[8]) & ~v[6]) && !(v[7] & v[8]) &&
                   v[9] <= static_cast<uint32_t>(kGatherMs / 1000.0);
        case GatherWord::Over: return fromHost && v[0] && v[2] < kGatherKinds && v[3] && v[4] < seats && v[5] && v[5] < static_cast<uint32_t>(Gather::End::Count) && v[6] < masks;
        case GatherWord::Refused: return fromHost && v[0] && v[1] && v[1] < static_cast<uint32_t>(Gather::Answer::Count);
        case GatherWord::Mode: return fromHost && v[0] < kGatherModes;
        case GatherWord::Joined: return fromHost && v[0] < kGatherKinds && v[1] && v[2] <= 1;
        case GatherWord::Doing: return v[0] < kGatherKinds && v[1] && v[2] <= GatherWord::Alone;
        case GatherWord::Lacks: return v[0] && (fromHost ? v[1] <= 1 : fromGuest && !v[1]);
        default: return false;
        }
    }
}
