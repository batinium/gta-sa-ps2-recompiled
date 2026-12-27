// [core] The Mod Bay (card view): the mods of the Mods tab as cards on one full page, the picked one's details beside them.
// Arrows / D-pad move, Enter / Cross switch the mod, Tab / L1 R1 / T the chips, R / Square restart when there are changes, Esc / Circle
// back to F5 > Mods. A click or a tap picks a card, a second one (or one on its switch) switches it; the wheel or a drag scrolls.
// Control channel: `modbay open|close|state|sel N|toggle|chip N`.
#include "core/mods/menu/mods_menu.h"
#include "core/mods/menu/mods_menu_data.h"

#include "runtime/ps2_control.h"
#include "ui/gametext.h"
#include "ui/menu_touch.h"
#include "ui/overlay_exit.h"
#include "ui/settings_menu.h" // pagesCovered
#include "ui/tab_menu.h"
#include "ui/theme.h"
#include "util/strfmt.h"

#include "imgui.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

namespace core::modsmenu
{
    namespace
    {
        namespace d = data;
        namespace theme = ui::theme;
        namespace tm = ui::touchmenu;
        using ui::gametext::tagged;

        bool g_open = false;
        int g_openedFrame = -1; // the press that opened it is not one of its own
        int g_sel = 0, g_top = 0; // the picked card; the first row of cards in view
        std::string g_chip;       // "" All, else a kind
        tm::Gesture g_gesture;
        int g_cols = 2, g_rowsShown = 1;

        std::vector<const d::Mod *> cardList()
        {
            std::vector<const d::Mod *> out;
            for (const d::Mod &m : d::modList().mods)
                if (d::modMatches(m, g_chip, d::searchText()))
                    out.push_back(&m);
            return out;
        }

        void closeCards(bool toTab)
        {
            g_open = false;
            g_gesture.reset();
            ui::overlay::closed();
            if (toTab)
                ui::tabmenu::nav().openAt("mods");
        }

        void stepChip(int dir)
        {
            const std::vector<d::Chip> cs = d::kindChips();
            int at = 0;
            for (size_t i = 0; i < cs.size(); ++i)
                if (cs[i].kind == g_chip)
                    at = static_cast<int>(i);
            const int n = static_cast<int>(cs.size());
            g_chip = cs[static_cast<size_t>(((at + dir) % n + n) % n)].kind;
            g_sel = g_top = 0;
        }

        void switchPicked(const std::vector<const d::Mod *> &list)
        {
            if (g_sel >= 0 && g_sel < static_cast<int>(list.size()))
                d::switchMod(std::string(list[static_cast<size_t>(g_sel)]->folder), !list[static_cast<size_t>(g_sel)]->on); // a copy: the list is read again
        }

        ImU32 toneColour(int tone)
        {
            const theme::Palette &p = theme::palette();
            switch (tone)
            {
            case 1: return theme::hex(0x2BB5A8);
            case 2: return p.green;
            case 3: return p.gold;
            case 4: return p.red;
            case 5: return theme::hex(0x4C9BE8);
            default: return p.dim;
            }
        }

        // a chip's word in a rounded box; returns its right edge
        float cardBadge(ImDrawList *dl, float x, float y, float size, ImU32 col, const std::string &english)
        {
            const std::string &s = ui::gametext::tr(english);
            const float w = theme::font()->CalcTextSizeA(size, FLT_MAX, 0.0f, s.c_str()).x, padX = size * 0.45f, h = size * 1.45f;
            dl->AddRect({x, y}, {x + w + padX * 2.0f, y + h}, col, h * 0.3f, 0, std::max(1.0f, theme::metrics().px * 1.5f));
            dl->AddText(theme::font(), size, {x + padX, y + (h - size) * 0.5f}, col, s.c_str());
            return x + w + padX * 2.0f;
        }

