// [sa] Two games in different homes find each other (docs/MULTIPLAYER.md "Join with the code alone"): the game's side of the meeting point
// (server/meeting). Off without an address (net/meet_address.h).
//
//   1. Both ask a STUN server, from the game's own socket, which address their router gives them.
//   2. The host leaves two sealed boxes at the meeting point: a card (name, how many play) and its ways (addresses). Every few
//      seconds it asks whether somebody wants in.
//   3. A guest who typed the code reads the card and is asked. Only after the player's yes it leaves a box with its own ways and gets the host's.
//   4. Both send to all ways of the other at once, so both routers let the other in, and the usual handshake (session.h) goes through.
//
// The meeting point gets a room number made from the code with a slow hash, never the code, and cannot open a box. A box it changed or
// made up does not open, a guest's box counts only for the session it was made for, and only addresses a player can have are used, so
// it cannot make a game send to somebody else. Everything it answers is read as from a stranger: exact sizes or nothing.
// Each game has a section there (net/meet_games.h). A server from before the sections is asked the old way, which has one for all; a guest whose
// host is in the other of the two finds it, because the server looks for the card in every section.
// Requests and the slow hash run in a thread of their own; a slow or dead server never holds up the game.
#pragma once

#include "net/session.h"
#include "util/https.h"

#include <array>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace sa_net
{
    enum class Meeting : uint8_t
    {
        Off,
        Asking,   // no answer yet
        Open,     // host: friends can come with the code
        Silent,   // the meeting point does not answer
        NoGame,   // guest: no game with this code
        Found,    // guest: card() is the game; accept() goes on
        Waiting,  // guest: the host's game has not looked yet
        Trying,   // guest: both games try to reach each other
        NoWay,    // guest: their networks do not let them
        OtherVersion,
        OtherGame,    // the code is for another of the games: card().game
    };

    struct MeetCard
    {
        std::string name;
        int players = 0, maxPlayers = 0;
        uint32_t gameVersion = 0;
        bool locked = false;
        std::string game = "", version = ""; // whose it is and which; read from a card: only when its version number proves them, else ""
    };

    // ---- what is sealed (tests too) ----
    constexpr size_t kWaysBytes = 96, kCardBytes = 48, kBoxExtra = 16 + seal::kOverhead;
    constexpr size_t kWaysDigits = 2 * (kWaysBytes + kBoxExtra), kCardDigits = 2 * (kCardBytes + kBoxExtra);
    struct MeetKeys
    {
        std::string room; // 32 hex digits: all the meeting point gets
        Key card{}, host{}, guest{}, punch{};
    };
    MeetKeys meetKeys(const std::string &code); // takes some tenths of a second, on purpose
    struct MeetWays
    {
        uint64_t session = 0, guest = 0; // the host's session; a guest's number, 0 in the host's
        bool changing = false;           // the router gives a new port for every address: hard to reach
        std::vector<Address> at;         // the one on the internet first
    };
    constexpr size_t kMostWays = 8;
    std::string sealWays(const Key &k, const MeetWays &w);
    bool openWays(const Key &k, const std::string &hex, MeetWays &w);
    std::string sealCard(const Key &k, const MeetCard &c, uint64_t session);
    bool openCard(const Key &k, const std::string &hex, MeetCard &c, uint64_t &session);
    struct MeetAnswer
    {
        int again = 0; // seconds
        std::string word;
        std::vector<std::string> boxes;
    };
    bool readAnswer(const std::string &body, size_t boxDigits, MeetAnswer &a);
    bool playersAddress(const Address &a); // one a player can have: no reserved address, no port of a service
    std::vector<uint8_t> stunQuestion(const std::array<uint8_t, 12> &id);
    bool stunAnswer(const std::vector<uint8_t> &d, const std::array<uint8_t, 12> &id, Address &own);

    class Meet
    {
    public:
        using Transport = std::function<sa_https::Response(const sa_https::Request &, const std::atomic<bool> *)>;
        struct Setup
        {
            std::string url;             // meetAddress()
            std::string game, version;   // as versionNumber() got them: the section at the meeting point, and what the card says. "": the old requests, which name no game
            std::vector<Address> stun;   // empty: kStunHost
            Transport transport = [](const sa_https::Request &r, const std::atomic<bool> *c) { return sa_https::perform(r, c); };
            std::vector<Network> (*networks)() = ownNetworks;
            bool loopback = false;       // tests: 127.0.0.x is an address like any other
        };
        Meet();
        ~Meet();
        static bool fits(const std::string &code) { return cleanCode(code).size() >= kOpenCode; }
        // False: no meeting point, or a code too short for it. A guest's session is a joinOpen() one.
        bool start(bool host, const std::string &code, uint32_t gameVersion, Setup setup);
        void stop();                 // a host: the room goes too, in the background
        void waitGone(double ms);    // at the program's end: gives stop() that long
        void accept() { m_accepted = true; } // the player's yes to card()
        bool accepted() const { return m_accepted; }
        // after session.poll(), with the same clock and under the same lock
        void poll(Session &s, double now, const MeetCard &own);
        Meeting state() const { return m_state; }
        const MeetCard &card() const { return m_card; }
        bool makesKeys() const { return m_state != Meeting::Off && m_keys.room.empty(); } // in its thread; a second or more on a slow device, and no other time runs meanwhile
        int requests() const { return m_requests; }
        bool busy() const { return !m_peers.empty(); } // host: somebody is on the way in
        int punches() const { return m_punches; }

    private:
        static constexpr size_t kOpenCode = 12;
        struct Work; // shared with the thread
        struct Stun
        {
            Address at, own; // own.port 0: not answered
            std::array<uint8_t, 12> id{};
            double next = 0;
            int tries = 0;
        };
        struct Peer // host: one guest's box
        {
            uint64_t guest = 0;
            std::vector<Address> at;
            double next = 0, since = 0;
        };
        void stunPoll(Session &s, double now);
        void hostPoll(Session &s, double now, const MeetCard &own);
        void guestPoll(Session &s, double now);
        std::vector<Address> ownWays(const Session &s) const;
        bool reachable(const Address &a, bool sameHome) const;
        void ask(const char *what, std::string form);
        void failed(double now);
        bool mayPunch(double now);

        Setup m_setup;
        std::shared_ptr<Work> m_work;
        int m_nones = 0;
        bool m_host = false, m_accepted = false;
        Meeting m_state = Meeting::Off;
        MeetKeys m_keys;
        uint64_t m_session = 0, m_guest = 0;
        uint32_t m_version = 0;
        MeetCard m_card;
        std::vector<Stun> m_stun;
        std::vector<Network> m_nets;
        double m_started = -1, m_next = 0, m_netsAt = -1e9, m_seenAt = 0, m_roundAt = 0, m_pace = 0, m_budget = 0, m_budgetAt = 0;
        int m_fails = 0, m_requests = 0, m_punches = 0, m_rounds = 0;
        std::vector<Address> m_sent; // the ways in m_box
        MeetCard m_sentCard;
        std::string m_box, m_cardBox;
        bool m_sentChanging = false, m_joined = false, m_peerChanging = false;
        std::vector<Peer> m_peers;
        std::vector<uint64_t> m_met; // guests whose box was used
    };
}
