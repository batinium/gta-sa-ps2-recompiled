// See settings_search_view.h.
#include "ui/settings_search_view.h"

#include "platform/platform.h"
#include "runtime/ps2_control.h"
#include "ui/gametext.h"
#include "ui/list_scroll.h"
#include "ui/menu_touch.h"
#include "ui/overlay_exit.h"
#include "ui/pad_nav.h"
#include "ui/pad_typer.h"
#include "ui/prompts.h"
#include "ui/prompts_menus.h"
#include "ui/theme.h"
#include "util/str.h"
#include "util/strfmt.h"

#include "imgui.h"
#include "imgui_internal.h" // ClearActiveID: a text that was set while the field is being typed in

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>

namespace ui::search
{
    namespace
    {
        namespace tm = ui::touchmenu;
        namespace th = ui::theme;

        // a line of the list
        struct Line
        {
            enum Kind { Result, Common, Note, Heading, ShowAll } kind;
            size_t at = 0; // Result: the row; Common: the place in kCommon
            std::string text;
        };

        bool g_open = false, g_focus = false, g_letters = false; // g_letters: the pad's letter picker
        bool g_keyboardInput = false; // an explicit keyboard shortcut uses the text field even with pad prompts
        bool g_waitBackspace = false; // the key that returned from a page must not edit the restored query
        Source g_source;
        Index g_index;
        unsigned g_language = 0; // gametext::generation() the index was made with
        char g_text[64] = {};
        std::string g_lastText; // resume a search from the settings page it opened
        std::string g_shown = "\x01"; // the text g_lines belongs to
        std::vector<Line> g_lines;
        int g_sel = 0; // -1: the text field
        float g_off = 0.0f;
        bool g_follow = true;
        tm::Gesture g_gesture;
        padtype::Buttons g_buttons;
        padtype::Typer g_typer;
        std::string g_state;

        bool canChoose(const Line &l) { return l.kind != Line::Note && l.kind != Line::Heading; }

        std::string resultPath(const Row &r)
        {
            std::vector<std::string> parts;
            for (const std::string &p : r.path)
                parts.push_back(gametext::trs(p));
            return sa_util::join(parts, "  \xE2\x80\xBA  "); // U+203A
        }

        void fillIndex(Index &index, const Source &source) { index.build(source.rows(), gametext::english() ? Translate() : Translate(&gametext::trs)); }

        void setText(const std::string &text)
        {
            std::snprintf(g_text, sizeof g_text, "%s", text.c_str());
            ImGui::ClearActiveID(); // the field keeps a copy of its own while it is typed in
        }

        void makeLines()
        {
            g_shown = g_text;
            g_lines.clear();
            for (const Hit &h : g_index.find(g_text))
                g_lines.push_back({Line::Result, h.row, {}});
            if (g_lines.empty())
            {
                if (!sa_util::trim(g_text).empty())
                {
                    g_lines.push_back({Line::Note, 0, gametext::trf("Nothing found for \"{0}\". Try another word.", {g_text})});
                    if (!g_source.showAllKey.empty())
                        g_lines.push_back({Line::ShowAll, 0, gametext::tr(g_source.showAllLabel)});
                }
                g_lines.push_back({Line::Heading, 0, gametext::tr("Common searches")});
                const size_t begin = th::metrics().touchDevice ? 0 : kCommonTouch; // a computer: the ones about the on-screen buttons last
                for (size_t n = 0; n < kCommonCount; ++n)
                    if (const size_t k = (begin + n) % kCommonCount; !g_index.find(kCommon[k], 1).empty())
                        g_lines.push_back({Line::Common, k, gametext::tr(kCommon[k])});
            }
            g_off = 0.0f;
            g_follow = true;
            g_sel = 0;
            while (g_sel + 1 < static_cast<int>(g_lines.size()) && !canChoose(g_lines[static_cast<size_t>(g_sel)]))
                ++g_sel;
        }