        void cardKeys(const std::vector<const d::Mod *> &list)
        {
            namespace k = ui::tabmenu;
            k::KeyTracker &t = k::keys();
            const int n = static_cast<int>(list.size());
            const ui::overlay::Keys &o = ui::overlay::keys();
            if (o.close() || t.edge2(platform::KEY_BACKSPACE, k::kPadEast) || o.back)
                return closeCards(!o.start);
            if (t.edge(platform::KEY_TAB) || t.edge(k::kPadR1) || t.edge(platform::KEY_T) || t.edge(k::kPadNorth))
                stepChip((t.now[platform::KEY_LEFT_SHIFT] || t.now[platform::KEY_RIGHT_SHIFT]) ? -1 : 1);
            if (t.edge(k::kPadL1))
                stepChip(-1);
            if ((t.edge(platform::KEY_R) || t.edge(k::kPadWest)) && d::pendingChanges() > 0)
                d::restartNow();
            if (!n)
                return;
            if (t.repeat2(platform::KEY_RIGHT, k::kPadRight))
                g_sel = std::min(n - 1, g_sel + 1);
            if (t.repeat2(platform::KEY_LEFT, k::kPadLeft))
                g_sel = std::max(0, g_sel - 1);
            if (t.repeat2(platform::KEY_DOWN, k::kPadDown))
                g_sel = std::min(n - 1, g_sel + g_cols);
            if (t.repeat2(platform::KEY_UP, k::kPadUp))
                g_sel = std::max(0, g_sel - g_cols);
            if (t.edge(platform::KEY_PAGE_DOWN))
                g_sel = std::min(n - 1, g_sel + g_cols * g_rowsShown);
            if (t.edge(platform::KEY_PAGE_UP))
                g_sel = std::max(0, g_sel - g_cols * g_rowsShown);
            if (t.edge2(platform::KEY_ENTER, k::kPadSouth) || t.edge(platform::KEY_KP_ENTER))
                switchPicked(list);
        }

