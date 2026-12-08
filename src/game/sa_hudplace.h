// [sa] HUD layout (Settings > Display > HUD): where the radar and the blocks of SA's top-right cluster go - the weapon (icon and
// ammo), the bars (health, armour, breath), the clock, the money and the wanted stars. Each block has a corner; a layout preset
// gives the corners not set by hand (PS2: SA's places; Mobile: the radar top right with the rest beside it, the default on
// touch screens, where the left stick sits over SA's radar). Plain C++ (no renderer, no game memory), so
// tools/tests/hudplace_test.cpp checks it on this computer.
//
// Units: the guest's 640x448 frame as the renderer finally places it on the picture ("P units": after the HUD squeeze, so in a
// wide picture an element 100 units wide in the 4:3 layout is 100 x squeeze P units wide). The renderer moves a HUD part
// (gs_hw.h gsHwSetHudPart) by (dx, dy) P units after its squeeze and scales it by k about a 4:3 point (cx, cy); placeHud()
// answers those numbers. The caller hands in the picture's safe area and the touch controls' boxes in P units.
#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

namespace gtasa::hudplace
{
    struct Rect
    {
        float l = 0.0f, t = 0.0f, r = 0.0f, b = 0.0f;
        float w() const { return r - l; }
        float h() const { return b - t; }
        bool valid() const { return r > l && b > t; }
        Rect grown(float g) const { return {l - g, t - g, r + g, b + g}; }
        Rect moved(float x, float y) const { return {l + x, t + y, r + x, b + y}; }
        Rect united(const Rect &o) const { return valid() ? Rect{std::min(l, o.l), std::min(t, o.t), std::max(r, o.r), std::max(b, o.b)} : o; }
    };
    inline bool overlaps(const Rect &a, const Rect &b) { return a.l < b.r && b.l < a.r && a.t < b.b && b.t < a.b; }
    inline bool inside(const Rect &a, const Rect &outer) { return a.l >= outer.l - 0.01f && a.t >= outer.t - 0.01f && a.r <= outer.r + 0.01f && a.b <= outer.b + 0.01f; }

    // The HUD's blocks (sa_hud.cpp elementOf names each draw's block).
    enum Block : int
    {
        Radar = 0,
        Weapon, // weapon icon and ammo
        Bars,   // health, armour, breath
        Clock,
        Money,
        Wanted,
        kBlocks,
    };
    // display.radar / display.hud_<block>: a block's corner (FromLayout: the preset's)
    enum Corner : int
    {
        FromLayout = 0,
        BottomLeft = 1,
        TopRight = 2,
        TopLeft = 3,
        BottomRight = 4,
        TopCentre = 5,
    };
    // display.hud_layout
    enum Preset : int
    {
        PresetAuto = 0, // Mobile while touch controls are on the screen, else PS2
        PresetPs2 = 1,
        PresetMobile = 2,
    };

    // The PS2 layout's boxes (640x448 units), with a unit or two to spare: the radar with its ring, rim blips and north mark
    // (internal RADAR_GANG: 36..137 x 341..429 in a 4:3 picture); the cluster's blocks from the classifier's log of the HUD
    // draws (sa_hud.cpp elementOf; internal HUDLAYOUT_REPORT.md): the weapon icon 497..544 x 18..72 with the ammo under it
    // (500..543 x 57..72), the clock 545..615 x 18..43, the bars 499..608 x 44..80 (armour under the clock, health across under
    // the icon), money 485..615 x 81..106 (its outline drawn 2 units up and down), the stars 497..615 x 104..130.
    constexpr Rect kBox[kBlocks] = {
        {34.0f, 338.0f, 140.0f, 432.0f},  // radar
        {495.0f, 16.0f, 546.0f, 74.0f},   // weapon
        {497.0f, 42.0f, 610.0f, 82.0f},   // bars
        {543.0f, 16.0f, 617.0f, 45.0f},   // clock
        {483.0f, 79.0f, 617.0f, 106.0f},  // money
        {483.0f, 103.0f, 617.0f, 132.0f}, // stars
    };
    constexpr Rect kCluster{483.0f, 16.0f, 617.0f, 132.0f}; // the blocks' union
    // Text the HUD draws elsewhere, kept clear: the help box at the top left (drawn about the middle, Centre | Top: elementOf's
    // y <= 130 band), mission timers and counters at the right edge (Right), subtitles and the area / vehicle names (Centre |
    // Bottom, y >= 372).
    constexpr Rect kHelpBox{20.0f, 12.0f, 280.0f, 130.0f};
    constexpr Rect kTimers{470.0f, 138.0f, 620.0f, 200.0f};
    constexpr Rect kSubtitles{150.0f, 372.0f, 490.0f, 440.0f};

