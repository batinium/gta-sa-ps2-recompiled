// [sa] See session.h.
#include "net/session.h"

#include "util/sha256.h"
#include "util/vec3.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>

namespace sa_net
{
    namespace
    {
        constexpr double kHelloEveryMs = 500.0, kPingEveryMs = 1000.0;
        constexpr double kSeatRestMs = 3000.0;    // a seat stays empty this long after a player left: the others hear of it in between
        constexpr double kOwnSeatMs = Session::kTimeoutMs + kSeatRestMs + 5000.0; // so long the host may still hold the seat of a guest who lost the line
        constexpr double kAsleepMs = 2000.0;      // no poll for this long: the device slept
        constexpr double kCookieMs = 10000.0;     // a cookie is good for one to two of these
        constexpr int kReadsPerPoll = 512;        // a flood cannot hold up the frame
        constexpr double kGuestPerSecond = 500.0, kCrowdsPerSecond = 60.0, kStrangerPerSecond = 80.0; // datagrams a guest / all strangers together may send: seven guests at once ask twice a second each, and check beside it

        // Of these, States and messages (each counted once, however often it had to come). A game sends 60 States; what a player does in the wildest
        // fight is well below half of the messages (Counters::mostEvents, `most=` of `net`). A State too many is dropped, a message too many is not confirmed and comes again
        constexpr double kStatesPerSecond = 150.0, kEventsPerSecond = 200.0;

        constexpr double kTidyMs = 500.0, kBriefMs = 1000.0;
        constexpr double kStuckMs = 3000.0; // with a full queue: nothing confirmed for this long
        constexpr size_t kEventsWaiting = 512, kEventWindow = 32, // of one player for one other; of all, on the way
                          kCrowdsWaiting = 16 * kMaxPlayers;
        constexpr size_t kEventsKept = 16384, kKeptOfOne = kEventsKept / 2; // come, and not taken by the game yet: a pause of minutes
        constexpr size_t kAroundBytes = 28; // UDP and IP put this much around every datagram
        // An event that is not confirmed goes out again after so long, the first time before any answer can be here: what is lost (a shot,
        // a crash) would be seen too late otherwise.
        constexpr double kEventAgainMs[] = {35.0, 70.0, 140.0, 200.0};
        constexpr size_t kMostKnown = 256, kMostKnocks = 4;
        constexpr double kKnockMs = 5000.0, kNoMs = 120000.0, kKickMs = 60000.0, kBlockedIpMs = 600000.0; // a visitor who has gone; how long a no holds, and a kick
        constexpr int kStretchRounds = 20000; // some ten milliseconds, once per session

        // a token bucket with one second's worth of room; false: too many
        bool allowed(double &tokens, double &at, double perSecond, double now)
        {
            tokens = std::min(perSecond, tokens + (now - at) * perSecond / 1000.0);
            at = now;
            if (tokens < 1.0)
                return false;
            tokens -= 1.0;
            return true;
        }
        bool due(double &next, double every, double now)
        {
            if (now < next)
                return false;
            next = now - next > every ? now + every : next + every; // keeps the rate, does not make up for a long pause
            return true;
        }
    }

    const char *reasonLine(Reason r)
    {
        static const char *const kLine[] = {
            "It ended.",
            "The game is full.",
            "The two games are different versions. Both need the same one.",
            "The two games are different versions. Both need the same one.",
            "The host ended the game.",
            "No connection to the other game.",
            "The join code is wrong.",
            "The host has removed you from the game.",
            "The host has blocked you. You cannot join this game.",
            "The host has locked the game: nobody new gets in now.",
            "The host said no.",
            "The host is being asked...",
            "The players voted to kick you. You can come back in 5 minutes.",
            "This code has run out. Ask the host for the new one.",
        };
        static_assert(sizeof kLine / sizeof *kLine == static_cast<size_t>(Reason::Count), "one line per Reason");
        return kLine[r < Reason::Count ? static_cast<size_t>(r) : 0];
    }

    std::string visitorTag(uint64_t who)
    {
        char t[8];
        std::snprintf(t, sizeof t, "#%04X", static_cast<unsigned>(who & 0xFFFFu));
        return t;
    }

    uint32_t Session::randomToken()
    {
        uint32_t t = 0;
        while (!t)
            t = static_cast<uint32_t>(m_random());
        return t;
    }

    void Session::forgetOthers()
    {
        static std::atomic<uint32_t> s_connections{0};
        m_connection = ++s_connections;
        m_id = -1;
        m_token = 0, m_seq = 0, m_present = 0;
        m_line = {};
        m_clock = {};
        m_rules = m_choices = 0;
        m_crowd.clear(), m_events.clear(), m_kept.fill(0), m_voteNews.clear();
        m_vote = {}, m_voteSeen = 0;
        m_links = {};
        std::memset(m_names, 0, sizeof m_names);
        m_pingMs = -1;
        for (Remote &r : m_remotes)
            r = {};
    }
    void Session::start()
    {
        m_why.clear();
        forgetOthers();
        m_cookie = 0, m_haveKey = false;
        m_lost = m_hold = m_asked = m_cannotAnswer = false, m_refusal = Reason::None;
        m_nonce = randomToken();
        m_heard = m_nextHello = m_nextState = m_nextPing = 0;
        m_strangerAllowance = m_strangerAt = 0;
        m_count = {};
        for (uint64_t &s : m_secret)
            s = (static_cast<uint64_t>(m_random()) << 32) | m_random();
        m_guests = {};
        m_openJoin = m_waitsForYes = m_keptOut = false;
        m_aside.clear(), m_known.clear(), m_blockedIps.clear(), m_knocks.clear(), m_no.clear();
        m_ballot = {};
        m_letInAt = 0, m_oldCodes.clear(), m_oldKeys.clear();
    }

