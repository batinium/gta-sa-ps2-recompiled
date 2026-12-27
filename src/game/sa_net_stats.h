// [sa] Multiplayer: "Stats" (docs/MULTIPLAYER.md "Free roam"): the host of a free roam chooses whether everybody plays with their own stats or with
// the same ones, and a fight always has the same ones. What counts is in sa_net_stats_core.h: health, stamina, muscle, fat, breath, driving and
// riding, the skill with every gun, the size of the gang, the rewards of side missions (never tired, fast reload, fireproof, more armour).
//
// The player's own stats are never written. The functions with which the game asks for them answer with the common numbers for as long as it lasts;
// what is trained meanwhile counts for the player's own. Only health, armour and four bytes of CPlayerInfo are lent in memory: they are the
// player's own again before each save (giveBackForSave), when the player leaves, when the line is gone, and a program that is killed has saved nothing.
//
// SA_NET_STATS=0: no choice, a host's choice is not listened to, fights as before.
#pragma once

#include "net/protocol.h"

#include <cstdint>
#include <string>

class PS2Runtime;

namespace gtasa::net::stats
{
    void install(PS2Runtime &runtime);
    // ---- game thread ----
    // once a game frame, also without a session; `ped` 0: not in the world. `in`: in a session, `lost`: the line is gone for the moment
    void frame(uint32_t ped, bool in, bool lost, int own);
    void heard(const sa_net::ModEvent &e); // a kEventStats
    void giveBackForSave(); // everything lent goes back, until the next frame
    void forgetLent(); // another game was read: what was lent went with the old one
    // ---- any thread ----
    bool statsAreSame(); // everybody has the same ones now, as this player's session goes
    bool hostWantsSame(); // the host's choice, kept for the next game (state net.stats)
    void chooseStats(bool same);
    bool takeStatsNews(sa_net::ModEvent &e); // the host has changed it: for everybody
    void greeting(sa_net::ModEvent &e, uint8_t to); // for who has just come in
    bool statsChoiceOn(); // SA_NET_STATS
    std::string report(); // ` stats=...`, for tests
    std::string command(const std::string &rest); // `net stats [own | same]`
}