    inline int ps2Corner(int block) { return block == Radar ? BottomLeft : TopRight; }

    // The corner of every block: a block's own setting, else the preset's (Auto: Mobile on a touch screen).
    inline void resolveCorners(int preset, bool touch, const int setting[kBlocks], int out[kBlocks])
    {
        const bool mobile = preset == PresetMobile || (preset == PresetAuto && touch);
        for (int b = 0; b < kBlocks; ++b)
            out[b] = setting[b] != FromLayout ? setting[b] : (mobile ? TopRight : ps2Corner(b));
    }

    struct Input
    {
        int corner[kBlocks] = {BottomLeft, TopRight, TopRight, TopRight, TopRight, TopRight}; // resolved (resolveCorners())
        int layout = 2;          // display.hud: 0 keep 4:3, 1 stretch, 2 screen edges
        // [sa] a block whose corner was chosen by hand (not the preset's) goes to the picture's real corner even with HUD Keep 4:3
        // (display.hud_corner_edges, SA_HUD_CORNER_EDGES=0: it stays in the 4:3 frame as before)
        bool edge[kBlocks] = {};
        float sx = 1.0f, sy = 1.0f; // the HUD squeeze across and down (1: none)
        Rect allowed{0.0f, 0.0f, 640.0f, 448.0f}; // the picture's safe area (P units)
        std::vector<Rect> keepOut;                // the touch controls (P units, grown by the gap already)
        float gap = 4.0f;                         // P units between two blocks
    };

    struct Part
    {
        float cx = 0.0f, cy = 0.0f, dx = 0.0f, dy = 0.0f, k = 1.0f; // for gsHwSetHudPart
        Rect box;          // where it ends up (P units)
        bool clear = true; // false: no free place was found (it overlaps something)
    };
    // The layout a block is placed with: Screen edges' rule (the whole picture's corner) when `edge` and the picture's mode is
    // Keep 4:3, else the picture's.
    inline int hudLayoutOf(const Input &in, int block) { return in.layout == 0 && in.edge[block] ? 2 : in.layout; }

    struct Result
    {
        Part part[kBlocks];
        bool moved = false; // a block is not at its PS2 place: the classifier gives every block its corner's anchor and its part
    };

    inline Rect squeezed(const Rect &r, float px, float py, float sx, float sy)
    {
        return {px + (r.l - px) * sx, py + (r.t - py) * sy, px + (r.r - px) * sx, py + (r.b - py) * sy};
    }
    // The squeeze pivot of a corner's anchor (Screen edges; Keep 4:3 / Stretch: the middle).
    inline void pivot(int corner, int layout, float &px, float &py)
    {
        if (layout != 2)
        {
            px = 320.0f;
            py = 224.0f;
            return;
        }
        px = corner == TopRight || corner == BottomRight ? 640.0f : corner == TopCentre ? 320.0f : 0.0f;
        py = corner == BottomLeft || corner == BottomRight ? 448.0f : 0.0f;
    }