    bool Session::host(const Address &at, int maxPlayers, const std::string &code, std::string &why)
    {
        leave();
        start();
        if (!m_udp.listen(at, why))
            return m_why = why, false;
        useCode(code);
        m_phase = Phase::Hosting;
        m_id = 0;
        m_maxPlayers = std::max(2, std::min({maxPlayers, kMaxPlayers, int{m_limits.mostPlayers}})); // [bully] a game may have room for fewer
        m_nets = ownNetworks();
        return true;
    }
    bool Session::changeCode(const std::string &code)
    {
        if (m_phase != Phase::Hosting)
            return false;
        constexpr size_t kMostOld = 2; // each takes a moment to prepare
        if (!m_code.empty())
            m_oldCodes.push_back(m_code);
        if (m_oldCodes.size() > kMostOld)
            m_oldCodes.erase(m_oldCodes.begin());
        useCode(code);
        m_oldKeys.clear();
        for (const std::string &old : m_oldCodes) // with the salt of now: so a code from before can be told from a wrong one
            m_oldKeys.push_back(seal::stretch(old, m_salt.data(), m_salt.size(), kStretchRounds));
        return true;
    }
    // Anybody may ask for a Challenge. The salt and the host's number in it are the same every time, also in the next session with this code:
    // two different answers would let a stranger try out codes at home, without a word from somebody who knows it.
    void Session::useCode(const std::string &code)
    {
        m_code = cleanCode(code);
        const Key salt = seal::Hmac(m_install.data(), m_install.size()).add("salt", 4).add(m_code.data(), m_code.size()).done();
        std::copy(salt.begin(), salt.begin() + static_cast<std::ptrdiff_t>(m_salt.size()), m_salt.begin());
        m_key = seal::stretch(m_code, m_salt.data(), m_salt.size(), kStretchRounds);
    }
    uint64_t Session::hostIdPad() const { return sa_util::le64(derive("host id", Message{}).data()); }

    bool Session::join(const std::vector<Address> &to, const std::string &code, std::string &why, double forMs)
    {
        leave();
        start();
        bool open = false;
        for (size_t i = 0; i < to.size() && !open; ++i) // a computer without a VPN has no way to the host's address in one
            open = m_udp.connect(to[i], why);
        if (!open)
            return m_why = why, false;
        m_code = cleanCode(code);
        m_phase = Phase::Joining;
        m_to = to, m_at = to.size() - 1; // the first poll goes to the first one
        m_lookMs = forMs, m_lookUntil = m_tryUntil = 0;
        return true;
    }
    bool Session::joinOpen(const std::string &code, std::string &why, double forMs)
    {
        leave();
        start();
        if (!m_udp.anyPort(why))
            return m_why = why, false;
        m_code = cleanCode(code);
        m_openJoin = true;
        m_phase = Phase::Joining;
        m_to.clear(), m_at = 0, m_host = {};
        m_lookMs = forMs, m_lookUntil = m_tryUntil = 0;
        return true;
    }
    void Session::addWay(const Address &a)
    {
        constexpr size_t kMostWays = 10;
        if (m_openJoin && m_phase == Phase::Joining && m_to.size() < kMostWays && std::find(m_to.begin(), m_to.end(), a) == m_to.end())
            m_to.push_back(a);
    }
    bool Session::takeAside(Address &from, std::vector<uint8_t> &data)
    {
        if (m_aside.empty())
            return false;
        from = m_aside.front().first, data = std::move(m_aside.front().second);
        m_aside.pop_front();
        return true;
    }
    void Session::greet(double now)
    {
        std::string why;
        if (m_openJoin)
            m_host = {};
        else
        {
            m_host = m_to[m_at];
            m_udp.connect(m_host, why); // it cannot now (no network at the moment): tried again with the next greeting
        }
        m_nonce = randomToken(), m_cookie = 0;
        m_haveKey = false; // a host that was started again has another salt
        m_nextHello = now, m_tryUntil = now + kTryMs;
    }
    void Session::tryNext(double now)
    {
        if ((m_openJoin || m_at + 1 >= m_to.size()) && m_refusal != Reason::None)
            return end(reasonLine(m_refusal));
        m_waitsForYes = false; // no word for some seconds
        if (m_openJoin)
            return greet(now);
        m_at = (m_at + 1) % m_to.size();
        greet(now);
    }
    void Session::refused(Reason r, double now)
    {
        if (m_lost && r == Reason::Full && now - m_lostAt < kOwnSeatMs)
            return; // the host may not know yet that this player is gone: it asks again
        m_waitsForYes = r == Reason::Asking;
        if (m_waitsForYes)
        {
            m_tryUntil = now + kTryMs; // the host is being asked: it goes on asking too
            return;
        }
        m_refusal = r;
        tryNext(now); // another address of the list may be the right one
    }
    void Session::lineLost(double now)
    {
        forgetOthers();
        m_phase = Phase::Joining;
        m_lost = true, m_lostAt = now;
        m_lookMs = kLookMs, m_lookUntil = 0;
        m_refusal = Reason::None, m_waitsForYes = false;
        m_to = {m_host}, m_at = 0;
        greet(now);
    }

    void Session::end(const std::string &why)
    {
        m_udp.close();
        m_phase = Phase::Ended;
        m_why = why;
        m_id = -1;
        for (Remote &r : m_remotes)
            r = {};
    }

    void Session::leave()
    {
        Message m;
        m.type = Type::Leave;
        m.reason = Reason::Bye;
        m_udp.setTestLink(0, 0, 0); // nothing sends a held-back datagram after this
        if (m_phase == Phase::Joined)
            sendTo(0, m, m_now);
        else if (m_phase == Phase::Hosting)
            for (int again = 0; again < 3; ++again) // nobody confirms it, and who misses it looks for this host for minutes
                for (int i = 1; i < kMaxPlayers; ++i)
                    if (m_guests[i].here)
                        sendTo(i, m, m_now);
        end("");
        m_phase = Phase::Off;
    }

    void Session::send(const Address &to, Message m, uint32_t token, double now)
    {
        m.token = token;
        const std::vector<uint8_t> d = encodeMessage(m);
        m_udp.send(to, d, now);
        ++m_count.sent, m_count.sentBytes += d.size() + kAroundBytes;
    }

    void Session::sendTo(int partner, Message m, double now)
    {
        const bool host = m_phase == Phase::Hosting;
        Line &l = host ? m_guests[partner].line : m_line;
        m.token = host ? m_guests[partner].token : m_token;
        const std::vector<uint8_t> d = seal::sealUp(l.out, ++l.sent, encodeMessage(m), kHeaderBytes);
        m_udp.send(host ? m_guests[partner].at : m_host, d, now);
        ++m_count.sent, m_count.sentBytes += d.size() + kAroundBytes;
    }

    Key Session::derive(const Key &k, const char *what, const Message &m)
    {
        std::vector<uint8_t> d(what, what + std::strlen(what));
        sa_util::putLe32(d, m.nonce);
        sa_util::putLe32(d, m.newToken);
        d.push_back(m.playerId), d.push_back(m.maxPlayers);
        sa_util::putLe64(d, m.cookie);
        sa_util::putLe64(d, m.hostNonce);
        return seal::Hmac(k.data(), k.size()).add(d.data(), d.size()).done();
    }
    void Session::makeLine(Line &l, const Message &welcome, bool host) const
    {
        l = {};
        l.out = derive(host ? "to the guest" : "to the host", welcome);
        l.in = derive(host ? "to the host" : "to the guest", welcome);
    }

