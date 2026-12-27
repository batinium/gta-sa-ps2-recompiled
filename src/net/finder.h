// [sa] Finding games in the home network (docs/MULTIPLAYER.md): asks "is there a game?" about once a second while somebody looks at the
// Multiplayer page, and lists who answered. It asks everybody at once, and beside that each address of the home network, a few at a time:
// an iPhone or iPad may neither send nor get a question to everybody (Apple gives a permit for that), some Wi-Fi routers and phones drop
// it, and a firewall on Linux lets an answer in only from an address that was asked. SA_NET_SWEEP=0: only everybody at once.
// The socket exists only between start() and stop(). Knows nothing about the game.
#pragma once

#include "net/udp.h"

#include <string>
#include <vector>

namespace sa_net
{
    struct FoundGame
    {
        Address at;
        std::string name;             // the host's; "" when it has none
        int players = 0, maxPlayers = 0;
        bool sameVersion = false;     // only such a game can be joined
        bool code = false;            // it asks for a join code
        double heard = 0;
    };

    // kDefaultPort, or SA_NET_FIND_PORT: tests beside a real game keep away from its port
    uint16_t searchPort();

    class Finder
    {
    public:
        static constexpr double kAskEveryMs = 1000.0, kForgetMs = 3500.0;
        static constexpr double kRoundMs = 2000.0; // once through all addresses. Linux keeps what goes to an address nobody has for 3 s, and its socket holds some 500 datagrams
        static constexpr size_t kMaxGames = 16;

        explicit Finder(uint32_t gameVersion) : Finder(gameVersion, searchPort()) {}
        Finder(uint32_t gameVersion, uint16_t firstPort) : m_gameVersion(gameVersion), m_firstPort(firstPort) {}
        bool start(); // false: no network
        void stop();
        bool looking() const { return m_udp.isOpen(); }
        void poll(double nowMs); // asks when it is time, reads the answers, forgets who has been silent
        const std::vector<FoundGame> &games() const { return m_games; } // in the order of their addresses
        void alsoAsk(const Address &a) { m_extra.push_back(a); }        // tests

    private:
        void ask(double nowMs);
        void askEach(double nowMs); // the next few addresses

        uint32_t m_gameVersion, m_nonce = 0;
        uint16_t m_firstPort;
        Udp m_udp;
        double m_nextAsk = 0;
        std::vector<uint32_t> m_each; // the addresses of this round
        size_t m_eachAt = 0;
        int m_round = 0;
        double m_roundAt = 0;
        std::vector<Network> m_own; // asked of the system with every question
        std::vector<Address> m_extra;
        std::vector<FoundGame> m_games;
    };
}
