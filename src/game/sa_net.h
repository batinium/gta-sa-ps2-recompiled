// [sa] Multiplayer, the game's side (docs/MULTIPLAYER.md): reads what this player does, hands it to the session (src/net/session.h), and
// shows every other player as a person the game walks, drives or seats in a car; their names, their dots on the radar and the map, the
// host's time and weather. The cars and people of the streets are sa_net_crowd.h. Hosting, joining, codes, the meeting point and the page are
// shared with Bully: core/net/play.h and core/net/multiplayer_page.h; this file is San Andreas' core::host::net.
//
// Control command `net` (core/net/play.h) and San Andreas' own verbs:
//   net ride | out               as a passenger into the nearest player's car / out of it
//   net map                      the whole map's state
//   net clothes [on|off|spin N]     how everybody's CJ looks (sa_net_look.h); spin: N looks one after another on the first one shown
#pragma once

#include "core/net/play.h"
#include "net/protocol.h"

#include <string>
#include <vector>

class PS2Runtime;

namespace gtasa::net
{
    using namespace ::core::net; // keepAlive(), sessionOn(), shutdown(), status() and the page's calls, takeNews(): the shared part

    void install(PS2Runtime &runtime, const std::string &version); // main thread, after the trainer (its frame callback); `version`: both sides need the same
    void beforeSave();                         // game thread, before the game writes a save: nothing of the session is in it (sa_mapsave.cpp)
    void drawNames();                          // main thread, with the other overlays: the names over the others' heads

    // Any thread. `ped` (guest address) stands for another player: how that player really is, as their own game says. The health the copy has
    // in this game's memory is not theirs. false: somebody of this game's own
    bool playerCondition(uint32_t ped, float &health, float &full, float &armour);

    // ---- for mods (game thread, sa_lua.cpp) ----
    struct PlayerView
    {
        bool here = false, self = false;
        std::string name;
        sa_net::PlayerState state; // valid when `known`
        bool known = false;
        int ped = 0, vehicle = 0; // script handles in this game's world, 0: not shown here
    };
    const PlayerView &playerView(int player); // as of this frame
    uint32_t playerColour(int player);        // 0xRRGGBB, of the name and the dot
    void setNameColour(int player, int32_t rgb);  // another one on this screen (a team's, from a script); below 0: the player's own again
    bool connected();                         // hosting or joined
    bool withOthers();                        // the same, or looking for a host that has vanished (main thread)
    bool missionsHeld();                      // the game's "on a mission" is set by the session, there is none
    int ownId();                              // -1 while not connected
    bool canBeHurt();                         // in a session whose host lets players hurt each other (game thread, as the next)
    double sinceHurt();                       // ms since this player and another one hurt each other
    bool hitUnderWay();                       // another player's copy was hurt here and the game is still being asked by whom
    bool sendModEvent(const sa_net::ModEvent &e, std::string &why);
}