    std::string Session::name(int player) const
    {
        return player == m_id ? m_own : player >= 0 && player < kMaxPlayers ? m_names[player] : "";
    }

    // ---- events ----
    bool Session::queueEvent(Link &l, const ModEvent &e)
    {
        if (l.behind[e.from].size() >= kEventsWaiting)
            return false;
        l.behind[e.from].push_back(e);
        moveUp(l);
        return true;
    }
    void Session::moveUp(Link &l)
    {
        for (size_t none = 0; none < l.behind.size() && l.out.size() < kEventWindow; l.turn = (l.turn + 1) % l.behind.size())
            if (std::deque<ModEvent> &next = l.behind[l.turn]; next.empty())
                ++none;
            else
                l.out.push_back({next.front()}), next.pop_front(), none = 0;
    }
    bool Session::sendEvent(ModEvent e)
    {
        if (m_phase != Phase::Hosting && m_phase != Phase::Joined)
            return false;
        e.from = static_cast<uint8_t>(m_id);
        if (e.id == kEventVote || !validEvent(e) || (e.to != kToAll && !(players() >> e.to & 1)))
            return false;
        if (m_phase == Phase::Joined)
            return queueEvent(m_links[0], e) && (atOnce(0, e), true);
        // To everybody or to nobody: who is told that it did not go sends it again, and the others would get it twice
        for (int i = 1; i < kMaxPlayers; ++i)
            if ((e.to == kToAll || e.to == i) && !roomFor(i, m_id) && m_guests[i].here)
                return false;
        bool any = e.to == kToAll || e.to == m_id;
        for (int i = 1; i < kMaxPlayers; ++i)
            if (m_guests[i].here && (e.to == kToAll || e.to == i))
                any = queueEvent(m_links[i], e), atOnce(i, e);
        return any;
    }
    // Host: is there room for one more of `from`? A guest who confirms nothing any more, and whose queue is full, has missed something. Their line counts as cut: they come back by
    // themselves and are told everything anew, and the others do not wait for them
    bool Session::roomFor(int seat, int from)
    {
        const Link &l = m_links[seat];
        if (!m_guests[seat].here || l.behind[static_cast<size_t>(from)].size() < kEventsWaiting)
            return true;
        if (l.out.front().tries && m_now - l.out.front().left > kStuckMs)
            dropGuest(seat, Reason::Timeout, m_now);
        return false;
    }
    double Session::answerMs(int player) const
    {
        const double own = m_links[m_phase == Phase::Joined ? 0 : std::clamp(player, 0, kMaxPlayers - 1)].wayMs;
        return (own < 0 ? 80.0 : std::min(own, 400.0)) * (m_phase == Phase::Joined && player != 0 ? 2.0 : 1.0); // another guest's go through the host
    }
    double Session::wayMs(int player) const
    {
        if (m_phase == Phase::Joined)
            return player == 0 ? m_pingMs : -1;
        return m_phase == Phase::Hosting && player > 0 && player < kMaxPlayers && m_guests[player].here ? m_links[player].wayMs : -1;
    }
    bool Session::takeEvent(ModEvent &out)
    {
        while (!m_events.empty() && stale(m_events.front()))
            --m_kept[m_events.front().event.from], m_events.pop_front();
        if (m_events.empty())
            return false;
        out = m_events.front().event;
        --m_kept[out.from], m_events.pop_front();
        return true;
    }
    bool Session::stale(const Came &c) const { return m_limits.keep && m_now - c.event.came > kBriefMs && m_limits.keep(c.event).how == Keep::Brief; }
    // A game that stands takes nothing, for minutes maybe. What comes is confirmed all the same, so nobody waits for it; of what only says how
    // something is now, the newest is enough. Messages less than half a second old stay as they came: a move that begins and ends in one frame is two
    void Session::keepEvent(const ModEvent &e, uint32_t seq)
    {
        if (m_limits.keep && !m_events.empty() && m_now - m_events.front().event.came > kTidyMs)
        {
            const Keep k = m_limits.keep(e);
            bool old = false; // a newer one of the same overtook it
            const auto same = [&](const Came &c) {
                if (k.how != Keep::Last || c.event.id != e.id || c.event.from != e.from)
                    return false;
                const Keep other = m_limits.keep(c.event);
                return other.how == Keep::Last && other.key == k.key;
            };
            m_events.erase(std::remove_if(m_events.begin(), m_events.end(), [&](const Came &c) {
                               bool goes = stale(c);
                               if (!goes && same(c))
                               {
                                   const bool newer = static_cast<int32_t>(seq - c.seq) > 0;
                                   old = old || !newer;
                                   goes = newer && m_now - c.event.came > kTidyMs;
                               }
                               m_kept[c.event.from] -= goes;
                               return goes;
                           }),
                           m_events.end());
            if (old)
                return;
        }
        if (m_kept[e.from] >= kKeptOfOne) // another guest has filled a half: the others need room as well
            return;
        ++m_kept[e.from];
        m_events.push_back({e, seq});
        m_events.back().event.came = m_now;
    }
    void Session::eventMessage(Link &l, const Message &m, int seat)
    {
        if (m.type == Type::EventAck)
        {
            const uint32_t done = m.seq - l.first;
            if (done == 0 || done > l.out.size())
                return;
            if (const Waiting &w = l.out[done - 1]; w.tries == 1) // sent twice: which one is answered is not known
                l.wayMs = l.wayMs < 0 ? m_now - w.left : l.wayMs + (m_now - w.left - l.wayMs) * 0.25;
            l.out.erase(l.out.begin(), l.out.begin() + static_cast<std::ptrdiff_t>(done));
            l.first = m.seq;
            return moveUp(l);
        }
        l.ack = true; // also for one that came twice: the first answer was lost
        const uint32_t ahead = m.seq - l.expect;
        if (ahead >= kEventWindow || m_events.size() >= kEventsKept || (!seat && m_kept[0] >= kKeptOfOne) || l.early.count(m.seq)) // full: not confirmed, it comes again
            return;
        if (Guest &g = m_guests[seat]; seat)
        {
            if (!allowed(g.events, g.eventsAt, kEventsPerSecond, m_now)) // the same: it comes again, a little later
                return static_cast<void>(++m_count.limited);
            countSaid(g, g.saidEvents);
        }
        // One before it is missing. The game's own (a shot, a push) do not wait for it, they would be late; a mod's keep their order.
        const bool now = ahead == 0 || m.event.id < kAnyOrderBelow;
        if (now)
            deliver(m.event, seat, m.seq);
        l.early.emplace(m.seq, now ? std::nullopt : std::optional<ModEvent>(m.event));
        for (auto it = l.early.find(l.expect); it != l.early.end(); it = l.early.find(++l.expect))
        {
            if (it->second)
                deliver(*it->second, seat, it->first);
            l.early.erase(it);
        }
    }
    void Session::countSaid(Guest &g, uint32_t &said)
    {
        if (m_now - g.second >= 1000.0)
            g.second = m_now, g.saidStates = g.saidEvents = 0;
        ++said;
        m_count.mostStates = std::max(m_count.mostStates, g.saidStates), m_count.mostEvents = std::max(m_count.mostEvents, g.saidEvents);
    }
    void Session::deliver(const ModEvent &e, int seat, uint32_t seq)
    {
        if (seat ? e.from != seat : e.from == m_id)
            return;
        if (e.id == kEventVote) // between a guest and the host only: never passed on
            return voteWord(e);
        if (e.to == kToAll || e.to == m_id)
            keepEvent(e, seq);
        if (seat) // the host passes it on
            for (int i = 1; i < kMaxPlayers; ++i)
                if (i != seat && m_guests[i].here && (e.to == kToAll || e.to == i) && roomFor(i, seat))
                    queueEvent(m_links[i], e); // full: only what this one says is lost, and only for a guest who is that far behind
    }
    void Session::serveLink(int partner, double now)
    {
        Link &l = m_links[partner];
        if (l.ack)
        {
            Message m;
            m.type = Type::EventAck, m.seq = l.expect;
            sendTo(partner, m, now);
            l.ack = false;
        }
        for (size_t k = 0; k < l.out.size(); ++k)
        {
            Waiting &w = l.out[k];
            if (now < w.again)
                continue;
            if (w.tries == 0)
                w.left = now;
            w.again = now + kEventAgainMs[std::min<size_t>(static_cast<size_t>(w.tries++), std::size(kEventAgainMs) - 1)];
            Message m;
            m.type = Type::Event, m.seq = l.first + static_cast<uint32_t>(k), m.event = w.event;
            sendTo(partner, m, now);
        }
    }

