// See unified_menu.h.
#include "ui/unified_menu.h"

#include "ui/gametext.h"
#include "ui/menu_fit.h" // [sa] fitted width, bottom sheet, help panel switch (docs/UX_MENUS.md)
#include "platform/platform.h"
#include "settings/settings.h"
#include "ui/prompts.h"
#include "ui/theme.h"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace ui::unified
{
    namespace
    {
        namespace tm = ui::touchmenu;
        float tyOf(float cy, float size)
        {
            ImFont *font = ImGui::GetFont();
            return cy - (font->GetFontBaked(size)->Ascent - size * 0.36f);
        }
    } // namespace

    Plan plan(float fs, bool touch, bool railFocus)
    {
        const theme::Metrics &m = theme::metrics();
        const float availW = m.x1 - m.x0;
        Plan p;
        p.layout = layoutFor(availW, fs);
        const float gap = std::round(fs * 0.5f);
        // [sa] docs/UX_MENUS.md: as wide as the page's rows (ui.menu_fit), Classic keeps the fixed 24 / 27 fs
        const float pageW = menufit::pageWidth(menufit::trainerNeed().value(), menufit::widthUnit(fs), touch, availW);
        const menufit::Box sheet = menufit::placeNow(fs);
        const float touchRail = std::round(fs * 12.5f);
        if ((sheet.place == menufit::Place::Full || sheet.place == menufit::Place::Wide) && (!compactPages() || railFocus) && sheet.x1 - sheet.x0 >= touchRail + gap + fs * 22.0f)
        {
            // the second screen, wide enough for both: the rail, and the page in all the rest
            p.layout = Layout::Medium;
            p.showHelp = false;
            p.railX0 = sheet.x0;
            p.railW = touchRail;
            p.pageX0 = sheet.x0 + touchRail + gap;
            p.pageW = sheet.x1 - p.pageX0;
            return p;
        }
        if (sheet.place != menufit::Place::Left)
        {
            // [sa] an upright phone: the rail and the page are one bottom sheet under the picture (the rail OR the page, as Narrow)
            p.layout = Layout::Narrow;
            p.showHelp = false;
            p.showRail = railFocus;
            p.showPage = !railFocus;
            p.pageX0 = p.railX0 = sheet.x0;
            p.pageW = p.railW = sheet.x1 - sheet.x0;
            return p;
        }
        const float railW = std::round(fs * (touch ? 12.5f : 11.0f));
        const float helpW = std::round(fs * 17.0f);
        const float x = m.x0 + availW * 0.025f;
        if (p.layout == Layout::Narrow)
        {
            p.showHelp = false;
            p.showRail = railFocus;
            p.showPage = !railFocus;
            p.pageX0 = p.railX0 = x;
            p.pageW = p.railW = pageW;
            return p;
        }
        p.railX0 = x;
        p.railW = railW;
        if (compactPages() && !railFocus) // [sa] inside a page: no rail, the page starts at the left edge
        {
            p.showRail = false;
            p.pageX0 = x;
            p.pageW = pageW;
            p.helpX0 = p.pageX0 + p.pageW + gap;
            p.helpW = std::min(helpW, std::max(0.0f, m.x1 - availW * 0.02f - p.helpX0));
            p.showHelp = p.helpW >= fs * 10.0f && menufit::helpPanelOn(); // [sa] ABOUT: ui.help_panel (default off)
            return p;
        }
        p.pageX0 = x + railW + gap;
        p.pageW = std::min(pageW, availW * 0.95f - railW - gap);
        p.showHelp = p.layout == Layout::Full;
        p.helpX0 = p.pageX0 + p.pageW + gap;
        p.helpW = std::min(helpW, std::max(0.0f, m.x1 - availW * 0.02f - p.helpX0));
        if (p.helpW < fs * 8.0f || !menufit::helpPanelOn()) // [sa] ABOUT: ui.help_panel (default off)
            p.showHelp = false;
        return p;
    }

    RailGeo railGeo(const Plan &p, float y0, float pageH, float fs, float off)
    {
        const theme::Metrics &m = theme::metrics();
        RailGeo g{};
        g.x0 = p.railX0;
        g.y0 = y0;
        g.w = p.railW;
        g.headH = std::round(fs * 2.9f);
        if (tm::touchMode())
            g.headH = std::max(g.headH, std::round(tm::targetSize() + 8.0f));
        g.rowH = tm::rowHeight(std::round(fs * 1.75f));
        g.secH = std::round(fs * 1.25f);
        // [sa] docs/UX_MENUS.md: alone on the screen (no page beside it with its own X) the rail gets the close button (SA_MENU_RAIL_X=0: not)
        g.closeBtn = p.layout == Layout::Narrow && p.showRail && !p.showPage && menufit::railCloseOn();
        const std::vector<int> vis = visibleTabs();
        std::string last;
        for (int i : vis) // the content: a heading where the group changes, then the tab's row
        {
            const Tab &t = tabs()[static_cast<size_t>(i)];
            if (t.group != last)
            {
                g.layout.add(g.secH);
                g.tabOfItem.push_back(-1);
                last = t.group;
            }
            g.itemOfVisible.push_back(g.layout.add(g.rowH));
            g.tabOfItem.push_back(i);
        }
        const float pad = std::round(fs * 0.4f);
        const float room = m.y1 - (m.y1 - m.y0) * 0.035f - y0 - g.headH - pad;
        const float need = g.layout.total();
        const float listH = std::min(need, std::max(room, g.rowH)); // does not fit: the tabs scroll inside the window
        g.h = std::max(g.headH + listH + pad, pageH);
        g.h = std::min(g.h, std::max(g.headH + listH + pad, room + g.headH + pad));
        g.listY = y0 + g.headH;
        g.list = {g.x0, g.listY, g.x0 + g.w, g.listY + std::max(listH, g.h - g.headH - pad)};
        if (g.list.y1 - g.list.y0 > need)
            g.list.y1 = g.list.y0 + need; // short list: the window is as tall as the tabs
        g.off = off;
        list::ListView(g.list, g.layout, g.off).clamp();
        // the tab slots in view, for "menu state" and the tests
        g.first = 0;
        g.shown = g.tabs = static_cast<int>(vis.size());
        if (g.layout.size() > 0)
        {
            int f = 0, l = -1;
            list::ListView(g.list, g.layout, g.off).visible(f, l);
            int a = -1, b = -1;
            for (int vi = 0; vi < static_cast<int>(vis.size()); ++vi)
            {
                const int item = g.itemOfVisible[static_cast<size_t>(vi)];
                if (item >= f && item <= l)
                {
                    if (a < 0)
                        a = vi;
                    b = vi;
                }
            }
            if (a >= 0)
                g.first = a, g.shown = b - a + 1;
        }
        return g;
    }

    list::ListView railView(const RailGeo &g, float &off) { return list::ListView(g.list, g.layout, off); }

    void railFollow(RailGeo &g, int selectedVisible)
    {
        if (selectedVisible < 0 || selectedVisible >= static_cast<int>(g.itemOfVisible.size()))
            return;
        const int item = g.itemOfVisible[static_cast<size_t>(selectedVisible)];
        const int first = item > 0 && g.tabOfItem[static_cast<size_t>(item - 1)] < 0 ? item - 1 : item; // its heading comes along
        list::ListView(g.list, g.layout, g.off).ensureVisible(first, item);
    }

    void drawRail(const RailGeo &g, const Nav &nav, bool focus, float fs, float alpha)
    {
        ImDrawList *dl = ImGui::GetForegroundDrawList();
        ImFont *font = ImGui::GetFont();
        const theme::Palette &P = theme::palette();
        const float bs = fs;
        const float sm = theme::snap(bs * 0.84f), tfs = theme::snap(bs * 1.3f);
        theme::panel(dl, g.x0, g.y0, g.x0 + g.w, g.y0 + g.h, g.headH, std::max(0.4f, alpha + 0.06f));
        tm::Rect backR, closeR; // the page's header has the close button; the rail leaves its corner free unless it is alone
        float textRight = g.x0 + g.w - 4.0f;
        if (g.closeBtn)
        {
            tm::headerButtons(g.x0, g.y0, g.x0 + g.w, g.headH - 3.0f, false, P.accent, backR, closeR);
            textRight = tm::headerTextRight(closeR);
        }
        else
        {
            tm::headerRects(g.x0, g.y0, g.x0 + g.w, g.headH - 3.0f, false, backR, closeR);
            closeR.x0 = closeR.x1 = g.x0 + g.w - 4.0f;
        }
        const float pad = std::round(bs * 0.8f);
        theme::bold(dl, tfs, g.x0 + pad, tyOf(g.y0 + g.headH * 0.36f, tfs), P.accent, "TRAINER");
        if (prompts::device() == prompts::Device::Keyboard) // function keys only where there are keys
            theme::text(dl, sm, g.x0 + pad, tyOf(g.y0 + g.headH * 0.72f, sm), textRight - bs * 0.3f, P.dim, platform::keyName(settings::value("controls.trainer_key")));
        float off = g.off;
        const list::ListView lv(g.list, g.layout, off);
        int f = 0, l = -1;
        lv.visible(f, l);
        dl->PushClipRect(ImVec2(g.list.x0, g.list.y0), ImVec2(g.list.x1, g.list.y1), true); // tabs slide under the header and the foot
        for (int item = f; item <= l && item >= 0; ++item)
        {
            const float y = lv.itemTop(item);
            const int ti = g.tabOfItem[static_cast<size_t>(item)];
            if (ti < 0)
            {
                const std::string &grp = tabs()[static_cast<size_t>(g.tabOfItem[static_cast<size_t>(item + 1)])].group;
                theme::section(dl, g.x0 + pad, g.x0 + g.w - pad, y, y + g.secH, grp);
                continue;
            }
            const Tab &t = tabs()[static_cast<size_t>(ti)];
            const bool sel = t.id == nav.tab();
            const float x1 = g.x0 + g.w - pad * 0.5f;
            if (sel && focus)
                theme::selected(dl, g.x0 + pad * 0.35f, y, x1, y + g.rowH - 2.0f);
            else if (sel)
            {
                dl->AddRectFilled(ImVec2(g.x0 + pad * 0.35f, y), ImVec2(x1, y + g.rowH - 2.0f), theme::withAlpha(P.accent, 0.16f), bs * 0.3f);
                dl->AddRectFilled(ImVec2(g.x0 + pad * 0.35f, y + 3.0f), ImVec2(g.x0 + pad * 0.35f + std::max(2.0f, bs * 0.18f), y + g.rowH - 5.0f), P.accent, 2.0f);
            }
            const float ty = tyOf(y + (g.rowH - 2.0f) * 0.5f, bs);
            float tx1 = x1 - pad * 0.3f;
            if (!t.key.empty() && prompts::device() == prompts::Device::Keyboard)
            {
                const float kw = font->CalcTextSizeA(sm, 1e9f, 0.0f, t.key.c_str()).x;
                dl->AddText(font, sm, ImVec2(tx1 - kw, tyOf(y + (g.rowH - 2.0f) * 0.5f, sm)), P.faint, t.key.c_str());
                tx1 -= kw + bs * 0.4f;
            }
            theme::text(dl, bs, g.x0 + pad + 2.0f, ty, tx1, sel ? (focus ? P.textSel : P.text) : P.dim, t.title);
        }
        dl->PopClipRect();
        if (lv.scrolls()) // where the list is
        {
            float tf = 0.0f, ts = 0.0f, tt = 0.0f;
            lv.thumb(tf, ts, tt);
            theme::scrollbar(dl, g.x0 + g.w - pad * 0.25f, g.list.y0 + 2.0f, g.list.y1 - 2.0f, tf, ts, tt);
        }
    }

    int railHit(const RailGeo &g, float x, float y, bool *closeHit)
    {
        if (closeHit)
            *closeHit = false;
        if (x < g.x0 || x >= g.x0 + g.w || y < g.y0 || y >= g.y0 + g.h)
            return -1;
        if (y < g.y0 + g.headH)
        {
            if (g.closeBtn && closeHit)
            {
                tm::Rect backR, closeR;
                tm::headerRects(g.x0, g.y0, g.x0 + g.w, g.headH - 3.0f, false, backR, closeR);
                *closeHit = closeR.contains(x, y);
            }
            return -1;
        }
        float off = g.off;
        const int item = list::ListView(g.list, g.layout, off).itemAt(x, y);
        return item >= 0 ? g.tabOfItem[static_cast<size_t>(item)] : -1; // -1 on a section heading too
    }

    void drawHelp(const Plan &p, float y0, float h, float fs, const std::string &title, const std::string &value, const std::string &body,
                  const std::vector<prompts::Item> &keys, float alpha)
    {
        ImDrawList *dl = ImGui::GetForegroundDrawList();
        ImFont *font = ImGui::GetFont();
        const theme::Metrics &m = theme::metrics();
        const theme::Palette &P = theme::palette();
        const float sm = theme::snap(fs * 0.84f), tfs = theme::snap(fs * 1.15f);
        const float x0 = p.helpX0, w = p.helpW, pad = std::round(fs * 0.8f), headH = std::round(fs * 2.9f);
        const float keysW = w - pad * 2.0f;
        const float keysH = keys.empty() ? 0.0f : prompts::linesHeight(prompts::lineCount(keys, sm, keysW), sm);
        const float bodyFs = theme::snap(fs * 0.92f);
        const float wrapW = std::max(1.0f, w - pad * 2.0f);
        const float titleH = title.empty() ? tfs * 1.2f : font->CalcTextSizeA(tfs, 1e9f, wrapW, gametext::tr(title).c_str()).y;
        const float titleStep = titleH + tfs * 0.35f;
        const float headerUsed = headH + fs * 0.5f + titleStep + (value.empty() ? 0.0f : sm * 1.6f);
        const float footerUsed = pad + keysH + (keys.empty() ? 0.0f : fs * 0.5f);
        const float needBodyH = body.empty() ? 0.0f : font->CalcTextSizeA(bodyFs, 1e9f, wrapW, gametext::tr(body).c_str()).y;
        const float maxH = std::max(h, m.y1 - (m.y1 - m.y0) * 0.035f - y0);
        h = std::min(maxH, std::max(h, headerUsed + needBodyH + footerUsed + fs * 0.3f));
        theme::panel(dl, x0, y0, x0 + w, y0 + h, headH, std::max(0.4f, alpha + 0.06f));
        theme::bold(dl, theme::snap(fs * 1.3f), x0 + pad, tyOf(y0 + headH * 0.36f, theme::snap(fs * 1.3f)), P.accent, "ABOUT");
        theme::text(dl, sm, x0 + pad, tyOf(y0 + headH * 0.72f, sm), x0 + w - pad, P.dim, "what the selected entry does");
        float y = y0 + headH + fs * 0.5f;
        if (!title.empty())
            theme::wrapped(dl, tfs, x0 + pad, y, x0 + w - pad, y + titleH + 2.0f, P.textSel, title);
        y += titleStep;
        if (!value.empty())
        {
            theme::text(dl, sm, x0 + pad, y, x0 + w - pad, P.accentHi, value);
            y += sm * 1.6f;
        }
        const float bodyBottom = y0 + h - footerUsed;
        if (bodyBottom > y + sm * 2.0f)
            theme::wrapped(dl, bodyFs, x0 + pad, y, x0 + w - pad, bodyBottom, P.text, body);
        if (!keys.empty())
        {
            const float ky = y0 + h - pad - keysH;
            theme::separator(dl, x0 + pad, x0 + w - pad, ky - fs * 0.3f);
            prompts::draw(dl, x0 + pad, ky + sm * 0.75f, x0 + w - pad, sm, keys, P.help, 0);
        }
    }

    std::string describePlan(const Plan &p, const RailGeo &g)
    {
        const ImGuiViewport *vp = ImGui::GetMainViewport();
        const float W = std::max(1.0f, vp->Size.x), H = std::max(1.0f, vp->Size.y);
        char b[360];
        std::snprintf(b, sizeof b, " layout=%s rail=%d,%.4f,%.4f page=%d,%.4f,%.4f help=%d,%.4f,%.4f railrow=%.4f railsec=%.4f railtop=%.4f railfirst=%d railshown=%d railtabs=%d",
                      p.layout == Layout::Full ? "full" : p.layout == Layout::Medium ? "medium" : "narrow", p.showRail ? 1 : 0,
                      (p.railX0 - vp->Pos.x) / W, p.railW / W, p.showPage ? 1 : 0, (p.pageX0 - vp->Pos.x) / W, p.pageW / W, p.showHelp ? 1 : 0,
                      (p.helpX0 - vp->Pos.x) / W, p.helpW / W, g.rowH / H, g.secH / H, (g.listY - vp->Pos.y) / H, g.first, g.shown, g.tabs);
        return b;
    }
}
