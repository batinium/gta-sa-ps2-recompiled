// The HUD layout's placement (src/game/sa_hudplace.h), headless. Built and run by tools/hudplace_check.py.
// The phone cases use the touch controls as laid out on a 2420x1080 phone (tools/touch_check.py's layout, measured from its
// drawing; cutout on the right or none): every block must keep clear of every control, of the HUD's texts and of each other.
#include "game/sa_hudplace.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace gtasa::hudplace;

namespace
{
    int g_fails = 0;
    void check(bool ok, const std::string &what)
    {
        std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what.c_str());
        if (!ok)
            ++g_fails;
    }
    std::string rectText(const Rect &r)
    {
        char b[96];
        std::snprintf(b, sizeof b, "(%.1f,%.1f)-(%.1f,%.1f)", r.l, r.t, r.r, r.b);
        return b;
    }
    const char *const kName[] = {"radar", "weapon", "bars", "clock", "money", "wanted"};

    // a phone's controls (UI px of a 2420x1080 screen, the picture fills it) in the picture's 640x448 units, grown by `g` px
    std::vector<Rect> phoneControls(float g)
    {
        const float px[][4] = {
            {73, 73, 241, 182},     {276, 73, 445, 182},    {73, 350, 425, 702},    {376, 653, 500, 778},   {73, 756, 324, 1007}, // L2 L1 stick L3 dpad
            {863, 22, 953, 82},     {984, 22, 1074, 82},    {1105, 22, 1195, 82},   {1226, 22, 1316, 82},   {1347, 22, 1437, 82}, // top row
            {1468, 22, 1558, 82},   {2095, 73, 2264, 182},  {1946, 294, 2115, 463}, {1799, 442, 1969, 611}, {2093, 442, 2263, 611}, // R2 face
            {1946, 589, 2115, 759}, {1965, 883, 2090, 1007}, {2124, 870, 2264, 1007}, // cross R3 R1
        };
        std::vector<Rect> out;
        for (const auto &b : px)
            out.push_back({(b[0] - g) * 640.0f / 2420.0f, (b[1] - g) * 448.0f / 1080.0f, (b[2] + g) * 640.0f / 2420.0f, (b[3] + g) * 448.0f / 1080.0f});
        return out;
    }

    // what the renderer draws for a block: its natural (squeezed) box scaled by k about the part's corner, moved by (dx, dy)
    Rect drawn(int block, int corner, const Input &in, const Part &p)
    {
        float px = 0.0f, py = 0.0f;
        pivot(corner, hudLayoutOf(in, block), px, py);
        const Rect n = squeezed(kBox[block], px, py, in.sx, in.sy);
        const float cx = px + (p.cx - px) * in.sx, cy = py + (p.cy - py) * in.sy;
        return {cx + (n.l - cx) * p.k + p.dx, cy + (n.t - cy) * p.k + p.dy, cx + (n.r - cx) * p.k + p.dx, cy + (n.b - cy) * p.k + p.dy};
    }

    void common(const std::string &n, const Input &in, const Result &r)
    {
        bool clear = true, insideAll = true, apart = true, controls = true, renderer = true;
        std::string detail;
        for (int b = 0; b < kBlocks; ++b)
        {
            const Part &p = r.part[b];
            clear = clear && p.clear;
            if (!inside(p.box, in.allowed))
            {
                insideAll = false;
                detail += std::string(" ") + kName[b] + rectText(p.box);
            }
            for (int o = b + 1; o < kBlocks; ++o)
                // blocks of one group keep SA's arrangement (the weapon icon and the bars' box share a corner there)
                if (in.corner[o] != in.corner[b] || b == Radar)
                    if (overlaps(p.box, r.part[o].box))
                    {
                        apart = false;
                        detail += std::string(" ") + kName[b] + "/" + kName[o];
                    }
            for (const Rect &k : in.keepOut)
                controls = controls && !overlaps(k, p.box);
            const Rect d = drawn(b, in.corner[b], in, p);
            renderer = renderer && std::fabs(d.l - p.box.l) < 0.02f && std::fabs(d.t - p.box.t) < 0.02f && std::fabs(d.r - p.box.r) < 0.02f &&
                       std::fabs(d.b - p.box.b) < 0.02f;
        }
        check(clear, n + ": a free place for every block");
        check(insideAll, n + ": every block inside the safe area " + rectText(in.allowed) + detail);
        check(apart, n + ": no two groups overlap" + detail);
        check(controls, n + ": clear of every touch control");
        check(renderer, n + ": the renderer's move (gsHwSetHudPart) puts each block there");
        bool help = inside(r.help.box, in.allowed);
        if (r.moved && (r.help.dx != 0.0f || r.help.dy != 0.0f)) // a moved help box: off every block, a picture of 3:4 or wider
            for (const Part &p : r.part)
                help = help && !overlaps(p.box, r.help.box);
        check(help, n + ": the help box is free " + rectText(r.help.box));
    }

    Input mobileInput(float sx, float sy)
    {
        Input in;
        const int none[kBlocks] = {};
        resolveCorners(PresetMobile, true, none, in.corner);
        in.sx = sx;
        in.sy = sy;
        for (bool &e : in.edge) // sa_hud.cpp frame(): the Mobile preset is the picture's corners
            e = true;
        return in;
    }
}

