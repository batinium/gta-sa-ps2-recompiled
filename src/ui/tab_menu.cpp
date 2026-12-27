// See tab_menu.h. Moved here from San Andreas' trainer (game/sa_trainer_menu.inc) so that another game's menu is the same one.
#include "ui/tab_menu.h"

#include "platform/platform.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "ui/achievement_card_core.h" // sanitizeText
#include "ui/gametext.h"
#include "ui/list_scroll.h"
#include "ui/menu_fit.h"
#include "ui/overlay_exit.h"
#include "ui/pad_nav.h"
#include "ui/prompts.h"
#include "ui/prompts_menus.h"
#include "ui/theme.h"
#include "util/clock.h"
#include "util/str.h"
#include "util/strfmt.h"

#include "imgui.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <utility>

namespace ui::tabmenu
{
    namespace
    {
        namespace gt = ui::gametext;
        using sa_str::fmt;
        using ui::theme::rgba;

        Model *g_m = nullptr; // the one frame() works with
        KeyTracker g_keys;
        ui::unified::Nav g_nav;
        unsigned g_navGen = ~0u;
        bool g_wasOpen = false;
        float g_panelAlpha = 0.86f;
        // [sa] touch (ui/menu_touch.h): the pointer's taps / drags, whether the list follows the selection (keys) or was
        // scrolled by a drag, and where the category chips were drawn last frame
        ui::touchmenu::Gesture g_gesture;
        bool g_follow = true;
        ui::helpcard::State g_helpCard; // [sa] the highlighted row's whole help over the rows (ui/help_card.h, as in F2)
        // the shared list scroll (ui/list_scroll.h): the tab rail's position, the category chips' (sideways), and the sizes they
        // were last drawn at (a changed Menu size brings the selection back into view)
        float g_railOff = 0.0f, g_railFs = 0.0f, g_pageFs = 0.0f;
        std::string g_railTab;
        float g_chipOff = 0.0f, g_chipContentW = 0.0f, g_chipViewW = 0.0f;
        int g_chipLast = -1;
        ui::touchmenu::Rect g_chipRegion;
        std::vector<std::pair<ui::touchmenu::Rect, int>> g_chipHits;
        std::string g_shellInfo, g_panelInfo, g_panelHelp; // the shell's plan; where the rows and the selected row's controls are (fractions); the help line

        // [sa] Rows that come or go above the highlighted one ("Restart now" after a mod's switch) move the highlight with its row:
        // else the next press switched the neighbour. Only when the list's length changed and nothing else moved the highlight.
        void keepRow(Cursor &l, const std::vector<Row> &rows)
        {
            const int n = static_cast<int>(rows.size());
            if (!l.rowLabel.empty() && l.sel == l.rowAt && n != l.rowCount)
                for (int d = 0; d < n + l.rowCount; ++d)
                {
                    const auto same = [&](int at) { return at >= 0 && at < n && rows[static_cast<size_t>(at)].label == l.rowLabel; };
                    if (same(l.sel + d) || same(l.sel - d))
                    {
                        l.sel += same(l.sel + d) ? d : -d;
                        break;
                    }
                }
            l.rowAt = l.sel, l.rowCount = n;
            l.rowLabel = l.sel >= 0 && l.sel < n ? rows[static_cast<size_t>(l.sel)].label : std::string();
        }
        // Heading rows (Row::heading) are never highlighted: from `sel` the first row that is none, going `dir` (+1 / -1) and wrapping.
        // Nothing but headings: `sel` stays.
        int landOn(const std::vector<Row> &rows, int sel, int dir)
        {
            const int n = static_cast<int>(rows.size());
            if (n <= 0)
                return sel;
            sel = std::clamp(sel, 0, n - 1);
            for (int i = 0; i < n; ++i, sel = (sel + dir + n) % n)
                if (!rows[static_cast<size_t>(sel)].heading)
                    return sel;
            return sel;
        }
        // the narrow layout (and the compact pages, ui/unified_nav.h) show the rail or the page, not both: the page's back button at
        // its first level opens the rail
        bool narrowToRail()
        {
            return g_m->depth() <= 1 && !g_nav.railFocus() &&
                   !ui::unified::plan(ui::theme::bodySize(1.0f), ui::touchmenu::touchMode(), false).showRail;
        }
        // the unified menu's description panel replaces the help card beside the page; the in-page help line stays where the panel is not shown
        bool descriptionPanelShown()
        {
            return ui::unified::plan(ui::theme::bodySize(1.0f), ui::touchmenu::touchMode(), g_nav.railFocus()).showHelp;
        }

        // [sa] the panel's geometry, shared by the drawing and the pointer (touch: rows a touch target high, as many as fit)
        struct PanelGeo
        {
            float fs, rowH, pad, w, headH, footH, x0, y0, chipH, bodyH, h, by, helpH;
            float subH = 0.0f; // [sa] what a two-line row (r.sub) adds to rowH
            int fit, shown;
        };
        float rowHt(const Row &r, const PanelGeo &g);
        ui::touchmenu::Rect panelWindow(const PanelGeo &g) { return {g.x0, g.by, g.x0 + g.w, g.by + g.bodyH - g.pad * 0.5f}; }
        PanelGeo panelGeo(const Cursor &lv, int nRows, const std::vector<Row> *rows = nullptr)
        {
            namespace tm = ui::touchmenu;
            const ImGuiViewport *vp = ImGui::GetMainViewport();
            const bool touch = tm::touchMode();
            PanelGeo g;
            // [uipolish] the shared text size (ui/theme.h: the screen's size, ui.scale), in the safe area
            const ui::theme::Metrics &m = ui::theme::metrics();
            const float availW = m.x1 - m.x0, availH = m.y1 - m.y0;
            g.fs = ui::theme::metrics().body;
            // [sa] docs/UX_MENUS.md: row height, padding, help lines and width from ui.menu_fit (compact or roomy rows)
            const ui::menufit::Style fst = ui::menufit::style();
            const ui::menufit::Sizes fz = ui::menufit::sizes(fst);
            g.rowH = tm::rowHeight(std::round(g.fs * fz.row));
            g.subH = std::round(ui::theme::snap(g.fs * 0.78f) * 1.35f);
            g.pad = std::round(g.fs * fz.pad);
            g.w = ui::menufit::pageWidth(ui::menufit::trainerNeed().value(), ui::menufit::widthUnit(g.fs), touch, availW);
            g.headH = std::round(g.fs * fz.head);
            if (touch)
                g.headH = std::max(g.headH, std::round(tm::targetSize() + 8.0f));
            g.footH = std::round(g.fs * fz.foot);
            if (touch && ui::menufit::responsiveOn())
                g.footH = std::round(g.fs * 1.2f);
            // [uipolish2] a help line (two or three lines of text) under the list, as in the settings menu
            g.helpH = descriptionPanelShown() ? 0.0f : std::round(ui::theme::snap(g.fs * 0.84f) * 1.25f * static_cast<float>(fz.helpLines) + g.fs * 0.9f);
            g.x0 = m.x0 + availW * 0.025f;
            { // [sa] the page sits between the rail and the description panel
                const ui::unified::Plan pl = ui::unified::plan(g.fs, touch, g_nav.railFocus());
                g.x0 = pl.pageX0;
                g.w = pl.pageW;
            }
            g.y0 = std::max(m.y0 + availH * (touch ? 0.035f : 0.07f), vp->Pos.y + tm::topInset()); // below the touch top row
            const ui::menufit::Box sheet = ui::menufit::placeNow(g.fs); // [sa] an upright phone: a bottom sheet under the picture
            const bool bottom = sheet.place != ui::menufit::Place::Left, full = sheet.place == ui::menufit::Place::Full; // Full: the second screen, all of it
            if (bottom)
                g.y0 = sheet.y0;
            g.chipH = g_m->chipCount() > 0 ? (touch ? std::round(tm::targetSize() + 6.0f) : std::round(g.fs * 2.0f)) : 0.0f;
            const float room = (bottom ? sheet.y1 : m.y1 - availH * 0.035f) - g.y0 - g.headH - g.chipH - g.footH - g.helpH - g.pad * 0.5f;
            g.fit = std::max(1, static_cast<int>(room / g.rowH));
            if (!full)
                g.fit = std::min(g_m->chipCount() > 0 ? 9 : 12, g.fit);
            g.shown = bottom ? g.fit : std::min(g.fit, std::max(8, nRows));
            g.bodyH = g.rowH * static_cast<float>(g.shown) + g.pad * 0.5f;
            if (ui::menufit::responsiveOn() && (touch || full) && ui::menufit::rowsFirstOn())
            {
                ui::menufit::StackIn in;
                in.room = (bottom ? sheet.y1 : m.y1 - availH * 0.035f) - g.y0;
                in.headH = g.headH + g.chipH;
                in.footH = g.footH;
                in.rowH = g.rowH;
                in.pad = g.pad;
                in.helpWant = g.helpH;
                in.helpMin = std::min(g.helpH, ui::theme::lineAdvance(ui::theme::snap(g.fs * 0.84f)) + g.fs * 0.8f);
                in.rows = nRows;
                in.maxRows = g_m->chipCount() > 0 && !full ? 9 : 12;
                std::vector<float> heights;
                if (rows)
                    for (size_t i = 0; i < rows->size() && i < static_cast<size_t>(in.maxRows); ++i)
                        heights.push_back(rowHt((*rows)[i], g));
                const ui::menufit::Stack st = ui::menufit::stackRows(in, heights);
                g.helpH = st.helpH;
                g.shown = g.fit = st.shown;
                g.bodyH = st.h - in.headH - in.footH - st.helpH;
                if (full)
                    g.bodyH = std::max(g.bodyH, in.room - in.headH - in.footH - g.helpH);
            }
            if (full)
                g.bodyH = std::max(g.bodyH, room + g.pad * 0.5f);
            g.h = g.headH + g.chipH + g.bodyH + g.helpH + g.footH;
            g.by = g.y0 + g.headH + g.chipH + g.pad * 0.25f;
            return g;
        }

