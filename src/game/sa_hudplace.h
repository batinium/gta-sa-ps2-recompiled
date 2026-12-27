// [sa] HUD layout (Settings > Customize screen): where the radar and the blocks of SA's top-right cluster go - the weapon (icon and
// ammo), the bars (health, armour, breath), the clock, the money and the wanted stars. Each block has a corner; a layout preset
// gives the corners not set by hand (PS2: SA's places; Mobile: the radar top left and the rest top right, at the picture's edges
// whatever the HUD position says, the default on touch screens, where the left stick sits over SA's radar). Plain C++ (no renderer, no game memory), so
// tools/tests/hudplace_test.cpp checks it on this computer.
//
// Units: the guest's 640x448 frame as the renderer finally places it on the picture ("P units": after the HUD squeeze, so in a
// wide picture an element 100 units wide in the 4:3 layout is 100 x squeeze P units wide). The renderer moves a HUD part
// (gs_hw.h gsHwSetHudPart) by (dx, dy) P units after its squeeze and scales it by k about a 4:3 point (cx, cy); placeHud()
// answers those numbers. The caller hands in the picture's safe area and the touch controls' boxes in P units.
#pragma once

#include "core/hud/hud_place.h" // Corner, Part, squeezed, search, inCorner, dirs, placeGroup: shared with Bully
#include "ui/rect.h" // Rect, overlaps, inside: the menus' rectangle (plain C++)

#include <algorithm>
#include <cmath>
#include <vector>

namespace gtasa::hudplace
{
    using Rect = ::ui::Rect;
    using ::ui::inside;
    using ::ui::overlaps;
    // the corners and the search for a free place (core/hud/hud_place.h)
    using core::hud::Corner;
    using enum core::hud::Corner;
    using core::hud::dirs;
    using core::hud::inCorner;
    using core::hud::Part;
    using core::hud::placeGroup;
    using core::hud::search;
    using core::hud::squeezed;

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
    // The help box as it is drawn: one untextured quad from (29, 21), 206 wide, as high as its lines (a short text: to 50). It moves
    // out of the way of a radar in its place (Result::help).
    constexpr Rect kHelpDrawn{27.0f, 19.0f, 238.0f, 112.0f};
    // A box is told by the range each edge of its quad is drawn in (the limits not included).
    struct BoxEdges
    {
        Rect lowest, highest;
        bool match(float x0, float y0, float x1, float y1) const
        {
            return x0 > lowest.l && x0 < highest.l && y0 > lowest.t && y0 < highest.t && x1 > lowest.r && x1 < highest.r && y1 > lowest.b && y1 < highest.b;
        }
    };
    constexpr BoxEdges kHelpEdges{{27.0f, 19.0f, 232.0f, 40.0f}, {31.0f, 23.0f, 238.0f, 330.0f}};
    // The stats box (Respect, Stamina, ...; held button), in the minimap's place while it is open: one untextured quad (40, 314)-(210, 426),
    // its title a little above it. Its bars are small enough to pass for pieces of the minimap: what is inside goes with the box.
    constexpr BoxEdges kStatsEdges{{37.0f, 260.0f, 207.0f, 422.0f}, {43.0f, 360.0f, 213.0f, 430.0f}};
    inline bool inStatsBox(float boxTop, float x0, float y0, float x1, float y1)
    {
        return x0 >= 36.0f && x1 <= 216.0f && y0 >= boxTop - 24.0f && y1 <= 432.0f;
    }
    // The stats box with its title, as high as it is usually drawn (its place in the layout).
    constexpr Rect kStatsDrawn{37.0f, 290.0f, 213.0f, 430.0f};
    constexpr float kStatsTitle = 20.0f; // the title's height above the box's quad
    constexpr Rect kTimers{470.0f, 138.0f, 620.0f, 200.0f};
    constexpr Rect kSubtitles{150.0f, 372.0f, 490.0f, 440.0f};

    inline int ps2Corner(int block) { return block == Radar ? BottomLeft : TopRight; }