int main()
{
    std::printf("hudplace: HUD layout placement\n");
    {
        Input in; // PS2: nothing moves; Auto on a computer is PS2
        const int none[kBlocks] = {};
        resolveCorners(PresetAuto, false, none, in.corner);
        in.sx = 0.595f;
        const Result r = placeHud(in);
        bool still = !r.moved;
        for (const Part &p : r.part)
            still = still && p.dx == 0.0f && p.dy == 0.0f && p.k == 1.0f;
        check(still, "Auto on a computer = PS2: nothing moves");
        int c[kBlocks];
        resolveCorners(PresetAuto, true, none, c);
        check(c[Radar] == TopLeft && c[Money] == TopRight, "Auto on a touch screen = Mobile: the radar top left, the rest top right");
        const int own[kBlocks] = {0, 0, 0, TopLeft, 0, 0};
        resolveCorners(PresetPs2, false, own, c);
        check(c[Radar] == BottomLeft && c[Clock] == TopLeft && c[Money] == TopRight, "a block's own corner wins over the preset");
    }
    {
        Input in = mobileInput(0.75f, 1.0f); // desktop 16:9, no controls
        const Result r = placeHud(in);
        common("16:9 Mobile", in, r);
        check(std::fabs(r.part[Radar].box.l - kBox[Radar].l * 0.75f) < 0.01f && std::fabs(r.part[Radar].box.t - kCluster.t) < 0.01f,
              "16:9 Mobile: the radar in the top left corner " + rectText(r.part[Radar].box));
        check(r.part[Clock].box.r > 620.0f && r.part[Money].k == 1.0f, "16:9 Mobile: the blocks in the top right corner, full size");
        check(r.help.dx > 0.0f && r.help.dy == 0.0f, "16:9 Mobile: the help box beside the radar " + rectText(r.help.box));
        in.layout = 0; // HUD position Keep 4:3: the same corners
        const Result k = placeHud(in);
        common("16:9 Mobile, Keep 4:3", in, k);
        bool same = true;
        for (int b = 0; b < kBlocks; ++b)
            same = same && std::fabs(k.part[b].box.l - r.part[b].box.l) < 0.01f && std::fabs(k.part[b].box.t - r.part[b].box.t) < 0.01f;
        check(same, "16:9 Mobile, Keep 4:3: the same places as with Screen edges");
    }
    for (const float inset : {0.0f, 113.0f})
    {
        Input in = mobileInput((4.0f / 3.0f) / (2420.0f / 1080.0f), 1.0f); // a 2420x1080 phone (2.24)
        in.allowed = {0.0f, 0.0f, (2420.0f - inset) * 640.0f / 2420.0f, 448.0f};
        in.keepOut = phoneControls(6.0f * 400.0f / 135.0f);
        const Result r = placeHud(in);
        const std::string n = inset > 0.0f ? "phone 2420x1080 Mobile, cutout right" : "phone 2420x1080 Mobile";
        common(n, in, r);
        check(r.part[Radar].box.t < 20.0f && r.part[Radar].box.l < 130.0f, n + ": the radar at the top left, beside L1 " + rectText(r.part[Radar].box));
        check(r.part[Wanted].box.b < 120.0f && r.part[Clock].box.r > 540.0f, n + ": the blocks at the top right, beside R2");
        check(r.part[Radar].k >= 0.85f && r.part[Money].k >= 0.85f, n + ": readable size");
        for (int b = 0; b < kBlocks; ++b)
            std::printf("      %s %s k %.2f\n", kName[b], rectText(r.part[b].box).c_str(), r.part[b].k);
    }
    for (const int layout : {0, 2}) // iPad, 4:3 full screen: the radar chosen by hand goes to its corner whatever the touch buttons there
        for (const int corner : {TopLeft, TopRight, BottomLeft, BottomRight})
        {
            Input in = mobileInput(1.0f, 1.0f);
            in.layout = layout;
            in.corner[Radar] = corner;
            in.hand[Radar] = true;
            in.keepOut = {{4.0f, 4.0f, 72.0f, 36.0f}, {625.0f, 4.0f, 640.0f, 36.0f}, {5.0f, 330.0f, 140.0f, 448.0f}, {500.0f, 330.0f, 640.0f, 448.0f}}; // L2 L1, R2, stick, face: a hand-chosen corner ignores them
            const Result r = placeHud(in);
            const Rect &b = r.part[Radar].box;
            const std::string n = std::string("iPad 4:3 layout ") + std::to_string(layout) + " radar corner " + std::to_string(corner);
            const bool left = corner == TopLeft || corner == BottomLeft, top = corner == TopLeft || corner == TopRight;
            check((left ? b.l < 60.0f : b.r > 580.0f) && (top ? b.t < 60.0f : b.b > 388.0f), n + ": in its corner " + rectText(b));
        }
    {
        Input in = mobileInput(1.0f, 0.5625f); // upright (3:4 picture, Vert+): the top row over the picture's top
        in.keepOut = {{80.0f, 10.0f, 560.0f, 40.0f}};
        common("upright 3:4 Mobile", in, placeHud(in));
    }
    {
        Input in = mobileInput(1.0f, (2172.0f / 2352.0f) / (4.0f / 3.0f)); // a near-square foldable
        common("foldable Mobile", in, placeHud(in));
    }
    {
        Input in = mobileInput(1.0f, 1.0f); // 4:3, Keep 4:3
        in.layout = 0;
        common("4:3 Keep 4:3 Mobile", in, placeHud(in));
    }
    {
        Input in; // every block in a corner of its own, 16:9
        in.sx = 0.75f;
        const int own[kBlocks] = {TopLeft, BottomRight, TopCentre, TopRight, BottomLeft, TopCentre};
        resolveCorners(PresetPs2, false, own, in.corner);
        const Result r = placeHud(in);
        common("16:9 every corner", in, r);
        check(r.part[Radar].box.t < 140.0f && r.part[Radar].box.l < 100.0f, "16:9 every corner: the radar top left " + rectText(r.part[Radar].box));
        check(r.part[Weapon].box.b > 300.0f && r.part[Weapon].box.r > 500.0f, "16:9 every corner: the weapon bottom right " + rectText(r.part[Weapon].box));
        check(r.part[Money].box.b > 300.0f && r.part[Money].box.l < 100.0f, "16:9 every corner: the money bottom left " + rectText(r.part[Money].box));
    }
    {
        Input in; // 4:3, PS2 + the radar top left: the help box goes under it (no room beside it)
        const int own[kBlocks] = {TopLeft, 0, 0, 0, 0, 0};
        resolveCorners(PresetPs2, false, own, in.corner);
        const Result r = placeHud(in);
        common("4:3 radar top left", in, r);
        check(r.part[Radar].box.t < 20.0f && !overlaps(r.part[Radar].box, r.help.box), "4:3 radar top left: the help box moves away " + rectText(r.help.box));
        check(r.part[Clock].dx == 0.0f && r.part[Clock].dy == 0.0f, "4:3 radar top left: the cluster stays");
    }
    {
        Input in = mobileInput(0.595f, 1.0f); // phone: every block bottom right, the radar bottom left (under the stick: moved off it)
        const int own[kBlocks] = {BottomLeft, BottomRight, BottomRight, BottomRight, BottomRight, BottomRight};
        resolveCorners(PresetMobile, true, own, in.corner);
        in.keepOut = phoneControls(6.0f * 400.0f / 135.0f);
        common("phone bottom corners", in, placeHud(in));
    }
    {
        // [sa] corners chosen by hand at the picture's real corners with HUD Keep 4:3 (16:9: the 4:3 frame is 80..560 across)
        Input in;
        in.sx = 0.75f;
        in.layout = 0;
        const int own[kBlocks] = {BottomRight, TopLeft, 0, 0, 0, 0};
        resolveCorners(PresetPs2, false, own, in.corner);
        const Result kept = placeHud(in);
        for (int b = 0; b < kBlocks; ++b)
            in.edge[b] = in.hand[b] = own[b] != 0;
        const Result r = placeHud(in);
        common("16:9 Keep 4:3, corners at the edges", in, r);
        check(kept.part[Radar].box.r <= 560.0f, "Keep 4:3, whole 4:3 frame: radar inside it " + rectText(kept.part[Radar].box));
        check(r.part[Radar].box.r > 600.0f && r.part[Radar].box.b > 420.0f, "radar bottom right at the picture's corner " + rectText(r.part[Radar].box));
        check(r.part[Weapon].box.l < 60.0f, "weapon top left at the picture's edge " + rectText(r.part[Weapon].box));
        check(r.part[Clock].box.r <= 560.0f, "blocks not set by hand stay in the 4:3 frame " + rectText(r.part[Clock].box));
        Input in2; // the radar set to its own PS2 corner: still moved out
        in2.sx = 0.75f;
        in2.layout = 0;
        in2.edge[Radar] = in2.hand[Radar] = true;
        const Result r2 = placeHud(in2);
        check(r2.moved && r2.part[Radar].box.l < 40.0f, "radar bottom left at the picture's edge " + rectText(r2.part[Radar].box));
        in2.layout = 2; // Screen edges gives the same place
        const Result r3 = placeHud(in2);
        check(std::fabs(r3.part[Radar].box.l - r2.part[Radar].box.l) < 1.0f, "Screen edges and Keep 4:3 + edges agree " + rectText(r3.part[Radar].box));
    }
    {
        // the stats box (issue #31): the box and its title, bars and texts are one piece; the minimap and subtitles are not in it
        check(kStatsEdges.match(40, 314, 210, 426) && !kStatsEdges.match(29, 21, 235, 68) && !kStatsEdges.match(0, 0, 640, 448), "the stats box is told from the help box");
        const float in[][4] = {{48, 296, 80, 324}, {130, 333, 130, 343}, {130, 378, 144, 388}, {130, 393, 200, 403}, {198, 333, 200, 343}};
        for (const auto &b : in)
            check(inStatsBox(314, b[0], b[1], b[2], b[3]), "a piece of the stats box stays with it");
        check(!inStatsBox(314, 205, 390, 225, 411) && !inStatsBox(314, 497, 18, 544, 72), "a subtitle's letter and the weapon icon are not in the stats box");
    }
    {
        // the help box and the stats box in a corner of the player's choice, with and without touch controls, at 4:3 and 20:9
        const Rect stick{20, 250, 170, 440}, buttons{470, 220, 630, 440};
        for (const float sx : {1.0f, 0.6f})
            for (const bool touch : {false, true})
                for (int c = BottomLeft; c <= TopCentre; ++c)
                {
                    Input in;
                    in.sx = sx;
                    if (touch)
                        in.keepOut = {stick, buttons};
                    const Result r = placeHud(in);
                    for (const bool stats : {false, true})
                    {
                        std::vector<Rect> keep;
                        for (int b = stats ? 1 : 0; b < kBlocks; ++b)
                            keep.push_back(r.part[b].box);
                        const BoxPlace b = placeBox(in, c, true, stats ? kStatsDrawn : kHelpDrawn, keep);
                        for (const float h : {30.0f, 93.0f, 300.0f})
                        {
                            const Part p = alignBox(b, 21.0f, 21.0f + h, in.sx, in.sy);
                            const std::string n = std::string(stats ? "stats" : "help") + " corner " + std::to_string(c) + " h " + std::to_string(h);
                            check(inside(p.box, in.allowed), n + " on the screen " + rectText(p.box));
                            bool clear = true;
                            for (const Rect &k : keep)
                                clear = clear && !overlaps(p.box, k);
                            check(h > 100.0f || clear, n + " off the blocks " + rectText(p.box));
                            const float mid = 0.5f * (p.box.l + p.box.r);
                            check(c == TopCentre || (c == TopLeft || c == BottomLeft ? mid < 400.0f : mid > 240.0f), n + " on its side " + rectText(p.box));
                            // where the renderer puts the quad's corners: the same box
                            float px = 0, py = 0;
                            pivot(c, b.layout, px, py);
                            const Rect now = squeezed({b.natural.l, 21.0f, b.natural.r, 21.0f + h}, px, py, in.sx, in.sy);
                            const float cy = py + (p.cy - py) * in.sy, top = cy + (now.t - cy) * p.k + p.dy, left = now.l + p.dx;
                            check(std::fabs(top - p.box.t) < 0.1f && std::fabs(left - p.box.l) < 0.1f, n + " drawn there " + rectText(p.box));
                        }
                    }
                }
    }
    {
        std::printf("the names at the lower right\n");
        const Rect names[] = {{474.0f, 380.0f, 616.0f, 420.0f}, {176.0f, 344.0f, 616.0f, 420.0f}, {426.0f, 340.0f, 618.0f, 374.0f}}; // short, two long lines, a vehicle's
        for (const float aspect : {4.0f / 3.0f, 16.0f / 10.0f, 16.0f / 9.0f, 2420.0f / 1080.0f, 21.0f / 9.0f})
            for (const bool touchy : {false, true})
                for (const Rect &n : names)
                {
                    Input in;
                    in.sx = (4.0f / 3.0f) / aspect;
                    if (touchy)
                    {
                        in.keepOut = phoneControls(6.0f);
                        in.allowed = {0.0f, 0.0f, 610.0f, 448.0f};
                    }
                    const std::vector<Rect> keep{squeezed(kBox[Radar], 0.0f, 448.0f, in.sx, 1.0f)};
                    const Part p = placeLowerRight(in, true, n, keep);
                    const std::string what = "aspect " + std::to_string(aspect) + (touchy ? " touch " : " ") + rectText(p.box);
                    bool clear = p.clear && !overlaps(p.box, keep[0]);
                    for (const Rect &b : in.keepOut)
                        clear = clear && !overlaps(p.box, b);
                    check(inside(p.box, in.allowed) && clear, what + " on the screen, off the radar and the buttons");
                    if (!touchy)
                        check(p.dx == 0.0f && p.dy == 0.0f && p.k == 1.0f && std::fabs(p.box.r - (640.0f - (640.0f - n.r) * in.sx)) < 0.01f, what + " as far from the edge as on the PS2");
                }
    }
    std::printf(g_fails ? "FAILED: %d\n" : "all ok\n", g_fails);
    return g_fails ? 1 : 0;
}