        void takeLine(const Line &l)
        {
            if (l.kind == Line::Common)
            {
                setText(gametext::trs(kCommon[l.at]));
                g_focus = g_keyboardInput || (!padtype::padActive() && !tm::touchMode());
                return;
            }
            if (!canChoose(l))
                return;
            const std::string key = l.kind == Line::ShowAll ? g_source.showAllKey : g_index.rows()[l.at].key;
            const auto choose = g_source.choose;
            leaveView();
            choose(key);
        }

        void stepResult(int by)
        {
            const int n = static_cast<int>(g_lines.size());
            for (int k = g_sel + by; k >= 0 && k < n; k += by)
                if (canChoose(g_lines[static_cast<size_t>(k)]))
                {
                    g_sel = k, g_follow = true;
                    return;
                }
            if (by < 0)
                g_sel = -1; // up from the first one: the field
        }
    }

    bool viewOpen() { return g_open; }

    namespace
    {
        float fieldHeight() { return std::max(std::round(th::metrics().body * 2.0f), tm::touchMode() ? tm::targetSize() : 0.0f); }
        tm::Rect fieldRect(const Panel &p)
        {
            const float y = p.y + p.header + p.pad * 0.25f;
            return {p.x + p.pad, y, p.x + p.width - p.pad, y + fieldHeight()};
        }
    }

    float barHeight(float pad) { return fieldHeight() + pad * 0.75f; }
    bool fieldContains(const Panel &p, float x, float y) { return fieldRect(p).contains(x, y); }
    void drawSearchBar(const Panel &p)
    {
        const tm::Rect r = fieldRect(p);
        const th::Palette &c = th::palette();
        const float fs = th::metrics().body;
        ImDrawList *dl = ImGui::GetForegroundDrawList();
        dl->AddRectFilled(ImVec2(r.x0, r.y0), ImVec2(r.x1, r.y1), c.control, fs * 0.3f);
        dl->AddRect(ImVec2(r.x0, r.y0), ImVec2(r.x1, r.y1), c.controlLine, fs * 0.3f, 0, 1.5f);
        th::text(dl, fs, r.x0 + fs * 0.5f, r.cy() - fs * 0.6f, r.x1 - fs * 0.5f, c.dim, gametext::tr(TR_NOOP("Search settings")));
    }

    void openView(Source source, const std::string &text, Focus focus)
    {
        g_source = std::move(source);
        fillIndex(g_index, g_source);
        g_language = gametext::generation();
        setText(text.empty() ? g_lastText : text);
        g_shown = "\x01";
        g_open = true;
        g_letters = false;
        g_keyboardInput = focus == Focus::Keyboard;
        g_focus = g_keyboardInput || (!padtype::padActive() && (focus == Focus::Field || !tm::touchMode()));
        g_waitBackspace = (!ps2control::hiddenMode() && platform::keyDown(platform::KEY_BACKSPACE)) || ps2control::keyDown(platform::KEY_BACKSPACE);
        g_typer = {};
        g_gesture.reset();
        g_buttons.begin();
        overlay::swallow(); // the press that opened it is not its close
    }

    void leaveView()
    {
        if (!g_open)
            return;
        g_open = false;
        g_lastText = g_text;
        g_state.clear();
        ImGui::ClearActiveID(); // takes the system's keyboard away
    }

    void pickResult(int result)
    {
        if (!g_open)
            return;
        makeLines();
        if (result >= 0 && result < static_cast<int>(g_lines.size()))
            takeLine(g_lines[static_cast<size_t>(result)]);
    }

    std::string resultsText(const Source &source, const std::string &text)
    {
        Index index;
        fillIndex(index, source);
        std::string out;
        for (const Hit &h : index.find(text, 10))
        {
            const Row &r = index.rows()[h.row];
            out += r.key + "\t" + r.label + "\t" + sa_util::join(r.path, " > ") + "\x1e";
        }
        return out;
    }

    std::string viewState() { return g_open ? "search=1 " + g_state : "search=0"; }

