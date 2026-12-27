// The Saves page (docs/SAVES.md "Quick saves and autosaves", docs/UX_MENUS.md "Saves page"): save now, the quick saves and
// autosaves with their date, place and last mission, and when the game saves by itself. Reached from F2's first page, F5 > Saves and the
// second screen's buttons. A row page (ui/row_page.h). Control channel: `savespage open|close|state|sel N|go|left|right`.
#pragma once

#include "util/quicksave_file.h"

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace ui::savespage
{
    // What the page asks of the game that has it (docs/SHARED_CODE.md: a struct handed to install(), no game's name here).
    struct Host
    {
        std::function<std::string()> whyNotNow;  // "" when a save can be made now, else the reason as a sentence
        std::function<std::string()> saveKeyText; // "F6", "" without a key
        std::function<void()> save;                // a quick save
        std::function<void()> lookAgain;           // the files are looked up anew
        std::function<void(const std::filesystem::path &)> load;
        std::function<std::vector<sa_util::quicksave::Info>()> quickSaves; // newest first
        std::function<std::string(const std::string &)> placeName;          // how a saved place is shown; without it as saved
        // Only a game that can save into the slots of its own load screen: saves in slot 1, 2 ..., and what is in them ([0] is slot 1, an
        // empty path: free; `place`, when it is given, stands in the row in place of the title)
        std::function<void(int)> saveTo;
        std::function<std::vector<sa_util::quicksave::Info>()> slots;
        std::function<bool()> slotsOffered;                // null: always; false: the rows that save in a slot are not there now
        const char *slotsHeading = nullptr, *slotsKept = nullptr; // the two sentences that count them; null: eight
        const char *slotNote = nullptr;                    // more of the help of a slot's rows
        bool beforeMission = false; // the game also has the setting "Save before a mission"
    };

    void draw();       // main thread, once per host frame (settings_menu.cpp drawSettingsMenu)
    bool savesShown(); // it has the keyboard, the pad and the mouse: the game gets no input
    void showSaves(bool fromSettingsMenu); // true: closing goes back to F2's first page
    void showSavesFromTab(const std::string &tab); // F5: closing opens that tab again
    void install(Host host); // before the control channel starts; a game without saves does not call it
}