        // [sa] phone layout (SA_MENU_ROWS_FIRST, ui/help_card.h): the help well of the highlighted row. A help too long for it shows
        // the whole sentences that fit and "more"; a tap / click on the well (Tab or Triangle where the page does not use them for
        // its categories) opens the card with the whole text over the rows. Not with the help panel beside (it has the whole text).
        ui::helpcard::Block helpBlockOf(const PanelGeo &g, const std::string &help, bool tabKey)
        {
            const float hy = g.y0 + g.headH + g.chipH + g.bodyH;
            const ui::touchmenu::Rect well{g.x0 + g.pad * 0.35f, hy + g.pad * 0.15f, g.x0 + g.w - g.pad * 0.35f, hy + g.helpH - g.pad * 0.15f};
            const ui::touchmenu::Rect text{g.x0 + g.pad, hy + g.fs * 0.45f, g.x0 + g.w - g.pad, hy + g.helpH - g.fs * 0.35f};
            return ui::helpcard::fitBlock(help, ui::theme::snap(g.fs * 0.84f), g.fs, well, text, g.helpH > 0.0f && ui::menufit::rowsFirstOn(), tabKey);
        }
        // the help well of the level's highlighted row (none while the rail has the keys: sel -1)
        ui::helpcard::Block selHelpBlock(const Cursor &lv, const std::vector<Row> &rows, const PanelGeo &g)
        {
            const bool has = lv.sel >= 0 && lv.sel < static_cast<int>(rows.size());
            return helpBlockOf(g, has ? g_m->help(rows[static_cast<size_t>(lv.sel)]) : std::string(), g_m->chipCount() == 0);
        }
        ui::helpcard::Card helpCardOf(const PanelGeo &g, const std::string &help)
        {
            const float hy = g.y0 + g.headH + g.chipH + g.bodyH;
            return ui::helpcard::cardIn({g.x0 + g.pad * 0.35f, g.by, g.x0 + g.w - g.pad * 0.35f, hy + g.helpH - g.pad * 0.15f}, ui::theme::snap(g.fs * 0.84f), g.pad, help);
        }

        // [sa] a row as the touch rules see it (ui/menu_touch.h)
        // dup-ok: maps this menu's row type to touch kinds; settings_menu has its own row type
        ui::touchmenu::Kind rowKind(const Row &r)
        {
            using K = ui::touchmenu::Kind;
            switch (r.kind)
            {
            case Row::Sub: return K::Sub;
            case Row::Toggle: return r.open ? K::ToggleGo : K::Toggle;
            case Row::Adjust: return r.enter && r.tapApply ? K::ValueAction : K::Value;
            case Row::Info: return K::Info;
            case Row::Item: return r.item >= 0 || r.enter ? K::Action : K::Info;
            }
            return K::Info;
        }
        // the list's window on the screen and its rows' layout (ui/list_scroll.h, the same helper as the settings menu and the rail)
        ui::touchmenu::RowRects rowRectsIn(const Row &r, float ry, float h, const PanelGeo &g, bool sel);
        float labelX(const Row &r, const PanelGeo &g) { return g.x0 + g.pad + 2.0f + static_cast<float>(r.indent) * g.fs * 1.1f; }
        // [sa] a name from the player's files (a mod, a script, a place) is shown whole: it wraps where the controls begin (as
        // laid out for the selected row, so selecting changes no height) and the row grows
        float labelWidth(const Row &r, const PanelGeo &g)
        {
            return std::max(g.fs * 4.0f, rowRectsIn(r, 0.0f, g.rowH, g, true).labelRight - g.fs * 0.3f - labelX(r, g));
        }
        float wrapExtra(const std::string &s, float size, float width) // what the wrapped lines after the first add
        {
            return std::max(0.0f, std::round(ImGui::GetFont()->CalcTextSizeA(size, 1e9f, width, gt::tr(s).c_str()).y - size));
        }
        float nameExtra(const Row &r, const PanelGeo &g) { return r.longName ? wrapExtra(r.label, g.fs, labelWidth(r, g)) : 0.0f; }
        // a status mark's word in the menus' language; a long one is cut between letters (a translated word has letters of two bytes)
        std::string markText(const Row::Mark &mk)
        {
            return ui::achcard::sanitizeText(gt::tr(mk.text), 18);
        }
        // [sa] a whole second line wraps left of the status marks (they sit at the end of its first line): the same fit test as the drawing's
        float subWidth(const Row &r, const PanelGeo &g)
        {
            const float lx = labelX(r, g), labelRight = rowRectsIn(r, 0.0f, g.rowH, g, true).labelRight;
            float mx = std::min(g.x0 + g.w - g.pad * 0.6f - g.pad * 0.9f, labelRight);
            const float mfs = ui::theme::snap(g.fs * 0.66f);
            for (size_t mi = r.marks.size(); mi-- > 0;)
            {
                const std::string mt = markText(r.marks[mi]);
                const float bw = ImGui::GetFont()->CalcTextSizeA(mfs, 1e9f, 0.0f, mt.c_str()).x + mfs * 0.9f;
                if (mx - bw < lx + g.fs * 6.0f)
                    break;
                mx -= bw + mfs * 0.4f;
            }
            return std::max(g.fs * 4.0f, mx - g.fs * 0.3f - lx);
        }
        float subExtra(const Row &r, const PanelGeo &g)
        {
            return r.wholeSub && !r.sub.empty() ? wrapExtra(r.sub, ui::theme::snap(g.fs * 0.82f), subWidth(r, g)) : 0.0f;
        }
        float rowHt(const Row &r, const PanelGeo &g) { return g.rowH + (r.sub.empty() ? 0.0f : g.subH) + nameExtra(r, g) + subExtra(r, g); }
        // dup-ok: lays out this menu's rows; settings_menu lays out its own row type
        const ui::list::Layout &rowLayout(const PanelGeo &g, const std::vector<Row> &rows)
        {
            static ui::list::Layout l;
            bool tall = false;
            for (const Row &r : rows)
                tall = tall || rowHt(r, g) != g.rowH;
            if (!tall)
            {
                l.uniform(static_cast<int>(rows.size()), g.rowH);
                return l;
            }
            l.clear();
            for (const Row &r : rows)
                l.add(rowHt(r, g));
            return l;
        }
        ui::touchmenu::RowRects rowRectsIn(const Row &r, float ry, float h, const PanelGeo &g, bool sel)
        {
            namespace tm = ui::touchmenu;
            const bool touch = tm::touchMode();
            const tm::Kind k = rowKind(r);
            ImFont *font = ImGui::GetFont();
            float vw = 0.0f;
            if (!r.value.empty())
                vw = font->CalcTextSizeA(ui::theme::snap(k == tm::Kind::Value || k == tm::Kind::ValueAction ? g.fs : g.fs * 0.84f), 1e9f, 0.0f, gt::tr(r.value).c_str()).x;
            if (k == tm::Kind::Value || k == tm::Kind::ValueAction)
                vw = std::max(vw, g.fs * 3.0f); // the arrows stay put while the number grows
            return tm::layoutRow(k, g.x0 + g.pad * 0.35f, ry, g.x0 + g.w - g.pad * 1.0f, ry + h - 2.0f, g.fs, tm::targetSize(), vw, touch || sel,
                                 touch && sel && (k == tm::Kind::Action || k == tm::Kind::ValueAction));
        }
        // dup-ok: rects of this menu's rows; settings_menu has its own row type
        ui::touchmenu::RowRects rowRects(const Row &r, float ry, const PanelGeo &g, bool sel) { return rowRectsIn(r, ry, rowHt(r, g), g, sel); }

        std::vector<ui::prompts::Item> footerHints()
        {
            return ui::prompts::items(g_m->chipCount() > 0 && g_m->chipsLeaveArrows() ? ui::prompts::modsTabFooter() : ui::prompts::trainerFooter(g_m->chipCount() > 0));
        }

