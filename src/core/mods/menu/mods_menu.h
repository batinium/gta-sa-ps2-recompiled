// [core] The F5 menu's Mods and Scripts tabs, and the Mod Bay (the full-page card view of the same mods), for a game whose mods are
// the mods folder of the mod manager (core/mods/mod_install.h: one folder per mod, modmanager.ini for on, off and order) and take effect
// when the game starts (Bully: laid over the disc, core/mods/disc_files.h). The list, the switches, the load order, the installs and the
// conflicts are the launcher's Mods page's own code (launcher/model/mods_native.h), so the two never disagree; what each mod did at the
// last start is its modresults.ini (core/mods/mod_status.h) and, while the game runs, what the game hands in (Host::applied).
//
// Same tab names, places and words as San Andreas' F5 > Mods (game/sa_menu_tabs.cpp, which has its own live loader behind it):
//   Mods tab: Mod Bay (card view), How to install, Installed mods, Rescan, Install all (inbox), Install from a path, Restart now, Open the
//             mods folder, Conflicts, Load order, Find a mod; then every mod with its switch (chips: All and the kinds of files, with
//             counts). Enter opens a mod's page: its switch, what it did at the last start, what it replaces and who wins, load order,
//             Rename, its folder.
//   Scripts tab (in the place of San Andreas' CLEO tab): the script collections the game runs, each with start / stop, and restart all.
// Every change of the mods folder applies at the next start: the rows say so, and "Restart now" counts the changes.
// A game with another store for its mods (its own list, loader and mod manager) hands in no Host::manager: the tab then has the mods of
// Host::own alone, with their switches, what each did at the start and who wins, and nothing of the mods folder's installs and load order.
// Not in every game's build: a game lists this folder's files in its game.cmake (no glob takes them), with mods_native.cpp.
#pragma once

#include "core/mods/disc_files.h" // ModUse: what a mod did at this start
#include "core/mods/mod_status.h" // Status: the chip
#include "ui/tab_menu.h"
#include "ui/unified_nav.h"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace core::modsmenu
{
    // One script collection the game runs (a folder with main.lua, docs/MODS.md "Script mods")
    struct Script
    {
        int id = 0;           // the game's number for it
        std::string name, mod; // the collection, and the mod folder it is in
        bool running = false;
        std::string note;     // why it does not run ("a mistake in main.lua:12"), "" when it does or was stopped
    };

    // What the menu asks of its game (docs/SHARED_CODE.md: a struct handed to install(), no game's name here)
    struct Host
    {
        std::filesystem::path modsRoot;
        // The mod manager behind the mods folder: one of its commands ({"list"}, {"enable", NAME} ...), its JSON answer or why it failed.
        // folderManager() (menu/mods_folder.h) is the launcher's. None: the mods are those of `own`, kept by the game itself.
        struct Answer
        {
            bool ok = false;
            std::string json, error;
        };
        std::function<Answer(const std::vector<std::string> &command)> manager;
        // what the mod of this folder did at this start (null: it was not on then, or the game cannot say)
        std::function<const core::discfiles::ModUse *(const std::string &folder)> applied;
        // the Scripts tab; without `scripts` there is none
        std::function<std::vector<Script>()> scripts;
        std::function<void(int id, bool run)> runScript; // start or stop one, now
        std::function<void()> restartScripts;            // every collection stopped and started again
        std::string scriptWord = "Lua";                   // what the scripts are written in, for the texts
        // [bully] Content of the game's own that is not in the mods folder but is switched like a mod (Bully: the Scholarship
        // Edition pack): listed first, with a switch and what it did at this start (`applied` by its folder); no load order,
        // rename or folder. `switchOwn` turns it on or off (it applies at the next start): false and the reason when it cannot.
        struct Own
        {
            std::string folder, title, version, description;
            bool on = true;
            long files = 0;
            long long bytes = 0;
            std::vector<std::string> kinds; // "script", "model", "data", "animation", "sound"
            // [stories] what a game that keeps its own list knows besides; left alone, the chip is WORKS while it is on
            std::string author;
            int priority = 50;                  // a higher one wins
            std::optional<core::modstatus::Status> status;
            std::string problem;                // why it does not (all) work, in the player's words: in place of the chip's sentence
            std::string report;                 // what it did at this start, line by line ("" when `applied` says it, or nobody knows)
            std::vector<std::string> conflicts; // the folders of other switched-on mods that change the same things
            int conflictFiles = 0;              // how many things
        };
        std::function<std::vector<Own>()> own;
        std::function<bool(const std::string &folder, bool on, std::string &why)> switchOwn;
        // Without a manager: where mods come from ("the launcher's Mods page ..."), and what the player has to know now ("" nothing)
        std::string howToInstall;
        std::function<std::string()> notice;
    };
    void install(Host host); // once, before the menu opens; installs the control commands (`modbay ...`)

    // The two tabs for ui::unified::setTabs, in the "Add-ons" group; the second only with Host::scripts
    std::vector<ui::unified::Tab> modTabs();
    bool ownsTab(const std::string &tab); // "mods" and "scripts": the game's menu hands those to tabModel()
    ui::tabmenu::Model &tabModel();          // the pages of those two tabs

    // A game's F5 menu with these two tabs in it: the pages of the game's own tabs from `game`, those of Mods and Scripts from tabModel()
    class WithModTabs final : public ui::tabmenu::Model
    {
    public:
        explicit WithModTabs(ui::tabmenu::Model &game) : m_game(game) {}
        Model &now() const { return ownsTab(ui::tabmenu::nav().tab()) ? tabModel() : m_game; }
        bool gameTab() const { return &now() == &m_game; }

        bool isOpen() const override { return m_game.isOpen(); }
        void close() override { m_game.close(); }
        void reset() override { now().reset(); }
        size_t depth() const override { return now().depth(); }
        ui::tabmenu::Cursor &cursor() override { return now().cursor(); }
        void pop() override { now().pop(); }
        void rows(std::vector<ui::tabmenu::Row> &out) override { now().rows(out); }
        void pick(const ui::tabmenu::Row &r) override { now().pick(r); }
        void link(const std::string &tab) override { m_game.link(tab); }
        std::string help(const ui::tabmenu::Row &row) override { return now().help(row); }
        std::string path() override { return now().path(); }
        std::string pageKey() override { return now().pageKey(); }
        int chipCount() override { return now().chipCount(); }
        int chip() override { return now().chip(); }
        std::string chipName(int i) override { return now().chipName(i); }
        void chooseChip(int i) override { now().chooseChip(i); }
        bool chipsLeaveArrows() override { return now().chipsLeaveArrows(); }
        bool chipsFitPage() override { return now().chipsFitPage(); }
        int rowAfterChip(const std::vector<ui::tabmenu::Row> &rows) override { return now().rowAfterChip(rows); }
        int firstRow() override { return now().firstRow(); }
        void placed(const ui::tabmenu::Placed &p) override { now().placed(p); }

    private:
        ui::tabmenu::Model &m_game;
    };

    // The Mod Bay (card view): main thread, once per host frame, after the F5 menu. The pages' text form (find, rename, install from a
    // path) is ui::textform, which the game draws (ui/text_form.h draw()).
    void draw();
    bool cardsOpen(); // it has the keys, the pad and the mouse: the game gets no input
    void openCards();
}
