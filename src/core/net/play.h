// [bully] Multiplayer's part that is no game's own (docs/MULTIPLAYER.md, docs/SHARED_CODE.md): hosting and joining, the join code and the
// meeting point, invites, who may join, votes, the games found in the home network, and the control command `net`. It owns the session
// (net/session.h); the game reads its own player, shows the others and calls served() once a game frame (San Andreas: src/game/sa_net.cpp,
// Bully: games/bully/net.cpp). The page over it is core/net/multiplayer_page.h. Moved here from San Andreas' sa_net.cpp on 2026-12-22,
// unchanged in what it does there.
//
// OFF until somebody hosts or joins (the page, or SA_NET_HOST=PORT / SA_NET_JOIN=ADDRESS:PORT[,ADDRESS:PORT...], SA_NET_PLAYERS=2..4,
// SA_NET_CODE=...). SA_NET_WAIT=1 (the launcher): only once the player stands in the world, and the player is told what it waits for.
// SA_NET_FIND_PORT=N: the page looks for games at this port and the next three, not at 7777 (tests beside a real game).
// SA_NET_OPEN=1, hidden test runs only: the trainer is allowed and nobody is asked before somebody joins, unless the settings say otherwise.
// Off: one atomic read a frame, no socket, no thread. Control command `net` (hidden test runs; tools/net_live_check.py):
//   net                          the state, this player and the others as they stand in this game's world (the game's report)
//   net host [ADDRESS:]PORT [CODE] | join ADDRESS:PORT [CODE] | leave
//   net rules N                  tests: the host's choices, 1 no trainer + 2 players hurt each other + 4 whole map open
//   net streets 0|1              tests: "Share people and cars" for the games hosted from now on, saved like the page's row
//   net codeage SECONDS          tests: the saved join code is so old (one for the internet runs out after an hour)
//   net look CODE | yes          through the meeting point (SA_NET_MEET): whose game is it; join it
//   net who near|code | guard LOCKED ASK | kick N [block] | let WHO 0|1      the host's
//   net link DELAY_MS JITTER_MS LOSS_PERCENT     tests: what this side sends is late and gets lost
//   net away SECONDS | trace FILE                tests: a phone with another app in front; a line for every frame into a file
//   and the game's own verbs (core::host::net::command)
#pragma once

#include "net/firewall.h"
#include "net/meet.h"
#include "net/protocol.h"
#include "net/reach.h"
#include "net/session.h"
#include "runtime/ps2_control.h"