        // [sa] docs/UX_MENUS.md: the page's content width for the fitted panel (ui.menu_fit): the widest row with its controls at the
        // size it is drawn, and the header's title with its buttons; kept per page (ui::menufit::Need)
        void noteNeed(const std::vector<Row> &rows, const Cursor &lv)
        {
            ui::menufit::Need &need = ui::menufit::trainerNeed();
            need.begin(g_nav.tab() + g_m->pageKey());
            PanelGeo g = panelGeo(lv, static_cast<int>(rows.size()), &rows);
            g.x0 = 0.0f;
            g.w = 100000.0f; // the controls sit at the right: their room is what is left of the label
            ImFont *font = ImGui::GetFont();
            for (const Row &r : rows)
            {
                const ui::touchmenu::RowRects rr = rowRects(r, 0.0f, g, true);
                const float controls = g.w - (rr.labelRight - g.fs * 0.3f);
                need.add(g.pad + 2.0f + font->CalcTextSizeA(g.fs, 1e9f, 0.0f, gt::tr(r.label).c_str()).x + controls + g.fs * 0.3f);
            }
            if (g_m->chipCount() > 0 && g_m->chipsFitPage()) // [sa] the garage's few chips fit in the page (the long lists' chips scroll sideways)
            {
                const float cfs = ui::theme::snap(g.fs * 0.84f);
                float cw = g.pad * 2.0f;
                for (int c = 0; c < g_m->chipCount(); ++c)
                    cw += std::max(font->CalcTextSizeA(cfs, 1e9f, 0.0f, gt::trs(g_m->chipName(c)).c_str()).x + g.fs * 0.9f,
                                    ui::touchmenu::touchMode() ? ui::touchmenu::targetSize() : 0.0f) + g.fs * 0.35f;
                need.add(cw);
            }
            if (ui::menufit::fitFullOn()) // [sa] ui_audit 2026-11-29: the footer's hints on one line beside the counter (desktop garage lost "Backspace back")
            {
                const float sm = ui::theme::snap(g.fs * 0.84f);
                const float hints = ui::prompts::rowWidth(footerHints(), sm);
                const std::string cnt = std::to_string(rows.size()) + " / " + std::to_string(rows.size());
                if (hints > 0.0f)
                    need.add(g.pad * 2.0f + hints + g.fs + font->CalcTextSizeA(sm, 1e9f, 0.0f, cnt.c_str()).x + sm * 0.5f);
            }
            const int ti = ui::unified::tabIndex(g_nav.tab());
            const std::string title = ui::theme::capitals(gt::tr(ti >= 0 ? ui::unified::tabs()[static_cast<size_t>(ti)].title : std::string("TRAINER")));
            need.add(font->CalcTextSizeA(ui::theme::snap(g.fs * 1.3f), 1e9f, 0.0f, title.c_str()).x + g.headH * 4.0f + g.fs * 1.4f);
        }

