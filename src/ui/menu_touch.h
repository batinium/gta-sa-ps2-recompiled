// Touch for the overlay menus (docs/CONTROLS.md "Touch in the menus"): the settings menu (F2), the trainer (F5) with its
// Experimental and tuning pages, and the Mod Bay card page all take a finger the same way through this
// one place.
//
//   - A finger drag scrolls the list and never presses anything: a touch is a tap only when it is let go within a few
//     points of where it went down (and soon enough). A quick flick keeps the list going for a moment.
//   - A tap on a row only selects it. Values change only from the row's own controls: the left / right arrows of a
//     choice, number or slider row, the switch of an on / off row.
//   - A row that opens a page opens with one tap (going back is one tap on the header's back button). A row that does
//     something in the game (spawn, teleport, start co-op, a cheat, a list entry) needs a second tap once it is
//     selected, or a tap on its Go button.
//   - The header has a back and a close button.
// The mouse follows the same rules (hover selects, so one click runs a selected row); keys and gamepads are unchanged.
//
// Two halves: the gesture and the row rules below are plain C++ (tests/touch_menus, tools/touch_menus_check.py); the
// metrics and the drawing (menu_touch_draw.cpp) use Dear ImGui and the touch controls' screen.
#pragma once

#include <cstdint>

namespace ui::touchmenu
{
    // ---------------- plain C++ ----------------
    struct Rect
    {
        float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
        bool empty() const { return x1 <= x0 || y1 <= y0; }
        bool contains(float x, float y) const { return !empty() && x >= x0 && x < x1 && y >= y0 && y < y1; }
        float cx() const { return (x0 + x1) * 0.5f; }
        float cy() const { return (y0 + y1) * 0.5f; }
    };
    // A menu's list on the screen, from the menu's measures: x0, w, by (where the rows begin), rowH, shown (rows).
    template <class Geo>
    Rect listWindow(const Geo &g) { return {g.x0, g.by, g.x0 + g.w, g.by + g.rowH * static_cast<float>(g.shown)}; }

    constexpr float kNowhere = -3.0e38f; // the pointer's place when it has none: the system took the finger away

    // One pointer (a finger, or the mouse's left button) over one menu: taps, drags and the scroll they make.
    class Gesture
    {
    public:
        // Once per frame: whether the pointer is down and where (UI coordinates), the time in seconds. `slop`: how far a
        // touch may move and still be a tap. `touch`: a finger (taps must also be short; a mouse click may be long).
        void update(bool down, float x, float y, double t, float slop, bool touch);
        void reset();                      // forget the pointer (the menu closed or changed page under it)
        bool pressed() const { return pressed_; }   // went down this frame
        bool tapped() const { return tapped_; }     // let go this frame as a tap (at downX / downY)
        bool held() const { return down_; }         // down now
        bool dragging() const { return dragging_; } // this touch moved past the slop: it scrolls, it never taps
        bool flinging() const { return fling_ != 0.0f; }
        float downX() const { return x0_; }
        float downY() const { return y0_; }
        // Scroll since the last call, in rows of `rowH` (positive: the list moves up, later rows come into view). The
        // part under a row is kept for the next call.
        int takeRows(float rowH);
        float takePixels();   // the same in UI coordinates (whole content scrolled by pixels)
        float takePixelsX();  // sideways (a horizontal strip): positive = the strip moves left, later items come into view
        void discardScroll() { acc_ = 0.0f; accX_ = 0.0f; } // nobody took this frame's drag (it began outside every list)
        void stopFling() { fling_ = 0.0f; acc_ = 0.0f; }

    private:
        bool down_ = false, pressed_ = false, tapped_ = false, dragging_ = false, touch_ = false;
        float x0_ = 0.0f, y0_ = 0.0f, lastY_ = 0.0f, lastX_ = 0.0f;
        double t0_ = 0.0, lastT_ = 0.0;
        float acc_ = 0.0f;  // scrolled pixels not yet taken
        float accX_ = 0.0f; // the same sideways
        float vel_ = 0.0f;  // smoothed finger speed (pixels / s, positive = list up)
        float fling_ = 0.0f; // after a flick: the speed it keeps scrolling at
    };

    // The kinds of rows, as the rules see them.
    enum class Kind
    {
        Info,        // nothing to do: a tap selects it
        Value,       // a choice, number or slider: arrows
        ValueAction, // a value with an apply step (Model id: Enter spawns): arrows, and Go / second tap applies
        Toggle,      // on / off: the switch
        ToggleGo,    // a row that opens a page and has an on / off switch (a mod in F5 > Mods): the chevron / the row opens, the switch flips
        Sub,         // opens a page: one tap
        Action,      // does something: second tap or Go
        Key,         // a key binding (the settings menu): its chip, like Go
    };
    enum class Part
    {
        None,
        Row,    // the row outside its controls (label, value text)
        Left,   // the left arrow
        Right,  // the right arrow
        Switch, // the switch
        Go,     // the Go button / a key chip / the chevron
    };
    enum class Do
    {
        Nothing,
        Select,   // highlight the row, change nothing
        Left,     // one step down
        Right,    // one step up
        Toggle,   // flip the switch
        Activate, // what Enter does (open the page, run the action, apply the value)
    };

