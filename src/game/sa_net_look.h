// [sa] Multiplayer: every player's CJ with his own clothes, hair, tattoos and build (docs/MULTIPLAYER.md "How each player's CJ looks").
//
// The game has one CJ: model 0, built from his clothes by the code of CLOTHES.NM. For another player's look the same builder runs once more, into a
// model and a texture dictionary of our own (a "stand") that no list of the game knows; the person who stands for that player is then given that
// model in place, as the game does with CJ when he changes clothes. Players who look the same share a stand. What is worn comes over the network
// as numbers that are looked up in this game's own list of pieces (sa_net_look_wire.h).
// Another skin (F5) is worn instead of all this. Game thread; setting `net.looks`, SA_NET_LOOKS=0: everybody looks like this player's CJ.
#pragma once

#include "net/protocol.h"

#include <cstdint>
#include <functional>
#include <string>

class PS2Runtime;

namespace gtasa::net::look
{
    void install(PS2Runtime &runtime);
    bool theirLooksShown();         // the player's choice; any thread
    void showTheirLooks(bool their);

    // once a frame. over: there is no session any more; `connection`: Session::connection(); here: in the world
    void frame(bool in, bool over, uint8_t players, int own, uint32_t connection, bool here, double now);
    bool receive(const sa_net::ModEvent &e, double now); // true: it was one of ours
    void sendLook(double now, const std::function<bool(const sa_net::ModEvent &)> &to); // last in the frame; `to` false: not now

    bool coming(int p, double now);    // p is about to be shown as CJ: his look is being built, wait a moment
    // what the person who stands for p has to wear: another number after every change, 0: this player's own CJ (model 0)
    uint32_t lookWanted(int p, double now);
    // Dresses the person (a script handle, made as model 0) for p; done(what they wear now) also when it could not be done. false: not now
    bool dress(int p, int32_t ped, std::function<void(uint32_t)> done);

    bool left(); // looks are still in memory: frame() goes on until they are gone
    std::string report();                             // for `net`
    std::string command(const std::string &rest);     // `net clothes ...`, for tests
}