        // dup-ok: draws the tab menu panel; the debug overlay draws its own panel
        void drawPanel(const std::vector<Row> &rows, const Cursor &lv, int total, bool pageOnly)
        {
            namespace tm = ui::touchmenu;
            (void)pageOnly;
            ImDrawList *dl = ImGui::GetForegroundDrawList();
            ImFont *font = ImGui::GetFont();
            const PanelGeo g = panelGeo(lv, static_cast<int>(rows.size()), &rows);
            const float fs = g.fs, rowH = g.rowH, pad = g.pad, w = g.w, headH = g.headH, x0 = g.x0, y0 = g.y0;
            const int shown = g.shown;
            const float bodyH = g.bodyH;
            // category chips (vehicle / ped / weapon lists)
            const bool chipped = g_m->chipCount() > 0;
            const int chip = chipped ? g_m->chip() : 0;
            const float chipH = g.chipH;
            const float extraH = chipH;
            const float h = g.h;
            const float a = g_panelAlpha;
            // [uipolish] the shared look (ui/theme.h): the same panel, header, rows and help as the settings menu
            const ui::theme::Palette &P = ui::theme::palette();
            const ImU32 amber = P.accent, ink = P.onAccent, text = P.text, dim = P.dim;
            const float sm = ui::theme::snap(fs * 0.84f), tfs = ui::theme::snap(fs * 1.3f);
            auto tyOf = [&](float cy, float size) { return cy - (font->GetFontBaked(size)->Ascent - size * 0.36f); };

            ui::theme::panel(dl, x0, y0, x0 + w, y0 + h, headH, std::max(0.4f, a + 0.06f));
            // header: back / close buttons, title, breadcrumb below
            tm::Rect backR, closeR;
            tm::headerButtons(x0, y0, x0 + w, headH - 3.0f, g_m->depth() > 1 || narrowToRail(), amber, backR, closeR);
            const float hx = backR.empty() ? x0 + pad : backR.x1 + fs * 0.45f, hr = tm::headerTextRight(closeR) - fs * 0.35f;
            const float titleCy = y0 + headH * 0.36f, crumbCy = y0 + headH * 0.72f;
            std::string headTitle = "TRAINER";
            {
                const int ti = ui::unified::tabIndex(g_nav.tab());
                if (ti >= 0)
                    headTitle = ui::unified::tabs()[static_cast<size_t>(ti)].title;
                headTitle = ui::theme::capitals(gt::tr(headTitle));
            }
            ui::theme::bold(dl, tfs, hx, tyOf(titleCy, tfs), amber, headTitle.c_str());
            std::string crumb;
            if (g_m->depth() == 1)
            {
                const int ti = ui::unified::tabIndex(g_nav.tab());
                crumb = ti >= 0 ? gt::tr(ui::unified::tabs()[static_cast<size_t>(ti)].group) : std::string();
            }
            else
                crumb = g_m->path();
            {
                // the end of a long breadcrumb (the page you are on) stays in view: whole steps go first; one too long alone is cut at its end
                const float room = hr - hx;
                const auto tooWide = [&] { return font->CalcTextSizeA(sm, 1e9f, 0.0f, crumb.c_str()).x > room; };
                const std::string step = "  \xE2\x80\xBA  ", dots = "\xE2\x80\xA6"; // U+203A, as path() joins them; U+2026
                for (size_t cut = crumb.find(step); cut != std::string::npos && tooWide(); cut = crumb.find(step, dots.size() + step.size()))
                    crumb = dots + crumb.substr(cut);
                if (crumb.rfind(dots, 0) == 0 && tooWide())
                    crumb.erase(0, dots.size() + step.size());
                dl->PushClipRect(ImVec2(hx, y0), ImVec2(hr, y0 + headH), true);
                dl->AddText(font, sm, ImVec2(hx, tyOf(crumbCy, sm)), text, ui::theme::ellipsize(crumb, sm, room).c_str());
                dl->PopClipRect();
            }

            g_chipHits.clear();
            g_chipRegion = {};
            if (chipped)
            {
                // chips: All, then the categories; scrolled so the chosen one is visible
                float &scrollX = g_chipOff;
                const float cfs = sm, chH = std::max(fs * 1.5f, chipH - fs * 0.5f), cgap = fs * 0.35f, innerW = w - pad * 2.0f;
                const int nChips = g_m->chipCount();
                std::vector<float> cx(static_cast<size_t>(nChips) + 1, 0.0f), cw(static_cast<size_t>(nChips), 0.0f);
                float run = 0.0f;
                for (int c = 0; c < nChips; ++c)
                {
                    cw[static_cast<size_t>(c)] = std::max(font->CalcTextSizeA(cfs, 1e9f, 0.0f, gt::trs(g_m->chipName(c)).c_str()).x + fs * 0.9f,
                                                          tm::touchMode() ? tm::targetSize() : 0.0f);
                    cx[static_cast<size_t>(c)] = run;
                    run += cw[static_cast<size_t>(c)] + cgap;
                }
                const float total = run - cgap;
                const float selL = cx[static_cast<size_t>(chip)], selR = selL + cw[static_cast<size_t>(chip)];
                g_chipContentW = total;
                g_chipViewW = innerW;
                g_chipRegion = {x0, y0 + headH, x0 + w, y0 + headH + chipH}; // a drag that begins here scrolls the chips sideways
                if (chip != g_chipLast) // the chosen chip comes into view when it changes; a drag scrolls freely
                {
                    g_chipLast = chip;
                    ui::list::ensureVisibleX(selL, selR, total, innerW, scrollX);
                }
                scrollX = std::clamp(scrollX, 0.0f, std::max(0.0f, total - innerW));
                const float cy = y0 + headH + (chipH - chH) * 0.5f + 1.0f;
                dl->PushClipRect(ImVec2(x0 + pad, y0 + headH), ImVec2(x0 + w - pad, y0 + headH + chipH), true);
                for (int c = 0; c < nChips; ++c)
                {
                    const float l = x0 + pad + cx[static_cast<size_t>(c)] - scrollX, r2 = l + cw[static_cast<size_t>(c)];
                    if (r2 < x0 + pad || l > x0 + w - pad)
                        continue;
                    g_chipHits.push_back({tm::Rect{std::max(l, x0 + pad), y0 + headH, std::min(r2, x0 + w - pad), y0 + headH + chipH}, c});
                    const bool on = c == chip;
                    if (on)
                        dl->AddRectFilled(ImVec2(l, cy), ImVec2(r2, cy + chH), amber, chH * 0.5f);
                    else
                    {
                        dl->AddRectFilled(ImVec2(l, cy), ImVec2(r2, cy + chH), P.control, chH * 0.5f);
                    }
                    const float tw = font->CalcTextSizeA(cfs, 1e9f, 0.0f, gt::trs(g_m->chipName(c)).c_str()).x;
                    dl->AddText(font, cfs, ImVec2(l + (r2 - l - tw) * 0.5f, tyOf(cy + chH * 0.5f, cfs)), on ? ink : text,
                                gt::trs(g_m->chipName(c)).c_str());
                }
                dl->PopClipRect();
                if (scrollX > 0.5f) // more chips off the left / right edge
                    dl->AddText(font, fs, ImVec2(x0 + 3.0f, cy + (chH - fs) * 0.5f), amber, "<");
                if (scrollX < total - innerW - 0.5f)
                    dl->AddText(font, fs, ImVec2(x0 + w - fs * 0.7f, cy + (chH - fs) * 0.5f), amber, ">");
            }

            // rows
            const float by = g.by;
            float scrollPx = lv.scroll;
            const ui::list::ListView lview(panelWindow(g), rowLayout(g, rows), scrollPx);
            int vFirst = 0, vLast = -1;
            lview.visible(vFirst, vLast);
            const int top = lview.firstIndex();
            dl->PushClipRect(ImVec2(x0, by), ImVec2(x0 + w, panelWindow(g).y1), true); // rows slide under the edges
            for (int idx = vFirst; idx <= vLast && idx >= 0; ++idx)
            {
                const Row &r = rows[static_cast<size_t>(idx)];
                const float ry = lview.itemTop(idx);
                const bool sel = idx == lv.sel;
                const float rx1 = x0 + w - pad * 0.6f;
                const float rh = rowHt(r, g); // [sa] a two-line row (the Mods tab) is taller
                if (sel)
                    ui::theme::selected(dl, x0 + pad * 0.35f, ry, rx1, ry + rh - 2.0f);
                else if (idx + 1 < static_cast<int>(rows.size()) && idx + 1 != lv.sel)
                    ui::theme::separator(dl, x0 + pad, rx1 - pad * 0.3f, ry + rh - 1.0f);
                const float ty = tyOf(ry + (rowH - 2.0f) * 0.5f, fs);
                if (r.stripe >= 0) // the state colour on the row's left edge
                {
                    const ImU32 sc = r.stripe == 1 ? P.accent : r.stripe == 2 ? P.green : r.stripe == 3 ? P.gold : r.stripe == 4 ? P.red : r.stripe == 5 ? rgba(110, 160, 235) : r.stripe == 6 ? rgba(170, 140, 230) : P.faint;
                    const float sx = x0 + pad * 0.35f + 1.0f;
                    dl->AddRectFilled(ImVec2(sx, ry + 3.0f), ImVec2(sx + std::max(3.0f, fs * 0.2f), ry + rh - 5.0f), sc);
                }
                // right side: switch / arrows and value / chevron / Go (ui/menu_touch.h, shared with the settings menu)
                const tm::RowRects rr = rowRects(r, ry, g, sel);
                tm::drawControls(rr, rowKind(r), r.value.c_str(), r.on, sel, !r.enabled, amber, text, fs);
                const float right = rr.labelRight - fs * 0.3f;
                const float lx = x0 + pad + 2.0f + static_cast<float>(r.indent) * fs * 1.1f;
                // the label: a name from the player's files wraps, a menu word ends where the controls begin
                const ImU32 labelCol = r.kind == Row::Info || !r.enabled ? dim : (sel ? P.textSel : text);
                const float extra = nameExtra(r, g);
                if (r.longName)
                    dl->AddText(font, fs, ImVec2(lx, ty), labelCol, gt::tr(r.label).c_str(), nullptr, labelWidth(r, g));
                else
                    ui::theme::text(dl, fs, lx, ty, std::max(x0 + pad + 20.0f, right), labelCol, r.label);
                if (!r.sub.empty())
                {
                    // the second line: status marks at its end (pills), the category / description line cut with "..." before them
                    const float sfs = ui::theme::snap(fs * 0.82f), sty = tyOf(ry + extra + rowH - 2.0f + g.subH * 0.5f - fs * 0.05f, sfs);
                    float mx = std::min(rx1 - pad * 0.9f, rowRectsIn(r, 0.0f, g.rowH, g, true).labelRight); // left of the switch / value (laid out as for the selected row, as subWidth() does: selecting moves nothing)
                    for (size_t mi = r.marks.size(); mi-- > 0;)
                    {
                        const Row::Mark &mk = r.marks[mi];
                        const ImU32 mc = mk.tone == 1 ? P.accent : mk.tone == 2 ? P.green : mk.tone == 3 ? P.gold : mk.tone == 4 ? P.red : mk.tone == 5 ? rgba(110, 160, 235) : mk.tone == 6 ? rgba(170, 140, 230) : P.faint;
                        const float mfs = ui::theme::snap(fs * 0.66f);
                        const std::string mt = markText(mk);
                        const float tw = font->CalcTextSizeA(mfs, 1e9f, 0.0f, mt.c_str()).x, bw = tw + mfs * 0.9f, bh = mfs * 1.35f;
                        if (mx - bw < lx + fs * 6.0f)
                            break; // no room: the rest of the marks are in the description panel
                        const float bcy = ry + extra + rowH - 2.0f + g.subH * 0.5f - fs * 0.05f;
                        dl->AddRectFilled(ImVec2(mx - bw, bcy - bh * 0.5f), ImVec2(mx, bcy + bh * 0.5f), ui::theme::withAlpha(mc, 0.22f), bh * 0.5f);
                        dl->AddText(font, mfs, ImVec2(mx - bw + mfs * 0.45f, tyOf(bcy, mfs)), mc, mt.c_str());
                        mx -= bw + mfs * 0.4f;
                    }
                    // a description is cut with "..." on purpose (the whole text is in the description panel); names are not
                    if (r.wholeSub)
                        dl->AddText(font, sfs, ImVec2(lx, sty), dim, gt::tr(r.sub).c_str(), nullptr, subWidth(r, g));
                    else
                    {
                        const std::string subCut = ui::theme::ellipsize(r.sub, sfs, std::max(20.0f, mx - fs * 0.3f - lx));
                        dl->AddText(font, sfs, ImVec2(lx, sty), dim, subCut.c_str()); // ellipsize looked the text up
                    }
                }
            }
            dl->PopClipRect();
            if (rows.empty())
                dl->AddText(font, fs, ImVec2(x0 + pad, by + rowH * 0.2f), dim, gt::tr("nothing here").c_str());
            {
                const ImGuiViewport *vp = ImGui::GetMainViewport();
                const float W = std::max(1.0f, vp->Size.x), H = std::max(1.0f, vp->Size.y);
                g_panelInfo = fmt<256>(" sel=%d", lv.sel) + fmt<256>(" touch=%d n=%d shown=%d top=%d x0=%.4f w=%.4f by=%.4f rowh=%.4f head=%.4f,%.4f", tm::touchMode() ? 1 : 0,
                                  static_cast<int>(rows.size()), shown, top, (x0 - vp->Pos.x) / W, w / W, (by - vp->Pos.y) / H, rowH / H,
                                  (y0 - vp->Pos.y) / H, headH / H);
                {
                    const ui::menufit::Box pb = ui::menufit::placeNow(fs); // [sa] docs/UX_MENUS.md: where the page went (tools/menu_ux_live.py)
                    const ui::menufit::Screen ps = ui::menufit::screenNow();
                    g_panelInfo += fmt<256>(" place=%s fs=%.1f y0=%.4f pic1=%.4f fit=%d", ui::menufit::placeName(pb.place), fs, (y0 - vp->Pos.y) / H,
                                            (ps.picY1 - vp->Pos.y) / H, static_cast<int>(ui::menufit::style()));
                }
                if (lv.sel >= vFirst && lv.sel <= vLast && lv.sel < static_cast<int>(rows.size()))
                {
                    const Row &r = rows[static_cast<size_t>(lv.sel)];
                    const tm::RowRects rr = rowRects(r, lview.itemTop(lv.sel), g, true);
                    auto cx = [&](const tm::Rect &q) { return q.empty() ? -1.0f : (q.cx() - vp->Pos.x) / W; };
                    g_panelInfo += fmt<256>(" sel_y=%.4f left=%.4f right=%.4f switch=%.4f go=%.4f label=%.4f on=%d value=%s row=%s|",
                                       (rr.row.cy() - vp->Pos.y) / H, cx(rr.left), cx(rr.right), cx(rr.sw), cx(rr.go), (x0 + pad * 2.0f - vp->Pos.x) / W,
                                       r.on ? 1 : 0, r.value.empty() ? "-" : gt::plainText(r.value).c_str(), gt::plainText(r.label).c_str());
                }
                {
                    // [sa] the help well (ui/help_card.h): cut or whole, the card open, its place (tests tap it)
                    const ui::helpcard::Block hb = selHelpBlock(lv, rows, g);
                    g_panelInfo += fmt<256>(" helpcut=%d helpcard=%d helpwell=%.4f,%.4f,%.4f,%.4f", hb.cut ? 1 : 0, g_helpCard.open && hb.cut ? 1 : 0,
                                            (hb.well.x0 - vp->Pos.x) / W, (hb.well.y0 - vp->Pos.y) / H, (hb.well.x1 - vp->Pos.x) / W, (hb.well.y1 - vp->Pos.y) / H);
                }
                std::string vis = " |rows|"; // the visible rows' labels, last (they hold spaces)
                for (int i = std::max(0, vFirst); i <= vLast && i < static_cast<int>(rows.size()); ++i)
                    vis += gt::plainText(rows[static_cast<size_t>(i)].label) + "|";
                g_panelInfo += vis;
            }
            // scroll thumb
            {
                float tf = 0.0f, ts = 0.0f, tt = 0.0f;
                lview.thumb(tf, ts, tt);
                ui::theme::scrollbar(dl, x0 + w - pad * 0.25f, by + pad * 0.1f, by + bodyH - pad * 0.6f, tf, ts, tt, tm::barWidth(pad));
            }
            // [uipolish2] the help line for the highlighted row, in a well of its own (as in the settings menu)
            const float hy = y0 + headH + extraH + bodyH;
            std::string helpLine, helpTitle;
            if (lv.sel >= 0 && lv.sel < static_cast<int>(rows.size()))
            {
                const Row &hr2 = rows[static_cast<size_t>(lv.sel)];
                helpLine = g_m->help(hr2);
                helpTitle = hr2.label;
            }
            const ui::helpcard::Block hblk = helpBlockOf(g, helpLine, !chipped); // [sa] cut: "more" and the card (ui/help_card.h)
            if (g.helpH > 0.0f)
            {
                dl->AddRectFilled(ImVec2(x0 + pad * 0.35f, hy + pad * 0.15f), ImVec2(x0 + w - pad * 0.35f, hy + g.helpH - pad * 0.15f),
                                  ui::theme::withAlpha(P.surface, 0.9f), fs * 0.3f);
                ui::helpcard::drawBlock(dl, hblk, sm, P.help);
            }
            if (g_helpCard.open && hblk.cut && g_helpCard.of == helpLine) // [sa] the card over the rows: the row's name, the whole help
                ui::helpcard::drawCard(dl, helpCardOf(g, helpLine), g_helpCard, sm, pad, fs, helpTitle, helpLine);
            g_panelHelp = gt::plainText(helpLine);
            // and the longer card beside (below) the panel: the row's whole name, the text, the page it is on
            // footer: key hints and the page counter
            const float fy = y0 + headH + extraH + bodyH + g.helpH;
            g_m->placed({rows, x0, y0, w, h, fs, a});
            ui::theme::separator(dl, x0 + pad, x0 + w - pad, fy);
            // [sa] the button prompts of the device in use (ui/prompts.h): circled symbols on a pad, key caps, tap wording on touch
            const std::vector<ui::prompts::Item> hintItems = footerHints();
            char cnt[32];
            const int off = total > 0 ? g_m->firstRow() : 0; // the Model id / Ammo (and Ammo set) rows are not list entries
            std::snprintf(cnt, sizeof cnt, "%d / %d", total - off > 0 ? std::max(0, lv.sel + 1 - off) : 0, total - off);
            const float fcy = fy + g.footH * 0.5f;
            const ImVec2 cs = font->CalcTextSizeA(sm, 1e9f, 0.0f, cnt);
            // [sa] ui_audit 2026-11-29: too long for one line: down to 80 % before the last hint is left out
            const float hsz = ui::menufit::fitFullOn() ? ui::prompts::fitSize(hintItems, sm, w - pad * 2.0f - cs.x - fs) : sm;
            ui::prompts::draw(dl, x0 + pad, fcy, x0 + w - pad - cs.x - fs, hsz, hintItems, dim, 1);
            dl->AddText(font, sm, ImVec2(x0 + w - pad - cs.x, tyOf(fcy, sm)), P.accentHi, cnt);
        }