    // Where a row's controls are. Built by layoutRow, read by hit and by the drawing.
    struct RowRects
    {
        Rect row, left, right, value, sw, go;
        float labelRight = 0.0f; // the label is clipped here
    };
    // A row from x0..x1, y0..y1. `target`: the smallest touch target (UI coordinates); `fs` the font size; `valueW` the
    // widest value text of the row; `controls`: the arrows / switch / Go are shown (touch: always; mouse and keys: on
    // the selected row); `go`: the row shows a Go button (a selected action row with touch).
    RowRects layoutRow(Kind kind, float x0, float y0, float x1, float y1, float fs, float target, float valueW, bool controls, bool go);
    Part hit(const RowRects &r, Kind kind, float x, float y);
    // What a tap on `part` of a row does. `selected`: the row was already selected before this tap.
    Do decide(Kind kind, Part part, bool selected);

    // ---------------- Dear ImGui side (menu_touch_draw.cpp) ----------------
    // Touch mode: bigger rows, the arrows and switches on every row, Go buttons, header buttons. On while the last
    // pointer was a finger, always on a phone or tablet; Settings > Touch controls > "Touch-friendly menus" can force it.
    bool touchMode();
    // The smallest touch target in UI coordinates (44 points, never under 7 mm on the screen), times `scale`.
    float targetSize(float scale = 1.0f);
    // The scroll bar of a menu's list whose rows end `pad` before the edge: how wide it is drawn (0: theme::scrollbar's thin line,
    // for a mouse and keys) and how far the strip where a finger pulls it goes on outside the menu (list::ListView::dragBar; inside
    // it is `pad`, the margin the rows leave free, so that a drag that begins on a row's switch moves the list and not the bar).
    float barWidth(float pad);
    float barGrip(float pad);
    // A row's height: `rowH`, raised to the touch target in touch mode.
    float rowHeight(float rowH);
    // The top of the screen the menus leave free: below the touch controls' top row when it is shown (UI coordinates
    // from the viewport's top; 0 when nothing is there).
    float topInset();

    // This frame's pointer for a menu (Dear ImGui's mouse, which carries the fingers no on-screen control took). In a
    // hidden run only synthetic touches count (there is no real mouse).
    struct Pointer
    {
        bool down = false, touch = false, moved = false;
        float x = 0.0f, y = 0.0f, wheel = 0.0f;
        double t = 0.0;
    };
    Pointer pointer();
    // Feeds `g` with this frame's pointer (the slop scaled for the screen).
    void feed(Gesture &g, const Pointer &p);

    // Drawing (foreground draw list). `accent` is the menu's colour (amber for the settings / trainer, teal for the
    // Mod Bay, green for CLEO). `ImU32` is a 32-bit colour.
    void drawArrow(const Rect &r, bool right, uint32_t accent, bool enabled, bool selected);
    void drawSwitch(const Rect &r, bool on, uint32_t accent, bool locked);
    void drawGo(const Rect &r, uint32_t accent, const char *label = "Go"); // the label is shown in the menu language
    // The sign in front of a group of rows: an arrow to the right (closed) or down (open).
    void drawFold(float x, float cy, bool open, uint32_t col, float fs);
    // The header's back (`back`: shown) and close buttons, square, at the header's left and right; their rects out.
    // headerRects only places them (for the hit test before drawing), headerButtons places and draws them. headerButtons
    // also draws the menu size buttons (A- A+) left of the close button and works them itself (a tap, a click, or L3 / R3 on
    // a pad), so every menu has them; a title ends at headerTextRight().
    void headerRects(float x0, float y0, float x1, float headH, bool back, Rect &backRect, Rect &closeRect);
    // `padSticks` false: the menu uses L3 / R3 for something else and offers the size itself.
    void headerButtons(float x0, float y0, float x1, float headH, bool back, uint32_t accent, Rect &backRect, Rect &closeRect,
                       bool padSticks = true);
    float headerTextRight(const Rect &closeRect);
    // The next Menu size (ui.scale) up (dir > 0) or down.
    void stepMenuSize(int dir);
    // Tests ("menu state" xclose=): the middle of the close button drawn last (any menu), as fractions of the viewport;
    // false when none was drawn in the last few frames.
    bool lastCloseButton(float &fx, float &fy);
    // The controls of one row drawn from its rects (arrows, switch, Go); `value` drawn between the arrows.
    void drawControls(const RowRects &r, Kind kind, const char *value, bool on, bool selected, bool locked, uint32_t accent,
                      uint32_t textCol, float fs);
}
