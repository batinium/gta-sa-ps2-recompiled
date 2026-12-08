// The unified in-game menu ("Trainer", F5): one window with a navigation rail on the left (Player, Vehicle, Weapons,
// World, Teleport, Two players, Experimental, Mods, CLEO, Settings, Reports), the tab's page in the middle and a description
// panel on the right. This file is the plain C++ half: the tab list, the entry registry (id, title, tab, help, widget,
// availability) and the navigation rules (which key opens which tab, where focus goes). No Dear ImGui, no game: it is
// tested on its own (tests/unified_menu, tools/unified_menu_check.py). The drawing is unified_menu_draw.cpp; the pages
// are built by the game side (game/sa_trainer_menu.inc, game/sa_menu_tabs.cpp).
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace ui::unified
{
    enum class TabKind
    {
        Page, // the tab's page is shown inside the menu
        Link, // the tab opens another menu (Settings F2, Reports F10) and closes this one
    };
    struct Tab
    {
        std::string id;     // "player", "mods", ...
        std::string title;  // the label on the rail
        std::string group;  // rail section: "Game", "Add-ons", "More"
        std::string help;   // shown on the description panel while the rail has the focus
        std::string key;    // key shown beside the title ("F2"), "" = none
        TabKind kind = TabKind::Page;
        std::function<bool()> available; // empty = always (Experimental off, CLEO off ...)
    };
    // The tabs in rail order. Set once at start-up by the game.
    void setTabs(std::vector<Tab> tabs);
    const std::vector<Tab> &tabs();
    std::vector<int> visibleTabs(); // indexes into tabs() of the available ones
    int tabIndex(const std::string &id); // -1 when unknown

    // ---- entry registry: what each page entry is, in one data table ----
    enum class Widget
    {
        Page,   // opens a sub page
        Action, // does something once (Enter / second tap / Go)
        Toggle, // on / off
        Value,  // a number or a choice (Left / Right)
        List,   // a list of things to pick (vehicles, places, mods)
        Info,   // read-only
    };
    struct Entry
    {
        std::string id;    // stable name: "veh.spawn"
        std::string tab;   // the tab it lives on
        std::string title; // the row's label (the page builders look entries up by tab + title)
        std::string help;  // the description panel's text ("" = the widget's generic help)
        Widget widget = Widget::Action;
        std::function<bool()> available; // empty = always
    };
    void addEntries(std::vector<Entry> entries);
    const std::vector<Entry> &entries();
    const Entry *findEntry(const std::string &tab, const std::string &title); // nullptr when none
    const Entry *findEntryById(const std::string &id);
    bool entryAvailable(const Entry &e);
    const char *genericHelp(Widget w); // "Left / Right change the value. Enter applies it." ...
    // The description for a row: its own text, else the registry's, else the widget's generic one.
    std::string helpFor(const std::string &tab, const std::string &title, const std::string &own, Widget fallback);
    // Entries whose title is registered on two tabs (the audit's duplicate check); each "tab/title" once.
    std::vector<std::string> duplicateTitles();

    // ---- navigation ----
    // Where the menu is and who has the keys. The rail has the focus when the menu opens from a tab key? No: from a shortcut the
    // content has it (you asked for that page); from F5 with no tab remembered, the rail has it.
    class Nav
    {
    public:
        enum class Result { Opened, Switched, Closed, Nothing };
        bool open() const { return open_; }
        const std::string &tab() const { return tab_; }
        bool railFocus() const { return rail_; }
        // The plain open / close key (F5, Insert): opens at the last page tab with the RAIL focused (no page entered), closes when open.
        Result toggle();
        void openAt(const std::string &tabId, bool railFocused = false);
        void close();
        // The rail: Up / Down (dir -1 / +1) moves over the available tabs (wraps); returns the new tab id, "" when none moved.
        std::string step(int dir);
        void select(const std::string &tabId); // a click on a rail entry
        void focusRail() { rail_ = true; }
        void focusContent() { rail_ = false; }
        // Back out of the content's first page: the rail gets the focus (true), or on the rail the menu closes (false).
        bool backToRail();
        // Bumped whenever the tab changes: the content starts the tab's first page again.
        unsigned generation() const { return gen_; }
        const std::string &lastPageTab() const { return last_; }

    private:
        bool open_ = false, rail_ = false;
        std::string tab_ = "player", last_ = "player";
        unsigned gen_ = 0;
        void setTab(const std::string &id);
    };

    // Layout rule shared by the drawing and the tests: how much of the window fits in `availW` of `fs`-sized text.
    enum class Layout { Full, Medium, Narrow }; // Full: rail + page + description; Medium: rail + page; Narrow: rail OR page
    Layout layoutFor(float availW, float fs);
    // [sa] Compact pages: inside a page the tab rail is hidden (the page and the description move left, the game stays more visible);
    // Back / Esc / the header's back button bring the rail back. Default on; SA_MENU_COMPACT=0 keeps the rail beside the page.
    bool compactPages();
}
