// The HUD layout's geometry that does not depend on a game (was San Andreas' sa_hudplace.h): the corners a HUD block can be put in, a
// moved block (the numbers for gsHwSetHudPart), and the search for the free place nearest to a corner that keeps clear of other boxes
// (the touch controls, other blocks). Plain C++ (no renderer, no game memory): tools/tests/hudplace_test.cpp checks it through San
// Andreas' layout. Units: the guest's 640x448 frame as the renderer places it on the picture ("P units"). San Andreas' layout is
// src/game/sa_hudplace.h, Bully's games/bully/hud.cpp.
#pragma once

#include "ui/rect.h" // Rect, overlaps, inside

#include <vector>

namespace core::hud
{
    using Rect = ::ui::Rect;
    using ::ui::inside;
    using ::ui::overlaps;

    // A HUD block's corner (the settings' codes: display.radar, display.hud_<block> in every game; FromLayout: the game's own place)
    enum Corner : int
    {
        FromLayout = 0,
        BottomLeft = 1,
        TopRight = 2,
        TopLeft = 3,
        BottomRight = 4,
        TopCentre = 5,
    };
    struct Part
    {
        float cx = 0.0f, cy = 0.0f, dx = 0.0f, dy = 0.0f, k = 1.0f; // for gsHwSetHudPart (runtime/gs/gs_hw.h)
        Rect box;          // where it ends up (P units)
        bool clear = true; // false: no free place was found (it overlaps something)
    };
    inline Rect squeezed(const Rect &r, float px, float py, float sx, float sy)
    {
        return {px + (r.l - px) * sx, py + (r.t - py) * sy, px + (r.r - px) * sx, py + (r.b - py) * sy};
    }
    // The free place nearest to `pref`, moved by steps of one unit across (dirX; 0: either way) and down (dirY), at a cost of wx
    // per unit across and wy per unit down; inside `allowed`, off every box of `keep`. False when there is none.
    inline bool search(const Rect &pref, int dirX, int dirY, float wx, float wy, const Rect &allowed, const std::vector<Rect> &keep, Rect &out, float *cost = nullptr)
    {
        Rect p = pref;
        if (p.r > allowed.r)
            p = p.moved(allowed.r - p.r, 0.0f);
        if (p.l < allowed.l)
            p = p.moved(allowed.l - p.l, 0.0f);
        if (p.b > allowed.b)
            p = p.moved(0.0f, allowed.b - p.b);
        if (p.t < allowed.t)
            p = p.moved(0.0f, allowed.t - p.t);
        if (!inside(p, allowed))
            return false;
        float best = 1e30f;
        const int nx = static_cast<int>(allowed.w()) + 1, ny = static_cast<int>(allowed.h()) + 1;
        for (int j = 0; j < ny && wy * j < best; ++j)
        {
            const Rect row = p.moved(0.0f, static_cast<float>(dirY * j));
            if (!inside({allowed.l, row.t, allowed.r, row.b}, allowed))
                break;
            int stopped = 0; // dirX 0: both ways, each until it leaves the area
            for (int i = 0; i < 2 * nx && stopped != 3; ++i)
            {
                const int side = dirX != 0 ? dirX : (i % 2 ? -1 : 1);
                if (dirX == 0 && (stopped & (side > 0 ? 1 : 2)))
                    continue;
                const int n = dirX != 0 ? i : (i + 1) / 2;
                if (dirX != 0 && i >= nx)
                    break;
                const float away = wx * n + wy * j;
                if (away >= best)
                    break;
                const Rect c = row.moved(static_cast<float>(side * n), 0.0f);
                if (!inside(c, allowed))
                {
                    if (dirX != 0)
                        break;
                    stopped |= side > 0 ? 1 : 2;
                    continue;
                }
                bool free = true;
                for (const Rect &k : keep)
                    if (overlaps(c, k))
                    {
                        free = false;
                        break;
                    }
                if (free)
                {
                    best = away;
                    out = c;
                    break; // the nearest on this row
                }
            }
        }
        if (cost)
            *cost = best;
        return best < 1e30f;
    }

    // A box of size (w, h) in a corner of `frame`, `m` units from its edges (l, t, r, b margins)
    inline Rect inCorner(int corner, const Rect &frame, float w, float h, const float m[4])
    {
        const bool right = corner == TopRight || corner == BottomRight, bottom = corner == BottomLeft || corner == BottomRight;
        const float l = corner == TopCentre ? 0.5f * (frame.l + frame.r - w) : right ? frame.r - m[2] - w : frame.l + m[0];
        const float t = bottom ? frame.b - m[3] - h : frame.t + m[1];
        return {l, t, l + w, t + h};
    }
    inline void dirs(int corner, int &dx, int &dy)
    {
        dx = corner == TopRight || corner == BottomRight ? -1 : corner == TopCentre ? 0 : +1;
        dy = corner == BottomLeft || corner == BottomRight ? -1 : +1;
    }

    // A group (blocks drawn together, their PS2 arrangement kept): at `pref` (its size, scaled by k keeping the corner it hugs),
    // else the nearest free place; a little smaller (to 85 %) when that keeps it clearly nearer to its corner (1 % of the size
    // for 2.5 units); 70 % only when nothing else fits; else at `pref` (clear = false).
    inline Part placeGroup(const Rect &natural, const Rect &pref, int corner, float wx, float wy, const Rect &allowed, const std::vector<Rect> &keep)
    {
        int dirX = 0, dirY = 0;
        dirs(corner, dirX, dirY);
        Part part;
        float best = 1e30f;
        for (const float k : {1.0f, 0.95f, 0.9f, 0.85f, 0.7f})
        {
            if (k < 0.8f && best < 1e30f)
                break;
            const float w = pref.w() * k, h = pref.h() * k;
            const float l = dirX < 0 ? pref.r - w : dirX == 0 ? pref.l + 0.5f * (pref.w() - w) : pref.l, t = dirY < 0 ? pref.b - h : pref.t;
            Rect got;
            float away = 0.0f;
            if (search({l, t, l + w, t + h}, dirX, dirY, wx, wy, allowed, keep, got, &away) && away + 250.0f * (1.0f - k) < best)
            {
                best = away + 250.0f * (1.0f - k);
                part.k = k;
                part.box = got;
                part.dx = got.l - natural.l;
                part.dy = got.t - natural.t;
            }
        }
        if (best < 1e30f)
            return part;
        part.clear = false;
        part.box = pref;
        part.dx = pref.l - natural.l;
        part.dy = pref.t - natural.t;
        return part;
    }
}