    // ---- cars and people ----
    void Session::sendCrowd(const std::vector<CrowdOne> &all, double now)
    {
        if (m_phase != Phase::Hosting && m_phase != Phase::Joined)
            return;
        Message m;
        m.type = Type::Crowd;
        m.crowd.from = static_cast<uint8_t>(m_id), m.crowd.time = static_cast<uint32_t>(std::fmod(now, 4294967296.0));
        if (m_phase == Phase::Hosting)
        {
            m.crowd.all = all;
            return passCrowd(m.crowd, 0, now);
        }
        for (size_t at = 0; at < all.size(); at += kCrowdMax)
        {
            m.crowd.all.assign(all.begin() + static_cast<std::ptrdiff_t>(at), all.begin() + static_cast<std::ptrdiff_t>(std::min(all.size(), at + kCrowdMax)));
            sendTo(0, m, now);
        }
    }
    void Session::passCrowd(const CrowdPart &c, int from, double now)
    {
        Message m;
        m.type = Type::Crowd;
        m.crowd.from = c.from, m.crowd.time = c.time;
        for (int i = 1; i < kMaxPlayers; ++i)
        {
            if (i == from || !m_guests[i].here)
                continue;
            const Remote &to = m_remotes[i];
            m.crowd.all.clear();
            for (const CrowdOne &e : c.all)
            {
                if (to.heard > 0 && sa_util::dist3(e.pos, to.at) > kCrowdMetres) // where a guest is that has sent no State yet is not known
                    continue;
                m.crowd.all.push_back(e);
                if (m.crowd.all.size() == kCrowdMax)
                    sendTo(i, m, now), m.crowd.all.clear();
            }
            if (!m.crowd.all.empty())
                sendTo(i, m, now);
        }
    }
    void Session::passState(const Message &m, int from, double now)
    {
        for (int i = 1; i < kMaxPlayers; ++i)
            if (i != from && m_guests[i].here && (m.state.seq % kFarEvery == 0 || !(m_remotes[i].heard > 0 && sa_util::dist3(m.state.pos, m_remotes[i].at) > kFarMetres)))
                sendTo(i, m, now);
    }
    bool Session::takeCrowd(CrowdPart &out)
    {
        if (m_crowd.empty())
            return false;
        out = std::move(m_crowd.front());
        m_crowd.pop_front();
        return true;
    }

    void Session::answerLook(const Address &from, const Message &m, double now)
    {
        Message a;
        a.type = Type::Here;
        a.nonce = m.nonce, a.gameVersion = m_gameVersion;
        for (int i = 0; i < kMaxPlayers; ++i)
            a.players = static_cast<uint8_t>(a.players + (players() >> i & 1));
        a.maxPlayers = static_cast<uint8_t>(m_maxPlayers);
        a.code = !m_code.empty();
        std::memcpy(a.names[0], m_own, kNameBytes);
        send(from, a, 0, now);
    }

    uint8_t Session::players() const
    {
        if (m_phase == Phase::Joined)
            return static_cast<uint8_t>(m_present | (1u << m_id));
        uint8_t mask = m_phase == Phase::Hosting ? 1 : 0;
        for (int i = 1; i < kMaxPlayers; ++i)
            if (m_guests[i].here)
                mask |= static_cast<uint8_t>(1u << i);
        return mask;
    }

    bool Session::remote(int player, double nowMs, PlayerState &out)
    {
        if (player < 0 || player >= kMaxPlayers || player == m_id || !(players() >> player & 1) || nowMs - m_remotes[player].heard > kTimeoutMs)
            return false;
        return m_remotes[player].motion.sample(nowMs, out);
    }

    double Session::quietMs(int player) const
    {
        if (player < 0 || player >= kMaxPlayers)
            return -1;
        const double last = std::max(m_remotes[player].heard, m_phase == Phase::Hosting ? m_guests[player].heard : player == 0 ? m_heard : 0.0);
        return last > 0 ? std::max(0.0, m_now - last) : -1;
    }

    // The proof that a guest really has the address it sends from: it must give back what was sent there. Made from the address, so the
    // host has to remember nothing.
    uint64_t Session::cookieOf(const Address &a, uint32_t nonce, uint32_t round) const
    {
        std::vector<uint8_t> d;
        for (uint64_t s : m_secret)
            sa_util::putLe64(d, s);
        sa_util::putLe32(d, a.ip);
        sa_util::putLe16(d, a.port);
        sa_util::putLe32(d, nonce);
        sa_util::putLe32(d, round);
        const uint64_t c = std::strtoull(sa_util::sha256Hex(d.data(), d.size()).substr(0, 16).c_str(), nullptr, 16);
        return c ? c : 1;
    }