    // The corner of every block: a block's own setting, else the preset's (Auto: Mobile on a touch screen).
    inline void resolveCorners(int preset, bool touch, const int setting[kBlocks], int out[kBlocks])
    {
        const bool mobile = preset == PresetMobile || (preset == PresetAuto && touch); // mobilePreset()
        for (int b = 0; b < kBlocks; ++b)
            out[b] = setting[b] != FromLayout ? setting[b] : (mobile && b == Radar ? TopLeft : ps2Corner(b));
    }
    inline bool mobilePreset(int preset, bool touch) { return preset == PresetMobile || (preset == PresetAuto && touch); }

    struct Input
    {
        int corner[kBlocks] = {BottomLeft, TopRight, TopRight, TopRight, TopRight, TopRight}; // resolved (resolveCorners())
        int layout = 2;          // display.hud: 0 keep 4:3, 1 stretch, 2 screen edges
        // [sa] a block that goes to the picture's real corner even with HUD Keep 4:3: the Mobile preset's, and one whose corner was
        // chosen by hand (display.hud_corner_edges, SA_HUD_CORNER_EDGES=0: that one stays in the 4:3 frame as before)
        bool edge[kBlocks] = {};
        // the corner was chosen by hand: the block is put there even under the touch controls
        bool hand[kBlocks] = {};
        float sx = 1.0f, sy = 1.0f; // the HUD squeeze across and down (1: none)
        Rect allowed{0.0f, 0.0f, 640.0f, 448.0f}; // the picture's safe area (P units)
        std::vector<Rect> keepOut;                // the touch controls (P units, grown by the gap already)
        float gap = 4.0f;                         // P units between two blocks
    };

    // The layout a block is placed with: Screen edges' rule (the whole picture's corner) when `edge` and the picture's mode is
    // Keep 4:3, else the picture's.
    inline int hudLayoutOf(const Input &in, int block) { return in.layout == 0 && in.edge[block] ? 2 : in.layout; }

