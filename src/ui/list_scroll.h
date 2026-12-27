// One scrollable list for every overlay menu (docs/CONTROLS.md "Touch in the menus"): the settings menu's rows, the trainer's
// page, and the unified menu's tab rail all lay out their items, keep the selection in view, scroll by a finger's drag (in pixels,
// not whole rows) and by the wheel through this one place, so they cannot drift apart. Plain C++ (no Dear ImGui): checked on a
// computer by tests/menu_touch (tools/menu_touch_check.py).
//
//   Layout   the items top to bottom, each with its own height (a section heading is shorter than a row), in content coordinates
//            (0 at the top of the first item).
//   ListView the layout seen through a window on the screen plus the scroll position (pixels the content is moved up): where
//            an item is on the screen, which item is at a point, which are visible, scrolling to an item, drag and wheel.
#pragma once

#include "ui/menu_touch.h"

#include <vector>

namespace ui::list
{
    class Layout
    {
    public:
        void clear();
        // `n` items of the same height (rows). Replaces any earlier content.
        void uniform(int n, float h);
        // Appends an item, returns its index. After uniform() the layout turns into an explicit one first.
        int add(float h);
        int size() const { return count_; }
        float top(int i) const;
        float bottom(int i) const;
        float height(int i) const { return bottom(i) - top(i); }
        float total() const; // the content's height
        // The item at content y, -1 outside every item.
        int indexAt(float y) const;

    private:
        int count_ = 0;
        float uniformH_ = 0.0f;
        std::vector<float> ends_; // explicit: where each item ends
        bool explicit_ = false;
        void makeExplicit();
    };

    class ListView
    {
    public:
        // `view`: the window on the screen (UI coordinates); `off`: where the scroll position is kept between frames.
        ListView(const touchmenu::Rect &view, const Layout &layout, float &off);

        const touchmenu::Rect &view() const { return view_; }
        float viewH() const { return view_.y1 - view_.y0; }
        float contentH() const { return layout_.total(); }
        float maxOffset() const;
        float offset() const { return *off_; }
        bool scrolls() const { return maxOffset() > 0.5f; }
        void clamp();            // keeps the position inside the content
        void scrollBy(float px); // moves the content up by `px` (negative: down); clamped
        void setOffset(float px);

        // Screen y of an item's top / bottom.
        float itemTop(int i) const { return view_.y0 + layout_.top(i) - *off_; }
        float itemBottom(int i) const { return view_.y0 + layout_.bottom(i) - *off_; }
        // The item under a screen point inside the window, -1 when none.
        int itemAt(float x, float y) const;
        // The first / last item with any part in the window (an empty layout gives 0, -1: a loop `first..last` runs zero times).
        void visible(int &first, int &last) const;
        // The first item that starts at or after the top edge: the "top row" the tests and the footer report.
        int firstIndex() const;
        // Scrolls the least that shows items first..last whole (a heading above a row goes in as `first`); `margin`
        // keeps that much room beyond. Used when keys / a tap move the selection.
        void ensureVisible(int first, int last, float margin = 0.0f);
        void ensureVisible(int i, float margin = 0.0f) { ensureVisible(i, i, margin); }
        // The thumb of the scroll bar as (first, shown, total) in pixels, for theme::scrollbar.
        void thumb(float &first, float &shown, float &total) const;

        // A drag of the finger / the mouse (touchmenu::Gesture) that began inside `region` moves the content with it, in
        // pixels. `region` is usually the window itself. True when it moved something.
        bool drag(touchmenu::Gesture &g, const touchmenu::Rect &region);
        bool drag(touchmenu::Gesture &g) { return drag(g, view_); }
        // A drag that began on the right edge (`width` wide) of a long list pulls the scroll bar: the whole list in one go. Call it
        // before drag(): true when the edge has this finger (nothing is left for the content then). `pages`: a list shorter than
        // that many windows has no such edge. `outside`: the strip goes on that far to the right of the list.
        bool dragBar(touchmenu::Gesture &g, float width, float pages = 3.0f, float outside = 0.0f);
        // The mouse wheel over the window: `notches` (positive: later items come into view) of `step` pixels each.
        bool wheel(float notches, float step, float x, float y);

    private:
        touchmenu::Rect view_;
        const Layout &layout_;
        float *off_;
    };

    // A horizontal strip (the trainer's category chips): the same drag rule along x. `content`: the strip's width, `viewW`: the
    // window's width; `off` is kept by the caller. True when it moved.
    bool dragX(touchmenu::Gesture &g, const touchmenu::Rect &region, float content, float viewW, float &off);
    // Scrolls `off` the least that shows [l, r] (content x) in a window of `viewW`, then clamps it.
    void ensureVisibleX(float l, float r, float content, float viewW, float &off);
}