    void Session::takeState(const PlayerState &s, double now)
    {
        m_remotes[s.id].heard = now;
        std::copy(s.pos, s.pos + 3, m_remotes[s.id].at);
        m_remotes[s.id].motion.push(s, now);
    }

    void Session::dropGuest(int seat, Reason r, double now)
    {
        Guest &g = m_guests[seat];
        Message m;
        m.type = Type::Leave;
        m.reason = r;
        if (r != Reason::Bye)
            sendTo(seat, m, now);
        g = {};
        g.freeAt = now + kSeatRestMs;
        m_remotes[seat] = {};
        m_links[seat] = {};
        std::memset(m_names[seat], 0, kNameBytes);
        m_nextPing = now; // tell the others at once
    }

    bool Session::isNear(uint32_t ip) const
    {
        return privateRange(ip) || vpnRange(ip) || ip >> 24 == 127 || inNet(ip, 0xA9FE0000u, 16) ||
               std::any_of(m_nets.begin(), m_nets.end(), [ip](const Network &n) { return n.mask && ((n.ip ^ ip) & n.mask) == 0; });
    }
    bool Session::playsFrom(const Address &a) const
    {
        return std::any_of(m_guests.begin(), m_guests.end(), [&a](const Guest &g) { return g.here && g.at == a; });
    }
    Session::Visitor Session::visitor(int player) const
    {
        return m_phase == Phase::Hosting && player > 0 && player < kMaxPlayers && m_guests[player].here ? m_guests[player].visitor : Visitor{};
    }
    std::vector<Session::Visitor> Session::asking() const
    {
        std::vector<Visitor> v;
        for (const Knock &k : m_knocks)
            if (m_now - k.heard < kKnockMs)
                v.push_back(k.visitor);
        return v;
    }
    void Session::decide(uint64_t who, bool yes)
    {
        m_knocks.erase(std::remove_if(m_knocks.begin(), m_knocks.end(), [who](const Knock &k) { return k.visitor.who == who; }), m_knocks.end());
        if (yes && m_known.size() < kMostKnown)
            m_known.push_back(who), m_no.erase(who), m_letInAt = m_now;
        else if (!yes && m_no.size() < kMostKnown)
            m_no[who] = {m_now + kNoMs, Reason::Declined};
    }
    void Session::sendOut(int player, Reason why)
    {
        const Visitor v = visitor(player);
        if (!v.who)
            return;
        m_known.erase(std::remove(m_known.begin(), m_known.end(), v.who), m_known.end());
        if (why == Reason::Blocked)
        {
            m_blocked.push_back(v.who);
            if (m_blockedIps.size() < kMostKnown)
                m_blockedIps[m_guests[player].at.ip] = m_now + kBlockedIpMs;
        }
        else if (m_no.size() < kMostKnown)
            m_no[v.who] = {m_now + (why == Reason::VotedOut ? kVotedOutMs : kKickMs), why};
        Message m;
        m.type = Type::Leave, m.reason = why;
        for (int again = 0; again < 2; ++again) // nobody confirms it
            sendTo(player, m, m_now);
        dropGuest(player, m.reason, m_now);
    }

    // ---- a vote to kick ----
    void Session::ballotPlayers(Ballot::Players &who) const
    {
        for (int p = 0; p < kMaxPlayers; ++p)
            who[p] = p == 0 ? ~0ull : visitor(p).who;
    }
    void Session::startVote(int target)
    {
        if (m_phase == Phase::Hosting)
            voteStart(0, target);
        else if (m_phase == Phase::Joined && target > 0 && target < kMaxPlayers && target != m_id)
            sendVote(0, {VoteWord::Start, static_cast<uint32_t>(target)});
    }
    void Session::sayVote(bool yes)
    {
        if (!m_vote.id || m_vote.said || m_vote.target == m_id)
            return;
        m_vote.said = true;
        Ballot::Players who;
        if (m_phase == Phase::Hosting)
            ballotPlayers(who), m_ballot.say(0, m_vote.id, yes, who);
        else
            sendVote(0, {VoteWord::Say, m_vote.id, yes});
    }
    bool Session::takeVoteNews(VoteNews &out)
    {
        if (m_voteNews.empty())
            return false;
        out = m_voteNews.front();
        m_voteNews.pop_front();
        return true;
    }
    void Session::sendVote(int seat, const VoteWord &v)
    {
        ModEvent e = voteEvent(static_cast<uint8_t>(seat), v);
        e.from = static_cast<uint8_t>(m_id);
        queueEvent(m_links[seat], e); // a guest's links: [0], the host
    }
    void Session::voteStart(int by, int target)
    {
        Ballot::Players who;
        ballotPlayers(who);
        const Ballot::Answer a = m_ballot.start(by, target, who, m_now);
        if (a != Ballot::Answer::Ok)
            return by ? sendVote(by, {VoteWord::Refused, static_cast<uint32_t>(a)}) : voteRefused(a);
        for (int p = 1; p < kMaxPlayers; ++p)
            if (m_guests[p].here)
                sendVote(p, {VoteWord::Runs, m_ballot.running(), static_cast<uint32_t>(target), static_cast<uint32_t>(by), static_cast<uint32_t>(kVoteMs / 1000)});
        voteRuns(m_ballot.running(), target, by, kVoteMs / 1000);
    }
    void Session::voteWord(const ModEvent &e)
    {
        VoteWord v;
        const bool host = m_phase == Phase::Hosting;
        if (!readVote(e, host, v) || m_voteNews.size() >= 16)
            return;
        Ballot::Players who;
        if (v.kind == VoteWord::Start)
            voteStart(e.from, static_cast<int>(v.a));
        else if (v.kind == VoteWord::Say)
            ballotPlayers(who), m_ballot.say(e.from, v.a, v.b != 0, who);
        else if (v.kind == VoteWord::Runs && v.a > m_voteSeen)
            voteRuns(v.a, static_cast<int>(v.b), static_cast<int>(v.c), v.d);
        else if (v.kind == VoteWord::Over)
            voteOver(v.a, static_cast<Ballot::End>(v.c));
        else if (v.kind == VoteWord::Refused)
            voteRefused(static_cast<Ballot::Answer>(v.a));
    }
    void Session::voteRuns(uint32_t id, int target, int by, double seconds)
    {
        m_vote = {id, by, target, name(by), name(target), m_now + seconds * 1000.0, by == m_id};
        m_voteNews.push_back({VoteNews::Runs, m_vote});
    }
    void Session::voteOver(uint32_t id, Ballot::End how)
    {
        m_voteSeen = std::max(m_voteSeen, id);
        if (m_vote.id != id)
            return;
        m_voteNews.push_back({how == Ballot::End::Kicked ? VoteNews::Kicked : VoteNews::Stays, m_vote});
        m_vote = {};
    }
    void Session::serveVote(double now)
    {
        if (m_phase == Phase::Joined && m_vote.id && now > m_vote.until + 5000.0) // the host's word never came
            m_vote = {};
        if (m_phase != Phase::Hosting || !m_ballot.running())
            return;
        Ballot::Players who;
        ballotPlayers(who);
        const uint32_t id = m_ballot.running();
        const int target = m_ballot.target();
        const Ballot::End how = m_ballot.look(who, now);
        if (how == Ballot::End::None)
            return;
        for (int p = 1; p < kMaxPlayers; ++p)
            if (m_guests[p].here && (p != target || how == Ballot::End::Stays))
                sendVote(p, {VoteWord::Over, id, static_cast<uint32_t>(target), static_cast<uint32_t>(how)});
        voteOver(id, how);
        if (how == Ballot::End::Kicked)
            sendOut(target, Reason::VotedOut);
    }

