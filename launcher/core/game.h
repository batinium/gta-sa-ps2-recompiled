// The game this launcher is built for (CMake: -DLAUNCHER_GAME=sa|bully|stories): its names, its disc and where its data is, in one
// place. The names the game itself uses (data folder, its variable, settings file) are read from its descriptor (core/game_info.h:
// games/bully/game.h, util/sa_game_info.h), not copied; the launcher does not link core::host, so it takes the constants. The
// game's own file (core/game_sa.h, games/bully/launcher.h, games/stories/launcher/game.h) defines kTitles and kGame; everything else
// asks kGame, or openTitle() for the one shown. What the launcher offers
// for it is in model/caps.h; what a game adds of its own (a page, its scene) is in model/game_part.h.
//
// Most games have one title: one disc, one program. A game may list several (GTA Stories: two cities, a disc each). The title bar then
// has a tab for each, and the disc, the check, the saves and the settings are the shown title's (App::selectTitle).
#pragma once

#include "core/i18n.h"
#include "core/mods/mod_kinds.h" // what its mods are made of
#include <iterator>
#include <string_view>

namespace core
{
    // the launcher's colours (ui/theme.h kFaces)
    enum class Face
    {
        Sunset,  // San Andreas'
        Vice,    // Vice City Stories'
        Liberty, // Liberty City Stories'
        Campus,  // Bully's
    };

    // one disc and the program made from it
    struct Title
    {
        const char *id;         // what a DiscResult says; what the game's tools take as --game when there are several
        const char *title;      // the big name on Home (and the tab's, when there are several)
        const char *program;    // the game's program, without .exe
        const char *discName;   // the game's name in a sentence about the disc
        const char *version;    // the one version that works
        const char *elfName, *elfSha1; // its executable on the disc
        const char *discTitle;  // what a verified disc is called
        const char *fileWord;   // lower case: a disc image with this in its name is the likeliest
        const char *noDiscFound;
        const char *isoFileName; // what a copy made from a DVD is called at first
        const char *isoEnv;
        const char *buildFolder = ""; // inside the build folder: its program and settings ("": the build folder itself)
        const char *dataFolder = "";  // inside the game's data folder: its saves and mods
        Face face = Face::Sunset;
        // a phone's app with several titles: its folder in the app's private one, its game pack, its saves on the memory card
        // (Game's packFile, cardPrefix, cardFolder, savesName and saveFile, which a game with one title sets)
        const char *phoneData = "userdata";
        const char *packFile = nullptr;
        const char *cardPrefix = nullptr, *cardFolder = nullptr, *savesName = nullptr, *saveFile = nullptr;
        const char *oldPack = nullptr; // the game file an app before the packs kept: there without a pack, the pack has to be made again
        // [stories] a title that plays together on its own: what its invites say and its version number is made with (Game::netGame); null: the game's
        const char *netGame = nullptr;
        // [stories] what a save file of it is: its size, how it starts (the last four bytes are the sum of the rest), and the first line behind
        // those bytes in its quick saves (model/saves_native.h CardGame); 0: not checked, and no export of a single save
        size_t saveSize = 0;
        const char *saveTag = "", *quickMark = nullptr;
        // [stories] titles that are games of their own on RetroAchievements, each with its own sign-in (Game's two); null: the game's
        const char *achievementsHash = nullptr, *achievementsProduct = nullptr;
        bool achievementsOn = false; // their switch until the player has chosen (core/achievements/game.h Game::onByDefault)
    };

