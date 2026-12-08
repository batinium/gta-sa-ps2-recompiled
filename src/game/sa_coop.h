// [sa] The game's two-player mode on a PC: who plays which player, finding the mode, starting it without the marker.
//
// The console game has a second player: stand in a red two-player marker (a pickup of type 21; the script makes ten of them
// at the start of a game and more later) and press any button on the pad in controller port 2 within half a second, and
// the marker's script creates player 2 next to the first (CREATE_PLAYER 1) and the shared camera and the second HUD follow.
// On a PC the keyboard is one device and a gamepad another, so this module decides what the second pad is:
//   Controller mode (controls.pad_roles, F2 > Controllers): Auto (default): one pad plays player 1 with the keyboard,
//   except while the two-player mode runs, or while player 1 (driven from the keyboard) stands in a marker, when it is
//   player 2; a second pad is always player 2. Shared: the first pad is player 1 with the keyboard, a second pad player 2.
//   Two players: the keyboard / mouse are player 1, the pad player 2. Swapped: two pads, the second is player 1.
//   A pad plugged in shows a prompt once (what it plays, how to start two players), standing in a marker a reminder.
//   "Start co-op now" (F2, trainer, `coop start`) creates player 2 beside CJ with the game's own script command;
//   "End co-op" removes player 2 with the game's own function. Both refuse during a mission.
//   On Android the on-screen controls take the keyboard's place ("Two players" with two pads is one pad each), and the seats hold still while two players play, in a
//   marker and in our menus (platform::setGamepadSeatHold).
// Control channel: `coop` (state), `coop start|end`, `coop mode N`, `pad2 ...` (a stand-in pad for hidden runs).
#pragma once

#include <functional>
#include <string>

namespace gtasa::coop
{
    void registerSettings(); // main thread, with the other add()s: the Controllers page
    void install();          // main thread, after the trainer: control commands
    void frame();            // main thread, each host frame (UI frame): prompts, Auto routing

    std::string modeText();   // "Auto", "Two players" ... and what the pads do now, for the menus' headers
    std::string statusText(); // a few words: pads, player 2, at a marker
    std::string modeShort();  // the mode in a few characters ("Auto: pad = P2") for narrow rows
    std::string padsText();   // "Nintendo Switch Pro Controller" / "none" / "A, B"
    bool playerTwoActive();   // CWorld::Players[1] has a ped (any thread)
    // Starts / ends the two-player mode; `done` gets the result text (game thread or at once).
    void startNow(std::function<void(const std::string &)> done);
    void endNow(std::function<void(const std::string &)> done);
}
