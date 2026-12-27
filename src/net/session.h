// [sa] A multiplayer session (docs/MULTIPLAYER.md): hosting or joining, who is here, and the players' States in and out. Knows the
// protocol and the clock, nothing about the game; runs in whatever thread calls poll() (one at a time).
//
// The host is player 0 and passes every guest's State on to the others, so guests only ever talk to the host. Nothing is sent or
// opened before host() / join().
#pragma once

#include "net/interp.h"
#include "net/protocol.h"
#include "net/udp.h"
#include "net/vote.h"

#include <array>
#include <deque>
#include <map>
#include <optional>
#include <random>
#include <string>

namespace sa_net
{
    enum class Phase { Off, Hosting, Joining, Joined, Ended }; // Ended: the guest's session is over, why() says how

    struct Counters
    {
        uint64_t sent = 0, received = 0, bad = 0, strange = 0, limited = 0, sentBytes = 0;
        uint32_t mostStates = 0, mostEvents = 0; // host: what one guest said within a second at the most (kStatesPerSecond, kEventsPerSecond)
        // sentBytes: with the 28 of UDP and IP; bad: not a valid message; strange: no such guest / token
    };

    class Session
    {
    public:
        // how often a State leaves (ms), how long a silent partner stays (ms)
        static constexpr double kStateEveryMs = 1000.0 / 60.0, kTimeoutMs = 10000.0;
        // What the host passes on to a guest. Further away than kFarMetres nobody is drawn, only their dot on the map: every kFarEvery-th State
        // is enough. A car or person of the streets is shown up to 180 m away: beyond kCrowdMetres it is left out.
        static constexpr float kFarMetres = 300.0f, kCrowdMetres = 250.0f;
        static constexpr uint32_t kFarEvery = 4;
        // a guest: how long one address is asked before the next, and how long it looks for a game or for a host that has vanished
        static constexpr double kTryMs = 4000.0, kLookMs = 5.0 * 60.0 * 1000.0;

        // [bully] `limits`: what this game's States may hold (net/protocol.h); San Andreas' when not given
        explicit Session(uint32_t gameVersion, const Limits &limits = kSanAndreas) : m_gameVersion(gameVersion), m_limits(limits) {}

        // `code`: what a guest has to know to join (cleanCode); "" lets everyone in
        bool host(const Address &at, int maxPlayers, const std::string &code, std::string &why);
        // `to`: the host's addresses, asked in turn and again from the first until one answers. `forMs`: how long at most, 0: for ever
        bool join(const std::vector<Address> &to, const std::string &code, std::string &why, double forMs = 0.0);
        bool join(const Address &to, const std::string &code, std::string &why) { return join(std::vector<Address>{to}, code, why); }
        // The same through a meeting point (net/meet.h): one socket for every way to the host, all of them asked at once. The ways come
        // later, with addWay(); until then it waits.
        bool joinOpen(const std::string &code, std::string &why, double forMs = 0.0);
        bool open() const { return m_openJoin; }
        void addWay(const Address &a);
        // What is no message of ours and looks like STUN (net/meet.h) comes and goes through the game's socket, or the routers would learn nothing from it
        void sendAside(const Address &to, const std::vector<uint8_t> &data, double now) { m_udp.send(to, data, now); }
        bool takeAside(Address &from, std::vector<uint8_t> &data);
        void leave(); // tells the others and closes the socket; the State of everyone is forgotten

        // once a frame: reads what arrived, answers, sends what is due. `local`: this player now, null while there is none (a menu, a
        // loading screen); then nothing is sent but the session goes on
        void poll(double nowMs, const PlayerState *local);