        // ---- [sa] the unified menu's shell: rail, description panel ----
        ui::unified::Widget widgetOf(const Row &r)
        {
            using W = ui::unified::Widget;
            switch (r.kind)
            {
            case Row::Sub: return W::Page;
            case Row::Toggle: return W::Toggle;
            case Row::Adjust: return W::Value;
            case Row::Info: return W::Info;
            case Row::Item: return r.item >= 0 ? W::List : W::Action;
            }
            return W::Action;
        }
        std::vector<ui::prompts::Item> keyHints() { return ui::prompts::items(ui::prompts::trainerKeys(platform::keyName(settings::value("controls.trainer_key")))); }
        struct Shell
        {
            ui::unified::Plan plan;
            ui::unified::RailGeo rail;
            PanelGeo page;
            std::string info;
        };
        Shell shellGeo(const Cursor &lv, int n, const std::vector<Row> *rows = nullptr)
        {
            Shell s;
            s.page = panelGeo(lv, n, rows);
            s.plan = ui::unified::plan(s.page.fs, ui::touchmenu::touchMode(), g_nav.railFocus());
            const std::vector<int> vis = ui::unified::visibleTabs();
            int selVis = 0;
            for (size_t i = 0; i < vis.size(); ++i)
                if (ui::unified::tabs()[static_cast<size_t>(vis[i])].id == g_nav.tab())
                    selVis = static_cast<int>(i);
            s.rail = ui::unified::railGeo(s.plan, s.page.y0, s.page.h, s.page.fs, g_railOff);
            if (g_nav.tab() != g_railTab || s.page.fs != g_railFs) // another tab, or a new Menu size: the tab comes into view
            {
                g_railTab = g_nav.tab();
                g_railFs = s.page.fs;
                ui::unified::railFollow(s.rail, selVis);
            }
            g_railOff = s.rail.off; // clamped (and followed)
            return s;
        }
        // the three panels: rail (left), page (drawPanel, middle), description (right). `shown`: the level drawn (its selection hidden
        // while the rail has the keys).
        void drawShell(const std::vector<Row> &rows, const Cursor &lv, int total)
        {
            noteNeed(rows, lv); // [sa] the fitted width, before the plan uses it
            const Shell sh = shellGeo(lv, total, &rows);
            const bool railFocus = g_nav.railFocus();
            if (sh.plan.showRail)
                ui::unified::drawRail(sh.rail, g_nav, railFocus, sh.page.fs, g_panelAlpha);
            if (sh.plan.showPage)
            {
                Cursor shown = lv;
                if (railFocus)
                    shown.sel = -1;
                drawPanel(rows, shown, total, false);
            }
            g_shellInfo = ui::unified::describePlan(sh.plan, sh.rail);
            if (sh.plan.showHelp)
            {
                std::string title, value, body;
                const int ti = ui::unified::tabIndex(g_nav.tab());
                if (railFocus || lv.sel < 0 || lv.sel >= static_cast<int>(rows.size()))
                {
                    title = ti >= 0 ? ui::unified::tabs()[static_cast<size_t>(ti)].title : "";
                    body = ti >= 0 ? ui::unified::tabs()[static_cast<size_t>(ti)].help : "";
                }
                else
                {
                    const Row &r = rows[static_cast<size_t>(lv.sel)];
                    title = r.label;
                    value = r.value;
                    body = g_m->help(r);
                }
                ui::unified::drawHelp(sh.plan, sh.page.y0, sh.page.h, sh.page.fs, title, value, body, keyHints(), g_panelAlpha);
                g_shellInfo += " help=" + gt::plainText(title) + "|" + gt::plainText(body).substr(0, 60);
            }
        }
        // A tap on the rail (or a tap on the page while the rail has the focus). true: the tap was used.
        bool railPointer(Cursor *lv, int n, const std::vector<Row> &rows)
        {
            if (!g_gesture.tapped())
                return false;
            const Shell sh = shellGeo(*lv, n, &rows);
            const float tx = g_gesture.downX(), ty = g_gesture.downY();
            if (sh.plan.showRail)
            {
                bool closeHit = false;
                const int ti = ui::unified::railHit(sh.rail, tx, ty, &closeHit);
                if (closeHit)
                {
                    g_m->close();
                    return true;
                }
                if (ti >= 0)
                {
                    const ui::unified::Tab &t = ui::unified::tabs()[static_cast<size_t>(ti)];
                    g_nav.select(t.id);
                    if (t.kind == ui::unified::TabKind::Link)
                        g_m->link(t.id);
                    else
                        g_nav.focusContent();
                    g_gesture.stopFling();
                    return true;
                }
            }
            if (g_nav.railFocus() && sh.plan.showPage && tx >= sh.page.x0 && tx < sh.page.x0 + sh.page.w && ty >= sh.page.y0 && ty < sh.page.y0 + sh.page.h)
                g_nav.focusContent(); // the tap goes on to the page
            return false;
        }
        // The rail has the keys: Up / Down change the tab, Enter / Right / Cross enter it, Backspace / Circle close the menu.
        void railKeys()
        {
            if (g_keys.repeat2(platform::KEY_DOWN, kPadDown))
                g_nav.step(+1);
            if (g_keys.repeat2(platform::KEY_UP, kPadUp))
                g_nav.step(-1);
            if (g_keys.edge(platform::KEY_PAGE_DOWN) || g_keys.edge(platform::KEY_WHEEL_DOWN))
                g_nav.step(+1);
            if (g_keys.edge(platform::KEY_PAGE_UP) || g_keys.edge(platform::KEY_WHEEL_UP))
                g_nav.step(-1);
            if (g_keys.edge2(platform::KEY_ENTER, kPadSouth) || g_keys.edge(platform::KEY_KP_ENTER) || g_keys.edge2(platform::KEY_RIGHT, kPadRight))
            {
                const int ti = ui::unified::tabIndex(g_nav.tab());
                if (ti >= 0 && ui::unified::tabs()[static_cast<size_t>(ti)].kind == ui::unified::TabKind::Link)
                    g_m->link(g_nav.tab());
                else
                    g_nav.focusContent();
            }
            if (g_keys.edge2(platform::KEY_BACKSPACE, kPadEast) || g_keys.edge(platform::KEY_ESCAPE) || ui::overlay::keys().back || ui::overlay::keys().esc)
                g_m->close(); // [sa] back from the tab list = out of the menu
        }