    // a guest with the right code; false: `no` says why
    bool Session::admits(const Address &from, const Visitor &v, double now, Reason &no)
    {
        const auto has = [](const auto &list, auto x) { return std::find(list.begin(), list.end(), x) != list.end(); };
        if (has(m_blocked, v.who))
            return no = Reason::Blocked, false;
        if (const auto it = m_no.find(v.who); it != m_no.end())
        {
            if (now < it->second.until)
                return no = it->second.reason, false;
            m_no.erase(it);
        }
        if (has(m_known, v.who))
            return true;
        if (const auto it = m_blockedIps.find(from.ip); it != m_blockedIps.end() && now < it->second)
            return no = Reason::Blocked, false;
        if (m_locked)
            return no = Reason::Locked, false;
        if (m_askFirst)
        {
            m_knocks.erase(std::remove_if(m_knocks.begin(), m_knocks.end(), [&](const Knock &k) { return now - k.heard >= kKnockMs; }), m_knocks.end());
            auto it = std::find_if(m_knocks.begin(), m_knocks.end(), [&v](const Knock &k) { return k.visitor.who == v.who; });
            if (it == m_knocks.end() && m_knocks.size() < kMostKnocks)
                it = m_knocks.insert(it, Knock{v, now});
            if (it != m_knocks.end())
                it->heard = now;
            return no = Reason::Asking, false;
        }
        return true;
    }

    void Session::hello(const Address &from, const Message &m, double now)
    {
        Message a;
        a.nonce = m.nonce;
        auto refuse = [&](Reason r) {
            a.type = Type::Refuse;
            a.reason = r;
            send(from, a, 0, now);
        };
        if (m.gameVersion != m_gameVersion)
            return refuse(Reason::OtherGame);
        const uint32_t round = static_cast<uint32_t>(now / kCookieMs);
        if (!m.cookie || (m.cookie != cookieOf(from, m.nonce, round) && m.cookie != cookieOf(from, m.nonce, round - 1)))
        {
            a.type = Type::Challenge;
            a.cookie = cookieOf(from, m.nonce, round);
            std::memcpy(a.salt, m_salt.data(), m_salt.size());
            a.hostId = sa_util::le64(seal::Hmac(m_install.data(), m_install.size()).add("host", 4).done().data()) ^ hostIdPad();
            return send(from, a, 0, now);
        }
        Visitor visitor;
        {
            Message said;
            said.nonce = m.nonce, said.cookie = m.cookie;
            const Key pad = derive("who", said);
            const auto proves = [&](const Key &k) {
                said.hostNonce = sa_util::le64(seal::Hmac(k.data(), k.size()).add(m.who, sizeof m.who).done().data()); // the proof is for these bytes too
                return seal::equalBytes(derive(k, "hello", said).data(), m.proof, sizeof m.proof);
            };
            if (!proves(m_key))
                return refuse(std::any_of(m_oldKeys.begin(), m_oldKeys.end(), proves) ? Reason::CodeOver : Reason::WrongCode);
            uint8_t who[sizeof m.who];
            for (size_t i = 0; i < sizeof who; ++i)
                who[i] = m.who[i] ^ pad[i];
            char name[kNameBytes];
            std::memcpy(name, who + 16, kNameBytes);
            if (!validName(name))
                return refuse(Reason::OtherGame);
            visitor.name = name;
            visitor.who = std::max<uint64_t>(1, sa_util::le64(seal::Hmac(who, 16).add("player", 6).done().data())); // what the host keeps is not the key itself
        }
        int seat = 0;
        for (int i = 1; i < m_maxPlayers && !seat; ++i)
            if (m_guests[i].here && m_guests[i].at == from && m_guests[i].nonce == m.nonce)
                seat = i; // its Welcome was lost: the same one again
        if (Reason no = Reason::None; !seat && !admits(from, visitor, now, no))
            return refuse(no);
        for (int i = 1; i < m_maxPlayers && !seat; ++i)
            if (!m_guests[i].here && now >= m_guests[i].freeAt)
            {
                seat = i;
                Guest &g = m_guests[i];
                g = {};
                g.here = true, g.at = from, g.token = randomToken(), g.nonce = m.nonce, g.visitor = visitor;
                if (m_known.size() < kMostKnown && std::find(m_known.begin(), m_known.end(), visitor.who) == m_known.end())
                    m_known.push_back(visitor.who);
                g.allowance = kGuestPerSecond, g.crowds = kCrowdsPerSecond, g.states = kStatesPerSecond, g.events = kEventsPerSecond, g.allowedAt = g.crowdsAt = g.statesAt = g.eventsAt = now;
                g.welcome.nonce = m.nonce, g.welcome.newToken = g.token, g.welcome.playerId = static_cast<uint8_t>(i);
                g.welcome.maxPlayers = static_cast<uint8_t>(m_maxPlayers);
                g.welcome.hostNonce = static_cast<uint64_t>(m_random()) << 32 | m_random();
                makeLine(g.line, g.welcome, true);
                std::memcpy(g.welcome.proof, derive("welcome", g.welcome).data(), sizeof g.welcome.proof);
                m_remotes[i] = {};
                m_links[i] = {};
                std::memset(m_names[i], 0, kNameBytes);
                m_nextPing = now;
            }
        if (!seat)
        {
            for (int i = 1; i < m_maxPlayers; ++i)
                if (!m_guests[i].here)
                    return; // a seat is free in a moment: it asks again
            return refuse(Reason::Full);
        }
        m_guests[seat].heard = now;
        a = m_guests[seat].welcome;
        a.type = Type::Welcome;
        send(from, a, 0, now);
    }

