// What goes where on the second screen (docs/ANDROID.md "A second screen"), plain arithmetic (tools/tests/screen2_layout_test.cpp): two
// panels, the main group of HUD parts (the radar) on one and the other groups on the other, beside each other (a wide screen) or one above
// the other (a tall one), and the buttons for a thumb along the bottom.
#pragma once

#include "ui/rect.h"

#include <algorithm>

namespace ui::secondpage
{
    // The PS2's 640 x 448 picture is shown at 4:3: one of its pixels is 0.933 as wide as it is tall.
    constexpr float kPixelAspect = (4.0f / 3.0f) / (640.0f / 448.0f);
    constexpr int kMaxButtons = 8, kMaxGroups = 16;

    // display.second_layout
    enum Layout : int
    {
        LargeMain = 0,
        LargeRest,
        Equal,
        ButtonsOnly, // the caller asks for no HUD
    };

    struct Group
    {
        Rect box;                          // in the game's picture, PS2 pixels
        float pixelAspect = kPixelAspect; // its pixels' width / height there
    };
    struct Placed
    {
        Rect at;         // on the screen, the group's shape kept
        float k = 0.0f; // screen pixels per PS2 line (0: not shown)
    };
    struct Plan
    {
        Placed group[kMaxGroups];
        Rect panel[2]; // the ground under the main group and under the others; not valid: nothing stands there
        Rect buttons[kMaxButtons];
        int buttonCount = 0;
        Rect strip; // the frame rate, over it all; not valid: not there
    };

    // The largest `g` of the right shape in `area`, centred
    inline Placed fitGroup(const Group &g, const Rect &area)
    {
        const float pw = g.box.w() * g.pixelAspect, ph = g.box.h();
        if (pw <= 0.0f || ph <= 0.0f)
            return {};
        const float k = std::max(0.0f, std::min(area.w() / pw, area.h() / ph));
        const float w = pw * k, h = ph * k, x = (area.l + area.r - w) * 0.5f, y = (area.t + area.b - h) * 0.5f;
        return {{x, y, x + w, y + h}, k};
    }

    // Several groups in one area: the grid that leaves the smallest of them the largest. An empty box takes no room.
    inline void fitGroups(const Group *groups, int from, int count, const Rect &area, float gap, Plan &plan)
    {
        int there[kMaxGroups], n = 0;
        for (int i = from; i < count; ++i)
            if (groups[i].box.valid())
                there[n++] = i;
        const auto cell = [&](int i, int columns) {
            const int rows = (n + columns - 1) / columns;
            const float w = (area.w() - gap * static_cast<float>(columns - 1)) / static_cast<float>(columns);
            const float h = (area.h() - gap * static_cast<float>(rows - 1)) / static_cast<float>(rows);
            const float x = area.l + (w + gap) * static_cast<float>(i % columns), y = area.t + (h + gap) * static_cast<float>(i / columns);
            return Rect{x, y, x + w, y + h};
        };
        int best = 1;
        float bestK = -1.0f;
        for (int columns = 1; columns <= n; ++columns)
        {
            float k = 1e9f;
            for (int i = 0; i < n; ++i)
                k = std::min(k, fitGroup(groups[there[i]], cell(i, columns)).k);
            if (k > bestK)
                best = columns, bestK = k;
        }
        for (int i = 0; i < n; ++i)
            plan.group[there[i]] = fitGroup(groups[there[i]], cell(i, best));
    }

    // The narrowest rectangle round the groups `from` .. count - 1 as they are placed
    inline Rect around(const Plan &plan, int from, int count)
    {
        Rect r;
        for (int i = from; i < count; ++i)
            if (plan.group[i].k > 0.0f)
                r = r.united(plan.group[i].at);
        return r;
    }

    inline float gapOf(float w, float h) { return std::max(4.0f, std::min(w, h) * 0.02f); }

