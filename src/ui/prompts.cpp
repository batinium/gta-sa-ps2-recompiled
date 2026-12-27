// [sa] Button prompts, the drawing half (prompts.h).
#include "ui/prompts.h"

#include "ui/gametext.h"
#include "ui/menu_touch.h"
#include "ui/prompts_menus.h"
#include "ui/theme.h"

#include <algorithm>
#include <cmath>

namespace ui::prompts
{
    namespace
    {
        constexpr float kBadge = 1.32f; // a badge's diameter / height in text sizes
        constexpr float kGap = 0.38f;   // between a badge and its label
        constexpr float kSep = 1.1f;    // between two hints

        ImFont *fnt() { return ui::theme::font() ? ui::theme::font() : ImGui::GetFont(); }
        float textW(float size, const std::string &s) { return s.empty() ? 0.0f : fnt()->CalcTextSizeA(size, 1e9f, 0.0f, s.c_str()).x; }

        bool isNewline(const Item &it) { return it.look == Look::Plain && it.label == "\n"; }

        // the PS2 symbol colours (the pause menu's), and the coloured letters of an Xbox / Nintendo pad
        ImU32 psColour(Button b)
        {
            switch (b)
            {
            case Button::Cross: return IM_COL32(110, 150, 235, 255);
            case Button::Circle: return IM_COL32(232, 84, 80, 255);
            case Button::Square: return IM_COL32(226, 128, 186, 255);
            default: return IM_COL32(70, 196, 140, 255); // Triangle
            }
        }
        ImU32 letterColour(Button b, Device d)
        {
            if (d == Device::Nintendo) // the pad's names are by position: B is the bottom button (Cross)
            {
                switch (b)
                {
                case Button::Cross: return IM_COL32(230, 190, 40, 255);   // B, yellow
                case Button::Circle: return IM_COL32(216, 70, 60, 255);   // A, red
                case Button::Square: return IM_COL32(70, 170, 90, 255);   // Y, green
                default: return IM_COL32(70, 130, 220, 255);              // X, blue
                }
            }
            switch (b) // Xbox: A green (bottom), B red (right), X blue (left), Y yellow (top)
            {
            case Button::Cross: return IM_COL32(88, 178, 70, 255);
            case Button::Circle: return IM_COL32(224, 70, 58, 255);
            case Button::Square: return IM_COL32(60, 130, 216, 255);
            default: return IM_COL32(229, 185, 31, 255);
            }
        }

        float capWidth(const Item &it, float size)
        {
            if (it.look == Look::Face)
                return size * kBadge;
            return textW(size * 0.86f, it.cap) + size * 0.8f;
        }