        Phase phase() const { return m_phase; }
        // A guest whose host fell silent (a crash, a cut line) is Joining again: the same address and code, for kLookMs. A host that says
        // goodbye or refuses ends the session instead.
        bool lost() const { return m_phase == Phase::Joining && m_lost; }
        void hold(bool on) { m_hold = on; } // while Joining: ask nobody now (a mission runs); the time does not count
        const std::string &why() const { return m_why; } // the last reason a session ended or could not start
        int id() const { return m_id; }                  // this player's number (host 0), -1 while not in
        uint32_t connection() const { return m_connection; } // another number after every host(), join() and lost line, in every Session: what was known of the others is void then
        int maxPlayers() const { return m_maxPlayers; }
        uint16_t port() const { return m_udp.port() ? m_udp.port() : m_udp.ownPort(); }
        const std::vector<Address> &asks() const { return m_to; } // a guest: the addresses it asks
        bool hasCode() const { return !m_code.empty(); }
        // a host: another device's question has come through since it started; and whether the last answer could not leave (no permission)
        bool asked() const { return m_asked; }
        bool cannotAnswer() const { return m_cannotAnswer; }
        uint8_t players() const; // bit n: player n is here (this one too)
        double pingMs() const { return m_pingMs; } // a guest's way to the host and back, -1: not known
        double quietMs(int player) const; // since this side heard of another player; -1: never yet
        double answerMs(int player) const; // how long an event to this player and its answer take, about
        double wayMs(int player) const;    // measured: there and back, by the Ping (a guest's to the host) or by answered events (a host's); -1: not known
        const Counters &counters() const { return m_count; }
        // another player as it is now (interpolated); false: not here, or nothing heard of it yet
        bool remote(int player, double nowMs, PlayerState &out);
        double shownLateMs(int player) const { return player >= 0 && player < kMaxPlayers ? m_remotes[player].motion.delay() : 0.0; } // how far in the past remote() is
        // this player's name, and another's ("" while it is not known or none was given)
        void setName(const std::string &name) { writeName(m_own, name); }
        std::string name(int player) const;
        // A mod's message: arrives once, in order, on every computer it is for (one below kAnyOrderBelow: at once, in any order). False: not connected, that player is not here, the
        // values cannot be sent, or too many of this player's are still on their way (then nobody gets it). A guest who confirms nothing for
        // three seconds with a full queue is dropped as one whose line is cut.
        bool sendEvent(ModEvent e);
        bool takeEvent(ModEvent &out); // the next one that arrived for this player
        // the host's time of day and weather: set by the host, read by the guests (set == 0: not known)
        void setClock(const Clock &c) { m_clock = c; }
        const Clock &clock() const { return m_clock; }
        void setRules(uint8_t r) { m_rules = r; } // the host's: Rules
        uint8_t rules() const { return m_rules; }
        void setChoices(uint8_t c) { m_choices = c; } // the host's: Choices
        uint8_t choices() const { return m_choices; }

        // ---- who may play ----
        // this install's secret: a guest's key for a host is made from it. Never sent, never shown
        void setSecret(const Key &k) { m_install = k; }
        struct Visitor
        {
            uint64_t who = 0; // a number made from the player's key: the same in every session with this host
            std::string name;
        };
        // the host's. Who has been in this session before passes `locked` and `askFirst`
        bool locked() const { return m_locked; }
        void setGuard(bool locked, bool askFirst) { m_locked = locked, m_askFirst = askFirst; }
        void setBlocked(const std::vector<uint64_t> &who)
        {
            if (who.size() < m_blocked.size())
                m_blockedIps.clear(); // somebody is let in again: not by the key alone
            m_blocked = who;
        }
        void setNearOnly(bool on) { m_nearOnly = on; } // answers only its own networks: home, a VPN. What else arrives is dropped unread
        bool keptOut() const { return m_keptOut; }     // ... and that has happened
        std::vector<Visitor> asking() const;           // they wait for the host's yes
        bool somebodyComes() const { return !asking().empty() || (m_letInAt > 0 && m_now - m_letInAt < 10000.0); } // ... or have just got it
        void decide(uint64_t who, bool yes);
        Visitor visitor(int player) const; // host: who sits there
        void kick(int player, bool block) { sendOut(player, block ? Reason::Blocked : Reason::Kicked); } // block: also nobody new from that address for ten minutes, no longer, as a home or a mobile provider has one address for many. Remembering `who` is the caller's
        // ---- a vote to kick, for every player; the host counts (net/vote.h) ----
        struct Vote
        {
            uint32_t id = 0; // 0: none runs
            int by = -1, target = -1;
            std::string byName, targetName;
            double until = 0;
            bool said = false; // this player has answered, or started it
        };
        const Vote &vote() const { return m_vote; }
        struct VoteNews
        {
            enum What { Runs, Kicked, Stays, Refused } what = Runs;
            Vote vote;                                   // not for Refused
            Ballot::Answer why = Ballot::Answer::Ok; // Refused: only who wanted to start one hears it
        };
        void startVote(int target);
        void sayVote(bool yes);
        bool takeVoteNews(VoteNews &out);
        bool changeCode(const std::string &code); // who is in stays; everybody else needs the new one, also who was in before
        bool waitsForYes() const { return m_phase == Phase::Joining && m_waitsForYes; } // a guest
        bool playsFrom(const Address &a) const; // host: a guest with this address is in
        // the cars and people this player looks after, to everybody: as often as the caller likes, split into datagrams here
        void sendCrowd(const std::vector<CrowdOne> &all, double nowMs);
        bool takeCrowd(CrowdPart &out); // the next part that arrived
        void setTestGate(const Address &gate) { m_udp.setTestGate(gate); }
        void setTestLink(int delayMs, int jitterMs, int lossPercent) { m_udp.setTestLink(delayMs, jitterMs, lossPercent); }