    // The free place nearest to `pref`, moved by steps of one unit across (dirX; 0: either way) and down (dirY), at a cost of wx
    // per unit across and wy per unit down; inside `allowed`, off every box of `keep`. False when there is none.
    inline bool search(const Rect &pref, int dirX, int dirY, float wx, float wy, const Rect &allowed, const std::vector<Rect> &keep, Rect &out)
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
                const float cost = wx * n + wy * j;
                if (cost >= best)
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
                    best = cost;
                    out = c;
                    break; // the nearest on this row
                }
            }
        }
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
    // else the nearest free place, else smaller (85 %, 70 %), else at `pref` (clear = false).
    inline Part placeGroup(const Rect &natural, const Rect &pref, int corner, float wx, float wy, const Rect &allowed, const std::vector<Rect> &keep)
    {
        int dirX = 0, dirY = 0;
        dirs(corner, dirX, dirY);
        Part part;
        for (const float k : {1.0f, 0.85f, 0.7f})
        {
            const float w = pref.w() * k, h = pref.h() * k;
            const float l = dirX < 0 ? pref.r - w : dirX == 0 ? pref.l + 0.5f * (pref.w() - w) : pref.l, t = dirY < 0 ? pref.b - h : pref.t;
            Rect got;
            if (search({l, t, l + w, t + h}, dirX, dirY, wx, wy, allowed, keep, got))
            {
                part.k = k;
                part.box = got;
                part.dx = got.l - natural.l;
                part.dy = got.t - natural.t;
                return part;
            }
        }
        part.clear = false;
        part.box = pref;
        part.dx = pref.l - natural.l;
        part.dy = pref.t - natural.t;
        return part;
    }

    inline Result placeHud(const Input &in)
    {
        Result res;
        const float sx = in.sx, sy = in.sy;
        for (int b = 0; b < kBlocks; ++b)
        {
            res.moved = res.moved || in.corner[b] != ps2Corner(b) || hudLayoutOf(in, b) != in.layout;
            float px = 0.0f, py = 0.0f;
            pivot(ps2Corner(b), hudLayoutOf(in, b), px, py);
            res.part[b].cx = kBox[b].l;
            res.part[b].cy = kBox[b].t;
            res.part[b].box = squeezed(kBox[b], px, py, sx, sy);
        }
        if (!res.moved)
            return res; // SA's places, untouched
        // the frame the HUD fills: the whole picture, or the squeezed 4:3 frame in the middle (Keep 4:3)
        auto frameOf = [&](int layout) {
            return layout == 0 ? squeezed({0.0f, 0.0f, 640.0f, 448.0f}, 320.0f, 224.0f, sx, sy) : Rect{0.0f, 0.0f, 640.0f, 448.0f};
        };
        auto allowedOf = [&](const Rect &frame) {
            Rect a{std::max(frame.l, in.allowed.l), std::max(frame.t, in.allowed.t), std::min(frame.r, in.allowed.r), std::min(frame.b, in.allowed.b)};
            return a.valid() ? a : frame;
        };
        // SA's margins: the radar's from the left and bottom edges, the cluster's from the right and top ones
        const float m[4] = {kBox[Radar].l * sx, kCluster.t * sy, (640.0f - kCluster.r) * sx, (448.0f - kBox[Radar].b) * sy};
        const bool edges = in.layout == 2;
        // keep: the blocks already placed (always kept clear). touch: the touch controls. text: where the HUD's texts go (help box,
        // timers, subtitles). The preset's places keep clear of all three; a corner the player chose by hand is where they asked:
        // at the picture's corner, under the touch buttons if need be (they are drawn over the picture) and not pushed down by the
        // help box's reserved area (so a top-left radar stays at the top left instead of dropping to the middle).
        std::vector<Rect> keep, touch = in.keepOut, text;
        text.push_back(squeezed(kHelpBox, 320.0f, edges ? 0.0f : 224.0f, sx, sy).grown(in.gap));
        text.push_back(squeezed(kTimers, edges ? 640.0f : 320.0f, 224.0f, sx, sy).grown(in.gap));
        text.push_back(squeezed(kSubtitles, 320.0f, edges ? 448.0f : 224.0f, sx, sy).grown(in.gap));
        if (!edges && std::any_of(in.edge, in.edge + kBlocks, [](bool v) { return v; }))
        {
            // blocks set by hand sit at the picture's edges: keep clear of the texts' edge places too
            text.push_back(squeezed(kHelpBox, 320.0f, 0.0f, sx, sy).grown(in.gap));
            text.push_back(squeezed(kTimers, 640.0f, 224.0f, sx, sy).grown(in.gap));
            text.push_back(squeezed(kSubtitles, 320.0f, 448.0f, sx, sy).grown(in.gap));
        }
        auto keepFor = [&](bool byHand) {
            std::vector<Rect> k = keep;
            if (!byHand)
            {
                k.insert(k.end(), touch.begin(), touch.end());
                k.insert(k.end(), text.begin(), text.end());
            }
            return k;
        };

        // the radar first: in its corner
        float px = 0.0f, py = 0.0f;
        const int rc = in.corner[Radar];
        const int radarLayout = hudLayoutOf(in, Radar);
        pivot(rc, radarLayout, px, py);
        const Rect radarNat = squeezed(kBox[Radar], px, py, sx, sy);
        Part &radar = res.part[Radar];
        const Rect radarFrame = frameOf(radarLayout);
        radar = placeGroup(radarNat, inCorner(rc, radarFrame, radarNat.w(), radarNat.h(), m), rc, 1.0f, 1.0f, allowedOf(radarFrame), keepFor(in.edge[Radar]));
        radar.cx = kBox[Radar].l;
        radar.cy = kBox[Radar].t;
        keep.push_back(radar.box.grown(in.gap));
        // then each corner's blocks as one group in SA's arrangement: beside the radar when it shares the corner
        static const int kGroups[] = {TopRight, TopLeft, BottomRight, BottomLeft, TopCentre, TopRight + 8, TopLeft + 8, BottomRight + 8, BottomLeft + 8, TopCentre + 8};
        for (const int cg : kGroups)
        {
            // a group is the blocks of one corner placed alike (+8: the ones set by hand, at the picture's edges)
            const int c = cg & 7, glayout = cg & 8 ? 2 : in.layout;
            auto member = [&](int b) { return in.corner[b] == c && hudLayoutOf(in, b) == glayout && (glayout == in.layout || in.edge[b]); };
            if (cg & 8 && in.layout != 0)
                continue;
            Rect u; // the group's 4:3 box
            for (int b = 1; b < kBlocks; ++b)
                if (member(b))
                    u = u.united(kBox[b]);
            if (!u.valid())
                continue;
            const Rect frame = frameOf(glayout), allowed = allowedOf(frame);
            pivot(c, glayout, px, py);
            const Rect nat = squeezed(u, px, py, sx, sy);
            Rect pref = inCorner(c, frame, nat.w(), nat.h(), m);
            if (rc == c && (radarLayout == glayout))
            {
                const Rect &r = radar.box;
                if (c == TopCentre)
                    pref = {0.5f * (r.l + r.r - nat.w()), r.b + in.gap, 0.5f * (r.l + r.r + nat.w()), r.b + in.gap + nat.h()};
                else
                {
                    const bool right = c == TopRight || c == BottomRight, bottom = c == BottomLeft || c == BottomRight;
                    const float l = right ? r.l - in.gap - nat.w() : r.r + in.gap;
                    const float t = bottom ? r.b - nat.h() : r.t;
                    pref = {l, t, l + nat.w(), t + nat.h()};
                }
            }
            bool byHand = true;
            for (int b = 1; b < kBlocks; ++b)
                if (member(b) && !in.edge[b])
                    byHand = false;
            Part g = placeGroup(nat, pref, c, 1.0f, 1.0f, allowed, keepFor(byHand));
            keep.push_back(g.box.grown(in.gap));
            for (int b = 1; b < kBlocks; ++b)
                if (member(b))
                {
                    // every block of the group: the same move, scaled about the group's corner
                    Part &p = res.part[b];
                    p = g;
                    p.cx = u.l;
                    p.cy = u.t;
                    const Rect own = squeezed(kBox[b], px, py, sx, sy);
                    p.box = {g.box.l + (own.l - nat.l) * g.k, g.box.t + (own.t - nat.t) * g.k, g.box.l + (own.r - nat.l) * g.k,
                             g.box.t + (own.b - nat.t) * g.k};
                }
        }
        return res;
    }
}