        void frame()
        {
            d::takeFinished();
            const std::vector<const d::Mod *> list = cardList();
            const int n = static_cast<int>(list.size());
            if (ImGui::GetFrameCount() != g_openedFrame)
                cardKeys(list);
            if (!g_open)
                return;
            g_sel = n ? std::clamp(g_sel, 0, n - 1) : 0;

            const theme::Metrics &m = theme::metrics();
            const theme::Palette &pal = theme::palette();
            ImDrawList *dl = ImGui::GetForegroundDrawList();
            const ImU32 accent = theme::hex(0x2BB5A8); // the Mod Bay's teal (ui/menu_touch.h)
            const float gap = std::round(m.body * 0.6f);
            const float x0 = m.x0 + gap, x1 = m.x1 - gap, y0 = m.y0 + gap + tm::topInset(), y1 = m.y1 - gap;
            const float headH = std::round(m.title * 2.1f);
            theme::panel(dl, x0, y0, x1, y1, headH, 0.97f);
            tm::Rect backR, closeR;
            tm::headerButtons(x0, y0, x1, headH, true, accent, backR, closeR); // back: to F5 > Mods, where the Mod Bay was opened
            const bool touch = tm::touchMode();
            {
                const std::string title = theme::capitals(ui::gametext::tr("Mod Bay"));
                const float titleX = backR.empty() ? x0 + gap * 1.5f : backR.x1 + gap;
                theme::bold(dl, m.title, titleX, y0 + (headH - m.title) * 0.5f, pal.text, title.c_str());
                size_t on = 0;
                for (const d::Mod &x : d::modList().mods)
                    on += x.on ? 1u : 0u;
                theme::text(dl, m.small, titleX + theme::font()->CalcTextSizeA(m.title, FLT_MAX, 0.0f, title.c_str()).x + gap * 2.0f,
                            y0 + (headH - m.small) * 0.5f, tm::headerTextRight(closeR), pal.dim,
                            tagged("{0} mods installed, {1} on.", {std::to_string(d::modList().mods.size()), std::to_string(on)}));
            }

            // the chips
            const float chipY = y0 + headH + gap, chipH = std::round(m.body * 1.9f);
            std::vector<std::pair<tm::Rect, std::string>> chipRects;
            {
                float cx = x0 + gap * 1.5f;
                for (const d::Chip &c : d::kindChips())
                {
                    const std::string label = ui::gametext::trs(d::kindChipName(c));
                    const float w = theme::font()->CalcTextSizeA(m.small, FLT_MAX, 0.0f, label.c_str()).x + m.small * 1.6f;
                    if (cx + w > x1 - gap)
                        break;
                    const bool sel = c.kind == g_chip;
                    dl->AddRectFilled({cx, chipY}, {cx + w, chipY + chipH}, sel ? accent : pal.control, chipH * 0.5f);
                    dl->AddText(theme::font(), m.small, {cx + m.small * 0.8f, chipY + (chipH - m.small) * 0.5f}, sel ? pal.onAccent : pal.text, label.c_str());
                    chipRects.push_back({{cx, chipY, cx + w, chipY + chipH}, c.kind});
                    cx += w + gap * 0.6f;
                }
            }

            // the footer: what the keys do, the restart banner
            const int changes = d::pendingChanges();
            const float footH = std::round(std::max(m.small * 2.4f, touch ? tm::targetSize() : 0.0f)), footY = y1 - footH; // a finger's height for Restart
            tm::Rect restartR;
            {
                // a finger has no Enter, Tab or Esc: the words of the touch menus
                std::string hint = touch ? ui::gametext::tr("Tap the switch: on / off") + "    " + ui::gametext::tr("Tap a chip: category")
                                         : ui::gametext::tr("Enter: on / off    Tab: category    Esc: back");
                if (changes > 0)
                {
                    std::string label = ui::gametext::trs(tagged(changes == 1 ? "Restart to apply ({0} change)" : "Restart to apply ({0} changes)", {std::to_string(changes)}));
                    if (!touch) // on a phone the whole box is the button
                        label += "    " + ui::gametext::tr("R: Restart now");
                    const float w = theme::font()->CalcTextSizeA(m.small, FLT_MAX, 0.0f, label.c_str()).x + m.small * 1.6f;
                    restartR = {x1 - gap * 1.5f - w, footY + footH * 0.12f, x1 - gap * 1.5f, footY + footH * 0.88f};
                    dl->AddRectFilled({restartR.x0, restartR.y0}, {restartR.x1, restartR.y1}, pal.gold, (restartR.y1 - restartR.y0) * 0.3f);
                    dl->AddText(theme::font(), m.small, {restartR.x0 + m.small * 0.8f, restartR.cy() - m.small * 0.5f}, pal.onAccent, label.c_str());
                }
                theme::text(dl, m.small, x0 + gap * 1.5f, footY + (footH - m.small) * 0.5f, restartR.empty() ? x1 - gap : restartR.x0 - gap, pal.dim, hint);
            }

            // the cards on the left, the picked one's details on the right
            const float bodyY = chipY + chipH + gap, bodyB = footY - gap * 0.5f;
            const float split = x0 + (x1 - x0) * 0.62f;
            const float gx0 = x0 + gap * 1.5f, gx1 = split - gap * 0.5f;
            const float minW = m.body * 13.0f;
            g_cols = std::clamp(static_cast<int>((gx1 - gx0 + gap) / (minW + gap)), 1, 3);
            const float cardW = (gx1 - gx0 - gap * static_cast<float>(g_cols - 1)) / static_cast<float>(g_cols);
            const float cardH = std::round(m.body * 5.4f);
            g_rowsShown = std::max(1, static_cast<int>((bodyB - bodyY + gap) / (cardH + gap)));
            const int rowsAll = (n + g_cols - 1) / g_cols, selRow = g_sel / std::max(1, g_cols);
            if (selRow < g_top)
                g_top = selRow;
            if (selRow >= g_top + g_rowsShown)
                g_top = selRow - g_rowsShown + 1;
            g_top = std::clamp(g_top, 0, std::max(0, rowsAll - g_rowsShown));

            // the pointer: a tap picks a card or a chip, a second tap (or one on the switch) switches it; a drag or the wheel scrolls
            const tm::Pointer p = tm::pointer();
            g_gesture.update(p.down, p.x, p.y, p.t, m.mm * 2.0f, p.touch);
            if (p.wheel != 0.0f && p.x < split)
                g_top = std::clamp(g_top - static_cast<int>(std::copysign(1.0f, p.wheel)), 0, std::max(0, rowsAll - g_rowsShown));
            if (const int rows = g_gesture.takeRows(cardH + gap); rows != 0)
                g_top = std::clamp(g_top + rows, 0, std::max(0, rowsAll - g_rowsShown));
            const bool tap = g_gesture.tapped() && ImGui::GetFrameCount() != g_openedFrame;
            const float tx = g_gesture.downX(), ty = g_gesture.downY();
            if (tap && closeR.contains(tx, ty))
                return closeCards(false);
            if (tap && backR.contains(tx, ty))
                return closeCards(true);
            if (tap && !restartR.empty() && restartR.contains(tx, ty))
                d::restartNow();
            for (const auto &[r, kind] : chipRects)
                if (tap && r.contains(tx, ty))
                    g_chip = kind, g_sel = g_top = 0;

            std::string flipFolder; // a switch is made after the cards are drawn: it reads the mods again, and `list` and `mod` point into that list
            bool flipOn = false;
            for (int i = g_top * g_cols; i < n && i < (g_top + g_rowsShown) * g_cols; ++i)
            {
                const d::Mod &mod = *list[static_cast<size_t>(i)];
                const int col = i % g_cols, row = i / g_cols - g_top;
                const float cx = gx0 + static_cast<float>(col) * (cardW + gap), cy = bodyY + static_cast<float>(row) * (cardH + gap);
                const tm::Rect card{cx, cy, cx + cardW, cy + cardH};
                const float swH = std::round(m.body * 1.4f), swW = swH * 1.9f;
                const tm::Rect sw{card.x1 - swW - gap * 0.7f, card.y1 - swH - gap * 0.6f, card.x1 - gap * 0.7f, card.y1 - gap * 0.6f};
                if (tap && card.contains(tx, ty))
                {
                    if (i == g_sel || sw.contains(tx, ty))
                        flipFolder = mod.folder, flipOn = !mod.on;
                    g_sel = i;
                }
                const bool sel = i == g_sel;
                dl->AddRectFilled({card.x0, card.y0}, {card.x1, card.y1}, sel ? theme::withAlpha(accent, 0.18f) : pal.surface, m.body * 0.4f);
                dl->AddRect({card.x0, card.y0}, {card.x1, card.y1}, sel ? accent : pal.edge, m.body * 0.4f, 0, sel ? std::max(2.0f, m.px * 2.5f) : m.px);
                dl->AddRectFilled({card.x0, card.y0 + m.body * 0.4f}, {card.x0 + std::max(3.0f, m.px * 4.0f), card.y1 - m.body * 0.4f},
                                  mod.on ? toneColour(d::tone(mod)) : pal.faint);
                const float tx0 = card.x0 + gap * 0.9f, txr = card.x1 - gap * 0.7f;
                theme::bold(dl, m.body, tx0, card.y0 + gap * 0.6f, mod.on ? pal.text : pal.dim, theme::ellipsize(mod.title, m.body, txr - tx0).c_str());
                theme::text(dl, m.small, tx0, card.y0 + gap * 0.6f + m.body * 1.35f, txr, pal.dim, d::modLine(mod));
                const float by = sw.y0 + (sw.y1 - sw.y0 - m.small * 1.45f) * 0.5f;
                const float bx = cardBadge(dl, tx0, by, m.small, mod.on ? toneColour(d::tone(mod)) : pal.faint, d::chipWord(mod));
                if (d::needsRestart(mod.folder))
                    cardBadge(dl, bx + gap * 0.4f, by, m.small, toneColour(5), TR_NOOP("RESTART"));
                tm::drawSwitch(sw, mod.on, accent, false);
            }
            if (rowsAll > g_rowsShown)
                theme::scrollbar(dl, gx1 + gap * 0.4f, bodyY, bodyB, static_cast<float>(g_top), static_cast<float>(g_rowsShown), static_cast<float>(rowsAll));
            if (!n)
                theme::wrapped(dl, m.body, gx0, bodyY, gx1, bodyB, pal.dim,
                               d::modList().mods.empty() && !d::managed() ? d::host().howToInstall
                               : d::modList().mods.empty() ? "No mods yet. Put a mod (.zip, .7z, .rar or a folder) in the mods folder, then Install all (inbox) on the Mods tab."
                                                      : "No mod matches. Choose All, or clear the search.");

            // the details
            const float dx0 = split + gap, dx1 = x1 - gap * 1.5f;
            dl->AddLine({split, bodyY}, {split, bodyB}, pal.separator, m.px);
            if (n)
            {
                const d::Mod &mod = *list[static_cast<size_t>(g_sel)];
                float y = bodyY;
                theme::bold(dl, m.title, dx0, y, pal.text, theme::ellipsize(mod.title, m.title, dx1 - dx0).c_str());
                y += m.title * 1.5f;
                std::string by = mod.author.empty() ? std::string() : ui::gametext::trs(tagged("By {0}", {mod.author}));
                if (!mod.version.empty())
                    by += (by.empty() ? "" : ", ") + ui::gametext::trs(tagged("version {0}", {mod.version}));
                if (!by.empty())
                {
                    theme::text(dl, m.small, dx0, y, dx1, pal.dim, by);
                    y += m.small * 1.5f;
                }
                const float bx = cardBadge(dl, dx0, y, m.small, mod.on ? toneColour(d::tone(mod)) : pal.faint, d::chipWord(mod));
                theme::text(dl, m.small, bx + gap * 0.6f, y + m.small * 0.2f, dx1, pal.dim, !mod.on ? std::string("off") : d::managed() ? tagged("on, priority {0}", {std::to_string(mod.priority)}) : std::string("on"));
                y += m.small * 2.1f;
                std::string text = d::whyLine(mod);
                if (const std::string a = d::startReport(mod); !a.empty())
                    text += "\n\n" + a;
                else if (mod.on && d::needsRestart(mod.folder))
                    text += "\n\n" + tagged("The game started before this mod was switched on or installed: it is taken at the next start.", {});
                for (const std::string &other : mod.conflicts)
                    if (const d::Mod *o = d::modByFolder(other))
                        text += "\n" + tagged(d::winsOver(mod, *o) ? "Same files as {0}: this one wins." : "Same files as {0}: that one wins.", {o->title});
                text += "\n\n" + tagged("{0}", {d::modLine(mod)});
                if (!mod.description.empty())
                    text += "\n\n" + mod.description;
                text += "\n\n" + tagged("The mod's folder in the mods folder: {0}", {mod.folder});
                theme::wrapped(dl, m.small, dx0, y, dx1, bodyB, pal.help, text);
            }
            if (!flipFolder.empty())
                d::switchMod(flipFolder, flipOn);
        }

