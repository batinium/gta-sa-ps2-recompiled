// [sa] An overlay screen made of rows: a title, one or two lines that say how things are, a list (headings, plain lines, buttons,
// choices), and the help of the picked row at the bottom (the Multiplayer and the Saves page). Esc, Backspace, B / Circle and Start close it, the
// header's X too. Arrows, pad and touch work the rows as in F2. Control channel, for hidden runs: `<command> open|close|state|sel N|go|
// left|right|back|places` (state lists the rows; places: where a finger finds the ones that can be seen, and the header's close and back
// buttons, 0..1 of the window).
#pragma once

#include "ui/menu_touch.h"

#include "imgui.h"

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace ui::rowpage
{
    struct Row
    {
        enum Kind { Heading, Info, Action, Choice } kind;
        std::string label, value, help;
        std::function<void()> go;       // Enter, a tap
        std::function<void(int)> turn; // left / right
        bool good = false;              // the value in green
        enum Dot { None, Green, Yellow, Red, Grey } dot = None; // a connection's state, in front of the label; the words say it too
        std::string note;               // dim, behind the label, in the player's language
        enum Tone { Usual, Warning, Sentence } tone = Usual; // an Info that has to be read: bright orange, or plain text; as small as its line needs
        bool leads = false;             // a page behind it: the ">" at its end
        bool answer = false;            // what the player was waiting for: marked when it comes, if there was only one row to mark until then
        int id = 0;                     // the owner's own mark, back from pickedId()
    };
    struct Content
    {
        std::vector<Row> rows; // never empty
        std::string head;      // under the title, in the player's language
        ImU32 headColour = 0;
        std::string state; // first words of the `state` answer, for the checks
        bool question = false; // rows in the place of the usual ones: it opens with the last one selected, which changes nothing (Back, Cancel)
        std::function<void()> back; // one step back inside the page (Backspace, B, Esc, the header's arrow); none: those close it
        int view = 0;               // which page of the page this is, 0: the first one. Another one starts at its top; the first one where it was left
        int start = -1;             // the row another one opens at, -1: its first
        const char *title = nullptr; // in the place of the page's own
        bool aside = false;          // the game has to be seen: at the left of the picture, on an upright screen below it
    };
    // a word the page's own command answers (verb, the rest, reply): true when it did
    using Extra = std::function<bool(const std::string &, const std::string &, const std::function<void(const std::string &)> &)>;

    class Page
    {
    public:
        Page(const char *name, const char *command, const char *title) : m_name(name), m_command(command), m_title(title) {}

        void install(Extra extra = {}); // before the control channel starts
        bool shown() const { return m_open.load(); } // it has the keyboard, the pad and the mouse: the game gets no input
        void show(bool fromSettingsMenu);             // true: closing goes back to F2's first page
        void showFromTab(const std::string &tab);     // F5: closing opens that tab again
        void leave();
        void leaveToGame() { m_fromMenu = false, m_backTab.clear(), leave(); } // no menu comes back
        // Main thread, once per host frame. `make` gives the rows, once per shown frame; true: the page has just opened.
        void draw(const std::function<Content(bool)> &make);
        // a line in the place of the head until the next press: why the last press did nothing (an English text; "" takes it away)
        void say(const std::string &text, bool good = false) { m_notice = text, m_noticeGood = good; }
        // Main thread, as last drawn: Row::id of the selected row; does the page cover this point; the middle of the picture it leaves free, across
        // (-1 to 1, 0: the middle of all of it)
        int pickedId() const { return m_picked; }
        bool covers(float x, float y) const { return m_box.contains(x, y); }
        float freeMiddle() const { return m_freeMiddle; }

    private:
        const char *m_name, *m_command, *m_title;
        std::atomic<bool> m_open{false};
        bool m_fromMenu = false, m_wasOpen = false, m_noticeGood = false;
        std::string m_backTab, m_notice, m_selLabel, m_firstLabel; // m_firstLabel: what was selected on the first page
        int m_sel = 0, m_view = 0;
        bool m_lone = false; // the last picture had one row to mark: the player cannot have chosen it
        float m_off = 0.0f, m_freeMiddle = 0.0f;
        int m_picked = 0;
        touchmenu::Rect m_box;
        touchmenu::Gesture m_gesture;
        std::atomic<int> m_cmdOpen{0}, m_cmdSel{-1}, m_cmdGo{0}; // the control channel's requests, taken by the next frame
        std::mutex m_stateMu;
        std::string m_state = "closed", m_places = "closed";
    };
}