        // One line in the log per drag of a finger over the page: what it did, and which menu keys count as held (a report of a list
        // that does not scroll)
        void noteDrag(const ui::touchmenu::Pointer &p, const ui::list::ListView &view)
        {
            static bool dragging = false;
            static float from = 0.0f;
            static int lines = 0;
            const bool now = g_gesture.dragging();
            if (now && !dragging)
                from = view.offset();
            if (!now && dragging && p.touch && lines < 30)
            {
                ++lines;
                std::string held;
                for (int k = 1; k < 512; ++k)
                    if (g_keys.now[k])
                        held += " " + std::to_string(k);
                std::fprintf(stderr, "[menu] drag in %s from %.0f,%.0f: list %.0f px in %.0f, at %.0f before, %.0f now; keys held:%s\n", g_nav.tab().c_str(),
                             g_gesture.downX(), g_gesture.downY(), view.contentH(), view.viewH(), from, view.offset(), held.empty() ? " none" : held.c_str());
            }
            dragging = now;
        }

        // [sa] A finger or the mouse on the panel (ui/menu_touch.h): a drag scrolls, a tap selects; only a row's arrows / switch
        // change it; an action row runs on a second tap or its Go button, a page opens with one tap. The header has back and
        // close buttons, the chips change the category. The mouse only while it is free (not captured for aiming).
        void pointerFrame(Cursor *&lv, std::vector<Row> &rows, int &n)
        {
            namespace tm = ui::touchmenu;
            tm::Pointer p = tm::pointer();
            if (!p.touch && platform::mouseCaptured())
                p = tm::Pointer{false, false, false, 0.0f, 0.0f, 0.0f, p.t};
            tm::feed(g_gesture, p);
            // [sa] the page as the finger saw it: a tap on the page while the rail has the focus gives the page the focus (railPointer),
            // and the layout then changes (the rail goes, the page moves left). The tap is judged on the old layout, else a first tap on
            // the page's X or a row lands on nothing.
            const PanelGeo g = panelGeo(*lv, n, &rows);
            const bool backShown = g_m->depth() > 1 || narrowToRail();
            if (railPointer(lv, n, rows)) // [sa] a tap on the rail changes the tab
                return;
            auto inPanel = [&](float x, float y) { return x >= g.x0 && x < g.x0 + g.w && y >= g.y0 && y < g.y0 + g.h; };
            auto rowAt = [&](float x, float y) {
                if (!inPanel(x, y) || y < g.by || y >= panelWindow(g).y1)
                    return -1;
                const int i = ui::list::ListView(panelWindow(g), rowLayout(g, rows), lv->scroll).itemAt(x, y);
                return i < n ? i : -1;
            };
            {
                // every scrollable area follows a drag that began on it, by pixels: the rail, the category chips, the list
                {
                    const Shell sh = shellGeo(*lv, n, &rows);
                    if (sh.plan.showRail)
                        ui::unified::railView(sh.rail, g_railOff).drag(g_gesture, sh.rail.list);
                }
                ui::list::dragX(g_gesture, g_chipRegion, g_chipContentW, g_chipViewW, g_chipOff);
                ui::list::ListView lview(panelWindow(g), rowLayout(g, rows), lv->scroll);
                if (g_helpCard.open) // [sa] the help card: a drag / the wheel scrolls its text, the rows under it stay
                {
                    const bool has = lv->sel >= 0 && lv->sel < n;
                    ui::helpcard::scrollCard(helpCardOf(g, has ? g_m->help(rows[static_cast<size_t>(lv->sel)]) : std::string()), g_helpCard, g_gesture,
                                             inPanel(p.x, p.y) ? p.wheel : 0.0f, ui::theme::snap(g.fs * 0.84f));
                }
                else if (tm::touchMode() && lview.dragBar(g_gesture, g.pad, 1.0f, tm::barGrip(g.pad))) // a finger pulls the bar
                    g_follow = g_follow && !g_gesture.dragging();
                else if (lview.drag(g_gesture, tm::Rect{g.x0, g.by, g.x0 + g.w, g.y0 + g.h}))
                    g_follow = false;
                noteDrag(p, lview);
                g_gesture.discardScroll();
                lv->top = lview.firstIndex();
            }
            if (!p.touch && p.moved && !g_gesture.dragging() && !g_helpCard.open) // the mouse's hover selects
                if (const int h = rowAt(p.x, p.y); h >= 0 && !rows[static_cast<size_t>(h)].heading)
                    lv->sel = h;
            if (!g_gesture.tapped())
                return;
            const float tx = g_gesture.downX(), ty = g_gesture.downY();
            if (!inPanel(tx, ty))
                return;
            if (ty < g.y0 + g.headH)
            {
                tm::Rect backR, closeR;
                tm::headerRects(g.x0, g.y0, g.x0 + g.w, g.headH - 3.0f, backShown, backR, closeR);
                if (closeR.contains(tx, ty))
                    g_m->close();
                else if (backR.contains(tx, ty) && g_m->depth() > 1)
                    g_m->pop();
                else if (backR.contains(tx, ty) && narrowToRail())
                    g_nav.focusRail();
                return;
            }
            if (ty < g.y0 + g.headH + g.chipH)
            {
                for (const auto &c : g_chipHits)
                    if (g_m->chipCount() > 0 && c.first.contains(tx, ty))
                    {
                        g_m->chooseChip(c.second);
                        lv->top = 0;
                        lv->scroll = 0.0f;
                        g_follow = true;
                        g_m->rows(rows);
                        n = static_cast<int>(rows.size());
                        lv->sel = g_m->rowAfterChip(rows), lv->rowLabel.clear();
                    }
                return;
            }
            if (ui::helpcard::onTap(g_helpCard, selHelpBlock(*lv, rows, g), tx, ty)) // [sa] closes the card / opens it on a cut help
                return;
            const int h = rowAt(tx, ty);
            if (h < 0 || rows[static_cast<size_t>(h)].heading)
                return;
            const Row r = rows[static_cast<size_t>(h)]; // a copy: running it may rebuild the rows
            const bool wasSel = h == lv->sel;
            const tm::Kind kind = rowKind(r);
            const tm::Do d = tm::decide(kind, tm::hit(rowRects(r, ui::list::ListView(panelWindow(g), rowLayout(g, rows), lv->scroll).itemTop(h), g, wasSel), kind, tx, ty), wasSel);
            lv->sel = h;
            switch (d)
            {
            case tm::Do::Left:
                if (r.left)
                    r.left();
                break;
            case tm::Do::Right:
                if (r.right)
                    r.right();
                break;
            case tm::Do::Toggle:
                if (r.enter)
                    r.enter();
                else if (r.right)
                    r.right();
                break;
            case tm::Do::Activate:
                if (r.item >= 0)
                    g_m->pick(r);
                else if (r.open)
                    r.open();
                else if (r.enter)
                    r.enter();
                g_follow = true;
                break;
            default: break;
            }
            g_gesture.stopFling();
            lv = &g_m->cursor(); // a page may have been opened
        }
    }