        std::string cardState()
        {
            const std::vector<const d::Mod *> list = cardList();
            const d::Mod *m = g_sel >= 0 && g_sel < static_cast<int>(list.size()) ? list[static_cast<size_t>(g_sel)] : nullptr;
            return sa_str::fmt("ok open=%d sel=%d n=%zu cols=%d chip=%s restart=%d", g_open ? 1 : 0, g_sel, list.size(), g_cols, g_chip.empty() ? "all" : g_chip.c_str(),
                               d::pendingChanges()) +
                   (m ? " mod=" + m->folder + " on=" + (m->on ? "1" : "0") : std::string());
        }
    }

    void openCards()
    {
        d::modListChanged();
        g_open = true;
        g_openedFrame = ImGui::GetFrameCount();
        g_gesture.reset();
        d::setFormBack([] { openCards(); });
        ui::overlay::swallow();
    }
    bool cardsOpen() { return g_open; }

    void draw()
    {
        if (!g_open)
        {
            d::takeFinished();
            return;
        }
        if (ui::tabmenu::nav().open()) // F5 came over it
        {
            g_open = false;
            return;
        }
        if (ui::pagesCovered())
            return;
        frame();
    }

    void installCardsCommand()
    {
        ui::overlay::declare({"modbay", [] { return g_open; }, [] { openCards(); }, [] { closeCards(false); }, [] { return closeCards(true), true; }});
        ps2control::addCommand("modbay", [](const std::string &args, ps2control::Reply reply) {
            const std::string verb = args.substr(0, args.find(' ')), rest = args.find(' ') == std::string::npos ? "" : args.substr(args.find(' ') + 1);
            if (verb == "open")
                openCards();
            else if (verb == "close")
                closeCards(false);
            else if (verb == "sel")
                g_sel = std::atoi(rest.c_str());
            else if (verb == "toggle")
                switchPicked(cardList());
            else if (verb == "chip")
                stepChip(std::atoi(rest.c_str()));
            else if (!verb.empty() && verb != "state")
                return reply("error modbay open|close|state|sel N|toggle|chip N");
            reply(cardState());
        });
    }
}
