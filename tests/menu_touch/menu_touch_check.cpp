// A desktop check of the overlay menus' touch rules (src/ui/menu_touch.cpp, the plain C++ half): taps, drags, flings and
// what a tap on each part of each kind of row does. No SDL, no Dear ImGui, no game:
//
//   python3 tools/menu_touch_check.py
#include "ui/list_scroll.h"
#include "ui/menu_touch.h"

#include <cmath>
#include <cstdio>
#include <string>

using namespace ui::touchmenu;

namespace
{
    int g_checks = 0, g_failures = 0;

    void check(bool ok, const std::string &what)
    {
        ++g_checks;
        if (!ok && g_failures++ < 40)
            std::printf("FAIL %s\n", what.c_str());
    }

    constexpr float kSlop = 8.0f;
    constexpr double kFrame = 1.0 / 60.0;

    // a finger from (x, y) moving by (dx, dy) over `frames` frames, then let go; true when it was a tap
    struct Run
    {
        Gesture g;
        double t = 1.0;
        bool tapped = false, everDragged = false;
        int rows = 0;
        float rowH = 44.0f;
        void frame(bool down, float x, float y)
        {
            t += kFrame;
            g.update(down, x, y, t, kSlop, true);
            tapped = tapped || g.tapped();
            everDragged = everDragged || g.dragging();
            rows += g.takeRows(rowH);
        }
        void stroke(float x, float y, float dx, float dy, int frames, int holdFrames = 0)
        {
            frame(true, x, y);
            for (int i = 1; i <= frames; ++i)
                frame(true, x + dx * static_cast<float>(i) / static_cast<float>(frames), y + dy * static_cast<float>(i) / static_cast<float>(frames));
            for (int i = 0; i < holdFrames; ++i)
                frame(true, x + dx, y + dy);
            frame(false, x + dx, y + dy);
        }
        void idle(int frames)
        {
            for (int i = 0; i < frames; ++i)
                frame(false, 0.0f, 0.0f);
        }
    };

    void gestures()
    {
        {
            Run r;
            r.stroke(100, 100, 0, 0, 2);
            check(r.tapped && !r.everDragged && r.rows == 0, "a still touch is a tap and scrolls nothing");
        }
        {
            Run r;
            r.stroke(100, 100, 5, -5, 4);
            check(r.tapped && r.rows == 0, "a touch that moves less than the slop is still a tap");
        }
        {
            Run r;
            r.stroke(100, 300, 0, -200, 20, 10); // slow drag up by 200, held still before the let-go
            check(!r.tapped, "a drag is never a tap");
            check(r.everDragged, "a drag past the slop is a drag");
            check(r.rows == 4, "a drag of 200 scrolls 4 rows of 44 (got " + std::to_string(r.rows) + ")");
            r.idle(60);
            check(r.rows == 4, "a drag that stopped before the let-go does not fling");
        }
        {
            Run r;
            r.stroke(100, 100, 0, 132, 12, 10); // drag down: the list goes back
            check(r.rows == -3, "a drag down scrolls back (got " + std::to_string(r.rows) + ")");
        }
        {
            Run r;
            r.stroke(100, 400, 0, -150, 3); // a quick flick
            check(!r.g.flinging(), "no inertia: a flick does not keep going");
        }
        {
            Run r;
            r.frame(true, 50, 50);
            for (int i = 0; i < 70; ++i)
                r.frame(true, 50, 50); // over a second
            r.frame(false, 50, 50);
            check(!r.tapped, "a long press is not a tap");
        }
        {
            Gesture g; // the system took the finger away (a call, the notification shade): no place, no tap, no scrolling
            g.update(true, 50, 50, 1.0, kSlop, true);
            g.update(true, 50, 50, 1.1, kSlop, true);
            g.update(false, ui::touchmenu::kNowhere, ui::touchmenu::kNowhere, 1.2, kSlop, true);
            check(!g.tapped() && !g.held() && !g.dragging() && g.takeRows(10.0f) == 0, "a finger that is taken away is not a tap");
        }
        {
            Gesture g; // the mouse: a long click still counts
            double t = 1.0;
            g.update(true, 10, 10, t, kSlop, false);
            g.update(true, 10, 10, t + 2.0, kSlop, false);
            g.update(false, 10, 10, t + 2.1, kSlop, false);
            check(g.tapped(), "a long mouse click is a click");
        }
        {
            Run r;
            r.stroke(100, 100, 30, 0, 4);
            check(!r.tapped && r.rows == 0, "a sideways drag is no tap and scrolls nothing");
        }
    }