    void KeyTracker::begin(unsigned pad)
    {
        t = sa_clock::nowSeconds();
        for (int k = 0; k < 512; ++k)
        {
            prev[k] = now[k];
            now[k] = k >= kPadUp ? ((pad >> (k - kPadUp)) & 1u) != 0 : platform::keyDown(k) || ps2control::keyDown(k);
        }
        applyNumpad(); // [sa] the keypad is the arrow keys (ui/key_repeat.h)
        for (int k = 0; k < 512; ++k)
            if (now[k] && !prev[k])
            {
                since[k] = t;
                nextRepeat[k] = t + 0.38;
            }
    }
    // dup-ok: this menu's key edge reader; overlay_exit has its own
    KeyTracker &keys() { return g_keys; }
    ui::unified::Nav &nav() { return g_nav; }
    void setAlpha(float alpha) { g_panelAlpha = alpha; }
    const std::string &shellInfo() { return g_shellInfo; }
    const std::string &panelInfo() { return g_panelInfo; }
    const std::string &panelHelp() { return g_panelHelp; }

    // dup-ok: this menu's close flag; overlay_exit has its own
    void closed()
    {
        g_helpCard.open = false;
        g_nav.close();
    }
    void reset(Model &m)
    {
        m.reset();
        g_navGen = g_nav.generation();
    }
    // dup-ok: this menu follows the pointer; the phone build one follows a build log
    void follow(Model &m)
    {
        const bool open = m.isOpen();
        if (open && !g_wasOpen)
        {
            ui::overlay::swallow(); // [exit] the press that opened it is not its close
            reset(m);
            g_gesture.reset();
            g_follow = true;
            g_railTab.clear(); // the rail shows the tab again
        }
        if (open && g_navGen != g_nav.generation()) // another tab: its first page
        {
            reset(m);
            g_gesture.reset();
            g_follow = true;
        }
        g_wasOpen = open;
    }

    void followSelection() { g_follow = true; }

    void frame(Model &m)
    {
        g_m = &m;
        std::vector<Row> rows;
        m.rows(rows);
        Cursor *lv = &m.cursor();
        int n = static_cast<int>(rows.size());
        keepRow(*lv, rows);
        // the list follows the selection unless a drag scrolled it (g_follow); vr: the rows that fit on the screen
        auto clampSel = [&] {
            lv->sel = n ? std::clamp(lv->sel, 0, n - 1) : 0;
            lv->sel = landOn(rows, lv->sel, +1);
            const PanelGeo pg = panelGeo(*lv, n, &rows);
            if (pg.fs != g_pageFs) // Menu size changed (live): the pixel position means something else now
            {
                g_pageFs = pg.fs;
                g_follow = true;
            }
            ui::list::ListView lview(panelWindow(pg), rowLayout(pg, rows), lv->scroll);
            if (g_follow)
                lview.ensureVisible(lv->sel);
            lview.clamp();
            lv->top = lview.firstIndex();
        };
        {
            // any navigation key brings the selection back into view: as it goes down, not while it is held. (A trigger or a stick that
            // a phone reports as held for good would pull the list back in every frame, and no finger could scroll it.)
            static const int kNav[] = {platform::KEY_DOWN, platform::KEY_UP, platform::KEY_WHEEL_DOWN, platform::KEY_WHEEL_UP, platform::KEY_PAGE_DOWN,
                                       platform::KEY_PAGE_UP, platform::KEY_LEFT, platform::KEY_RIGHT, platform::KEY_TAB, platform::KEY_ENTER,
                                       platform::KEY_BACKSPACE, kPadUp, kPadDown, kPadLeft, kPadRight, kPadSouth, kPadEast, kPadL1, kPadR1, kPadL2, kPadR2, kPadSelect};
            for (int k : kNav)
                if (g_keys.edge(k))
                    g_follow = true;
        }
        clampSel();
        // [exit] Start (a pad's, or the touch controls' pause button in a menu) closes the whole menu from any page
        if (g_keys.edge(kPadStart) || ui::overlay::keys().start)
        {
            g_m->close();
            ui::overlay::closed();
            return;
        }
        // [sa] pad navigation (ui/pad_nav_core.h): L1 / R1 = the previous / next tab from anywhere (the first row of the new page), Select = the
        // tab list; ui.pad_nav off keeps L1 / R1 for the categories
        if (ui::padnav::navOn())
        {
            const int tabDir = (g_keys.edge(kPadR1) ? 1 : 0) - (g_keys.edge(kPadL1) ? 1 : 0);
            if (tabDir != 0 || (g_keys.edge(kPadSelect) && !g_nav.railFocus()))
            {
                if (tabDir != 0)
                {
                    const bool wasRail = g_nav.railFocus();
                    g_nav.step(tabDir);
                    if (!wasRail)
                        g_nav.focusContent();
                }
                else
                    g_nav.focusRail();
                g_helpCard.open = false;
                reset(*g_m);
                g_follow = true;
                lv = &g_m->cursor();
                g_m->rows(rows);
                n = static_cast<int>(rows.size());
                clampSel();
                drawShell(rows, *lv, n);
                return;
            }
        }
        if (g_nav.railFocus()) // [sa] the tab list has the keys
        {
            g_helpCard.open = false;
            railKeys();
            pointerFrame(lv, rows, n);
            if (!g_m->isOpen())
                return;
            if (g_navGen != g_nav.generation()) // another tab: its first page
            {
                reset(*g_m);
                g_follow = true;
            }
            lv = &g_m->cursor();
            g_m->rows(rows);
            n = static_cast<int>(rows.size());
            clampSel();
            drawShell(rows, *lv, n);
            return;
        }

        {
            // [sa] the help card (ui/help_card.h): Tab / Triangle, where the page does not use them for its categories
            const bool chipped = m.chipCount() > 0;
            const bool kHelp = (!chipped && g_keys.edge(platform::KEY_TAB)) || (!(chipped && m.chipsLeaveArrows()) && g_keys.edge(kPadNorth));
            ui::helpcard::onKey(g_helpCard, selHelpBlock(*lv, rows, panelGeo(*lv, n, &rows)), kHelp);
        }
        const bool helpWasOpen = g_helpCard.open; // Back closes the card first
        const bool dnKey = g_keys.repeat2(platform::KEY_DOWN, kPadDown), upKey = g_keys.repeat2(platform::KEY_UP, kPadUp);
        if (dnKey || upKey) // held: each repeated step takes the list along, also after a finger scrolled it away
            g_follow = true;
        if (helpWasOpen)
        {
            // [sa] the open help card scrolls on every input: Up / Down / D-pad, PgUp / PgDn, the right stick (the wheel and a drag: pointerFrame)
            const float step = ui::theme::bodySize(1.0f) * 1.3f;
            g_helpCard.scroll = std::max(0.0f, g_helpCard.scroll + (dnKey ? step : 0.0f) - (upKey ? step : 0.0f));
            if (g_keys.edge(platform::KEY_PAGE_DOWN))
                g_helpCard.scroll += step * 6.0f;
            if (g_keys.edge(platform::KEY_PAGE_UP))
                g_helpCard.scroll = std::max(0.0f, g_helpCard.scroll - step * 6.0f);
            if (platform::gamepadConnected())
                g_helpCard.scroll = std::max(0.0f, g_helpCard.scroll + platform::gamepadAxis(platform::AXIS_RIGHT_Y) * step * 0.4f);
        }
        if (dnKey && n && !helpWasOpen)
            lv->sel = landOn(rows, lv->sel + 1 >= n ? 0 : lv->sel + 1, +1);
        if (upKey && n && !helpWasOpen)
            lv->sel = landOn(rows, lv->sel <= 0 ? n - 1 : lv->sel - 1, -1);
        if (g_keys.edge(platform::KEY_WHEEL_DOWN) && n && !helpWasOpen) // the mouse wheel scrolls the list (no wrap; the help card: its text)
            lv->sel = landOn(rows, std::min(n - 1, lv->sel + 1), +1);
        if (g_keys.edge(platform::KEY_WHEEL_UP) && n && !helpWasOpen)
            lv->sel = landOn(rows, std::max(0, lv->sel - 1), -1);
        const int vr = panelGeo(*lv, n, &rows).fit;
        const bool padPages = ui::padnav::navOn() && m.chipCount() == 0; // [sa] L2 / R2 page the list where the page has no category chips
        if ((g_keys.edge(platform::KEY_PAGE_DOWN) || (padPages && g_keys.edge(kPadR2))) && n && !helpWasOpen)
            lv->sel = landOn(rows, std::min(n - 1, lv->sel + vr), +1);
        if ((g_keys.edge(platform::KEY_PAGE_UP) || (padPages && g_keys.edge(kPadL2))) && n && !helpWasOpen)
            lv->sel = landOn(rows, std::max(0, lv->sel - vr), -1);
        clampSel();
        const bool chipped = m.chipCount() > 0;
        const bool kLeft = g_keys.repeat2(platform::KEY_LEFT, kPadLeft), kRight = g_keys.repeat2(platform::KEY_RIGHT, kPadRight);
        const bool padNav = ui::padnav::navOn();
        const bool l1 = padNav ? g_keys.edge(kPadL2) : g_keys.edge(kPadL1), r1 = padNav ? g_keys.edge(kPadR2) : g_keys.edge(kPadR1); // [sa] L2 / R2 change the category; L1 / R1 switch the tab
        // lists with chips: Left / Right, Tab / Shift+Tab and L1 / R1 change the category from any row (an empty list too), except
        // that Left / Right adjust the number on the Model id / Ammo row (Tab, L1 and R1 still work there)
        if (chipped)
        {
            const bool onNumber = n && lv->sel < n && (rows[static_cast<size_t>(lv->sel)].left || rows[static_cast<size_t>(lv->sel)].right);
            const bool shift = g_keys.now[platform::KEY_LEFT_SHIFT] || g_keys.now[platform::KEY_RIGHT_SHIFT];
            const bool tab = g_keys.edge(platform::KEY_TAB);
            int chipStep = 0;
            // [sa] the Mods tab: Left / Right still switch the mod under the cursor (or go back to the tab list); the category is
            // Triangle / T (Shift+T: back), as on the Mod Bay card page, and also Tab / Shift+Tab and L1 / R1
            const bool modChips = m.chipsLeaveArrows();
            const bool tKey = modChips && g_keys.edge(platform::KEY_T), tri = modChips && g_keys.edge(kPadNorth);
            if (l1 || (tab && shift) || (tKey && shift) || (!modChips && kLeft && !onNumber))
                chipStep = -1;
            if (r1 || (tab && !shift) || (tKey && !shift) || tri || (!modChips && kRight && !onNumber))
                chipStep = 1;
            if (chipStep)
            {
                m.chooseChip(m.chip() + chipStep);
                lv->top = 0;
                lv->scroll = 0.0f;
                g_m->rows(rows);
                n = static_cast<int>(rows.size());
                lv->sel = g_m->rowAfterChip(rows), lv->rowLabel.clear();
                g_follow = true;
                clampSel();
            }
        }
        if (n && lv->sel < n)
        {
            const Row &r = rows[static_cast<size_t>(lv->sel)];
            if (kLeft && r.left)
                r.left();
            if (kRight && r.right)
                r.right();
        }
        if (n && lv->sel < n)
        {
            const Row &r = rows[static_cast<size_t>(lv->sel)];
            if (g_keys.edge2(platform::KEY_ENTER, kPadSouth) || g_keys.edge(platform::KEY_KP_ENTER))
            {
                if (r.item >= 0)
                    g_m->pick(r);
                else if (r.open)
                    r.open();
                else if (r.enter)
                    r.enter();
            }
        }
        pointerFrame(lv, rows, n);
        // [sa] Left / D-pad left on a tab's first page with nothing to adjust: back to the tab list (one key, no Backspace needed)
        if (g_m->isOpen() && g_m->depth() == 1 && (!chipped || m.chipsLeaveArrows()) && kLeft && !(n && lv->sel < n && rows[static_cast<size_t>(lv->sel)].left))
            g_nav.focusRail();
        else if (g_m->isOpen() && (g_keys.edge2(platform::KEY_BACKSPACE, kPadEast) || ui::overlay::keys().back || g_keys.edge(platform::KEY_ESCAPE) || ui::overlay::keys().esc))
        {
            if (helpWasOpen && g_helpCard.open)
                g_helpCard.open = false; // [sa] the help card first
            else if (g_m->depth() > 1)
                g_m->pop();
            else
                g_nav.focusRail(); // [sa] from a tab's first page: the tab list
        }
        if (!g_m->isOpen())
            return;
        lv = &g_m->cursor(); // a submenu may have been pushed / popped
        g_m->rows(rows);
        n = static_cast<int>(rows.size());
        keepRow(*lv, rows);
        clampSel();
        drawShell(rows, *lv, n);
    }
    namespace
    {
        // the row a text names: -1 none; headings never
        int findRow(const std::vector<Row> &rows, const std::string &text)
        {
            const std::string want = sa_util::lower(text);
            int part = -1;
            for (size_t i = 0; i < rows.size(); ++i)
            {
                if (rows[i].heading)
                    continue;
                const std::string have = sa_util::lower(rows[i].label);
                if (have == want)
                    return static_cast<int>(i);
                if (part < 0 && have.find(want) != std::string::npos)
                    part = static_cast<int>(i);
            }
            return part;
        }
        char kindLetter(const Row &r)
        {
            switch (r.kind)
            {
            case Row::Sub: return 'S';
            case Row::Toggle: return 'T';
            case Row::Adjust: return 'A';
            case Row::Info: return 'N';
            default: return 'I';
            }
        }
        std::string menuStateText(Model &m)
        {
            if (!m.isOpen())
                return "ok open=0";
            std::vector<Row> rows;
            m.rows(rows);
            const Cursor &c = m.cursor();
            const bool has = c.sel >= 0 && c.sel < static_cast<int>(rows.size());
            const Row *r = has ? &rows[static_cast<size_t>(c.sel)] : nullptr;
            return "ok open=1 tab=" + g_nav.tab() + " depth=" + std::to_string(m.depth()) + " path=" + m.path() + " sel=" + std::to_string(c.sel) + "/" +
                   std::to_string(rows.size()) + " row=" + (r ? r->label : std::string("-")) + " kind=" + (r ? std::string(1, kindLetter(*r)) : "-") +
                   " enabled=" + (r && r->enabled ? "1" : "0") + " rail=" + (g_nav.railFocus() ? "1" : "0");
        }
    }

