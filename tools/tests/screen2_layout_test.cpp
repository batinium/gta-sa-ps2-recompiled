// The second screen's layout (src/ui/second_screen_layout.h), headless. Built and run by tools/screen2_layout_check.py.
#include "ui/second_screen_layout.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace ui::secondpage;
using ui::Rect;

namespace
{
    int g_fails = 0;
    void check(bool ok, const std::string &what)
    {
        if (!ok)
            std::printf("  FAIL %s\n", what.c_str()), ++g_fails;
    }
    bool insideScreen(const Rect &b, float w, float h) { return b.l >= 0.0f && b.t >= 0.0f && b.r <= w + 0.5f && b.b <= h + 0.5f; }
    bool clear(const Rect &a, const Rect &b) { return a.r <= b.l + 0.5f || b.r <= a.l + 0.5f || a.b <= b.t + 0.5f || b.b <= a.t + 0.5f; }
    bool sameSpot(float a, float b) { return std::fabs(a - b) < 0.02f; }
}

int main()
{
    // the HUD of each game: its radar, then the other groups, in PS2 pixels
    struct Game
    {
        const char *name;
        std::vector<Group> groups;
    };
    const std::vector<Game> games = {
        {"San Andreas", {{{26, 330, 148, 440}}, {{480, 12, 622, 134}}}},
        {"Vice City", {{{26, 326, 132, 426}}, {{474, 20, 632, 126}}}},
        {"Liberty City", {{{20, 330, 132, 434}}, {{474, 20, 632, 126}}}},
        {"San Andreas, weapon and clock only", {{{26, 330, 148, 440}}, {{492, 12, 622, 77}}}},
        {"no radar", {{}, {{480, 12, 622, 134}}}},
        {"the radar alone", {{{26, 330, 148, 440}}}},
        // a HUD the game squeezes for a wide picture itself, its radar at the top right, five parts of which one is not drawn now
        {"Bully at 16:9", {{{520, 16, 616, 136}, 1.2444f}, {{43.5f, 330, 94.5f, 394}, 1.2444f}, {{445, 30, 524.5f, 66}, 1.2444f}, {{225.5f, 22, 414.5f, 62}, 1.2444f},
                           {{30, 34, 98.25f, 118}, 1.2444f}, {{556, 392, 620.5f, 428}, 1.2444f}, {{200, 24, 440, 64}, 1.2444f}}},
        {"Bully, no mission", {{{488, 16, 616, 136}}, {{58, 330, 126, 394}}, {{380, 30, 486, 66}}}},
        {"five groups", {{{500, 8, 626, 144}, 1.24f}, {{52, 324, 132, 400}, 1.24f}, {{372, 24, 482, 67}, 1.24f}, {}, {{35, 30, 136, 122}, 1.24f}, {{501, 386, 628, 436}, 1.24f}}},
    };
    struct Size
    {
        float w, h, dpi;
    };
    int cases = 0;
    for (const Game &g : games)
        for (const Size &s : {Size{1240, 1080, 297}, {1080, 1240, 297}, {1920, 1080, 320}, {720, 1280, 260}, {640, 480, 220}, {1080, 2400, 420}, {3840, 2160, 160}})
            for (int buttons = 0; buttons <= kMaxButtons; ++buttons)
                for (int layout = LargeMain; layout <= ButtonsOnly; ++layout)
                    for (bool swap : {false, true})
                    {
                        ++cases;
                        const bool hud = layout != ButtonsOnly;
                        const std::string name = std::string(g.name) + ", " + std::to_string(static_cast<int>(s.w)) + "x" + std::to_string(static_cast<int>(s.h)) + " buttons " +
                                                 std::to_string(buttons) + " layout " + std::to_string(layout) + (swap ? " swapped" : "");
                        const int count = static_cast<int>(g.groups.size());
                        const Plan p = layOut(s.w, s.h, std::min(s.w, s.h) * 0.012f, 44.0f * s.dpi / 160.0f, buttons, hud, g.groups.data(), count, static_cast<Layout>(layout), swap);
                        check(p.buttonCount == buttons, name + ": a button each");
                        const Plan q = layOut(s.w, s.h, std::min(s.w, s.h) * 0.012f, 44.0f * s.dpi / 160.0f, buttons, hud, g.groups.data(), count, static_cast<Layout>(layout), swap, s.h * 0.03f);
                        check(!p.strip.valid() && q.strip.valid() && insideScreen(q.strip, s.w, s.h), name + ": the frame rate's row, only when asked for");
                        for (int k = 0; k < count + q.buttonCount; ++k)
                            check(clear(q.strip, k < count ? q.group[k].at : q.buttons[k - count]), name + ": the frame rate's row over something");
                        for (int i = 0; i < p.buttonCount; ++i)
                        {
                            const Rect &b = p.buttons[i];
                            check(insideScreen(b, s.w, s.h) && b.valid(), name + ": a button leaves the screen");
                            check(b.h() >= s.dpi * 0.25f, name + ": a button lower than a quarter inch");
                            for (int k = 0; k < i; ++k)
                                check(clear(p.buttons[k], b), name + ": buttons overlap");
                            for (int k = 0; hud && k < count; ++k)
                                check(p.group[k].k <= 0.0f || clear(p.group[k].at, b), name + ": a button over the HUD");
                        }
                        for (int k = 0; k < count; ++k)
                        {
                            const Placed &a = p.group[k];
                            const Group &from = g.groups[static_cast<size_t>(k)];
                            check((a.k > 0.0f) == (hud && from.box.valid()), name + ": a group is there when it is asked for");
                            if (a.k <= 0.0f)
                                continue;
                            check(insideScreen(a.at, s.w, s.h), name + ": the HUD leaves the screen");
                            check(std::fabs(a.at.w() / a.at.h() - from.box.w() * from.pixelAspect / from.box.h()) < 0.01f, name + ": a group's shape");
                            for (int m = 0; m < k; ++m)
                                check(p.group[m].k <= 0.0f || clear(p.group[m].at, a.at), name + ": two groups overlap");
                        }
                        if (hud && layout == LargeMain && buttons <= 4 && g.groups[0].box.valid())
                            check(p.group[0].at.w() > std::min(s.w, s.h) * 0.43f, name + ": a small radar");
                        for (int k = 0; k < count; ++k)
                            check(p.group[k].k <= 0.0f || inside(p.group[k].at, p.panel[k ? 1 : 0].valid() ? p.panel[k ? 1 : 0] : p.panel[1]), name + ": a part beside its panel");
                        check(!p.panel[0].valid() || !p.panel[1].valid() || clear(p.panel[0], p.panel[1]), name + ": the panels overlap");
                        if (hud && count == 2 && g.groups[0].box.valid())
                        {
                            const Rect &a = p.group[0].at, &b = p.group[1].at;
                            check(s.w > s.h * 1.2f ? (a.l < b.l) != swap : s.h > s.w * 1.2f ? (a.t > b.t) != swap : true, name + ": the radar's side");
                            // the status is about as wide as the minimap, the one that is to be larger is; both about one line
                            const float ratio = b.w() / a.w();
                            check(layout == LargeMain ? ratio > 0.6f && ratio < 0.95f : layout == LargeRest ? ratio > 1.05f : ratio > 0.8f && ratio < 1.25f, name + ": the widths " + std::to_string(ratio));
                            const Rect &pa = p.panel[0], &pb = p.panel[1];
                            check(pa.t == pb.t ? sameSpot((a.t + a.b) * 0.5f, (b.t + b.b) * 0.5f) : sameSpot((a.l + a.r) * 0.5f, (b.l + b.r) * 0.5f), name + ": not on one line");
                        }
                    }
    // A menu: as wide as is comfortable and in the middle, or beside the HUD where the screen is wide enough
    for (const Size &s : {Size{1240, 1080, 297}, {1080, 1240, 297}, {1920, 1080, 320}, {720, 1280, 260}, {640, 480, 220}, {1080, 2400, 420}, {3840, 2160, 160}, {2560, 1080, 300}})
        for (float wanted : {400.0f, 900.0f, 1200.0f, 4000.0f})
            for (bool swap : {false, true})
            {
                ++cases;
                const std::string name = "a menu of " + std::to_string(static_cast<int>(wanted)) + " on " + std::to_string(static_cast<int>(s.w)) + "x" + std::to_string(static_cast<int>(s.h));
                const Beside b = besideMenu(s.w, s.h, 13.0f, wanted, swap);
                check(insideScreen(b.menu, s.w, s.h) && b.menu.w() > std::min(wanted, s.w - 26.0f) - 0.5f, name + ": its width");
                check(b.menu.h() > s.h * 0.9f, name + ": not the full height");
                if (!b.hud.valid())
                    check(sameSpot(b.menu.l + b.menu.r, s.w), name + ": not in the middle");
                else
                    check(insideScreen(b.hud, s.w, s.h) && clear(b.menu, b.hud) && (b.hud.l < b.menu.l) != swap, name + ": the HUD beside it");
            }
    check(!besideMenu(1240, 1080, 13, 1120, false).hud.valid() && besideMenu(1920, 1080, 13, 1180, false).hud.valid() && !besideMenu(1080, 2400, 13, 1400, false).hud.valid(),
          "the HUD beside a menu: on the wide screen only");
    const Plan none = layOut(0.0f, 0.0f, 0.0f, 48.0f, 3, true, games[0].groups.data(), 2);
    check(none.buttonCount == 0 && none.group[0].k == 0.0f, "no size: nothing");
    std::printf("screen2 layout: %d cases, %d failure(s)\n", cases, g_fails);
    return g_fails ? 1 : 0;
}