    const char *kindName(Kind k)
    {
        switch (k)
        {
        case Kind::Info: return "info";
        case Kind::Value: return "value";
        case Kind::ValueAction: return "value+apply";
        case Kind::Toggle: return "toggle";
        case Kind::ToggleGo: return "toggle+open";
        case Kind::Sub: return "sub";
        case Kind::Action: return "action";
        case Kind::Key: return "key";
        }
        return "?";
    }

    void rows()
    {
        const float x0 = 20, x1 = 620, y0 = 100, y1 = 144, fs = 18, target = 44;
        const Kind kinds[] = {Kind::Info, Kind::Value, Kind::ValueAction, Kind::Toggle, Kind::ToggleGo, Kind::Sub, Kind::Action, Kind::Key};
        for (Kind k : kinds)
            for (int sel = 0; sel < 2; ++sel)
            {
                const std::string name = std::string(kindName(k)) + (sel ? " (selected)" : "");
                const RowRects r = layoutRow(k, x0, y0, x1, y1, fs, target, 60.0f, true, sel != 0);
                const float labelX = x0 + 30, my = (y0 + y1) * 0.5f;
                // the label never changes a value or a switch
                const Do onLabel = decide(k, hit(r, k, labelX, my), sel != 0);
                if (k == Kind::Value || k == Kind::Toggle || k == Kind::Info)
                    check(onLabel == Do::Select, name + ": a tap on the label only selects");
                if (k == Kind::Sub || k == Kind::ToggleGo)
                    check(onLabel == Do::Activate, name + ": a tap opens the page");
                if (k == Kind::Action || k == Kind::ValueAction || k == Kind::Key)
                    check(onLabel == (sel ? Do::Activate : Do::Select), name + ": the first tap selects, the second runs");
                check(r.labelRight > labelX + 100.0f, name + ": the label keeps room");
                // every control is a touch target
                for (const Rect *q : {&r.left, &r.right, &r.sw, &r.go})
                    if (!q->empty())
                    {
                        check(q->x1 - q->x0 >= target - 0.01f, name + ": a control is at least a touch target wide");
                        check(q->x1 <= x1 + 0.01f && q->x0 >= r.labelRight, name + ": controls sit right of the label, in the row");
                    }
                if (k == Kind::Value || k == Kind::ValueAction)
                {
                    check(!r.left.empty() && !r.right.empty() && r.left.x1 <= r.value.x0 && r.value.x1 <= r.right.x0,
                          name + ": left arrow, value, right arrow");
                    check(decide(k, hit(r, k, r.left.cx(), my), sel != 0) == Do::Left, name + ": the left arrow steps down");
                    check(decide(k, hit(r, k, r.right.cx(), my), sel != 0) == Do::Right, name + ": the right arrow steps up");
                    check(decide(k, hit(r, k, r.right.cx(), y0 + 1), sel != 0) == Do::Right, name + ": the arrow takes the row's whole height");
                    check(decide(k, hit(r, k, r.value.cx(), my), sel != 0) != Do::Left &&
                              decide(k, hit(r, k, r.value.cx(), my), sel != 0) != Do::Right,
                          name + ": the value text between the arrows changes nothing");
                }
                if (k == Kind::ToggleGo)
                {
                    check(!r.sw.empty() && !r.go.empty() && r.go.x1 <= r.sw.x0, name + ": the chevron sits left of the switch");
                    check(decide(k, hit(r, k, r.go.cx(), my), sel != 0) == Do::Activate, name + ": the chevron opens the page");
                }
                if (k == Kind::Toggle || k == Kind::ToggleGo)
                {
                    check(!r.sw.empty(), name + ": has a switch");
                    check(decide(k, hit(r, k, r.sw.cx(), my), sel != 0) == Do::Toggle, name + ": the switch toggles");
                }
                if ((k == Kind::Action || k == Kind::ValueAction) && sel)
                {
                    check(!r.go.empty(), name + ": the selected row shows Go");
                    check(decide(k, hit(r, k, r.go.cx(), my), true) == Do::Activate, name + ": Go runs it");
                }
                if (k == Kind::Action && !sel)
                    check(r.go.empty(), name + ": no Go until selected");
                check(decide(k, hit(r, k, x1 + 5, my), sel != 0) == Do::Nothing, name + ": outside the row: nothing");
                check(decide(k, hit(r, k, labelX, y1 + 1), sel != 0) == Do::Nothing, name + ": below the row: nothing");
            }
        // mouse / keys: no arrows on a row that is not selected, and its label still changes nothing
        const RowRects plain = layoutRow(Kind::Value, x0, y0, x1, y0 + 30, fs, target, 60.0f, false, false);
        check(plain.left.empty() && plain.right.empty(), "without controls a value row has no arrows");
        check(decide(Kind::Value, hit(plain, Kind::Value, plain.value.cx(), y0 + 15), false) == Do::Select,
              "without controls a click on the value only selects");
        // a narrow phone row: the controls still fit and leave some label
        const RowRects phone = layoutRow(Kind::ValueAction, 0, 0, 340, 44, 15, 44, 70, true, true);
        check(phone.labelRight > 40.0f, "a phone-width row keeps some of its label");
    }
}