        // one badge at x, vertically centred on cy; returns its width
        float drawBadge(ImDrawList *dl, float x, float cy, float size, const Item &it)
        {
            const ui::theme::Palette &P = ui::theme::palette();
            const float h = size * kBadge;
            const float w = capWidth(it, size);
            if (it.look == Look::Face)
            {
                const ImVec2 c(x + h * 0.5f, cy);
                const float r = h * 0.5f;
                if (it.device == Device::PlayStation)
                {
                    const ImU32 col = psColour(it.face);
                    const float lw = std::max(1.5f, r * 0.2f), a = r * 0.46f;
                    dl->AddCircleFilled(c, r, IM_COL32(24, 22, 30, 235), 24);
                    dl->AddCircle(c, r, IM_COL32(190, 188, 200, 255), 24, std::max(1.0f, r * 0.11f));
                    switch (it.face)
                    {
                    case Button::Cross:
                        dl->AddLine(ImVec2(c.x - a, c.y - a), ImVec2(c.x + a, c.y + a), col, lw);
                        dl->AddLine(ImVec2(c.x - a, c.y + a), ImVec2(c.x + a, c.y - a), col, lw);
                        break;
                    case Button::Circle: dl->AddCircle(c, a * 1.05f, col, 20, lw); break;
                    case Button::Square: dl->AddRect(ImVec2(c.x - a * 0.95f, c.y - a * 0.95f), ImVec2(c.x + a * 0.95f, c.y + a * 0.95f), col, 0.0f, 0, lw); break;
                    default:
                        dl->AddTriangle(ImVec2(c.x, c.y - a * 1.1f), ImVec2(c.x - a * 1.05f, c.y + a * 0.8f), ImVec2(c.x + a * 1.05f, c.y + a * 0.8f), col, lw);
                        break;
                    }
                }
                else // Xbox / Nintendo: a coloured disc with the letter
                {
                    const ImU32 col = letterColour(it.face, it.device);
                    dl->AddCircleFilled(c, r, col, 24);
                    dl->AddCircle(c, r, IM_COL32(255, 255, 255, 70), 24, 1.0f);
                    const float fs = size * 0.95f;
                    const float tw = textW(fs, it.cap);
                    const bool dark = it.device == Device::Xbox && it.face == Button::Triangle;
                    dl->AddText(fnt(), fs, ImVec2(std::round(c.x - tw * 0.5f), std::round(cy - fs * 0.5f)), dark ? IM_COL32(30, 26, 20, 255) : IM_COL32(255, 255, 255, 255),
                                it.cap.c_str());
                }
                return w;
            }
            // a pill (pad) or a key cap (keyboard)
            const float ts = size * 0.86f;
            const ImVec2 a(x, cy - h * 0.5f), b(x + w, cy + h * 0.5f);
            const bool cap = it.look == Look::Cap;
            dl->AddRectFilled(a, b, P.control, cap ? size * 0.22f : h * 0.5f);
            dl->AddRect(a, b, P.controlLine, cap ? size * 0.22f : h * 0.5f, 0, 1.0f);
            if (cap) // the key's lower edge
                dl->AddLine(ImVec2(a.x + size * 0.18f, b.y - 0.5f), ImVec2(b.x - size * 0.18f, b.y - 0.5f), P.accent, std::max(1.0f, size * 0.1f));
            dl->AddText(fnt(), ts, ImVec2(std::round(x + (w - textW(ts, it.cap)) * 0.5f), std::round(cy - ts * 0.5f)), P.text, it.cap.c_str());
            return w;
        }

        // an item's width with its label cut to `room` (0: as it is)
        float widthOf(const Item &it, float size) { return (it.cap.empty() ? 0.0f : capWidth(it, size) + (it.label.empty() ? 0.0f : size * kGap)) + textW(size, gametext::tr(it.label)); }
    }

    Device device()
    {
        Device d = core::prompts::active();
        if (!core::prompts::padPrompts()) // SA_GLYPHS=0: active() says PlayStation, our menus keep their keyboard hints
            d = Device::Keyboard;
        if (d == Device::Keyboard && ui::touchmenu::touchMode())
            return Device::Touch; // the menus are in touch mode (a finger last, or forced) and no pad is the chosen prompt style
        return d;
    }

    std::string confirmWord()
    {
        const Device d = device();
        if (d == Device::Touch)
            return TR_NOOP("Tap");
        const std::string n = core::prompts::name(Button::Cross, d);
        return n.empty() || d == Device::Keyboard ? TR_NOOP("Enter") : n;
    }

    NameFn defaultNames()
    {
        return [](Button b, Device d) { return core::prompts::name(b, d); };
    }

    std::vector<Item> items(const std::vector<Hint> &hints, Device d)
    {
        return resolve(hints, d, defaultNames());
    }
    std::vector<Item> items(const std::vector<Hint> &hints) { return items(hints, device()); }

    float itemWidth(const Item &it, float size) { return widthOf(it, size); }

    float rowWidth(const std::vector<Item> &list, float size)
    {
        float w = 0.0f;
        for (const Item &it : list)
        {
            if (isNewline(it))
                break;
            w += (w > 0.0f ? size * kSep : 0.0f) + widthOf(it, size);
        }
        return w;
    }

    float fitSize(const std::vector<Item> &list, float size, float width)
    {
        float z = size;
        while (z > ui::theme::snap(size * 0.8f) && rowWidth(list, z) > width)
            z = ui::theme::snap(z - std::max(ui::theme::metrics().px, size * 0.04f));
        return z;
    }

