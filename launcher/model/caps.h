// What this launcher can do, as data. The desktop launcher is a front end for the Python tools (build, recompile, backup,
// report, phone install); a phone's launcher has no process to spawn, so it is the subset that disc, pack, mods,
// settings and Play need. Screens ask the caps for a desktop-only feature instead of testing a platform macro, so one
// set of screens serves both, and `--caps mobile` (or SA_LAUNCHER_CAPS=mobile) shows the phone's set in a desktop
// window or screenshot.
#pragma once

#include "core/game.h"

#include <string_view>

namespace launcher
{
    struct Caps
    {
        bool runsTools = true;        // can spawn the Python tools: doctor, build, recompile, prepare (tasks_tools.cpp)
        bool hasSetupPipeline = true; // the four-step Setup (folder, disc, build tools, game); off: the disc step alone
        bool hasDiscInstall = true;   // copy the disc into the data home, copy it from a DVD drive, the data home's place
        bool hasDiscShrink = true;    // "Make the disc image smaller (CHD)": a checked .chd made in this process (model/disc_shrink.h); a phone writes it into the app's storage
        bool hasDataHome = true;      // the player's data is in one folder the launcher can choose, move and copy the disc into (src/util/sa_home.h)
        bool hasDataChoice = false;   // the saves are in a folder of the game's own, and the player can choose another one (tools/data_dir.py)
        bool hasPackImport = false;   // the game's code arrives as a prepared pack that is imported (a phone); the desktop makes it
        bool hasModsPage = true;      // the Mods page
        bool hasBackup = true;        // the Saves page: the memory card's backups
        bool hasReport = true;        // the Logs page and "Make a report" (a computer: tools/report.py)
        bool hasReportPanel = true;   // the "Report a problem" page: every platform (a phone makes the zip in C++ and shares it)
        bool hasPhoneInstall = true;  // the Mobile page: install the app and the pack on a connected phone
        bool spawnsGame = true;       // Play starts the game as a process of its own and the launcher steps aside (minimize / close)
        bool hasUpdateCheck = true;   // the update check and its banner (a phone uses its platform HTTPS hook)
        bool apkUpdates = false;      // the update is an APK: the banner is offered only for a release whose notes carry a newer one
        bool nativeMods = false;      // the Mods page runs in C++ (model/mods_native.h) instead of tools/mods.py; a phone has no Python
        bool hasMedia = true;         // the Media page: the game's screenshots, videos and bug captures on this computer (a phone keeps its own gallery)
        bool hasFileManager = true;   // the system has a file manager the launcher can open at a folder (a phone: no "Open folder" buttons)
        bool hasSaveTransfer = true;  // Saves: a PS2 save brought in, the saves taken out (model/saves_native.h knows the game's files)
        bool hasGamePages = true;     // San Andreas' own: Multiplayer, the game's language, keys, graphics and profiles
        bool hasAchievements = core::achievementsHashOf(core::kTitles[0]) != nullptr; // the Achievements page (RetroAchievements)
        bool hasMultiplayer = core::kGame.netPlayers > 0; // the Multiplayer page and Home's button
        bool touchFirst = false;      // finger input first: the one switch that is off on the desktop (touch UI, next phase)

        // the desktop: every feature (what the launcher has always been)
        static Caps desktop() { return {}; }
        // a computer that builds the game from its own tools, without San Andreas' own pages
        static Caps builds()
        {
            Caps c;
            c.hasGamePages = c.hasDataHome = false;
            c.hasDataChoice = core::kGame.dataFolder != nullptr;
            c.hasModsPage = core::kGame.mods;
            c.nativeMods = !core::kGame.modsInTools;
            c.hasSaveTransfer = core::kGame.saveFile || core::kTitles[0].saveFile; // [stories] or each title's own
            c.hasPhoneInstall = core::kGame.phoneApp;
            return c;
        }
        // what the game this launcher is built for has on a computer (core/game.h)
        static Caps standard()
        {
            return core::kGame.gamePages ? desktop() : builds();
        }
        // a phone or tablet: disc and pack status, mods, settings, Play
        static Caps mobile()
        {
            Caps c;
            c.runsTools = c.hasSetupPipeline = c.hasDiscInstall = c.hasDataHome = c.hasReport = c.hasPhoneInstall = false; // hasBackup stays: the Saves page is native (model/saves_native.h)
            c.spawnsGame = c.hasMedia = false;
            c.apkUpdates = true;
            c.nativeMods = c.hasModsPage = core::kGame.mods;
            c.hasGamePages = core::kGame.gamePages;
            c.hasSaveTransfer = c.hasGamePages || core::kGame.saveFile || core::kTitles[0].saveFile;
            c.hasPackImport = true;
            c.hasFileManager = false;
            c.touchFirst = true;
            return c;
        }
        // An iPhone or iPad runs its signed game pack inside the app. The shared native pages still manage
        // mods, saves and reports in the app's documents folder.
        static Caps ios()
        {
            Caps c = mobile();
            c.hasPackImport = false;
            c.hasDiscShrink = false; // not tried on an iPhone yet (Files, the app's sandbox): Android only for now
            c.apkUpdates = false; // an iPhone app opens the release page for a manual update
            return c;
        }
    };

    // the caps of this run: Caps::standard() unless setCaps changed them (before the first frame)
    const Caps &caps();
    void setCaps(const Caps &c);
    // "desktop" or "mobile" (the names --caps and SA_LAUNCHER_CAPS take); false for any other word
    bool capsByName(std::string_view name, Caps &out);
}
