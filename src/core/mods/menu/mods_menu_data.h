// [core] What the Mods tab (mods_menu.cpp) and the Mod Bay card view (mod_cards.cpp) share: the list of mods as the launcher's Mods
// page reads it (launcher/model/mods_native.h `list`), the changes made since the start, and the actions both screens offer. Main thread.
#pragma once

#include "core/mods/menu/mods_menu.h"
#include "core/mods/mod_status.h"

#include <functional>
#include <string>
#include <vector>

namespace core::modsmenu::data
{
    struct Mod
    {
        std::string folder, title, author, version, description, path, pack;
        bool on = true;
        std::vector<std::string> kinds;     // "script", "model", "data", "animation", "sound"
        std::vector<std::string> conflicts; // other switched-on mods with files of the same name
        int conflictFiles = 0;
        long files = 0;
        long long bytes = 0;
        int priority = 50;
        core::modstatus::Status status; // what it did at the last start, or what its files alone say
        bool own = false;               // [bully] Host::own: the game's own content, switched like a mod, not in the mods folder
        std::string problem, report;    // Host::Own's
    };
    struct List
    {
        std::vector<Mod> mods; // newest first, as the launcher lists them
        std::vector<std::string> inbox; // archives and folders waiting to be installed
        std::string error;      // the list could not be read
    };

    void useHost(Host host);
    const Host &host();
    bool managed(); // the mod manager's folder is behind the list (Host::manager): installs, load order, names
    const List &modList();        // read again when it is older than a few seconds or something changed
    void modListChanged();            // something changed the mods folder: read it again before the next use
    const Mod *modByFolder(const std::string &folder);

    // the chips: All, then the kinds some mod has
    struct Chip
    {
        std::string kind; // "" = All
        int count = 0;
    };
    std::vector<Chip> kindChips();
    std::string kindChipName(const Chip &c); // "Scripts 3", in the player's language
    std::string fileKindLabel(const std::string &kind); // "Scripts" (English, for tr())
    bool modMatches(const Mod &m, const std::string &kind, const std::string &find);

    // the chip's word and colour: 0 dim, 1 teal, 2 green, 3 amber, 4 red, 5 blue (ui::tabmenu::Row::Mark tone)
    int tone(const Mod &m);
    std::string chipWord(const Mod &m); // "WORKS", "OFF"
    std::string whyLine(const Mod &m);  // one sentence: why that chip
    std::string modLine(const Mod &m);  // "Scripts, Data files  -  12 files, 3.4 MB  -  Author"

    // what the game says it did with the mod at this start (Host::applied), a few lines; "" when it cannot say
    std::string startReport(const Mod &m);
    // which of `m`'s conflicts it wins: the one loaded later wins (a higher priority, then the later name)
    bool winsOver(const Mod &m, const Mod &other);

    // ---- actions: they say what happened (a toast) and note what needs a restart ----
    void switchMod(std::string folder, bool on); // a copy: the caller's may be a name inside the list this reads again
    void moveInOrder(std::string folder, int step); // -1 earlier, +1 later
    void installWaiting();
    void installFrom(const std::string &path);
    bool installing();
    void renameForm(const std::string &folder);         // a text form; `back` runs when it closes
    void findForm();
    const std::string &searchText();
    void clearFind();
    void showModFolder(const std::string &folder);     // "" the mods folder
    void restartNow();
    int pendingChanges(); // switches, installs and order changes since the start
    bool needsRestart(const std::string &folder);
    void takeFinished(); // main thread, every frame: finished installs
    void setFormBack(std::function<void()> back);   // where a text form goes back to (the F5 tab, the card view)
}

namespace core::modsmenu
{
    void installCardsCommand(); // mod_cards.cpp: the overlay entry and `modbay ...`
}