    // The HUD in `area`: group 0 is the main one, the others share the second panel. `swap`: the main one stands at the right (a wide area)
    // or above (a tall one) instead of at the left or below.
    inline void layOutHud(const Rect &area, float gap, const Group *groups, int count, Layout layout, bool swap, Plan &p)
    {
        count = std::min(count, kMaxGroups);
        if (count < 1 || area.w() < 16.0f || area.h() < 16.0f)
            return;
        const float pad = gap * 1.2f;
        const bool main = groups[0].box.valid();
        const bool others = std::any_of(groups + 1, groups + count, [](const Group &g) { return g.box.valid(); });
        if (!main || !others)
        {
            if (main || others)
            {
                p.panel[main ? 0 : 1] = area;
                fitGroups(groups, 0, count, area.grown(-pad), gap, p);
            }
            return;
        }
        const bool wide = area.w() >= area.h();
        // the first part of the area, left or above: the main group's of a wide screen, the others' of a tall one; `swap` turns it round
        const bool mainFirst = wide != swap;
        const float share = layout == Equal ? 0.5f : layout == LargeRest ? 0.42f : 0.54f;
        Rect first = area, second = area;
        const float split = mainFirst ? share : 1.0f - share;
        if (wide)
            first.r = area.l + (area.w() - gap) * split, second.l = first.r + gap;
        else
            first.b = area.t + (area.h() - gap) * split, second.t = first.b + gap;
        const Rect mine = mainFirst ? first : second, theirs = mainFirst ? second : first;
        p.panel[0] = mine, p.panel[1] = theirs;
        // Each as large as its panel allows; then the one that is to be smaller keeps a little under the other's width, in the middle
        const auto narrowed = [](Rect r, float width) {
            const float cut = std::max(0.0f, r.w() - width) * 0.5f;
            r.l += cut, r.r -= cut;
            return r;
        };
        const Rect a = mine.grown(-pad), b = theirs.grown(-pad);
        const auto placeMain = [&](float width) { p.group[0] = fitGroup(groups[0], narrowed(a, width)); return p.group[0].at.w(); };
        const auto placeOthers = [&](float width) { fitGroups(groups, 1, count, narrowed(b, width), gap, p); return around(p, 1, count).w(); };
        const float mainW = placeMain(1e9f), othersW = placeOthers(1e9f);
        if (layout == LargeMain)
            placeOthers(mainW * 0.9f);
        else if (layout == LargeRest)
            placeMain(othersW * 0.8f);
        else
            placeMain(othersW), placeOthers(mainW);
    }

    // The frame rate's row, `height` high (0: none), off the top of `area`
    inline Rect takeStrip(Rect &area, float height, float gap)
    {
        if (height <= 0.0f)
            return {};
        const Rect r{area.l, area.t, area.r, area.t + height};
        area.t = r.b + gap;
        return r;
    }

