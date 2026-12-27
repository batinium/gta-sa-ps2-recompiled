// Multiplayer from the launcher (docs/LAUNCHER.md "Multiplayer"): what the Multiplayer page starts the game with, and the few things
// it has to know: this computer's addresses, the join code, what is in an invite. No socket stays open and nothing is sent or searched
// here, except on the Join page: it asks the home network for games (src/net/finder.h) while it is open, and "Check
// connection" asks one (src/net/reach.h); and on its pages for the internet whether the meeting point answers (askServer); hosting and joining are the game's (src/game/sa_net.h).
//
// The game gets its orders as environment variables of that one start (docs/MULTIPLAYER.md "Without the page"):
//   host:  SA_NET_HOST=7777  SA_NET_PLAYERS=N
//   guest: SA_NET_JOIN=ADDRESS:PORT[,ADDRESS:PORT...]   in the invite's order
//          SA_NET_JOIN=meet   the code alone: the game asks the meeting point whose game it is, then the player (src/net/meet.h)
//   both:  SA_NET_CODE=CODE (left out for an open game)  SA_NET_WAIT=1 (only once a save is loaded)  SA_MODS=0 (if asked for)
//          SA_NET_FREEROAM=1 (free roam: no save is needed, src/game/sa_net_freeroam.h)
#pragma once

#include "core/game.h"
#include "net/finder.h"
#include "net/invite.h"
#include "net/meet_address.h"
#include "net/protocol.h"
#include "net/reach.h"

#include <string>
#include <utility>
#include <vector>

namespace launcher::netplay
{
    struct Start
    {
        bool host = true;
        int players = sa_net::kUsualPlayers; // 2..playerLimit(), the host included
        std::string code; // "": open to everybody who knows the address
        std::vector<sa_net::Address> at; // join: the host's addresses; none: the code alone
        bool withoutMods = false;
        bool freeRoam = true; // false: the player's own story save
    };
    std::vector<std::pair<std::string, std::string>> startEnv(const Start &s);
    std::string addressList(const std::vector<sa_net::Address> &at); // "1.2.3.4:7777,5.6.7.8:7777"

    // A launcher that the game brought back ("Exit to launcher") has the game's environment: what was meant for that one
    // multiplayer start goes, or the next Play would host again. Once, before anything reads the environment.
    void dropInherited();

    // The addresses friends can reach this computer at, the home network first, VPNs last.
    std::vector<sa_net::Address> inviteAddresses();

    // The games in the home network, looked for in a thread of its own while this is called at least every two seconds.
    struct Search
    {
        std::vector<sa_net::FoundGame> games;
        double seconds = 0;   // how long it has been looking
        sa_net::Reach hint = sa_net::Reach::Asking; // found nothing for ten seconds, and this device knows why: NoNetwork, MobileOnly, NoPermission; else Silence
    };
    Search lookForGames(const std::string &version);
    uint32_t gameVersionNumber(const std::string &version); // as the game makes it (net/invite.h versionNumber with core::netGameName(): the open title's own)
    int playerLimit(); // in one game, the host included: this game's limit (core/game.h netPlayers)
    int saidPlayers(); // the number the page's texts say
    // [stories] the title of this launcher an invite names ("Join my GTA Vice City Stories game"), when that is not the open one; null: none
    const core::Title *otherTitleIn(const std::string &text);

    // Whether the meeting point (net/meet_address.h) answers: one plain GET in a thread of its own, with nothing of the player in it. Call it only while a
    // page for a game over the internet is open: it asks the first time, then at most once a minute, or at once with `again` (the player's press).
    enum class Server { Asking, Ready, Silent };
    Server askServer(bool again = false);

    // What somebody pasted or typed. An invite with anything around it, or "192.168.1.20 ABCD2345" (the port is optional, the
    // code may be written ABCD-2345 or ABCD 2345). False: no address in it.
    bool understand(const std::string &text, sa_net::Invite &out);
    // A code for the internet and nothing else: "ABCD-2345-EFGH". "" when it is not one, or there is no meeting point.
    std::string codeAlone(const std::string &text);
    // The same, short, for the one-line field: "192.168.1.20 or 100.101.102.103 ABCD2345" (understand() reads it back)
    std::string shortText(const sa_net::Invite &i);
    std::string shortAddress(const sa_net::Address &a); // without the usual port
}