namespace
{
    // the shared list (ui/list_scroll.h): layout, keep-in-view, drag by pixels, hit test, sideways strip
    void lists()
    {
        using namespace ui::list;
        Layout rows;
        rows.uniform(20, 44.0f);
        check(rows.total() == 880.0f && rows.indexAt(45.0f) == 1 && rows.indexAt(880.0f) == -1, "uniform layout: total and hit");
        Layout mixed; // a section heading, two rows, a heading, a row (a rail)
        mixed.add(20.0f);
        mixed.add(40.0f);
        mixed.add(40.0f);
        mixed.add(20.0f);
        mixed.add(40.0f);
        check(mixed.total() == 160.0f && mixed.top(3) == 100.0f && mixed.indexAt(59.0f) == 1 && mixed.indexAt(60.0f) == 2 && mixed.indexAt(159.0f) == 4,
              "mixed heights: tops and hit");
        Layout grown;
        grown.uniform(3, 10.0f);
        grown.add(5.0f);
        check(grown.total() == 35.0f && grown.top(3) == 30.0f, "a uniform layout grows into a mixed one");

        float off = 0.0f;
        const Rect view{10, 100, 310, 100 + 5 * 44}; // 5 rows in view
        ListView lv(view, rows, off);
        check(lv.scrolls() && lv.maxOffset() == 880.0f - 220.0f, "scrolls: 15 rows beyond the window");
        int f = 0, l = 0;
        lv.visible(f, l);
        check(f == 0 && l == 4, "visible rows at the top");
        lv.ensureVisible(10);
        check(lv.itemBottom(10) <= view.y1 + 0.01f && lv.itemTop(10) >= view.y0 - 0.01f, "keeping row 10 in view scrolls the least");
        check(off == 11 * 44.0f - 220.0f, "scrolled by whole rows when keys move it");
        lv.ensureVisible(2);
        check(lv.itemTop(2) == view.y0, "going back up puts the row at the top edge");
        lv.setOffset(3.0f * 44.0f + 10.0f); // a drag left it between rows
        lv.visible(f, l);
        check(f == 3 && l == 8 && lv.firstIndex() == 4, "pixel scroll: a cut row shows at both ends, the top row is the first whole one");
        check(lv.itemAt(20, view.y0 + 5) == 3 && lv.itemAt(20, view.y0 - 1) == -1, "hit test follows the pixel position");
        {
            Layout none;
            float o2 = 0.0f;
            ListView ev(view, none, o2);
            int ef = 5, el = 5;
            ev.visible(ef, el);
            check(ef == 0 && el == -1 && ev.firstIndex() == 0 && ev.itemAt(20, view.y0 + 5) == -1, "an empty layout gives an empty visible range");
        }
        lv.setOffset(-50.0f);
        check(off == 0.0f, "never scrolled above the first row");
        lv.setOffset(1e6f);
        check(off == lv.maxOffset(), "never scrolled below the last row");

        // a drag moves the list by the pixels the finger moved, and a tap never scrolls
        {
            Gesture g;
            double t = 1.0;
            float o = 0.0f;
            ListView v(view, rows, o);
            g.update(true, 100, 300, t += kFrame, kSlop, true);
            g.update(true, 100, 295, t += kFrame, kSlop, true);
            check(!v.drag(g), "a move inside the slop scrolls nothing");
            g.update(true, 100, 260, t += kFrame, kSlop, true);
            check(v.drag(g) && o == 40.0f, "a drag of 40 up scrolls 40 pixels (got " + std::to_string(o) + ")");
            g.update(true, 100, 250, t += kFrame, kSlop, true);
            check(v.drag(g) && o == 50.0f, "and on, 10 more");
            g.update(false, 100, 250, t += kFrame, kSlop, true);
            check(!g.tapped() && !v.drag(g), "a drag never taps, nothing left over at the let-go");
            Gesture g2; // a drag that began outside the window does not scroll it
            g2.update(true, 500, 300, t += kFrame, kSlop, true);
            g2.update(true, 500, 200, t += kFrame, kSlop, true);
            const float before = o;
            check(!v.drag(g2) && o == before, "a drag that began outside the list leaves it alone");
            g2.discardScroll();
            g2.update(false, 500, 200, t += kFrame, kSlop, true);
        }
        // the bar at the right edge, pulled by a finger: the way a bar moves, and also in a list of less than three windows when asked
        {
            const Rect win{0, 0, 300, 400};
            Layout rows20;
            rows20.uniform(20, 40.0f); // 800 high: two windows
            for (float pages : {3.0f, 1.0f})
            {
                Gesture g;
                double t = 1.0;
                float o = 0.0f;
                ListView v(win, rows20, o);
                g.update(true, 290, 100, t += kFrame, kSlop, true);
                g.update(true, 290, 200, t += kFrame, kSlop, true);
                const bool took = v.dragBar(g, 24.0f, pages);
                check(took == (pages == 1.0f), "a list of two windows has the edge only when it is asked for");
                check(o == (took ? 200.0f : 0.0f), "the finger down by a quarter: a quarter of the list on (got " + std::to_string(o) + ")");
            }
            Gesture g;
            double t = 1.0;
            float o = 0.0f;
            Layout few;
            few.uniform(5, 40.0f);
            ListView v(win, few, o);
            g.update(true, 290, 100, t += kFrame, kSlop, true);
            g.update(true, 290, 200, t += kFrame, kSlop, true);
            check(!v.dragBar(g, 24.0f, 1.0f) && o == 0.0f, "a list that fits has no bar");
            for (float outside : {0.0f, 20.0f}) // just right of the list
            {
                Gesture g2;
                float o2 = 0.0f;
                ListView v2(win, rows20, o2);
                g2.update(true, 310, 100, t += kFrame, kSlop, true);
                g2.update(true, 310, 200, t += kFrame, kSlop, true);
                check(v2.dragBar(g2, 24.0f, 1.0f, outside) == (outside > 0.0f), "the strip goes on outside only as far as asked");
            }
        }
        // the sideways strip
        {
            Gesture g;
            double t = 1.0;
            float o = 0.0f;
            const Rect strip{0, 0, 300, 40};
            g.update(true, 200, 20, t += kFrame, kSlop, true);
            g.update(true, 100, 20, t += kFrame, kSlop, true);
            check(dragX(g, strip, 600.0f, 300.0f, o) && o == 100.0f, "a sideways drag scrolls the strip");
            check(g.takePixels() == 0.0f, "and nothing up or down");
            ensureVisibleX(550, 600, 600.0f, 300.0f, o);
            check(o == 300.0f, "the chosen chip scrolls into view, clamped to the end");
        }
    }
}

int main()
{
    gestures();
    rows();
    lists();
    std::printf("menu touch check: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
