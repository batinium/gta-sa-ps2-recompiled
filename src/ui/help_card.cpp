// See help_card.h: the help block's "more" tag and the help card (moved here from settings_menu.cpp so F5 shares it).
#include "ui/help_card.h"

#include "ui/list_scroll.h"
#include "ui/prompts.h"
#include "ui/theme.h"

#include "imgui.h"

#include <algorithm>
#include <cfloat>

namespace ui::helpcard
{
    namespace
    {
        // the card's text as one item of a list, so list::ListView scrolls it (drag, wheel, thumb)
        const list::Layout &textLayout(const Card &c)
        {
            static list::Layout l;
            l.uniform(1, c.textH);
            return l;
        }
    } // namespace

    std::string moreTag(bool tabKey)
    {
        const prompts::Device d = prompts::device();
        if (d == prompts::Device::Keyboard)
            return tabKey ? "Tab: more" : "click: more";
        return d == prompts::Device::Touch ? "more \xE2\x80\xBA" : "more"; // U+203A
    }

    Block fitBlock(const std::string &help, float size, float fs, const touchmenu::Rect &well, const touchmenu::Rect &text, bool canCut,
                   bool tabKey)
    {
        Block b;
        b.help = help;
        b.tabKey = tabKey;
        b.well = well;
        b.text = text;
        const float boxH = text.y1 - text.y0;
        b.line = theme::fitSentences(help, size, text.x1 - text.x0, boxH);
        if (!canCut || (b.line == help && theme::wrapFits(help, size, text.x1 - text.x0, boxH)))
            return b;
        b.cut = true;
        b.moreX0 = text.x1 - theme::font()->CalcTextSizeA(size, FLT_MAX, 0.0f, moreTag(tabKey).c_str()).x;
        b.text.x1 = b.moreX0 - fs * 0.5f;
        b.line = theme::fitSentences(help, size, b.text.x1 - b.text.x0, boxH);
        return b;
    }

    void drawBlock(ImDrawList *dl, const Block &b, float size, ImU32 col)
    {
        // word-wrapped; a long text steps down a little, then its last line ends in an ellipsis (a cut one has "more" and the
        // card instead, so it is not noted for ui_audit)
        theme::wrapped(dl, size, b.text.x0, b.text.y0, b.text.x1, b.text.y1, col, b.line, !b.cut);
        if (b.cut)
        {
            const std::string more = moreTag(b.tabKey);
            dl->AddText(theme::font(), size, ImVec2(b.moreX0, b.text.y1 - theme::lineAdvance(size)), theme::palette().accentHi, more.c_str());
        }
    }

    Card cardIn(const touchmenu::Rect &box, float size, float pad, const std::string &help)
    {
        Card c;
        const float lh = theme::lineAdvance(size);
        c.box = box;
        c.text = {box.x0 + pad * 0.65f, box.y0 + pad * 0.5f + lh * 1.4f, box.x1 - pad * 1.0f, box.y1 - pad * 0.4f - lh * 1.3f};
        c.textH = theme::font()->CalcTextSizeA(size, FLT_MAX, c.text.x1 - c.text.x0, help.c_str()).y;
        return c;
    }

    void scrollCard(const Card &c, State &st, touchmenu::Gesture &g, float wheel, float size)
    {
        list::ListView hv(c.text, textLayout(c), st.scroll);
        hv.drag(g, c.box);
        if (wheel != 0.0f)
            hv.scrollBy(-wheel * 3.0f * theme::lineAdvance(size));
        hv.clamp();
    }

    void drawCard(ImDrawList *dl, const Card &c, State &st, float size, float pad, float fs, const std::string &title, const std::string &help)
    {
        const theme::Palette &P = theme::palette();
        const float lh = theme::lineAdvance(size);
        // opaque: the rows under it must not show through (the surface colour alone is see-through)
        dl->AddRectFilled(ImVec2(c.box.x0, c.box.y0), ImVec2(c.box.x1, c.box.y1), theme::withAlpha(P.panel, 1.0f), fs * 0.3f);
        dl->AddRectFilled(ImVec2(c.box.x0, c.box.y0), ImVec2(c.box.x1, c.box.y1), P.surface, fs * 0.3f);
        dl->AddRect(ImVec2(c.box.x0, c.box.y0), ImVec2(c.box.x1, c.box.y1), P.accent, fs * 0.3f, 0, std::max(theme::metrics().px, 1.0f));
        if (!title.empty())
            theme::text(dl, size, c.text.x0, c.box.y0 + pad * 0.5f, c.text.x1, P.accentHi, title);
        const list::ListView hv(c.text, textLayout(c), st.scroll);
        dl->PushClipRect(ImVec2(c.text.x0, c.text.y0), ImVec2(c.text.x1 + theme::metrics().px, c.text.y1), true);
        dl->AddText(theme::font(), size, ImVec2(c.text.x0, hv.itemTop(0)), P.help, help.c_str(), nullptr, c.text.x1 - c.text.x0);
        dl->PopClipRect();
        float tf = 0.0f, ts = 0.0f, tt = 0.0f;
        hv.thumb(tf, ts, tt);
        theme::scrollbar(dl, c.box.x1 - pad * 0.45f, c.text.y0, c.text.y1, tf, ts, tt);
        const prompts::Device d = prompts::device();
        const std::string closeHint = d == prompts::Device::Touch ? "tap to close" : d == prompts::Device::Keyboard ? "click, Tab or Backspace: close" : "close: back";
        const std::string scrollHint = d == prompts::Device::Touch ? "  \xC2\xB7  drag: scroll" : "  \xC2\xB7  wheel, Up / Down, stick: scroll"; // U+00B7
        theme::text(dl, size, c.text.x0, c.box.y1 - pad * 0.3f - lh, c.text.x1, P.dim, hv.scrolls() ? closeHint + scrollHint : closeHint);
    }

    void onKey(State &st, const Block &b, bool key)
    {
        if (st.open && (!b.cut || b.help != st.of)) // another row / page, or the help became whole (a wider panel)
            st.open = false;
        if (key && b.cut)
            st.open = !st.open, st.scroll = 0.0f, st.of = b.help;
    }

    bool onTap(State &st, const Block &b, float x, float y)
    {
        if (st.open) // a tap on the card (or anywhere) closes it
        {
            st.open = false;
            return true;
        }
        if (b.cut && b.well.contains(x, y)) // a tap on a cut help line opens the card
        {
            st.open = true, st.scroll = 0.0f, st.of = b.help;
            return true;
        }
        return false;
    }
} // namespace ui::helpcard