    private:
        struct Line // the keys of one link: ours to write with, the other side's to read with
        {
            Key out{}, in{};
            uint64_t sent = 0;
            Replay seen;
        };
        struct Guest // host: one seat
        {
            bool here = false;
            Address at;
            uint32_t token = 0, nonce = 0;
            Visitor visitor;
            double heard = 0, freeAt = 0, allowance = 0, allowedAt = 0, crowds = 0, crowdsAt = 0, states = 0, statesAt = 0, events = 0, eventsAt = 0, second = 0;
            uint32_t saidStates = 0, saidEvents = 0; // since `second`
            Line line;
            Message welcome; // sent again when it got lost
        };
        // the events between this side and one other, both ways
        struct Waiting
        {
            ModEvent event;
            double again = 0, left = 0; // when it goes out (once more), when it first did
            int tries = 0;
        };
        struct Link
        {
            std::deque<Waiting> out; // sent and not confirmed, kEventWindow at most; the first has the number `first`
            std::array<std::deque<ModEvent>, kMaxPlayers> behind; // for later, by who says it; they take turns, so nobody's many messages hold up another's
            size_t turn = 0;
            std::map<uint32_t, std::optional<ModEvent>> early; // by number: came before one that is missing; empty: passed on already
            uint32_t first = 1, expect = 1;
            bool ack = false;
            double wayMs = -1; // there and back, with the time both games need for a frame
        };
        struct Remote
        {
            Interpolator motion;
            double heard = 0;
            float at[3] = {}; // where the newest State has it, once `heard`
        };

        void readAll(double now);
        void hostMessage(const Address &from, const Message &m, double now);
        void hello(const Address &from, const Message &m, double now);
        void guestMessage(const Message &m, double now);
        void takeState(const PlayerState &s, double now);
        void dropGuest(int seat, Reason r, double now);
        // host: to every guest but `from` (0: this player's own), less for those who are far away from it
        void passState(const Message &m, int from, double now);
        void passCrowd(const CrowdPart &c, int from, double now);
        void end(const std::string &why);
        void start();
        void forgetOthers();          // everything that belongs to one connection
        void greet(double now);       // Joining: a new greeting to m_to[m_at]
        void tryNext(double now);     // the next address
        void refused(Reason r, double now);
        bool admits(const Address &from, const Visitor &v, double now, Reason &no); // host
        bool isNear(uint32_t ip) const;
        void lineLost(double now);
        static bool queueEvent(Link &l, const ModEvent &e);
        static void moveUp(Link &l);
        bool roomFor(int seat, int from);
        void serveLink(int partner, double now);
        void atOnce(int partner, const ModEvent &e) // the game's own do not wait for the next frame
        {
            if (e.id < kAnyOrderBelow)
                serveLink(partner, m_now);
        }
        void deliver(const ModEvent &e, int seat, uint32_t seq);
        void countSaid(Guest &g, uint32_t &said);
        void eventMessage(Link &l, const Message &m, int seat); // seat: the guest it came from, 0: the host
        void strangerAsks(const Address &from, const Message &m, double now);
        void sendOut(int player, Reason why);
        void answerLook(const Address &from, const Message &m, double now);
        // what the session key and the proofs are made of
        Key derive(const char *what, const Message &m) const { return derive(m_key, what, m); }
        static Key derive(const Key &k, const char *what, const Message &m);
        void useCode(const std::string &code);
        uint64_t hostIdPad() const; // what the host's number in a Challenge is covered with
        void makeLine(Line &l, const Message &welcome, bool host) const;
        void send(const Address &to, Message m, uint32_t token, double now); // readable: the handshake and the search
        void sendTo(int partner, Message m, double now);                     // encrypted: to a seat (host), or 0: to the host
        uint64_t cookieOf(const Address &a, uint32_t nonce, uint32_t round) const;
        uint32_t randomToken();