    void Session::strangerAsks(const Address &from, const Message &m, double now)
    {
        if (!m_asked && from.ip >> 24 != 127) // once true, the system is not asked again
        {
            const std::vector<Network> own = ownNetworks();
            m_asked = std::none_of(own.begin(), own.end(), [&](const Network &n) { return n.ip == from.ip; });
        }
        (void)m_udp.takeTrouble();
        m.type == Type::Hello ? hello(from, m, now) : answerLook(from, m, now);
        const Trouble t = m_udp.takeTrouble();
        m_cannotAnswer = t == Trouble::NotAllowed || t == Trouble::NoWay;
    }

    void Session::hostMessage(const Address &from, const Message &m, double now)
    {
        if (m.type == Type::Hello || m.type == Type::Look)
            return strangerAsks(from, m, now);
        int seat = 0;
        for (int i = 1; i < kMaxPlayers; ++i)
            if (m_guests[i].here && m_guests[i].at == from && m_guests[i].token == m.token)
                seat = i;
        if (!seat)
        {
            ++m_count.strange;
            return;
        }
        Guest &g = m_guests[seat];
        if (m.type == Type::State)
        {
            if (m.state.id != seat) // a guest speaks for itself only
            {
                ++m_count.strange;
                return;
            }
            g.heard = now;
            if (!allowed(g.states, g.statesAt, kStatesPerSecond, now))
                return static_cast<void>(++m_count.limited);
            countSaid(g, g.saidStates);
            takeState(m.state, now);
            passState(m, seat, now);
        }
        else if (m.type == Type::Crowd && m.crowd.from == seat)
        {
            if (!allowed(g.crowds, g.crowdsAt, kCrowdsPerSecond, now)) // the biggest datagram there is, and it goes on to everybody: a game sends thirty
            {
                ++m_count.limited;
                return;
            }
            passCrowd(m.crowd, seat, now);
            if (m_crowd.size() < kCrowdsWaiting)
                m_crowd.push_back(m.crowd);
        }
        else if (m.type == Type::Event || m.type == Type::EventAck)
            eventMessage(m_links[seat], m, seat);
        else if (m.type == Type::Ping)
        {
            g.heard = now;
            Message a;
            a.type = Type::Pong;
            a.time = m.time;
            std::memcpy(m_names[seat], m.names[seat], kNameBytes);
            sendTo(seat, a, now);
        }
        else if (m.type == Type::Leave)
            dropGuest(seat, Reason::Bye, now);
    }

    void Session::guestMessage(const Message &m, double now)
    {
        if (m_phase == Phase::Joining)
        {
            if (m.nonce != m_nonce)
                return;
            if (m.type == Type::Challenge)
            {
                if (!m_haveKey || std::memcmp(m_salt.data(), m.salt, m_salt.size()) != 0)
                {
                    if (m_haveKey)
                        return; // one host, one salt: somebody else is answering
                    std::memcpy(m_salt.data(), m.salt, m_salt.size());
                    m_key = seal::stretch(m_code, m_salt.data(), m_salt.size(), kStretchRounds);
                    m_haveKey = true;
                    m_tryUntil = now + kTryMs; // somebody is there
                }
                m_cookie = m.cookie, m_nextHello = now;
                m_hostId = m.hostId ^ hostIdPad();
            }
            else if (m.type == Type::Refuse)
                refused(m.reason, now);
            else if (m.type == Type::Welcome)
            {
                // the host proves that it knows the code too
                if (!m_haveKey || !seal::equalBytes(derive("welcome", m).data(), m.proof, sizeof m.proof))
                    return;
                makeLine(m_line, m, false);
                m_nextPing = now; // our name
                m_token = m.newToken, m_id = m.playerId, m_maxPlayers = m.maxPlayers;
                m_heard = now;
                m_phase = Phase::Joined;
                m_lost = false;
            }
            return;
        }
        if (m.token != m_token)
        {
            ++m_count.strange;
            return;
        }
        m_heard = now;
        if (m.type == Type::State && m.state.id != m_id)
            takeState(m.state, now);
        else if (m.type == Type::Ping)
        {
            const uint8_t gone = static_cast<uint8_t>(m_present & ~m.players);
            for (int i = 0; i < kMaxPlayers; ++i)
                if (gone >> i & 1)
                    m_remotes[i] = {};
            m_present = m.players;
            std::memcpy(m_names, m.names, sizeof m_names);
            m_clock = m.clock, m_rules = m.rules, m_choices = m.choices;
        }
        else if (m.type == Type::Crowd)
        {
            if (m.crowd.from != m_id && m_crowd.size() < kCrowdsWaiting)
                m_crowd.push_back(m.crowd);
        }
        else if (m.type == Type::Event || m.type == Type::EventAck)
            eventMessage(m_links[0], m, 0);
        else if (m.type == Type::Pong)
            m_pingMs = std::fmod(now, 4294967296.0) - m.time;
        else if (m.type == Type::Leave)
            m.reason == Reason::Timeout ? lineLost(now) : end(reasonLine(m.reason)); // Timeout: the host heard nothing of us
    }

