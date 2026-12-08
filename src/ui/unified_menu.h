// The unified menu's shared drawing (Dear ImGui half of unified_nav.h): the shell's geometry, the navigation rail on the left
// and the description panel on the right. The middle page is the trainer's panel (game/sa_trainer_menu.inc) drawn at the
// content rectangle this plan gives it. Same theme (ui/theme.h), same touch rules (ui/menu_touch.h).
#pragma once

#include "ui/prompts_core.h"
#include "ui/list_scroll.h"
#include "ui/menu_touch.h"
#include "ui/unified_nav.h"

#include <string>
#include <vector>

namespace ui::unified
{
    // Where the three parts go. `fs` is the body text size.
    struct Plan
    {
        Layout layout = Layout::Full;
        bool showRail = true, showPage = true, showHelp = true;
        float pageX0 = 0.0f, pageW = 0.0f; // the page panel
        float railX0 = 0.0f, railW = 0.0f; // the rail panel
        float helpX0 = 0.0f, helpW = 0.0f; // the description panel
    };
    // `railFocus`: in the narrow layout only the rail or only the page fits, the one with the focus is shown.
    Plan plan(float fs, bool touch, bool railFocus);

    struct RailGeo
    {
        float x0 = 0, y0 = 0, w = 0, h = 0, headH = 0, rowH = 0, secH = 0, listY = 0;
        touchmenu::Rect list;           // the window the tabs scroll in (below the header)
        list::Layout layout;            // section headings and tab rows, top to bottom (ui/list_scroll.h)
        std::vector<int> tabOfItem;     // layout item -> index into tabs(), -1 for a section heading
        std::vector<int> itemOfVisible; // index into visibleTabs() -> layout item
        float off = 0.0f;               // how far the tabs are scrolled, pixels (the caller keeps it between frames)
        int first = 0, shown = 0, tabs = 0; // the first fully shown tab (an index into visibleTabs()), how many tabs are in view, how many there are
        bool closeBtn = false;          // [sa] the rail is shown alone (bottom sheet, narrow layout): its header has the close X
    };
    // The rail. `y0`: top of all panels; `pageH`: the page panel's height (the rail is at least as tall); `off`: the scroll
    // position the caller keeps (clamped here and returned in `off` of the geometry); returns the geometry.
    RailGeo railGeo(const Plan &p, float y0, float pageH, float fs, float off);
    // Scrolls the geometry's position the least that shows visible tab `selectedVisible` (with its section heading when it starts one).
    void railFollow(RailGeo &g, int selectedVisible);
    // The rail's scrollable list over the geometry and the caller's position (`off`), for dragging: `ListView(...).drag(gesture)`.
    list::ListView railView(const RailGeo &g, float &off);
    // Draws the rail; the selected tab is highlighted strongly when `focus` (the rail has the keys) and softly otherwise.
    void drawRail(const RailGeo &g, const Nav &nav, bool focus, float fs, float alpha);
    // The tab at a point (an index into tabs()), -1 when none; `closeHit`: the point is on the rail header's close button.
    int railHit(const RailGeo &g, float x, float y, bool *closeHit = nullptr);

    // The description panel at the page's right: `title` (the row), `value` (its state), `body` (wrapped), `keys` (the button prompts, ui/prompts.h: what the buttons of the device in use do).
    void drawHelp(const Plan &p, float y0, float h, float fs, const std::string &title, const std::string &value, const std::string &body,
                  const std::vector<prompts::Item> &keys, float alpha);

    // "menu state" text for tests: layout and where the rail rows are (fractions of the viewport).
    std::string describePlan(const Plan &p, const RailGeo &g);
}