        Udp m_udp;
        Phase m_phase = Phase::Off;
        std::string m_why;
        uint32_t m_gameVersion;
        Limits m_limits;
        int m_id = -1, m_maxPlayers = kUsualPlayers;
        uint32_t m_connection = 0;
        Address m_host;
        std::vector<Address> m_to; // a guest: the addresses to ask, m_host is the one at m_at
        size_t m_at = 0;
        double m_lookMs = 0, m_lookUntil = 0, m_tryUntil = 0, m_lostAt = 0; // m_lookUntil 0: not started, or for ever
        Reason m_refusal = Reason::None; // what an address of the list has answered
        bool m_lost = false, m_hold = false;
        bool m_openJoin = false, m_waitsForYes = false;
        std::deque<std::pair<Address, std::vector<uint8_t>>> m_aside;
        Key m_install{};
        // host: who may play
        struct Knock
        {
            Visitor visitor;
            double heard = 0;
        };
        struct No
        {
            double until = 0;
            Reason reason = Reason::None;
        };
        bool m_locked = false, m_askFirst = false, m_nearOnly = false, m_keptOut = false;
        std::vector<Network> m_nets;
        std::vector<uint64_t> m_blocked, m_known; // m_known: has been in, or was given a yes
        std::map<uint32_t, double> m_blockedIps; // until when
        std::vector<Knock> m_knocks;
        double m_letInAt = 0;
        std::map<uint64_t, No> m_no;
        void ballotPlayers(Ballot::Players &who) const;
        void voteStart(int by, int target);
        void voteWord(const ModEvent &e);
        void sendVote(int seat, const VoteWord &v);
        void voteRuns(uint32_t id, int target, int by, double seconds);
        void voteOver(uint32_t id, Ballot::End how);
        void voteRefused(Ballot::Answer why) { m_voteNews.push_back({VoteNews::Refused, {}, why}); }
        void serveVote(double now);
        Ballot m_ballot; // host
        Vote m_vote;
        uint32_t m_voteSeen = 0; // guest: the last one that is over. Its "runs" may come after its "over"
        std::deque<VoteNews> m_voteNews;
        bool m_asked = false, m_cannotAnswer = false;
        uint32_t m_token = 0, m_nonce = 0, m_seq = 0;
        uint64_t m_cookie = 0, m_hostId = 0;
        std::string m_code;
        std::vector<std::string> m_oldCodes;
        std::vector<Key> m_oldKeys; // host: of its last codes. They open nothing, but who has one reads that it has run out
        Key m_key{};                   // made from the code and m_salt
        std::array<uint8_t, 16> m_salt{};
        bool m_haveKey = false;
        Line m_line; // guest: to the host
        Clock m_clock;
        uint8_t m_rules = 0;
        uint8_t m_choices = 0;
        std::deque<CrowdPart> m_crowd;
        uint8_t m_present = 0; // guest: the host's last word on who is here
        bool m_renew = false; // the host slept: its socket is made again
        double m_heard = 0, m_nextHello = 0, m_nextState = 0, m_nextPing = 0, m_pingMs = -1, m_now = 0;
        double m_strangerAllowance = 0, m_strangerAt = 0;
        std::array<uint64_t, 4> m_secret{};
        std::array<Guest, kMaxPlayers> m_guests;
        std::array<Remote, kMaxPlayers> m_remotes;
        std::array<Link, kMaxPlayers> m_links; // host: one per seat; a guest: [0], to the host
        struct Came
        {
            ModEvent event;
            uint32_t seq; // the number on its line
        };
        void keepEvent(const ModEvent &e, uint32_t seq); // for this player, until takeEvent()
        bool stale(const Came &c) const;
        std::deque<Came> m_events;
        std::array<size_t, kMaxPlayers> m_kept{}; // how many of them are from whom
        char m_own[kNameBytes] = {};                    // this player's name
        char m_names[kMaxPlayers][kNameBytes] = {};     // the others', by their number
        Counters m_count;
        std::random_device m_random;
    };

    const char *reasonLine(Reason r);
    std::string visitorTag(uint64_t who); // "#4F2A": tells two people with one name apart
    inline constexpr const char *kNobodyAnswers = "Nobody answers there. Is the host's game open?";
    inline constexpr const char *kNoAnswerYet = "The host has not said yes. Try again later.";
    inline constexpr const char *kHostStaysAway = "The host did not come back.";
}
