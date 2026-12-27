// [sa] The Multiplayer page (docs/MULTIPLAYER.md, docs/UX_MENUS.md "Multiplayer page"): start a game for others, find and join one in the
// home network, who is here, leave. Reached from F2's first page, F5 > Multiplayer and the second screen's buttons. Shared by every game with
// multiplayer (core/net/play.h); what only one game has comes through ui::host::mppage below. [bully] moved from src/game/ on 2026-12-22.
//
// An overlay screen like the Achievements page: Esc, B / Circle and Start close it, the header's X too. Names, addresses and codes are
// typed in the text form (ui/text_form.h), which works with a keyboard, a phone's keyboard and a pad. What it remembers (the settings file):
// net.name, net.players, net.code, net.codetime, net.address, net.joincode, net.who, net.online, net.ask, net.blocked, net.key, net.streets.
//
// Control channel: `mppage open|close|state|sel N|go|left|right|back` (state lists the rows of the page shown, `view=` says which).
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace ui::mppage
{
    void draw();      // main thread, once per host frame (the game's ui::host::drawOthers)
    bool multiplayerShown(); // it has the keyboard, the pad and the mouse: the game gets no input
    void showMultiplayer(bool fromSettingsMenu);          // true: closing goes back to F2's first page
    void showMultiplayerFromTab(const std::string &tab); // F5: closing opens that tab again
    void install();   // before the control channel starts
}

// What each game with the page defines once (San Andreas: src/game/sa_net.cpp, Bully: games/bully/net.cpp)
namespace ui::host::mppage
{
    struct GameRow // a game for everybody: a race, a fight, a mode
    {
        std::string name, value, help; // English, or the mod's own words
        std::function<void()> open;     // after the page has closed (ownRows: it stays)
    };
    std::vector<GameRow> games(); // none: no row "Race, fight and more"
    std::vector<GameRow> rowsAbout(int player); // under another player's row: what can be done with him now ("Go to NAME"); it leaves the page
    std::vector<GameRow> ownRows();              // at the end of the players: this player's own choices and offers; the page stays open
    std::string whereabouts(int player);         // where another player is, English; "": the page's own words ("In your car", "{0} m away")
    const char *joinHelp();       // what joining does to the player's own world, under the row of a game; English
    bool missionsHeld();          // the game starts no mission while players are together (the headline says so)
}