#include <atomic>
#include <cstdio>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace core::net
{
    // main thread, at the start: `version` both sides need the same (an invite shows it; its number keeps two games apart, so a game
    // whose name is not in it adds its own to what it hands in); `limits` what this game's States may hold; `game` the invite's "Join my
    // ... game". Registers `net` and starts what SA_NET_HOST / SA_NET_JOIN ask for.
    void start(const std::string &version, const sa_net::Limits &limits = sa_net::kSanAndreas, const std::string &game = "San Andreas");
    // Before start(): from now on a thread of its own reads and answers between the game's pictures too, so that what arrives is stamped, passed on and
    // confirmed when it comes, not at the next picture. Every use of the session is under Shared::mutex, and a time for it is read after
    // that lock is taken. SA_NET_BETWEEN=0: as before, once a picture
    void serveBetweenPictures();
    void keepAlive();   // main thread, every picture: keeps the connection while the game itself stands (pause menu, loading)
    bool sessionOn();   // any thread: a session runs, or waits for the world to be there
    bool joinUnderWay(); // any thread, not under the mutex: this player is about to join, or has joined, somebody's game (from the launcher's start on;
                         // false for a moment between two steps of it)
    // each player's colour, red, green, blue: the name over the head and the mark on the map (San Andreas' own list has a green that its map's
    // parks swallow and no purple). White, green, purple, yellow, light blue, orange, red, blue: no two are closer than 41 in CIE Lab
    inline constexpr uint8_t kPlayerColours[][3] = {{240, 240, 240}, {122, 206, 110}, {196, 140, 232}, {240, 214, 96}, {70, 215, 240}, {255, 145, 30}, {235, 60, 70}, {60, 110, 255}};
    static_assert(sizeof(kPlayerColours) / sizeof(kPlayerColours[0]) == sa_net::kMaxPlayers, "a colour for everybody");
    int mostPlayers();  // the most this game takes, the host included (sa_net::Limits)
    void shutdown();    // main thread, at the end: says goodbye so the others need not wait for the timeout

    // ---- for the page (main thread) ----
    struct Person
    {
        bool here = false;
        std::string name;
        float away = -1.0f; // metres; -1: not known, or in another interior
        bool riding = false; // in this player's car, or this player in theirs
        enum Line { Unknown, Good, Slow, Silent } line = Unknown; // its connection, as far as this side knows it
        int ping = -1;       // ms there and back, only between a guest and the host
        int shownLate = -1;  // ms: how far in the past this game shows them
        uint64_t who = 0;    // for the host: what kick() and the block list know the player by
    };
    struct Status
    {
        sa_net::Phase phase = sa_net::Phase::Off;
        bool lost = false;    // a guest looks for a host that has vanished (phase Joining)
        bool planned = false; // SA_NET_WAIT: it starts by itself when the player is in the world
        int id = -1, maxPlayers = 0;
        double ping = -1;
        std::string why;     // the last reason a session ended or could not start
        std::vector<std::string> addresses; // the host: where the others find it, one for each network, the likeliest first (none: no network)
        std::vector<std::string> vpnAddresses; // the same in a VPN such as Tailscale
        uint8_t rules = 0;   // sa_net::Rules, the host's choice
        uint8_t choices = 0; // sa_net::Choices, the same
        std::string code;    // the host's join code; "" when it asks for none
        // a guest who finds nobody: why, looked at again every few seconds; Asking: nothing to say (yet)
        sa_net::ReachResult reach;
        // a host: what stands between it and its friends, as far as this device can tell
        sa_net::Online online = sa_net::Online::Yes;
        sa_net::Firewall firewall = sa_net::Firewall::Unknown;
        bool notAllowed = false; // the system lets the game send nothing to the home network
        bool asked = false;      // another device's question has come through
        bool locked = false, keptOut = false; // the host's: nobody new gets in; somebody from the internet was not answered (whoFinds())
        std::vector<sa_net::Session::Visitor> asking; // they wait for the host's yes
        bool waitsForYes = false;  // a guest: the host is being asked
        std::string hostName;      // a guest: whose game it joins, "": not known
        sa_net::Meeting meeting = sa_net::Meeting::Off; // the meeting point, for both
        sa_net::MeetCard card;     // the game a code leads to, from Meeting::Found on
        Person people[sa_net::kMaxPlayers];
        sa_net::Session::Vote vote; // a vote to kick that runs
        int voteLeft = 0;           // its seconds
        std::string voteNote;       // why no vote started, for some seconds
    };
    Status status();
    std::string waitingLine(const std::string &host); // "Waiting for NAME to let you in.", in the player's language
    // "" or why not, in English (the page looks it up)
    std::string hostGame(int players, const std::string &code);
    // the host's choices for everybody, kept for the next game too; they count at once in a running one. Only those of core::host::net::rules() exist
    bool hostAllowsTrainer();
    bool hostAllowsHurting();
    bool hostOpensMap();
    void chooseRules(bool trainerAllowed, bool hurting, bool mapOpen);
    // [bully] "Share people and cars" (sa_net::SharedStreets): everybody has the host's people and cars. On until the host turns it off, kept for the next game
    // too. A game that is being hosted keeps what it began with: people and cars do not change hands in the middle
    void offerStreets();     // the game can do it (once, at its start); without it the page has no such row
    bool streetsOffered();
    bool hostSharesStreets();
    void shareStreets(bool on);
    std::string joinGame(const std::string &address, const std::string &code); // `address`: one or several, as in an invite
    // "Check connection": asks the game at `address` (as joinGame) for a few seconds and joins nothing. "" or why not.
    std::string checkConnection(const std::string &address, const std::string &code);
    void forgetCheck();
    bool checkRuns();
    sa_net::ReachResult checkResult(); // Asking: none, or not yet
    std::string inviteForFriends(); // the host's, net/invite.h; "" without a network
    const std::string &thisVersion();   // this game's, as an invite says it
    void leaveGame();

    // ---- friends on the internet: the meeting point (net/meet.h). Without an address for one nothing here does anything, and the page shows nothing ----
    bool meetKnown();
    // "Who can find this game?": only the own networks (home, a VPN), or everybody who has the code. With "only" a question from anywhere else is not answered.
    bool friendsOnline();
    void chooseFriendsOnline(bool on); // counts at once in a running game
    bool onlineExplained();            // the player has read once what it means
    void rememberExplained();
    std::string lookUpCode(const std::string &code); // whose game is it? status().meeting and card say; "" or why not
    std::string joinFound();                         // the player's yes to it
    void forgetLookUp();

    // ---- the host's door ----
    bool askFirst(); // "Ask me before somebody joins", kept
    void setAskFirst(bool on);
    void lockGame(bool on); // this game only
    void answerVisitor(uint64_t who, bool yes);
    void startVote(int player, const std::string &name); // a vote to kick; `name`: as with kickPlayer()
    void sayVote(uint32_t vote, bool yes);
    void kickPlayer(int player, uint64_t who, bool block); // `who`: the one the page showed, if another sits there by now nothing happens
    std::string newCode(const std::string &code);           // for the running game
    std::string makeOwnCode(); // for this player's own games: twelve letters for the internet, else eight; kept, with the time
    int ownCodeLeft();         // seconds the kept one is still good, 0: run out, -1: it does not run out (the own network)
    std::vector<sa_net::Session::Visitor> blockedPlayers(); // kept on this device only
    void unblock(uint64_t who);
    struct Found
    {
        std::string address, name;
        int players = 0, maxPlayers = 0;
        bool sameVersion = false, code = false;
    };
    // Games in the home network. Looks while it is called at least once a second, and stops by itself.
    std::vector<Found> foundGames();
    std::string ownName();
    void setOwnName(const std::string &typed);
    std::string shownCode(const std::string &code); // "ABCD-2345"

    // ---- news for mods (game thread) ----
    struct News
    {
        enum Kind { Started, Ended, Joined, Left, Event } kind;
        int player;
        sa_net::ModEvent event;
    };
    std::vector<News> takeNews(); // what happened since the last call

    // ---- for the game's own part: what it shares with this one ----
    struct Shared
    {
        std::mutex mutex; // the session, the meeting point, the finder and the game's copies: the game thread, the main thread and the control command
        std::atomic<bool> on{false};
        std::atomic<double> lastLoop{0.0};      // when one of the game's two loops last served the session
        std::atomic<double> awayUntil{0.0};     // tests (`net away`): until then both loops stand, as on a phone with another app in front
        std::atomic<double> lastFrame{0.0};     // when the game last made a frame: none come in the pause menu and while it loads
        std::atomic<bool> waiting{false};       // SA_NET_WAIT: it starts when the player is in the world
        std::atomic<double> lastGameFrame{0.0}; // while it waits
        std::atomic<bool> onlyJoins{false};     // the game's: its player waits for nothing but this join (SA_NET_WAIT then has no moment to stand)
        std::atomic<bool> hadPlayer{false};     // the game's: the player was in the world last frame
        std::unique_ptr<sa_net::Session> session;
        uint32_t gameVersion = 0;
        std::string version;
        uint32_t modSum = 0;           // core::host::net::modSum() as this session began (under mutex)
        FILE *trace = nullptr;         // tests (`net trace FILE`): every frame's report (under mutex)
        std::string report;            // `net`'s answer: this player and the others, made by the game once a frame (under mutex)
        std::vector<News> news;
        sa_net::PlayerState lastMe;    // what the others were told last, for the time in the pause menu (under mutex)
        bool lastMeGood = false;
    };
    Shared &shared();
    // mutex held, after the session's poll in the game's frame: the meeting point, votes, the code, questions, who came and went
    void served(double now);
    void logChanges(); // mutex held: who came and left, the session's start and end, as notices
    std::string playerName(int player); // mutex held: the name given, else "Player N"
    void addNews(News::Kind kind, int player, const sa_net::ModEvent &e = sa_net::ModEvent());
    void netLog(const std::string &text);
}

