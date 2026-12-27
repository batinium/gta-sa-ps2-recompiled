// [sa] See finder.h.
#include "net/finder.h"

#include "net/protocol.h"
#include "util/env.h"

#include <algorithm>
#include <random>

namespace sa_net
{
    namespace
    {
        constexpr size_t kMostNetworks = 4;
    }

    uint16_t searchPort() { return static_cast<uint16_t>(sa_env::intClamped("SA_NET_FIND_PORT", kDefaultPort, 1, 65535 - kPorts)); }

    bool Finder::start()
    {
        stop();
        std::string why;
        if (!m_udp.anyPort(why))
            return false;
        m_udp.allowBroadcast();
        m_nonce = std::random_device{}();
        m_nextAsk = m_roundAt = 0, m_round = 0;
        m_each.clear(), m_eachAt = 0;
        return true;
    }

    void Finder::stop()
    {
        m_udp.close();
        m_games.clear();
    }

    void Finder::ask(double now)
    {
        Message m;
        m.type = Type::Look;
        m.nonce = m_nonce;
        const std::vector<uint8_t> d = encodeMessage(m);
        std::vector<uint32_t> to{0x7F000001u}; // another copy of the game on this computer
        m_own = ownNetworks();
#if !defined(SA_IOS) // iOS lets an app do this only with a permit from Apple
        to.push_back(0xFFFFFFFFu);
        size_t asked = 0;
        for (const Network &n : m_own)
            if (!n.vpn && ++asked <= kMostNetworks)
                to.push_back(n.everybody()); // systems with several networks send the one above to the first only
#endif
        for (const uint32_t ip : to)
            for (int p = 0; p < kPorts; ++p)
                m_udp.send({ip, static_cast<uint16_t>(m_firstPort + p)}, d, now);
        for (const FoundGame &g : m_games) // it stays in the list, however long a round takes
            m_udp.send(g.at, d, now);
        for (const Address &a : m_extra)
            m_udp.send(a, d, now);
    }

    void Finder::askEach(double now)
    {
#if defined(SA_IOS)
        constexpr bool kOnlyWay = true;
#else
        constexpr bool kOnlyWay = false;
#endif
        static const bool on = kOnlyWay || sa_env::defaultOn("SA_NET_SWEEP");
        if (!on)
            return;
        if (m_eachAt >= m_each.size() && (!m_roundAt || now - m_roundAt >= kRoundMs))
        {
            m_each.clear(), m_eachAt = 0, m_roundAt = now, ++m_round;
            size_t asked = 0;
            for (const Network &n : m_own)
                if (!n.vpn && ++asked <= kMostNetworks)
                    for (const uint32_t ip : neighbours(n))
                        m_each.push_back(ip);
        }
        // evenly over the round, so that neither the system's queue nor a weak Wi-Fi gets hundreds at once
        const size_t until = std::min(m_each.size(), static_cast<size_t>(static_cast<double>(m_each.size()) * (now - m_roundAt) / kRoundMs) + 1);
        if (m_eachAt >= until)
            return;
        Message m;
        m.type = Type::Look;
        m.nonce = m_nonce;
        const std::vector<uint8_t> d = encodeMessage(m);
        for (; m_eachAt < until; ++m_eachAt)
            for (int p = 0; p < kPorts; ++p)
                // nearly every host has the first port. The others take turns, but where this is the only way every one is asked each round
                if (kOnlyWay || p == (m_round % 2 ? 0 : 1 + m_round / 2 % (kPorts - 1)))
                    m_udp.send({m_each[m_eachAt], static_cast<uint16_t>(m_firstPort + p)}, d, now);
    }

    void Finder::poll(double now)
    {
        if (!looking())
            return;
        if (now >= m_nextAsk)
        {
            m_nextAsk = now + kAskEveryMs;
            ask(now);
        }
        askEach(now);
        uint8_t buf[kMaxBytes];
        Address from;
        for (int i = 0; i < 256; ++i)
        {
            const int n = m_udp.receive(buf, sizeof buf, from);
            if (n < 0)
                break;
            Message m;
            if (decodeMessage(buf, static_cast<size_t>(n), m) != Decoded::Ok || m.type != Type::Here || m.nonce != m_nonce)
                continue;
            FoundGame g{from, m.names[0], m.players, m.maxPlayers, m.gameVersion == m_gameVersion, m.code, now};
            const auto at = std::find_if(m_games.begin(), m_games.end(), [&](const FoundGame &x) { return x.at == from; });
            if (at != m_games.end())
                *at = g;
            else if (m_games.size() < kMaxGames)
                m_games.push_back(g);
        }
        m_games.erase(std::remove_if(m_games.begin(), m_games.end(), [&](const FoundGame &g) { return now - g.heard > kForgetMs; }), m_games.end());
        // a game on this computer answers under all of its addresses: the first one other computers can use stays
        const auto rank = [this](uint32_t ip) { // -1: another computer's
            for (size_t i = 0; i < m_own.size(); ++i)
                if (m_own[i].ip == ip)
                    return static_cast<int>(i);
            return ip == 0x7F000001u ? static_cast<int>(m_own.size()) : -1;
        };
        const std::vector<FoundGame> all = m_games;
        m_games.erase(std::remove_if(m_games.begin(), m_games.end(),
                                     [&](const FoundGame &g) {
                                         const int r = rank(g.at.ip);
                                         return std::any_of(all.begin(), all.end(), [&](const FoundGame &x) { return x.at.port == g.at.port && rank(x.at.ip) >= 0 && rank(x.at.ip) < r; });
                                     }),
                      m_games.end());
        std::sort(m_games.begin(), m_games.end(), [](const FoundGame &a, const FoundGame &b) { return a.at.ip != b.at.ip ? a.at.ip < b.at.ip : a.at.port < b.at.port; });
    }
}