    void Session::readAll(double now)
    {
        uint8_t buf[kMaxBytes];
        std::vector<uint8_t> plain;
        Address from;
        for (int i = 0; i < kReadsPerPoll && m_udp.isOpen(); ++i)
        {
            const int n = m_udp.receive(buf, sizeof buf, from);
            if (n < 0)
                return;
            ++m_count.received;
            Guest *g = nullptr;
            if (m_phase == Phase::Hosting)
            {
                if (m_nearOnly && !isNear(from.ip))
                {
                    m_keptOut = true, ++m_count.limited;
                    continue;
                }
                for (Guest &x : m_guests)
                    if (x.here && x.at == from)
                        g = &x;
                if (!(g ? allowed(g->allowance, g->allowedAt, kGuestPerSecond, now) : allowed(m_strangerAllowance, m_strangerAt, kStrangerPerSecond, now)))
                {
                    ++m_count.limited;
                    continue;
                }
            }
            if (n >= 20 && n <= 256 && buf[0] < 2 && sa_util::be32(buf + 4) == kStunCookie)
            {
                if (m_aside.size() < 32)
                    m_aside.emplace_back(from, std::vector<uint8_t>(buf, buf + n));
                continue;
            }
            if (m_openJoin && (m_phase == Phase::Joined || m_haveKey ? from != m_host : std::find(m_to.begin(), m_to.end(), from) == m_to.end()))
            {
                ++m_count.strange; // the system does not sort them out for a socket that is open to all
                continue;
            }
            Message m;
            const uint8_t *data = buf;
            size_t bytes = static_cast<size_t>(n);
            if (bytes >= kHeaderBytes && bytes <= kMaxBytes && sa_util::le32(buf) == kMagic && sa_util::le16(buf + 4) == kProtocol && sealed(static_cast<Type>(buf[6])))
            {
                Line *l = g ? &g->line : m_phase == Phase::Joined ? &m_line : nullptr;
                uint64_t number = 0;
                if (!l || !seal::openSealed(l->in, buf, bytes, kHeaderBytes, number, plain) || !l->seen.fresh(number))
                {
                    ++m_count.strange;
                    continue;
                }
                data = plain.data(), bytes = plain.size();
            }
            const Decoded d = decodeMessage(data, bytes, m, m_limits);
            if (d == Decoded::OtherProtocol && m_phase == Phase::Hosting && m.type == Type::Hello && n >= static_cast<int>(kOldHelloBytes))
            {
                Message a;
                a.type = Type::Refuse;
                a.nonce = m.nonce;
                a.reason = Reason::OtherProtocol;
                send(from, a, 0, now);
            }
            else if (d == Decoded::OtherProtocol && m_phase == Phase::Joining && m.type == Type::Refuse && m.nonce == m_nonce)
                refused(Reason::OtherProtocol, now);
            else if (d != Decoded::Ok)
                ++m_count.bad;
            else if (m_phase == Phase::Hosting)
                hostMessage(from, m, now);
            else
            {
                if (m_openJoin && m_phase == Phase::Joining && !m_haveKey && m.type == Type::Challenge && m.nonce == m_nonce)
                    m_host = from; // the first way that answers is the one
                guestMessage(m, now);
            }
        }
    }

    void Session::poll(double now, const PlayerState *local)
    {
        const double passed = now - m_now;
        if (m_phase == Phase::Hosting && (m_renew || (m_now > 0 && passed > kTimeoutMs))) // its guests are looking for it, at the same port
            m_renew = !m_udp.renew();
        m_now = now;
        readAll(now);
        if (m_phase == Phase::Joining)
        {
            if (m_lookMs > 0 && m_lookUntil <= 0)
                m_lookUntil = now + m_lookMs;
            else if (m_hold || passed > kAsleepMs)
                m_lookUntil += passed, m_tryUntil += passed;
            if (m_lookMs > 0 && now > m_lookUntil)
                return end(m_refusal != Reason::None ? reasonLine(m_refusal) : m_waitsForYes ? kNoAnswerYet : m_lost ? kHostStaysAway : kNobodyAnswers);
            if (!m_hold && now >= m_tryUntil)
                tryNext(now);
        }
        if (!m_udp.isOpen())
            return;
        if (m_phase == Phase::Joining && !m_hold && due(m_nextHello, kHelloEveryMs, now))
        {
            Message m;
            m.type = Type::Hello;
            m.nonce = m_nonce, m.cookie = m_cookie;
            if (m_cookie)
            {
                std::vector<uint8_t> host;
                sa_util::putLe64(host, m_hostId);
                const Key own = seal::Hmac(m_install.data(), m_install.size()).add("player", 6).add(host.data(), host.size()).done(), pad = derive("who", m);
                std::memcpy(m.who, own.data(), 16), std::memcpy(m.who + 16, m_own, kNameBytes);
                for (size_t i = 0; i < sizeof m.who; ++i)
                    m.who[i] ^= pad[i];
                m.hostNonce = sa_util::le64(seal::Hmac(m_key.data(), m_key.size()).add(m.who, sizeof m.who).done().data());
                std::memcpy(m.proof, derive("hello", m).data(), sizeof m.proof);
            }
            m.gameVersion = m_gameVersion;
            if (m_openJoin && !m_haveKey)
                for (const Address &way : m_to)
                    send(way, m, 0, now);
            else
                send(m_host, m, 0, now);
            m_cookie = 0; // an answer that got lost: the next Hello asks for a fresh one
        }
        if (m_phase == Phase::Joined && now - m_heard > kTimeoutMs)
            return lineLost(now);
        if (m_phase == Phase::Hosting)
            for (int i = 1; i < kMaxPlayers; ++i)
                if (m_guests[i].here && now - m_guests[i].heard > kTimeoutMs)
                    dropGuest(i, Reason::Timeout, now);
        if (m_phase != Phase::Hosting && m_phase != Phase::Joined)
            return m_udp.flush(now);

        auto toAll = [&](const Message &m) {
            if (m_phase == Phase::Joined)
                return sendTo(0, m, now);
            for (int i = 1; i < kMaxPlayers; ++i)
                if (m_guests[i].here)
                    sendTo(i, m, now);
        };
        const uint32_t clock = static_cast<uint32_t>(std::fmod(now, 4294967296.0));
        if (due(m_nextPing, kPingEveryMs, now))
        {
            Message m;
            m.type = Type::Ping;
            m.time = clock;
            m.players = m_phase == Phase::Hosting ? players() : 0;
            if (m_phase == Phase::Hosting)
                std::memcpy(m.names, m_names, sizeof m_names), m.clock = m_clock, m.rules = m_rules, m.choices = m_choices;
            std::memcpy(m.names[m_id], m_own, kNameBytes);
            toAll(m);
        }
        serveVote(now);
        if (m_phase == Phase::Joined)
            serveLink(0, now);
        for (int i = 1; m_phase == Phase::Hosting && i < kMaxPlayers; ++i)
            if (m_guests[i].here)
                serveLink(i, now);
        // A quarter of a State's time early is on time: a game of 60 pictures a second never makes one after exactly 16.7 ms, and one that came
        // 0.1 ms too soon left its State to the next picture, a gap of 33 ms for the others, who are shown him that much later.
        if (local && now >= m_nextState - kStateEveryMs / 4.0 && due(m_nextState, kStateEveryMs, std::max(now, m_nextState)))
        {
            Message m;
            m.type = Type::State;
            m.state = *local;
            m.state.id = static_cast<uint8_t>(m_id);
            m.state.seq = ++m_seq;
            m.state.time = clock;
            if (validState(m.state, m_limits)) // nobody would take it
                m_phase == Phase::Hosting ? passState(m, 0, now) : sendTo(0, m, now);
        }
        m_udp.flush(now);
    }
}