    struct Game
    {
        const char *id;
        const char *eyebrow;    // the small line above the name on Home
        const char *name;       // the launcher's own name: the window, the message boxes
        const char *owned;      // "... belongs to Rockstar Games / Take-Two"
        const char *settingsKey; // opens the settings in the game
        const char *settingsFile, *isoFile; // the game's settings; where the launcher keeps the disc's place (iso=)
        const char *skipMoviesEnv;
        const char *dataFolder, *dataEnv; // a data folder of its own, as the game itself picks it; null: the data home (src/util/sa_home.h)
        bool brandFont;         // the name in the player's Pricedown, when installed
        bool namesOtherDiscs;   // a wrong disc of the same series is named in the message (the PAL release, LCS, VCS, VC, III): the GTA ones only
        bool gamePages = true;  // San Andreas' own pages (Multiplayer, Achievements, phones ...); Caps::builds leaves them out
        const char *launcher = "GTASALauncher"; // the launcher's own file name (launcher/CMakeLists.txt), without .exe or .app
        const char *desktopEntry = "gta-sa-launcher.desktop"; // Linux: its shortcut's file
        const char *discord = "https://batinium.github.io/gta-sa-ps2-recompiled/discord.html"; // Home's Discord button (site/discord.html sends the browser on to the invite, which can change there without a new version); null: none
        const char *guide = "docs/GETTING_STARTED.md", *modsGuide = "docs/MODS_GUIDE.md"; // the pages Help opens on GitHub
        bool scansDesktop = false; // a disc image on the Desktop is looked for too

        // ---- a game built in the source folder with tools of its own (the defaults: San Andreas' way, tools/ and the data home) ----
        const char *toolsFolder = "tools";  // its tools; a script that is not there is the shared one in tools/
        const char *eventPrefix = "@sa ";   // how its tools start a line for the launcher
        const char *progressEnv = nullptr;  // its tools' own name for SA_PROGRESS
        const char *buildFolder = nullptr;  // where it is built, from the source folder
        const char *buildEnv = nullptr;     // this variable names another build folder, the shown title's own
        const char *buildPointer = nullptr; // this file (from the source folder) names another build folder
        const char *versionFile = "VERSION"; // from the source folder
        bool playsInData = false;           // its settings, pictures and bug captures are in its data folder, not next to its program
        bool mods = true;                   // it loads mods: the Mods page
        bool modCatalogue = false;          // the Mods page has a Catalogue of known mods: its entries are the game's own (tools/games/<game>.json
                                            // "catalogue", made into a header by tools/mod_packs.py; launcher/CMakeLists.txt SA_CATALOGUE_HEADER)
        bool cleoFilter = false;            // the Mods page shows CLEO scripts apart (a filter, "Scripts / CLEO"): San Andreas'
        const char *catalogueUrl = nullptr; // the list "Refresh catalogue" fetches (https: the game's website, or the file in its public
                                            // repository, "site" in tools/games/<game>.json); null: the built-in list only, no button
        const char *catalogueAgent = "GTASARecompiled-catalogue"; // the User-Agent of that request
        bool catalogueNamed = false;        // every list of it says "game" (its id): one that does not is refused. Off: San Andreas' lists
                                            // from before that key are taken too. A list that names another game never is
        bool modsInTools = true;            // tools/mods.py knows its mods; off: the page's own C++ does it all (a password is not taken)
        core::modkinds::Kinds modKinds{};   // files and folders its mods have besides San Andreas'
        const char *modsNote = nullptr;     // one line under the Mods page's buttons: what a player should know first
        bool photos = true;                 // its camera saves pictures as files too: Photos on the Media page
        const char *achievementsHash = nullptr; // what RetroAchievements knows its disc by (core/achievements/session.h ps2GameHash): the Achievements page; null: none
        const char *achievementsProduct = "GTASARecompiled"; // the program's name in what is sent there (core/achievements/client.h setProduct)
        const char *achievementsOff = nullptr;  // which cheats turn them off, one sentence; null: San Andreas' list
        const char *slotEnv = nullptr;      // this variable makes the game load that save slot at the start: "Play" on the Saves page
        bool settingsDump = false;          // its program lists its settings (--dump-settings-json): the Game settings page
        bool compatSwitches = false;        // [stories] a phone's Settings has "If the game has trouble" (model/compat.h)
        bool psvSaves = false;              // [stories] its import takes a .psv, a save from a PlayStation 3 (model/saves_native.h CardGame): no real one was read yet
        bool phoneApp = false;              // it has a phone app of its own: the Mobile page runs its android.py, phone.py and ios.py
        const char *phoneApk = "GTA-SA-PS2-Recompiled-{0}-Android-arm64.apk"; // the app signed with the player's own key, {0}: the version (its app_ids.py)
        const char *phoneBuild = "build/android"; // where its android.py builds, when it has no data home
        const char *packFile = "GTASARecompiled-pack.sapack"; // its game pack for the Android app (its app_ids.py PACK_NAME)
        const char *iosBuild = "build/ios", *iosApp = "GTASARecompiled.app";  // where its ios.py builds, and what
        bool iosShell = false;              // its iPhone app takes the game as a pack: "Make my iPhone app" works without a Mac (ios.py insert)
        // its saves on the memory card: how its folders there start, the one it uses, how an exported file starts, and, when the saves of
        // that folder belong together (they share a table), how their names start ("#": with a digit, the slot); null: San Andreas' own save files
        const char *cardPrefix = "BASLUS-20946", *cardFolder = "BASLUS-20946GTA50000", *savesName = "GTASA", *saveFile = nullptr;
        const char *shortName = "GTA SA Recompiled"; // in the one line a problem report starts with
        const char *toolKeys = nullptr;     // the tools of its own that have a key (core::toolkeys::ToolInfo::id), each pressed alone; null: all, as sa.ini has them
        const char *updateRepo = nullptr;   // "owner/repository" of its releases; null: util/update_check.h's
        bool transitionToLibrary = false; // standalone installations can move to the shared launcher by hand
        int netPlayers = 8;                 // [bully] playing together (the Multiplayer page): the most players, the host included; 0: none
        const char *netGame = "San Andreas"; // what its invites say and its version number is made with (src/net/invite.h versionNumber)
        const char *homeTitle = nullptr, *homeSubtitle = nullptr; // optional launcher Home branding
    };

}
#ifdef SA_LAUNCHER_GAME_HEADER
#include SA_LAUNCHER_GAME_HEADER // kTitles and kGame of this launcher's game (launcher/CMakeLists.txt LAUNCHER_GAME)
#else
#include "core/game_sa.h"
#endif