    float linesHeight(int lines, float size) { return size * 1.5f * static_cast<float>(std::max(1, lines)); }

    int lineCount(const std::vector<Item> &list, float size, float width)
    {
        int lines = 1;
        float x = 0.0f;
        for (const Item &it : list)
        {
            if (isNewline(it))
            {
                ++lines;
                x = 0.0f;
                continue;
            }
            const float w = widthOf(it, size);
            if (x > 0.0f && x + w > width)
            {
                ++lines;
                x = 0.0f;
            }
            x += w + size * kSep;
        }
        return lines;
    }

    float draw(ImDrawList *dl, float x, float cy, float maxX, float size, const std::vector<Item> &list, ImU32 col, int maxLines)
    {
        if (list.empty() || maxX <= x)
            return 0.0f;
        const float x0 = x, lineH = size * 1.5f;
        int line = 0;
        float cx = x0;
        for (const Item &it : list)
        {
            if (isNewline(it))
            {
                if (maxLines && line + 1 >= maxLines)
                    break;
                ++line;
                cx = x0;
                continue;
            }
            Item cut = it;
            float w = widthOf(cut, size);
            if (cx > x0 && cx + w > maxX) // wrap, or leave the rest out when no more lines are allowed
            {
                if (maxLines && line + 1 >= maxLines)
                {
                    // [sa] ui_audit 2026-11-29: a hint left out is noted like a cut text (it was dropped without a trace)
                    std::string rest;
                    float restW = 0.0f;
                    for (const Item *p = &it; p != list.data() + list.size(); ++p)
                        if (!isNewline(*p))
                        {
                            rest += (rest.empty() ? "" : ", ") + (p->cap.empty() ? std::string() : p->cap + " ") + p->label;
                            restW += size * kSep + widthOf(*p, size);
                        }
                    ui::theme::noteClip("hints left out: " + rest, cx - x0 - size * kSep + restW, maxX - x0); // cx is past a gap already
                    break;
                }
                ++line;
                cx = x0;
            }
            if (cx + w > maxX) // alone on its line and still too wide: the label is cut
            {
                const float badgeW = cut.cap.empty() ? 0.0f : capWidth(cut, size) + (cut.label.empty() ? 0.0f : size * kGap);
                if (badgeW >= maxX - cx)
                    break;
                const std::string full = cut.label;
                cut.label = ui::theme::ellipsize(full, size, maxX - cx - badgeW);
                ui::theme::noteClip(full, textW(size, gametext::tr(full)), maxX - cx - badgeW);
                w = widthOf(cut, size);
            }
            const float cy1 = cy + lineH * static_cast<float>(line);
            float tx = cx;
            if (!cut.cap.empty())
            {
                tx += drawBadge(dl, cx, cy1, size, cut) + (cut.label.empty() ? 0.0f : size * kGap);
            }
            if (!cut.label.empty())
                dl->AddText(fnt(), size, ImVec2(std::round(tx), std::round(cy1 - size * 0.5f - size * 0.04f)), col, gametext::tr(cut.label).c_str());
            cx += w + size * kSep;
        }
        return lineH * static_cast<float>(line + 1);
    }

    float drawRight(ImDrawList *dl, float minX, float cy, float maxX, float size, const std::vector<Item> &list, ImU32 col)
    {
        float w = 0.0f;
        for (const Item &it : list)
            w += widthOf(it, size) + size * kSep;
        w = std::max(0.0f, w - size * kSep);
        const float x = std::max(minX, maxX - w);
        draw(dl, x, cy, maxX, size, list, col, 1);
        return std::min(w, maxX - minX);
    }

    std::string describeAll(Device d)
    {
        std::string out;
        for (const Named &n : everything())
        {
            if (!out.empty())
                out += "\x1e";
            std::string t = plain(resolve(n.hints, d, defaultNames()));
            for (char &c : t)
                if (c == '\n')
                    c = '|';
            out += n.name + "\t" + t;
        }
        return out;
    }
}
