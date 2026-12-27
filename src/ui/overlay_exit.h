// [exit] How every overlay screen is left (docs/CONTROLS.md "Leaving a screen"): the settings menu, the trainer and its
// pages, the Mod Bay, the CLEO list, the report page, the touch controls' layout editor and the prompts on top of them.
// One rule for all of them, so that a phone or tablet with no function keys, and a controller, never meet a dead end:
//   - a visible touch-sized button: Back (one level up, at the header's left) on a sub page, Close (the X at the header's
//     right) on the top level (ui/menu_touch.h headerButtons);
//   - B / Circle goes one level back, from the top level it closes; Escape the same; Start closes the whole screen;
//   - the game takes none of these presses (the overlay owns the input until every button is let go: holdsInput()).
// This file is the shared half: the three keys as per-frame edges (a real pad, the touch controls' on-screen buttons and
// the control channel's `overlay press b|start|esc` alike), the input hold after a close, and the registry the audit
// (`overlay list`, tools/overlay_exits_check.py) reads: an overlay that is not declared here has no exit by the rules.
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace ui::overlay
{
    struct Keys
    {
        bool back = false;  // Escape's twin on a pad: B / Circle (one level up)
        bool start = false; // the pad's Start: out of the whole screen
        bool esc = false;   // Escape (also the Android Back key)
        bool backspace = false; // a separate text-editing key, used as Back outside text fields
        bool close() const { return esc || start; }
        bool any() const { return back || start || esc; }
    };

    // Keep the held state across overlay transitions, even when swallow() consumes the edge.
    struct ButtonEdge
    {
        bool down = false;
        bool read(bool held)
        {
            const bool edge = held && !down;
            down = held;
            return edge;
        }
    };

    // Once per host frame, first thing (settings_menu.cpp's draw): reads the buttons, merges the injected ones.
    void frame();
    // This frame's edges (the last frame() call's).
    const Keys &keys();
    // An overlay was just opened by this frame's press: it does not see that press as its own close.
    void swallow();
    // An overlay was just closed: the game stays blind to input until every key and button is let go (Start held down
    // would otherwise open the pause menu behind it).
    void closed();
    bool holdsInput();
    // [sa] The open menu was opened by a finger on the second screen: the keys, the pad and the game's input stay the game's, the
    // menu is worked by touch alone (no Back, Close or D-pad from the pad). A menu opened with the pad or a key owns them as
    // everywhere. second_screen_page.cpp sets it and takes it back when the menu closes. Main thread.
    void setTouchOwned(bool on);
    bool touchOwned();

    // The registry. `open` / `close` are what the control channel and the test use; `back` (optional) is "one level up" and
    // returns false when already at the top. `levels` is a free word for the list ("page", "tab list").
    struct Info
    {
        std::string id;
        std::function<bool()> isOpen;
        std::function<void()> open;
        std::function<void()> close;
        std::function<bool()> back;
    };
    void declare(Info info);
    const std::vector<Info> &all();

    // The control channel: `overlay list` (id, open 0/1), `overlay open|close <id>`, `overlay press b|start|esc`,
    // `overlay state` (the open ones, and the close button's place). Call once before the channel starts.
    void install();
}