// What each game with multiplayer defines once (San Andreas: src/game/sa_net.cpp, Bully: games/bully/net.cpp). Main thread unless it says.
namespace core::host::net
{
    bool available(std::string &why);  // any thread: the game can show others now; else why not, in English
    bool playerHere();                // any thread: the player stands in the world
    bool missionRuns();                // any thread: a mission of the player's own runs (nobody joins, a guest asks nobody)
    bool storyAway();                  // any thread: this game runs without its story (free roam): missionRuns() holds nothing then
    bool settling();                   // the player is in a menu or the picture fades: SA_NET_WAIT waits on
    uint32_t modSum();                 // a number for the mods that change how the game plays; 0: none
    void started(bool host);           // any thread, mutex held: a session has begun (achievements are off from now on)
    void say(const std::string &text, float seconds); // any thread: a notice, already in the player's language; 0 s: the game's usual time
    void chime();                      // somebody new knocks
    struct Question
    {
        std::string title;
        const char *text = "", *textPad = "", *textTouch = ""; // English, {0}: the key or button
        std::function<void()> onYes;
    };
    void ask(Question q);              // any thread: a small question over the game that leads to the page; it stays until gone
    void askGone();
    bool askUp();
    void greet(sa_net::Session &s, int player);          // mutex held: a player came; the game's first word to them (San Andreas: its map and mods)
    void standing(sa_net::Session &s, double now, bool here); // mutex held: the game makes no frames (pause menu); the others' marks go on
    void personSeen(int player, float &away, bool &riding);   // mutex held: how far another player is in this game, -1: not seen
    uint8_t rules();                   // which of sa_net::Rules the host can choose; 0: none
    // the game's own `net` verbs; false: not one of them
    bool command(const std::string &verb, const std::string &rest, ps2control::Reply reply);
    const char *commandHelp();         // " | ride [SEAT] | out": its verbs for the usage line
}
