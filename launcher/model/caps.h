// What this launcher can do, as data. The desktop launcher is a front end for the Python tools (build, recompile, backup,
// report, phone install); a phone's launcher has no process to spawn, so it is the subset that disc, pack, mods,
// settings and Play need. Screens ask the caps for a desktop-only feature instead of testing a platform macro, so one
// set of screens serves both, and `--caps mobile` (or SA_LAUNCHER_CAPS=mobile) shows the phone's set in a desktop
// window or screenshot.
#pragma once

#include <string_view>

namespace launcher
{
    struct Caps
    {
        bool runsTools = true;        // can spawn the Python tools: doctor, build, recompile, prepare (tasks_tools.cpp)
        bool hasSetupPipeline = true; // the four-step Setup (folder, disc, build tools, game); off: the disc step alone
        bool hasDiscInstall = true;   // copy the disc into the data home, copy it from a DVD drive, the data home's place
        bool hasPackImport = false;   // the game's code arrives as a prepared pack that is imported (a phone); the desktop makes it
        bool hasModsPage = true;      // the Mods page
        bool hasBackup = true;        // the Saves page: the memory card's backups
        bool hasReport = true;        // the Logs page and "Make a report" (a computer: tools/report.py)
        bool hasReportPanel = true;   // the "Report a problem" page: every platform (a phone makes the zip in C++ and shares it)
        bool hasPhoneInstall = true;  // the Mobile page: install the app and the pack on a connected phone
        bool spawnsGame = true;       // Play starts the game as a process of its own and the launcher steps aside (minimize / close)
        bool hasUpdateCheck = true;   // the update banner (a phone's store does that)
        bool nativeMods = false;      // the Mods page runs in C++ (model/mods_native.h) instead of tools/mods.py; a phone has no Python
        bool hasMedia = true;         // the Media page: the game's screenshots, videos and bug captures on this computer (a phone keeps its own gallery)
        bool hasFileManager = true;   // the system has a file manager the launcher can open at a folder (a phone: no "Open folder" buttons)
        bool touchFirst = false;      // finger input first: the one switch that is off on the desktop (touch UI, next phase)

        // the desktop: every feature (what the launcher has always been)
        static Caps desktop() { return {}; }
        // a phone or tablet: disc and pack status, mods, settings, Play
        static Caps mobile()
        {
            Caps c;
            c.runsTools = c.hasSetupPipeline = c.hasDiscInstall = c.hasReport = c.hasPhoneInstall = false; // hasBackup stays: the Saves page is native (model/saves_native.h)
            c.hasUpdateCheck = c.spawnsGame = c.hasMedia = false;
            c.nativeMods = true;
            c.hasPackImport = true;
            c.hasFileManager = false;
            c.touchFirst = true;
            return c;
        }
        // an iPhone or iPad: a phone's set, but the game is inside the app (iOS runs only code signed with the app: there is
        // no pack to import), so Play needs the disc and nothing else
        static Caps ios()
        {
            Caps c = mobile();
            c.hasPackImport = false;
            return c;
        }
    };

    // the caps of this run: the desktop's unless setCaps changed them (before the first frame)
    const Caps &caps();
    void setCaps(const Caps &c);
    // "desktop" or "mobile" (the names --caps and SA_LAUNCHER_CAPS take); false for any other word
    bool capsByName(std::string_view name, Caps &out);
}
