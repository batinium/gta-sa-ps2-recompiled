// The tabbed menu (F5), without what is in it: the tab rail, the page with its rows, the description panel, and the keys, pad, mouse and
// fingers that work them. A game gives it the tabs (ui/unified_nav.h setTabs) and a Model: the pages, their rows and what they do.
// San Andreas' trainer is game/sa_trainer_menu.inc, Bully's is games/bully/trainer.cpp. Main thread, a Dear ImGui frame open.
#pragma once

#include "ui/help_card.h"
#include "ui/key_repeat.h"
#include "ui/menu_touch.h"
#include "ui/unified_menu.h"

#include <functional>
#include <string>
#include <vector>

namespace ui::tabmenu
{
    // ---- keys: this frame's state, edges, auto-repeat. Physical and injected (control channel) keys alike. ----
    // gamepad buttons as virtual keys of the tracker (indices above the real ones)
    enum PadKey { kPadUp = 480, kPadDown, kPadLeft, kPadRight, kPadSouth, kPadEast, kPadNorth, kPadL1, kPadR1, kPadStart, kPadWest, kPadL2, kPadR2, kPadSelect }; // = the order of padnav::menuBits
    struct KeyTracker : ui::KeyRepeat // now / prev / nextRepeat / t, edge, repeat (ui/key_repeat.h)
    {
        double since[512] = {};
        void begin(unsigned pad); // once per host frame; pad: bit (key - kPadUp) of each button held
        bool edge2(int a, int b) const { return edge(a) || edge(b); }
        bool repeat2(int a, int b)
        {
            const bool x = repeat(a), y = repeat(b); // both advance their timers
            return x || y;
        }
    };
    KeyTracker &keys();

    struct Row
    {
        enum Kind { Item, Sub, Toggle, Adjust, Info } kind = Item;
        std::string label, value;
        bool on = false;
        int item = -1; // list rows: the id of the item (vehicle model, weapon type ...) or the place index; Enter asks Model::pick
        bool tapApply = true; // Adjust rows: a second tap / Go runs `enter` (false: Enter only steps the value)
        std::function<void()> enter, left, right;
        std::string help; // [sa] the description panel's own text for this row ("" = the registry's)
        // [sa] a two-line row (the Mods tab): a dim second line, status marks at the end of that line, a state stripe on the left edge.
        // tone: 0 dim, 1 teal, 2 green, 3 amber, 4 red, 5 blue, 6 purple (sa_modmgr_view.h Tone); stripe -1 = none
        struct Mark
        {
            std::string text;
            int tone = 0;
        };
        std::string sub;
        std::vector<Mark> marks;
        int stripe = -1;
        std::function<void()> open; // [sa] a Toggle row that also opens a page (a mod): Enter / a tap on the row / the chevron
        bool longName = false;      // [sa] a name from the player's files: wrapped, the row grows
        bool wholeSub = false;      // [sa] the second line wraps too (it names mods)
        int indent = 0;             // [sa] a part of an open pack: starts this many steps to the right
        bool enabled = true;        // else it is shown dimmed; what it runs has to do nothing then
        bool heading = false;       // a title above the rows below it (Bully's trainer): drawn like an Info row, never highlighted, keys and taps pass over it
    };

    // Where a page is: the highlighted row and how far the list is scrolled.
    struct Cursor
    {
        int sel = 0, top = 0; // top: the first row in view (for reports); the list itself is scrolled by `scroll` pixels
        float scroll = 0.0f;
        // [sa] keepRow: the highlighted row as it was last drawn (its place, its name, the length of the list)
        std::string rowLabel;
        int rowAt = -1, rowCount = 0;
    };

    // Where the page was drawn.
    struct Placed
    {
        const std::vector<Row> &rows;
        float x0, y0, w, h, fs, alpha;
    };

    // What the menu shows. The pages are a stack: the first is the tab's own. A row may open or leave pages, switch the tab or close
    // the menu; the cursor is asked for again after that (a page's cursor stays where it is in memory while pages above it come and go).
    class Model
    {
    public:
        virtual ~Model() = default;
        virtual bool isOpen() const = 0;
        virtual void close() = 0; // has to call closed() below
        virtual void reset() = 0; // the first page of nav().tab(), alone
        virtual size_t depth() const = 0;
        virtual Cursor &cursor() = 0; // of the page in view
        virtual void pop() = 0;       // one page back; only with a depth over 1
        virtual void rows(std::vector<Row> &out) = 0;
        virtual void pick(const Row &) {}              // Enter on a list row (Row::item)
        virtual void link(const std::string & /*tab*/) {} // a tab that opens something else
        virtual std::string help(const Row &row) = 0;
        virtual std::string path() = 0;    // the pages below the tab's first one, in the player's language
        virtual std::string pageKey() = 0; // tells the pages apart (the fitted width is kept for each)

        // the category chips above the list; 0: the page has none
        virtual int chipCount() { return 0; }
        virtual int chip() { return 0; }
        virtual std::string chipName(int) { return {}; }
        virtual void chooseChip(int) {}                                  // any number, it goes round
        virtual bool chipsLeaveArrows() { return false; }               // Left / Right belong to the rows there; T and Triangle are the chips' keys
        virtual bool chipsFitPage() { return false; }                   // the page is wide enough for all of them
        virtual int rowAfterChip(const std::vector<Row> &) { return firstRow(); } // the cursor after another one was chosen
        virtual int firstRow() { return 0; }                            // the rows before it are not counted as the list's

        virtual void placed(const Placed &) {} // after the page was drawn
    };

    ui::unified::Nav &nav();
    // The menu was closed: the help card and the rail go back to how they start.
    void closed();
    // The tab's first page again.
    void reset(Model &m);
    // Once per host frame, after everything that may open, close or switch tabs: a menu that just opened and another tab start at their first page.
    void follow(Model &m);
    // The list scrolls to the highlighted row at the next frame() (after the game pushed a page itself).
    void followSelection();
    // Keys, pointer and drawing. While the menu is open and nothing covers it.
    void frame(Model &m);

    // The control channel's `trainer` verbs on any Model (a game registers them: Bully does, in games/bully/trainer.cpp; San Andreas' own
    // command has its own, older ones). Main thread, between the host frames' follow() and frame(). Answer: "ok ..." / "error ...".
    //   state            ok open=0   |   ok open=1 tab=T depth=D path=P sel=I/N row=LABEL kind=K enabled=E rail=R
    //   open [TAB]       opens at the TAB's first page (the last page tab without one); answers like state
    //   rows             ok N PATH, then one \x1e and "INDEX \t KIND \t LABEL \t VALUE \t FLAGS" per row (KIND S sub, T toggle, A adjust,
    //                    N info, I item; FLAGS: s highlighted, h heading, d dimmed, o on)
    //   select TEXT      the highlight goes to the row (exact name, else the first that contains the text; not a heading)
    //   pick TEXT        select, then what Enter does there
    //   back             one page back (depth 1: nothing)
    //   close
    std::string runControlVerb(Model &m, const std::string &args);

    // A Model's path(): the titles of the pages below the first, joined with " > " (U+203A). Pages: anything with a `title`.
    template <class Pages> std::string pagePath(const Pages &pages)
    {
        std::string all;
        for (size_t i = 1; i < pages.size(); ++i)
            all += (i > 1 ? "  \xE2\x80\xBA  " : "") + pages[i].title;
        return all;
    }

    void setAlpha(float alpha); // the panels' (0.4 .. 1)
    const std::string &shellInfo(), &panelInfo(), &panelHelp(); // what was drawn last (tests)
}