    // `strip`: the height of the frame rate's row, 0: none. `finger`: a comfortable touch target in pixels. `hud`: HUD parts are drawn there (else the buttons get the middle).
    inline Plan layOut(float w, float h, float inset, float finger, int buttons, bool hud, const Group *groups, int count, Layout layout = LargeMain,
                       bool swap = false, float strip = 0.0f)
    {
        Plan p;
        if (w < 32.0f || h < 32.0f)
            return p;
        const float gap = gapOf(w, h);
        Rect all{inset + gap, inset + gap, w - inset - gap, h - inset - gap};
        p.strip = takeStrip(all, strip, gap);
        p.buttonCount = std::clamp(buttons, 0, kMaxButtons);
        Rect rest = all;
        if (p.buttonCount > 0)
        {
            // as many in a row as have room for an icon and a word, 4 at most, the rows as even as they get
            const float most = hud ? all.h() * 0.34f : all.h() * 0.7f; // of all the rows
            const auto rowsOf = [&](int inRow) { return (p.buttonCount + inRow - 1) / inRow; };
            const auto roomOf = [&](int n) { return (most - gap * static_cast<float>(n - 1)) / static_cast<float>(n); };
            int fit = std::clamp(static_cast<int>((all.w() + gap) / (finger * 3.3f + gap)), 2, 4);
            while (fit < 4 && roomOf(rowsOf(fit)) < finger) // a low screen: narrower ones before lower ones
                ++fit;
            int rows = rowsOf(fit);
            float bh = std::max(all.h() * 0.08f, std::min(finger * (hud ? 1.35f : 2.0f), roomOf(rows)));
            const auto blockOf = [&](int n, float height) { return height * static_cast<float>(n) + gap * static_cast<float>(n - 1); };
            rest.b = all.b - blockOf(rows, bh) - gap;
            if (hud && rest.w() >= rest.h())
            {
                // HUD panels beside each other that are higher than what stands on them: the buttons take what is over
                layOutHud(rest, gap, groups, count, layout, swap, p);
                const float over = rest.h() - gap * 5.0f - std::max(p.group[0].at.h(), around(p, 1, count).h()), room = blockOf(rows, bh) + over;
                if (over > 0.0f && p.group[0].k > 0.0f)
                {
                    if (p.buttonCount > 2 && blockOf(rows * 2, bh) <= room && rows * 2 <= p.buttonCount)
                        rows *= 2;
                    bh = std::clamp((room + gap) / static_cast<float>(rows) - gap, bh, std::max(bh, finger * 1.8f));
                    rest.b = all.b - blockOf(rows, bh) - gap;
                }
            }
            const int columns = (p.buttonCount + rows - 1) / rows;
            const float block = blockOf(rows, bh);
            const float y1 = hud ? all.b : (all.t + all.b + block) * 0.5f, y0 = y1 - block;
            const float bw = (all.w() - gap * static_cast<float>(columns - 1)) / static_cast<float>(columns);
            for (int i = 0; i < p.buttonCount; ++i)
            {
                const int row = i / columns, inRow = std::min(columns, p.buttonCount - row * columns);
                const float indent = (all.w() - bw * static_cast<float>(inRow) - gap * static_cast<float>(inRow - 1)) * 0.5f; // a short last row: in the middle
                const float x = all.l + indent + (bw + gap) * static_cast<float>(i % columns), y = y0 + (bh + gap) * static_cast<float>(row);
                p.buttons[i] = {x, y, x + bw, y + bh};
            }
        }
        if (hud)
            layOutHud(rest, gap, groups, count, layout, swap, p);
        return p;
    }

    // With a menu open: `menu` has the width that is comfortable to read, in the middle; where the screen is wide enough for the HUD beside
    // it, the HUD keeps a panel at the main group's side. `wanted`: the comfortable width.
    struct Beside
    {
        Rect menu, hud; // hud not valid: no room, the HUD goes back to the main screen
    };
    inline Beside besideMenu(float w, float h, float inset, float wanted, bool swap)
    {
        const float gap = gapOf(w, h);
        const Rect all{inset, inset, w - inset, h - inset};
        const float menu = std::min(wanted, all.w()), left = all.w() - menu - gap * 2.0f;
        if (left >= all.h() * 0.4f && left >= all.w() * 0.28f)
        {
            const float side = std::min(left, all.h() * 0.75f), over = (left - side) * 0.5f; // an extra wide screen: both in the middle
            const float l = all.l + over + gap, t = all.t + gap, b = all.b - gap;
            return swap ? Beside{{all.l + over, all.t, all.l + over + menu, all.b}, {all.r - over - gap - side, t, all.r - over - gap, b}}
                        : Beside{{all.r - over - menu, all.t, all.r - over, all.b}, {l, t, l + side, b}};
        }
        const float x = (all.l + all.r - menu) * 0.5f;
        return {{x, all.t, x + menu, all.b}, {}};
    }
}