    std::string runControlVerb(Model &m, const std::string &args)
    {
        const size_t sp = args.find(' ');
        const std::string verb = args.substr(0, sp);
        std::string rest = sp == std::string::npos ? "" : args.substr(sp + 1);
        while (!rest.empty() && rest.front() == ' ')
            rest.erase(rest.begin());
        while (!rest.empty() && std::isspace(static_cast<unsigned char>(rest.back())))
            rest.pop_back();
        if (verb.empty() || verb == "state")
            return menuStateText(m);
        if (verb == "open")
        {
            const std::string tab = rest.empty() ? g_nav.lastPageTab() : rest;
            const int at = ui::unified::tabIndex(tab);
            if (at < 0 || ui::unified::tabs()[static_cast<size_t>(at)].kind != ui::unified::TabKind::Page)
                return "error no page tab " + tab;
            g_nav.openAt(tab, false);
            follow(m); // its first page, now
            return menuStateText(m);
        }
        if (!m.isOpen())
            return "error the menu is closed (trainer open [TAB])";
        if (verb == "close")
        {
            m.close();
            return "ok";
        }
        if (verb == "back")
        {
            if (m.depth() > 1)
                m.pop();
            return "ok depth=" + std::to_string(m.depth());
        }
        std::vector<Row> rows;
        m.rows(rows);
        if (verb == "rows")
        {
            std::string out = "ok " + std::to_string(rows.size()) + " " + m.path();
            for (size_t i = 0; i < rows.size(); ++i)
            {
                const Row &r = rows[i];
                std::string flags;
                flags += static_cast<int>(i) == m.cursor().sel ? "s" : "";
                flags += r.heading ? "h" : "";
                flags += r.enabled ? "" : "d";
                flags += r.on ? "o" : "";
                out += "\x1e" + std::to_string(i) + "\t" + std::string(1, r.heading ? 'H' : kindLetter(r)) + "\t" + r.label + "\t" + r.value + "\t" + flags;
            }
            return out;
        }
        if (verb == "select" || verb == "pick")
        {
            const int at = findRow(rows, rest);
            if (at < 0)
                return "error no row " + rest;
            m.cursor().sel = at;
            g_follow = true;
            if (verb == "select")
                return menuStateText(m);
            const Row r = rows[static_cast<size_t>(at)]; // a copy: running it may rebuild the rows
            if (r.item >= 0)
                m.pick(r);
            else if (r.open)
                r.open();
            else if (r.enter)
                r.enter();
            else
                return "error that row does nothing: " + r.label;
            return std::string("ok picked=") + r.label + (r.enabled ? "" : " (dimmed: it only says why)") + " depth=" + std::to_string(m.depth()) +
                   " open=" + (m.isOpen() ? "1" : "0");
        }
        return "error usage: trainer state|open [TAB]|rows|select TEXT|pick TEXT|back|close";
    }
}