namespace core
{
    constexpr int kTitleCount = int(std::size(kTitles));
    inline int g_titleShown = 0; // written by App::selectTitle and the start only
    // the title the launcher shows now: the only one, or the tab that is open
    inline const Title &openTitle() { return kTitles[g_titleShown]; }
    constexpr bool kSeveralTitles = kTitleCount > 1;
    // whose game pack the app takes: the shown title's own when there are several, else the game's
    inline const char *packGame() { return kSeveralTitles ? openTitle().id : kGame.id; }
    inline const char *packFileName() { return openTitle().packFile ? openTitle().packFile : kGame.packFile; }
    // the saves of its folder on the memory card belong together: an import replaces them all
    inline bool savesTogether() { return openTitle().saveFile || kGame.saveFile; }
    // what playing together calls the title: two titles of one launcher never meet when each has its own name
    constexpr const char *netGameOf(const Title &t) { return t.netGame ? t.netGame : kGame.netGame; }
    inline const char *netGameName() { return netGameOf(openTitle()); }
    // what RetroAchievements knows the title's disc by (null: it has no Achievements page), and the program's name there
    constexpr const char *achievementsHashOf(const Title &t) { return t.achievementsHash ? t.achievementsHash : kGame.achievementsHash; }
    constexpr const char *achievementsProductOf(const Title &t) { return t.achievementsProduct ? t.achievementsProduct : kGame.achievementsProduct; }
    inline const Title *titleById(std::string_view id)
    {
        for (const Title &t : kTitles)
            if (id == t.id)
                return &t;
        return nullptr;
    }
}