    struct Result
    {
        Part part[kBlocks];
        Part help; // the help box (kHelpDrawn), beside or under the radar when that is in its place; dx = dy = 0: not moved
        bool moved = false; // a block is not at its PS2 place: the classifier gives every block its corner's anchor and its part
    };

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
        // (beside touch controls half the top one: the room between them is low)
        const float m[4] = {kBox[Radar].l * sx, kCluster.t * sy * (in.keepOut.empty() ? 1.0f : 0.5f), (640.0f - kCluster.r) * sx, (448.0f - kBox[Radar].b) * sy};
        const bool edges = in.layout == 2;
        // keep: the blocks already placed (always kept clear). touch: the touch controls. text: where the HUD's texts go (help box,
        // timers, subtitles). The preset's places keep clear of all three; a corner the player chose by hand is where they asked:
        // at the picture's corner, under the touch buttons if need be (they are drawn over the picture) and not pushed down by the
        // help box's reserved area (so a top-left radar stays at the top left instead of dropping to the middle).
        std::vector<Rect> keep, touch = in.keepOut, text;
        const Rect help = squeezed(kHelpBox, 320.0f, edges ? 0.0f : 224.0f, sx, sy);
        text.push_back(squeezed(kTimers, edges ? 640.0f : 320.0f, 224.0f, sx, sy).grown(in.gap));
        text.push_back(squeezed(kSubtitles, 320.0f, edges ? 448.0f : 224.0f, sx, sy).grown(in.gap));
        if (!edges && std::any_of(in.edge, in.edge + kBlocks, [](bool v) { return v; }))
        {
            // blocks at the picture's edges: keep clear of the texts' edge places too
            text.push_back(squeezed(kTimers, 640.0f, 224.0f, sx, sy).grown(in.gap));
            text.push_back(squeezed(kSubtitles, 320.0f, 448.0f, sx, sy).grown(in.gap));
        }
        // the help box makes room for what is in the top left corner (below); the other corners' blocks keep clear of it
        auto keepFor = [&](bool byHand, int corner) {
            std::vector<Rect> k = keep;
            if (!byHand)
            {
                if (corner != TopLeft)
                    k.push_back(help.grown(in.gap));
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
        radar = placeGroup(radarNat, inCorner(rc, radarFrame, radarNat.w(), radarNat.h(), m), rc, 1.0f, 1.0f, allowedOf(radarFrame), keepFor(in.hand[Radar], rc));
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
                if (member(b) && !in.hand[b])
                    byHand = false;
            Part g = placeGroup(nat, pref, c, 1.0f, 1.0f, allowed, keepFor(byHand, c));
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
        // the help box: a block in its place moves it to that block's right, or under it when the top right blocks leave no room
        const Rect drawn = squeezed(kHelpDrawn, 320.0f, edges ? 0.0f : 224.0f, sx, sy);
        res.help.cx = kHelpDrawn.l;
        res.help.cy = kHelpDrawn.t;
        res.help.box = drawn;
        Rect under;
        for (const Part &p : res.part)
            if (overlaps(p.box.grown(in.gap), drawn) && p.box.l < drawn.l + 0.5f * drawn.w())
                under = under.united(p.box);
        if (under.valid())
        {
            const Rect right = drawn.moved(under.r + in.gap - drawn.l, 0.0f), below = drawn.moved(0.0f, under.b + in.gap - drawn.t);
            bool room = right.r <= in.allowed.r;
            for (const Part &p : res.part)
                room = room && !overlaps(p.box, right);
            res.help.box = room ? right : below;
            res.help.dx = res.help.box.l - drawn.l;
            res.help.dy = res.help.box.t - drawn.t;
        }
        return res;
    }

    // The help box or the stats box put in a corner by the player (display.hud_help, display.hud_stats). Their height is known only
    // when they are drawn: placeBox() finds the place for the usual height, alignBox() moves the box drawn to it.
    struct BoxPlace
    {
        int corner = FromLayout; // FromLayout: not placed here
        int layout = 2;          // pivot(): 2 the picture's corner, else the 4:3 area's
        Rect natural;            // 4:3 units
        Rect target, allowed;    // P units
        float k = 1.0f;
        bool on() const { return corner != FromLayout; }
    };
    inline bool bottomCorner(int corner) { return corner == BottomLeft || corner == BottomRight; }

    // `keep`: what the box stays clear of (blocks, the other box). The touch controls (in.keepOut) too when a free place is near.
    inline BoxPlace placeBox(const Input &in, int corner, bool edges, const Rect &natural, std::vector<Rect> keep)
    {
        BoxPlace out;
        out.corner = corner;
        out.layout = edges ? 2 : in.layout;
        out.natural = natural;
        const Rect whole{0.0f, 0.0f, 640.0f, 448.0f};
        const Rect frame = out.layout == 0 ? squeezed(whole, 320.0f, 224.0f, in.sx, in.sy) : whole;
        out.allowed = {std::max(frame.l, in.allowed.l), std::max(frame.t, in.allowed.t), std::min(frame.r, in.allowed.r), std::min(frame.b, in.allowed.b)};
        if (!out.allowed.valid())
            out.allowed = frame;
        float px = 0.0f, py = 0.0f;
        pivot(corner, out.layout, px, py);
        const Rect nat = squeezed(natural, px, py, in.sx, in.sy);
        const float m[4] = {kBox[Radar].l * in.sx, kCluster.t * in.sy, (640.0f - kCluster.r) * in.sx, (448.0f - kBox[Radar].b) * in.sy};
        const Rect pref = inCorner(corner, frame, nat.w(), nat.h(), m);
        for (Rect &r : keep)
            r = r.grown(in.gap);
        std::vector<Rect> all = keep;
        all.insert(all.end(), in.keepOut.begin(), in.keepOut.end());
        Part p = placeGroup(nat, pref, corner, 1.0f, 1.0f, out.allowed, all);
        constexpr float kNear = 200.0f; // further than this it is no longer the corner asked for
        if (!in.keepOut.empty() && (!p.clear || std::fabs(p.box.l - pref.l) + std::fabs(p.box.t - pref.t) > kNear))
            p = placeGroup(nat, pref, corner, 1.0f, 1.0f, out.allowed, keep);
        out.target = p.box;
        out.k = p.k;
        return out;
    }
    // The HUD part that puts the box drawn from y0 to y1 (4:3 units) there: its top at the target's top, in a bottom corner its
    // bottom at the target's bottom; a box higher than usual stays inside the safe area.
    inline Part alignBox(const BoxPlace &b, float y0, float y1, float sx, float sy)
    {
        float px = 0.0f, py = 0.0f;
        pivot(b.corner, b.layout, px, py);
        const Rect now = squeezed({b.natural.l, y0, b.natural.r, y1}, px, py, sx, sy);
        const float h = now.h() * b.k;
        Part p;
        p.k = b.k;
        p.cx = b.natural.l;
        p.dx = b.target.l - now.l;
        float top = 0.0f;
        if (bottomCorner(b.corner))
        {
            top = std::max(b.target.b - h, b.allowed.t);
            p.cy = y1;
            p.dy = top + h - now.b;
        }
        else
        {
            top = std::max(std::min(b.target.t, b.allowed.b - h), b.allowed.t);
            p.cy = y0;
            p.dy = top - now.t;
        }
        p.box = {b.target.l, top, b.target.l + now.w() * b.k, top + h};
        return p;
    }

    // The name of the area, the vehicle or the mission at the lower right (natural: where the game prints it, 4:3 units): as far from the
    // right edge as the money, moved left and up only as far as `keep` (the blocks) and the touch controls ask. edges: the picture's edge,
    // else the 4:3 area's.
    inline Part placeLowerRight(const Input &in, bool edges, const Rect &natural, const std::vector<Rect> &keep)
    {
        Part p;
        p.cx = natural.l;
        p.cy = natural.t;
        float px = 0.0f, py = 0.0f;
        pivot(BottomRight, edges ? 2 : 0, px, py);
        p.box = squeezed(natural, px, py, in.sx, in.sy);
        std::vector<Rect> all = in.keepOut;
        for (const Rect &r : keep)
            all.push_back(r.grown(in.gap));
        if (inside(p.box, in.allowed) && std::none_of(all.begin(), all.end(), [&](const Rect &r) { return overlaps(r, p.box); }))
            return p;
        const Part moved = placeGroup(p.box, p.box, BottomRight, 1.0f, 1.0f, in.allowed, all);
        if (!moved.clear)
        {
            p.clear = false;
            return p;
        }
        p.dx = moved.dx;
        p.dy = moved.dy;
        p.k = moved.k;
        p.box = moved.box;
        return p;
    }

    // The HUD as the achievement pop-ups keep clear of it (ui::achcard::Env::hud; was achievement_card_core's hudZones): the cluster
    // (weapon, bars, clock, money, stars) and the radar, the help box, the mission timers and the subtitles, in the picture's 640 x 448
    // units. `pic` is the picture on the screen (its shape gives the squeeze), `hudLayout` display.hud (0 keep 4:3, 1 stretch, 2 screen
    // edges); `moved` (hud::blockBoxes): the blocks are where `movedBoxes` (kBlocks of them) says, not at SA's places.
    inline Rect hudSqueezed(const Rect &pic, int hudLayout, const Rect &r, int side) // side: 0 left, 1 right, 2 middle
    {
        const float aspect = pic.valid() ? pic.w() / pic.h() : 4.0f / 3.0f;
        const float sx = hudLayout == 1 ? 1.0f : std::min(1.0f, (4.0f / 3.0f) / std::max(0.2f, aspect));
        return squeezed(r, hudLayout == 2 && side != 2 ? 640.0f * static_cast<float>(side) : 320.0f, 0.0f, sx, 1.0f);
    }
    inline std::vector<Rect> blockZones(const Rect &pic, int hudLayout, bool moved, const Rect *movedBoxes) // the cluster and the radar alone
    {
        if (moved && movedBoxes)
            return {movedBoxes, movedBoxes + kBlocks};
        return {hudSqueezed(pic, hudLayout, kCluster, 1), hudSqueezed(pic, hudLayout, kBox[Radar], 0)};
    }
    inline std::vector<Rect> cardZones(const Rect &pic, int hudLayout, bool moved, const Rect *movedBoxes)
    {
        std::vector<Rect> z = blockZones(pic, hudLayout, moved, movedBoxes);
        const auto sq = [&](const Rect &r, int side) { return hudSqueezed(pic, hudLayout, r, side); };
        z.push_back(sq(kHelpBox, 0));
        z.push_back(sq(kTimers, 1));
        z.push_back(sq(kSubtitles, 2));
        return z;
    }
}
