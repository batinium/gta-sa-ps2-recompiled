// [sa] See row_page.h.
#include "ui/row_page.h"

#include "platform/platform.h"
#include "runtime/ps2_control.h"
#include "ui/gametext.h"
#include "ui/list_scroll.h"
#include "ui/menu_fit.h"
#include "ui/menu_host.h" // returnToTab: the game's F5 menu
#include "ui/overlay_exit.h"
#include "ui/pad_nav.h"
#include "ui/settings_menu.h"
#include "ui/text_form.h"
#include "ui/theme.h"
#include "util/str.h"
#include "util/strfmt.h"

#include <algorithm>
#include <cfloat>
#include <cstdlib>

namespace ui::rowpage
{
    namespace
    {
        namespace tm = ui::touchmenu;
        namespace th = ui::theme;

        bool pickable(const Row &r) { return r.kind != Row::Heading; }
        // the next row in that direction that is not a heading
        int moved(const std::vector<Row> &rows, int from, int d)
        {
            for (int k = from + d; k >= 0 && k < static_cast<int>(rows.size()); k += d)
                if (pickable(rows[static_cast<size_t>(k)]))
                    return k;
            return from;
        }
    }

    void Page::show(bool fromSettingsMenu)
    {
        if (fromSettingsMenu)
            ui::closeSettingsMenu();
        m_fromMenu = fromSettingsMenu;
        m_backTab.clear();
        m_open = true;
    }
    void Page::showFromTab(const std::string &tab)
    {
        m_fromMenu = false;
        m_backTab = tab;
        m_open = true;
    }
    void Page::leave()
    {
        if (!m_open.exchange(false))
            return;
        m_wasOpen = false;
        m_notice.clear();
        ui::overlay::closed();
        if (m_fromMenu)
            ui::openSettingsMenu("");
        else if (!m_backTab.empty())
            ui::host::returnToTab(m_backTab);
        m_fromMenu = false;
        m_backTab.clear();
        std::lock_guard<std::mutex> l(m_stateMu);
        m_state = m_places = "closed";
    }

    void Page::install(Extra extra)
    {
        ui::overlay::declare({m_name, [this] { return m_open.load(); }, [this] { m_cmdOpen = 1; }, [this] { m_cmdOpen = 2; }, nullptr});
        ps2control::addCommand(m_command, [this, extra](const std::string &args, ps2control::Reply reply) {
            std::string verb, rest;
            sa_util::splitVerb(args, verb, rest);
            if (verb == "open" || verb == "close")
                return m_cmdOpen = verb == "open" ? 1 : 2, reply("ok");
            if (verb == "sel")
                return m_cmdSel = std::atoi(rest.c_str()), reply("ok");
            if (verb == "go" || verb == "left" || verb == "right" || verb == "back")
                return m_cmdGo = verb == "go" ? 1 : verb == "left" ? 2 : verb == "right" ? 3 : 4, reply("ok");
            if (extra && extra(verb, rest, reply))
                return;
            std::lock_guard<std::mutex> l(m_stateMu);
            reply("ok " + (verb == "places" ? m_places : m_state));
        });
    }