    void drawView(Panel panel)
    {
        if (!g_open)
            return;
        if (g_language != gametext::generation())
            fillIndex(g_index, g_source), g_language = gametext::generation(), g_shown = "\x01";

        const bool hidden = ps2control::hiddenMode();
        // Tab can also return from the result list or the pad picker to the keyboard field.
        if ((!hidden && ImGui::IsKeyPressed(ImGuiKey_Tab, false)) || ps2control::keyPressed(platform::KEY_TAB))
        {
            g_keyboardInput = true;
            g_focus = true;
            g_sel = -1;
        }
        const bool touch = tm::touchMode(), pad = !g_keyboardInput && padtype::padActive();
        g_letters = g_letters && pad;
        g_buttons.begin();
        const overlay::Keys &keys = overlay::keys();
        if (g_waitBackspace && !((!hidden && platform::keyDown(platform::KEY_BACKSPACE)) || ps2control::keyDown(platform::KEY_BACKSPACE)))
            g_waitBackspace = false;
        padnav::Tracker &nav = padnav::tracker();

        // ---- the pad's letters ----
        bool closeAll = false;
        if (g_letters)
        {
            const padtype::Out o = g_typer.update(g_buttons);
            const size_t n = std::char_traits<char>::length(g_text);
            if (o.add && n + 1 < sizeof g_text)
                g_text[n] = o.add, g_text[n + 1] = 0;
            if (o.back && n)
            {
                size_t cut = n - 1; // a whole UTF-8 character
                while (cut && (static_cast<unsigned char>(g_text[cut]) & 0xC0) == 0x80)
                    --cut;
                g_text[cut] = 0;
            }
            if (o.done || o.cancel || (o.back && !n) || keys.esc)
                g_letters = false;
        }
        else
        {
            // Backspace edits a focused query. Outside the field it returns to the page.
            const bool backspace = !ImGui::GetIO().WantTextInput && keys.backspace;
            const Exit action = exitAction(keys.back || backspace, keys.esc, keys.start);
            if (action == Exit::Close)
                closeAll = true;
            else if (action == Exit::Back)
                return leaveView();
        }

        if (g_shown != g_text)
            makeLines();

        // ---- keys: the field keeps Left, Right and the letters for itself ----
        bool enter = false;
        if (!g_letters)
        {
            const auto key = [&](ImGuiKey k, int code, bool repeat) { return (!hidden && ImGui::IsKeyPressed(k, repeat)) || ps2control::keyPressed(code); };
            const bool pn = padnav::navOn();
            if (key(ImGuiKey_DownArrow, platform::KEY_DOWN, true) || (pn && nav.repeat(padnav::Down)))
            {
                if (ImGui::GetIO().WantTextInput && !pad)
                    ImGui::ClearActiveID(), g_sel = -1; // move from the field to the first result
                stepResult(+1);
            }
            if (key(ImGuiKey_UpArrow, platform::KEY_UP, true) || (pn && nav.repeat(padnav::Up)))
            {
                stepResult(-1);
                if (g_sel < 0 && !pad && !touch)
                    g_focus = true;
            }
            enter = key(ImGuiKey_Enter, platform::KEY_ENTER, false) || key(ImGuiKey_KeypadEnter, platform::KEY_KP_ENTER, false) || (pn && nav.edge(padnav::Accept));
            if (pad && pn && (nav.edge(padnav::More) || (enter && g_sel < 0)))
                g_letters = true, enter = false;
        }

        // ---- where everything is ----
        const th::Metrics &M = th::metrics();
        const th::Palette &P = th::palette();
        const float fs = M.body, small = M.small, inset = std::round(fs * 0.7f);
        const bool typing = ImGui::GetIO().WantTextInput;
        panel.height = std::max(panel.height, std::min(std::max(0.0f, M.y1 - panel.y), fs * 18.0f));
        if (M.touchDevice && typing)
        {
            // Keep the field and a few results above the system keyboard on a phone.
            const float bottom = M.y0 + (M.y1 - M.y0) * 0.55f;
            const float minimum = panel.header + barHeight(panel.pad) + fs * 4.0f;
            panel.y = std::max(M.y0, std::min(panel.y, bottom - minimum));
            panel.height = std::max(1.0f, std::min(panel.height, bottom - panel.y));
        }
        // Search uses the current settings panel and its field position on every device.
        const float x0 = panel.x, x1 = panel.x + panel.width, y0 = panel.y, y1 = panel.y + panel.height;
        const float headH = panel.header;
        const bool flat = y1 - y0 < fs * 13.0f;

        ImGui::SetNextWindowPos(ImVec2(x0, y0));
        ImGui::SetNextWindowSize(ImVec2(x1 - x0, y1 - y0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        const bool begun = ImGui::Begin("##settings_search", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav |
                                                                          ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::PopStyleVar(2);
        int chosen = -1;
        bool back = false;
        if (begun)
        {
            ImDrawList *dl = ImGui::GetWindowDrawList();
            dl->PushClipRectFullScreen();
            th::panel(dl, x0, y0, x1, y1, headH);
            dl->PopClipRect();
            tm::Rect backR, closeR;
            tm::headerButtons(x0, y0, x1, headH - 3.0f, true, P.accent, backR, closeR);
            const float left = backR.x1 + fs * 0.45f, right = tm::headerTextRight(closeR) - fs * 0.35f;
            th::bold(dl, M.title, left, y0 + headH * 0.36f - M.title * 0.64f, P.accent, TR_NOOP("SETTINGS"));
            th::text(dl, small, left, y0 + headH * 0.72f - small * 0.64f, right, P.dim, panel.breadcrumb);

            // the field
            const tm::Rect field = fieldRect(panel);
            const char *const hint = TR_NOOP("Type a word: buttons, map, sound");
            const bool full = g_text[0] != 0;
            const tm::Rect wipe{field.x1 - (field.y1 - field.y0), field.y0, field.x1, field.y1}; // the little x that empties it
            dl->AddRectFilled(ImVec2(field.x0, field.y0), ImVec2(field.x1, field.y1), P.control, fs * 0.3f);
            dl->AddRect(ImVec2(field.x0, field.y0), ImVec2(field.x1, field.y1), typing || g_letters || g_sel < 0 ? P.accent : P.controlLine, fs * 0.3f, 0, 1.5f);
            if (pad)
            {
                const std::string t = std::string(g_text) + (g_letters ? "_" : "");
                th::text(dl, fs, field.x0 + fs * 0.5f, (field.y0 + field.y1 - fs * 1.2f) * 0.5f, wipe.x0, t.empty() ? P.dim : P.text, t.empty() ? gametext::tr(hint) : t);
            }
            else
            {
                ImGui::PushFont(th::font(), fs);
                ImGui::PushStyleColor(ImGuiCol_FrameBg, 0);
                ImGui::PushStyleColor(ImGuiCol_Text, P.text);
                ImGui::PushStyleColor(ImGuiCol_TextDisabled, P.dim);
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(fs * 0.5f, std::max(0.0f, (field.y1 - field.y0 - ImGui::GetFontSize()) * 0.5f)));
                ImGui::SetCursorScreenPos(ImVec2(field.x0, field.y0));
                ImGui::SetNextItemWidth((full ? wipe.x0 : field.x1) - field.x0);
                if (g_focus && !g_waitBackspace)
                    ImGui::SetKeyboardFocusHere(), g_focus = false;
                ImGui::InputTextWithHint("##text", gametext::tr(hint).c_str(), g_text, sizeof g_text, ImGuiInputTextFlags_AutoSelectAll);
                ImGui::PopStyleVar();
                ImGui::PopStyleColor(3);
                ImGui::PopFont();
            }
            if (full && !pad)
            {
                const float r = fs * 0.28f, cx = wipe.cx(), cy = wipe.cy(), thick = std::max(1.5f, fs * 0.1f);
                dl->AddLine(ImVec2(cx - r, cy - r), ImVec2(cx + r, cy + r), P.dim, thick);
                dl->AddLine(ImVec2(cx - r, cy + r), ImVec2(cx + r, cy - r), P.dim, thick);
            }

            // the end of the panel: the letters, or the help of the chosen one and the keys
            float bottom = y1 - inset * 0.5f;
            const Line *cur = g_sel >= 0 && g_sel < static_cast<int>(g_lines.size()) ? &g_lines[static_cast<size_t>(g_sel)] : nullptr;
            if (g_letters)
                bottom = padtype::draw(g_typer, dl, th::font(), fs, x0 + inset, bottom, x1 - x0 - inset * 2.0f, false) - inset * 0.5f;
            else if (!flat)
            {
                const std::vector<prompts::Item> hints = prompts::items(prompts::settingsSearchFooter());
                const float line = th::lineAdvance(small), helpH = line * 2.0f + small * 0.6f, footH = hints.empty() ? 0.0f : line * 1.5f;
                bottom -= footH;
                if (!hints.empty())
                    prompts::draw(dl, x0 + inset, bottom + footH * 0.5f, x1 - inset, small, hints, P.dim, 1);
                if (!(touch && typing))
                {
                    bottom -= helpH;
                    dl->AddLine(ImVec2(x0 + inset, bottom), ImVec2(x1 - inset, bottom), P.separator);
                    if (cur && cur->kind == Line::Result)
                        th::wrapped(dl, small, x0 + inset, bottom + small * 0.3f, x1 - inset, bottom + helpH, P.help,
                                    th::fitSentences(gametext::trs(g_index.rows()[cur->at].help), small, x1 - x0 - inset * 2.0f, line * 2.0f), false);
                    bottom -= small * 0.3f;
                }
            }

            // the list
            const tm::Rect area{x0 + inset * 0.5f, field.y1 + inset * 0.5f, x1 - inset * 0.5f, bottom};
            const float rowH = tm::rowHeight(std::round(flat ? fs * 1.9f : fs * 1.35f + small * 1.5f + fs * 0.4f));
            list::Layout layout;
            for (const Line &l : g_lines)
                layout.add(l.kind == Line::Heading ? fs * 1.8f
                           : l.kind == Line::Note  ? th::font()->CalcTextSizeA(fs, FLT_MAX, area.x1 - area.x0 - fs * 1.6f, l.text.c_str()).y + fs * 0.9f
                           : l.kind == Line::Result ? rowH
                                                    : tm::rowHeight(std::round(fs * 1.9f)));
            list::ListView view(area, layout, g_off);
            if (g_follow)
                view.ensureVisible(g_sel > 0 ? g_sel : 0);
            g_follow = false;

            // ---- a finger or the mouse ----
            const tm::Pointer p = tm::pointer();
            tm::feed(g_gesture, p);
            if (!(touch && view.dragBar(g_gesture, inset, 1.0f)))
                view.drag(g_gesture);
            view.wheel(p.wheel, rowH, p.x, p.y);
            view.clamp();
            g_gesture.discardScroll();
            const auto lineAt = [&](float x, float y) {
                const int i = view.itemAt(x, y);
                return i >= 0 && canChoose(g_lines[static_cast<size_t>(i)]) ? i : -1;
            };
            if (!p.touch && p.moved && !g_gesture.dragging())
                if (const int h = lineAt(p.x, p.y); h >= 0)
                    g_sel = h;
            if (g_gesture.tapped())
            {
                const float tx = g_gesture.downX(), ty = g_gesture.downY();
                if (closeR.contains(tx, ty))
                    closeAll = true;
                else if (backR.contains(tx, ty))
                    back = true;
                else if (full && wipe.contains(tx, ty))
                    setText(""), g_focus = !pad;
                else if (pad && field.contains(tx, ty))
                    g_letters = true;
                else if (const int h = lineAt(tx, ty); h >= 0)
                    g_sel = chosen = h;
            }
            if (enter)
                chosen = std::max(g_sel, 0);

            // ---- the lines ----
            int from = 0, to = -1;
            view.visible(from, to);
            dl->PushClipRect(ImVec2(area.x0, area.y0), ImVec2(area.x1, area.y1), true);
            for (int i = from; i <= to; ++i)
            {
                const Line &l = g_lines[static_cast<size_t>(i)];
                const float top = view.itemTop(i), low = view.itemBottom(i), lx = area.x0 + fs * 0.6f, rx = area.x1 - fs * 0.9f;
                if (l.kind == Line::Heading)
                {
                    th::section(dl, lx, rx, top, low, l.text);
                    continue;
                }
                if (l.kind == Line::Note)
                {
                    th::wrapped(dl, fs, lx, top + fs * 0.4f, rx, low, P.text, l.text);
                    continue;
                }
                if (i == g_sel)
                    th::selected(dl, area.x0, top, area.x1 - fs * 0.5f, low - 2.0f);
                else if (i < to)
                    th::separator(dl, lx, rx, low - 1.0f);
                const ImU32 colour = i == g_sel ? P.textSel : P.text;
                if (l.kind != Line::Result)
                {
                    th::text(dl, fs, lx, (top + low - fs * 1.25f) * 0.5f, rx, colour, l.text);
                    continue;
                }
                const Row &r = g_index.rows()[l.at];
                const std::string label = gametext::trs(r.label), path = resultPath(r);
                if (flat)
                {
                    const float room = std::min(th::font()->CalcTextSizeA(small, FLT_MAX, 0.0f, path.c_str()).x, (rx - lx) * 0.5f);
                    th::text(dl, fs, lx, (top + low - fs * 1.25f) * 0.5f, rx - room - fs, colour, label);
                    th::text(dl, small, rx - room, (top + low - small * 1.2f) * 0.5f, rx + 1.0f, P.dim, path);
                    continue;
                }
                const float block = fs * 1.25f + small * 1.25f, ty = (top + low - 2.0f - block) * 0.5f;
                th::text(dl, fs, lx, ty, rx, colour, label);
                th::text(dl, small, lx, ty + fs * 1.3f, rx, P.dim, path);
            }
            dl->PopClipRect();
            if (view.scrolls())
            {
                float a = 0.0f, b = 0.0f, c = 0.0f;
                view.thumb(a, b, c);
                th::scrollbar(dl, area.x1, area.y0, area.y1, a, b, c, tm::barWidth(inset));
            }

            // for the tests: what is there, and where the field and the first lines are (0..1 of the window)
            const ImGuiViewport *vp = ImGui::GetMainViewport();
            const auto spot = [&](float x, float y) { return sa_str::fmt<48>("%.4f,%.4f", (x - vp->Pos.x) / vp->Size.x, (y - vp->Pos.y) / vp->Size.y); };
            g_state = "text=" + std::string(g_text) + " typing=" + std::to_string(typing) + " letters=" + std::to_string(g_letters) + " sel=" + std::to_string(g_sel) + " n=" + std::to_string(g_lines.size()) +
                      " field=" + spot(field.cx(), field.cy()) + " back=" + spot(backR.cx(), backR.cy());
            for (int i = from; i <= to; ++i)
                g_state += " line" + std::to_string(i) + "=" + spot((area.x0 + area.x1) * 0.5f, (view.itemTop(i) + view.itemBottom(i)) * 0.5f);
        }
        ImGui::End();
        const Exit action = exitAction(back, false, closeAll);
        if (action == Exit::Close)
        {
            const auto all = g_source.closeAll;
            leaveView();
            all();
        }
        else if (action == Exit::Back)
            leaveView();
        else if (chosen >= 0 && chosen < static_cast<int>(g_lines.size()))
            takeLine(Line(g_lines[static_cast<size_t>(chosen)]));
    }
}
