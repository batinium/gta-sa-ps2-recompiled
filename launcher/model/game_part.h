// What only one game's launcher has: a tab of its own beside the titles, its own mods page, a build made in its own way,
// a backdrop. The shared launcher calls the hooks below and knows nothing of what is behind them; every one of them does
// nothing by default. A game with a part of its own keeps the code in games/<id>/launcher, defines gamePart() there and is
// built with SA_LAUNCHER_GAME_PART (launcher/CMakeLists.txt); the others use the empty one (caps.cpp).
// First ask whether the feature is good for every game: then it belongs in the launcher itself.
#pragma once

#include "core/game.h"
#include "core/math.h"
#include "model/mods_native.h"

#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace launcher
{
    class App;
    struct DiscResult;
    struct GameLaunch;
    struct Task;
    namespace netplay
    {
        struct Start;
    }

    struct GamePart
    {
        virtual ~GamePart() = default;

        // the tab after the titles' own (App::partTab while it is open): its name, nullptr for none, and its Home
        virtual const char *tab() const { return nullptr; }
        virtual void drawTab(App &, core::Rect) {}

        // its keys in launcher.ini
        virtual bool readSetting(App &, const std::string &, const std::string &) { return false; } // true: the key is its own
        virtual void writeSettings(App &, std::vector<std::pair<std::string, std::string>> &) {}
        // rows of its own at the end of Settings > Game; the height they took
        virtual float drawSettings(App &, core::Rect) { return 0; }

        virtual void update(App &) {}                  // once a frame
        virtual bool taskEnded(App &, const Task &) { return false; } // any task that has ended; true: it was the part's own, and shows nowhere
        // a chosen disc that is good but not the open title's: true when it was taken (else the launcher opens that title)
        virtual bool takeDisc(App &, const std::filesystem::path &, const DiscResult &) { return false; }
        virtual void buildArgs(App &, const core::Title &, std::vector<std::string> &) {} // more arguments of the title's build
        // Play pressed, or the Multiplayer page's start (`net`, null for Play): true when something has to run first (the part starts
        // the game in the same way when it is done)
        virtual bool beforePlay(App &, int /*slot*/, const netplay::Start * /*net*/) { return false; }
        // while that runs: its line in the place of Play, and the one under it. false: Play as always
        virtual bool drawPlay(App &, core::Rect, std::string & /*below*/) { return false; }
        // Play on the part's own tab: false and the reason when something is missing (a title's tab: its disc and its program)
        virtual bool canStart(App &, std::string & /*error*/) { return true; }
        virtual void changeLaunch(App &, GameLaunch &) {}
        // the game has ended by itself: true when what it left running is ended with it
        virtual bool endsWhole(App &) { return false; }

        // the Mods page: true when the part drew its own
        virtual bool drawMods(App &, core::Rect) { return false; }
        virtual bool installMods(App &, const std::vector<std::filesystem::path> &) { return false; } // chosen or dropped on it; true: taken
        // [stories] its mods are put in by a tool of its own (tools/mods.py of its folder, modsTool below), which opens every archive
        // itself: none goes to the shared installer, and Mods > Catalogue has no card for a pack it does not know
        virtual bool ownModsTool() const { return false; }
        // [bully] content of the game's own that is managed like a mod: a card at the top of Mods > Catalogue (under the search box, `search`
        // the player's words in lower case) and a row at the top of My mods (`r.h` 0: from r.y, r.w wide); the height they took
        virtual float drawCatalogue(App &, core::Rect, const std::string & /*search*/) { return 0; }
        virtual float drawModsList(App &, core::Rect) { return 0; }
        // where no tool runs (a phone): its own mods commands, off the UI thread, in place of the shared ones; empty: the shared ones
        virtual std::function<modsnative::Outcome(const std::vector<std::string> &)> modsTool(App &) { return {}; }
        // the picture behind everything (`hero` 0..1: how much of Home's scene shows; `alive`: it may move): true when the part
        // drew it (screens/scene.h has the pieces). The mark in the title bar likewise
        virtual bool drawBackdrop(core::Rect, float /*hero*/, bool /*alive*/) { return false; }
        virtual bool drawLogo(core::Rect) { return false; }
    };

    GamePart &gamePart();
}