    void Page::draw(const std::function<Content(bool)> &make)
    {
        if (const int c = m_cmdOpen.exchange(0); c == 1 && !m_open.load())
            m_fromMenu = false, m_open = true;
        else if (c == 2)
            leave();
        const bool isUp = m_open.load(), fresh = isUp && !m_wasOpen;
        m_wasOpen = isUp;
        if (!isUp || ui::pagesCovered())
            return;
        if (fresh)
        {
            ui::overlay::swallow(); // the press that opened it is not its close
            m_gesture.reset();
            m_off = 0.0f, m_sel = 0;
        }
        const Content content = make(fresh);
        const std::vector<Row> &rows = content.rows;
        bool follow = false;
        if (fresh)
            m_view = content.view;
        else if (content.view != m_view)
        {
            if (m_view == 0)
                m_firstLabel = m_selLabel;
            m_view = content.view;
            m_off = 0.0f, follow = true;
            const auto was = [&](const Row &r) { return pickable(r) && r.label == m_firstLabel; };
            const auto does = [](const Row &r) { return r.kind == Row::Action || r.kind == Row::Choice; };
            auto to = m_view == 0 ? std::find_if(rows.begin(), rows.end(), was) : content.question ? rows.end() - 1 : rows.end();
            if (to == rows.end())
                to = std::find_if(rows.begin(), rows.end(), does);
            m_sel = to == rows.end() ? 0 : static_cast<int>(to - rows.begin());
            if (m_view != 0 && content.start >= 0)
                m_sel = std::min(content.start, static_cast<int>(rows.size()) - 1);
            m_selLabel = rows[static_cast<size_t>(m_sel)].label;
        }
        if (const int n = m_cmdSel.exchange(-1); n >= 0)
            m_sel = n, follow = true;
        else if (!fresh && (m_sel >= static_cast<int>(rows.size()) || rows[static_cast<size_t>(m_sel)].label != m_selLabel)) // rows came or went: the same one stays selected
        {
            auto same = std::find_if(rows.begin(), rows.end(), [&](const Row &r) { return m_lone && pickable(r) && r.answer; });
            if (same == rows.end())
                same = std::find_if(rows.begin(), rows.end(), [&](const Row &r) { return pickable(r) && r.label == m_selLabel; });
            if (follow = same != rows.end() || content.question; follow)
                m_sel = static_cast<int>((same != rows.end() ? same : rows.end() - 1) - rows.begin());
        }
        m_sel = std::clamp(m_sel, 0, static_cast<int>(rows.size()) - 1);
        if (!pickable(rows[static_cast<size_t>(m_sel)]))
            m_sel = moved(rows, m_sel, 1);

        m_lone = std::count_if(rows.begin(), rows.end(), pickable) == 1;

        const bool hidden = ps2control::hiddenMode(), form = ui::textform::blocksKeys(), touchy = tm::touchMode();
        ui::padnav::Tracker &pad = ui::padnav::tracker();
        const bool pn = ui::padnav::navOn();
        const auto key = [&](ImGuiKey k, int pk) { return !form && ((!hidden && ImGui::IsKeyPressed(k, true)) || ps2control::keyPressed(pk)); };
        const auto act = [&](ui::padnav::Act a) { return !form && pn && pad.repeat(a); };
        const bool bksp = !form && ((!hidden && ImGui::IsKeyPressed(ImGuiKey_Backspace, false)) || ps2control::keyPressed(platform::KEY_BACKSPACE));
        if (!form && !fresh && (bksp || ui::overlay::keys().any()))
        {
            if (content.back && !ui::overlay::keys().start)
                return m_notice.clear(), content.back();
            leave();
            return;
        }
        const int step = (key(ImGuiKey_DownArrow, platform::KEY_DOWN) || act(ui::padnav::Down)) - (key(ImGuiKey_UpArrow, platform::KEY_UP) || act(ui::padnav::Up));
        const int cmd = m_cmdGo.exchange(0);
        int turn = (key(ImGuiKey_RightArrow, platform::KEY_RIGHT) || act(ui::padnav::Right) || cmd == 3) - (key(ImGuiKey_LeftArrow, platform::KEY_LEFT) || act(ui::padnav::Left) || cmd == 2);
        bool go = cmd == 1 || (!form && !fresh && ((!hidden && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false))) ||
                                         ps2control::keyPressed(platform::KEY_ENTER) || (pn && pad.edge(ui::padnav::Accept))));
        if (step)
            m_sel = moved(rows, m_sel, step);
        tm::feed(m_gesture, tm::pointer());
        const tm::Pointer ptr = tm::pointer();
        const bool tapped = !form && !fresh && m_gesture.tapped();

        const th::Metrics &M = th::metrics();
        const th::Palette &P = th::palette();
        const float fs = M.small, body = M.body, line = th::lineAdvance(fs), inset = fs * 0.7f, margin = std::max(8.0f, fs * 0.6f);
        const float full = M.x1 - M.x0 - 2 * margin;
        const bool under = content.aside && M.y1 - M.y0 > (M.x1 - M.x0) * 1.1f; // [sa] beside the picture, on an upright screen under it
        const float width = under ? full : content.aside ? std::min(full * 0.5f, (touchy ? 40.0f : 34.0f) * fs) : touchy ? full : std::min(full, 48.0f * fs);
        const float x0 = content.aside ? M.x0 + margin : (M.x0 + M.x1 - width) * 0.5f, x1 = x0 + width, y1 = M.y1 - margin;
        float y0 = std::max(M.y0, ImGui::GetMainViewport()->Pos.y + tm::topInset()) + margin;
        m_freeMiddle = 0.0f;
        if (content.aside)
        {
            const ui::menufit::Screen all = ui::menufit::screenNow();
            if (under)
                y0 = std::max(y0, std::clamp(all.picY1 + margin, M.y1 - (M.y1 - M.y0) * 0.72f, M.y1 - (M.y1 - M.y0) * 0.45f));
            else
                m_freeMiddle = ui::menufit::freeCentreNdc({}, x1, all.picX0, all.picX1);
        }
        m_box = {x0, y0, x1, y1};
        ImGui::SetNextWindowPos(ImVec2(x0, y0), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(x1 - x0, y1 - y0), ImGuiCond_Always);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImGui::ColorConvertU32ToFloat4(th::withAlpha(P.panel, 0.96f)));
        ImGui::PushStyleColor(ImGuiCol_Border, ImGui::ColorConvertU32ToFloat4(P.controlLine));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
        bool close = false, stepBack = cmd == 4;
        if (ImGui::Begin((std::string("##") + m_name).c_str(), nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNav))
        {
            ImDrawList *dl = ImGui::GetWindowDrawList();
            const float ix0 = x0 + inset, ix1 = x1 - inset;
            const float headH = touchy ? tm::targetSize() + 8.0f : body * 2.0f; // headerRects takes 6 off: the A- A+ X keep a full finger size
            tm::Rect back, shut;
            tm::headerButtons(x0, y0 + inset * 0.5f, x1, headH, static_cast<bool>(content.back), P.accent, back, shut);
            th::bold(dl, body, content.back ? back.x1 + inset * 0.5f : ix0, y0 + inset * 0.5f + (headH - body) * 0.5f, P.accent, content.title ? content.title : m_title);
            close = tapped && shut.contains(m_gesture.downX(), m_gesture.downY());
            stepBack = stepBack || (tapped && back.contains(m_gesture.downX(), m_gesture.downY()));
            float y = y0 + headH + inset;
            const std::string head = m_notice.empty() ? content.head : gametext::trs(m_notice);
            const ImU32 headColour = m_notice.empty() ? content.headColour : m_noticeGood ? P.green : P.red;
            const float headSize = th::wrapped(dl, fs, ix0, y, ix1, y + line * 2.2f, headColour, head); // one line or two
            y += std::min(line * 2.2f, th::font()->CalcTextSizeA(headSize, FLT_MAX, ix1 - ix0, head.c_str()).y) + fs * 0.5f;
            const float helpH = line * (touchy ? 2.2f : 3.2f);
            const tm::Rect area{ix0, y, ix1, y1 - inset - helpH};

            const float rowH = std::max(line * 1.9f, touchy ? tm::targetSize() : 0.0f), headingH = line * 1.7f;
            ui::list::Layout layout;
            const auto toneSize = [&](const Row &r) { return r.tone == Row::Warning ? body * 1.1f : body; };
            for (const Row &r : rows) // a sentence that has to be read takes as many lines as it needs
                layout.add(r.kind == Row::Heading ? headingH : r.tone == Row::Usual ? rowH : th::font()->CalcTextSizeA(toneSize(r), FLT_MAX, ix1 - ix0 - fs * 1.8f, gametext::trs(r.label).c_str()).y + fs * 0.9f);
            ui::list::ListView view(area, layout, m_off);
            if (step || fresh || follow)
                view.ensureVisible(m_sel > 0 && !pickable(rows[static_cast<size_t>(m_sel - 1)]) ? m_sel - 1 : m_sel, m_sel);
            if (!form)
                view.drag(m_gesture), view.wheel(ptr.wheel, rowH, ptr.x, ptr.y);
            view.clamp();
            if (tapped && area.contains(m_gesture.downX(), m_gesture.downY()))
                if (const int hit = view.itemAt(m_gesture.downX(), m_gesture.downY()); hit >= 0 && pickable(rows[static_cast<size_t>(hit)]))
                {
                    // [sa] beside the picture: left and right by finger, on the arrows; the first tap there only picks the row, which shows them
                    const Row &r = rows[static_cast<size_t>(hit)];
                    const float mid = area.x0 + (area.x1 - area.x0) * 0.58f, x = m_gesture.downX();
                    if (content.aside && r.kind == Row::Choice && r.turn && x > mid)
                    {
                        const std::string shown = "<  " + gametext::trs(r.value) + "  >";
                        const float vw = std::max(th::font()->CalcTextSizeA(body, FLT_MAX, 0.0f, shown.c_str()).x, tm::targetSize());
                        turn = hit != m_sel ? 0 : x < area.x1 - fs * 1.2f - vw * 0.5f ? -1 : 1;
                        m_sel = hit;
                    }
                    else
                        m_sel = hit, go = true;
                }
            int first = 0, last = -1;
            view.visible(first, last);
            dl->PushClipRect(ImVec2(area.x0, area.y0), ImVec2(area.x1, area.y1), true);
            for (int k = first; k <= last; ++k)
            {
                const Row &r = rows[static_cast<size_t>(k)];
                const float top = view.itemTop(k), bottom = view.itemBottom(k), mid = area.x0 + (area.x1 - area.x0) * 0.58f;
                if (r.kind == Row::Heading)
                {
                    th::text(dl, fs, area.x0 + fs * 0.2f, bottom - fs * 1.25f, area.x1, P.section, r.label);
                    continue;
                }
                if (k == m_sel)
                    th::selected(dl, area.x0, top, area.x1 - fs * 0.6f, bottom - 2.0f);
                const float ty = top + (bottom - top - body) * 0.5f, right = area.x1 - fs * (r.leads ? 2.0f : 1.2f);
                if (r.leads)
                {
                    const float s = fs * 0.28f, cx = area.x1 - fs * 1.2f, cy = (top + bottom) * 0.5f;
                    const ImVec2 arrow[3] = {{cx - s * 0.5f, cy - s}, {cx + s * 0.5f, cy}, {cx - s * 0.5f, cy + s}};
                    dl->AddPolyline(arrow, 3, P.accent, 0, std::max(1.5f, fs * 0.1f));
                }
                if (r.tone != Row::Usual)
                {
                    th::wrapped(dl, toneSize(r), area.x0 + fs * 0.6f, top + fs * 0.3f, right, bottom, r.tone == Row::Warning ? IM_COL32(255, 152, 0, 255) : P.text, gametext::trs(r.label));
                    continue;
                }
                const std::string value = gametext::trs(r.value);
                const std::string shown = r.kind == Row::Choice && k == m_sel ? "<  " + value + "  >" : value;
                const float vw = th::font()->CalcTextSizeA(body, 1e9f, 0.0f, shown.c_str()).x;
                float left = area.x0 + fs * 0.6f;
                if (r.dot != Row::None)
                {
                    dl->AddCircleFilled(ImVec2(left + body * 0.3f, ty + body * 0.55f), body * 0.26f, r.dot == Row::Green ? P.green : r.dot == Row::Yellow ? P.gold : r.dot == Row::Red ? P.red : P.dim);
                    left += body * 0.95f;
                }
                if (!r.note.empty())
                {
                    const float at = left + th::font()->CalcTextSizeA(body, FLT_MAX, 0.0f, gametext::trs(r.label).c_str()).x + fs * 0.8f;
                    th::text(dl, fs, at, ty + (body - fs) * 0.6f, right - vw - fs, P.dim, r.note);
                }
                th::text(dl, body, left, ty, value.empty() ? right : std::max(mid, right - vw - fs), r.kind == Row::Info ? P.dim : P.text, r.label);
                if (!value.empty())
                    th::text(dl, body, std::max(mid, right - vw), ty, right + 1.0f, r.good ? P.green : r.kind == Row::Info ? P.text : P.accent, shown);
            }
            dl->PopClipRect();
            const ImVec2 at = ImGui::GetMainViewport()->Pos, all = ImGui::GetMainViewport()->Size;
            const auto place = [&](float x, float py) { return sa_str::fmt<48>(" %.4f,%.4f", (x - at.x) / all.x, (py - at.y) / all.y); };
            std::string places = "close" + place(shut.cx(), shut.cy()) + (content.back ? " | back" + place(back.cx(), back.cy()) : "");
            for (int k = first; k <= last; ++k)
                if (const float mid = (view.itemTop(k) + view.itemBottom(k)) * 0.5f; mid > area.y0 && mid < area.y1)
                    places += " | " + std::to_string(k) + place((area.x0 + area.x1) * 0.5f, mid);
            if (view.scrolls())
            {
                float a = 0, b = 0, c = 0;
                view.thumb(a, b, c);
                th::scrollbar(dl, area.x1 - fs * 0.3f, area.y0, area.y1, a, b, c, touchy ? fs * 0.5f : 0.0f);
            }
            dl->AddLine(ImVec2(ix0, area.y1 + fs * 0.2f), ImVec2(ix1, area.y1 + fs * 0.2f), P.separator);
            th::wrapped(dl, fs * 0.94f, ix0, area.y1 + fs * 0.45f, ix1, y1 - inset * 0.5f, P.help, rows[static_cast<size_t>(m_sel)].help);

            std::string t = "open=1 " + content.state + "sel=" + std::to_string(m_sel) + " head=" + gametext::plainText(head);
            for (size_t k = 0; k < rows.size(); ++k)
                t += " | " + std::to_string(k) + " " + gametext::plainText(rows[k].label) + (rows[k].value.empty() ? "" : ": " + gametext::plainText(rows[k].value)) + (rows[k].note.empty() ? "" : " [" + rows[k].note + "]");
            std::lock_guard<std::mutex> l(m_stateMu);
            m_state = std::move(t), m_places = std::move(places);
        }
        ImGui::End();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
        const Row &r = rows[static_cast<size_t>(m_sel)];
        m_selLabel = r.label, m_picked = r.id;
        if (turn && r.turn)
            m_notice.clear(), r.turn(turn);
        else if (go && r.go)
            m_notice.clear(), r.go();
        if (stepBack && content.back)
            m_notice.clear(), content.back();
        if (close)
            leave();
    }
}
