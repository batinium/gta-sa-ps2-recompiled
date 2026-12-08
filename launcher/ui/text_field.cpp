#include "text_field.h"

#include "render/draw.h"
#include "ui/theme.h"
#include "ui/widgets.h"
#include "util/str.h" // appendUtf8

#include <algorithm>
#include <cmath>

namespace ui
{
    namespace
    {
        Id g_focused = 0; // the field with the focus (0: none)

        // the typed characters of this frame go in; Backspace takes the last code point off. True when the text changed.
        bool takeTyping(std::string &text, size_t maxBytes)
        {
            const platform::Input &in = platform::input;
            const std::string before = text;
            for (char32_t c : in.text)
            {
                std::string one;
                if (c >= 32 && c != 127)
                    sa_util::appendUtf8(one, uint32_t(c));
                if (!one.empty() && text.size() + one.size() <= maxBytes)
                    text += one;
            }
            if (in.key(platform::kKeyBackspace) && !text.empty())
            {
                size_t cut = text.size() - 1;
                for (; cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80; --cut)
                {
                }
                text.resize(cut);
            }
            return text != before;
        }
    }

    void focusField(std::string_view idLabel) { g_focused = id(idLabel); }
    void clearFieldFocus() { g_focused = 0; }
    bool fieldFocused(std::string_view idLabel) { return g_focused != 0 && g_focused == id(idLabel); }

    std::string fieldTail(float size, const std::string &text, float width)
    {
        if (render::measure(render::kFontBody, size, text) <= width)
            return text;
        const std::string ellipsis = "\xE2\x80\xA6";
        std::string tail = text;
        while (!tail.empty() && render::measure(render::kFontBody, size, ellipsis + tail) > width)
        {
            size_t n = 1;
            while (n < tail.size() && (static_cast<unsigned char>(tail[n]) & 0xC0) == 0x80)
                ++n;
            tail.erase(0, n);
        }
        return ellipsis + tail;
    }

    FieldEvent textField(std::string_view idLabel, Rect r, std::string &text, std::string_view placeholder, size_t maxBytes)
    {
        const Id me = id(idLabel);
        const platform::Input &in = platform::input;
        const bool over = mouseOver(r);
        // a finger: the field takes the focus on a tap (a drag that starts on it scrolls the page and opens no keyboard)
        const bool tapped = state.touch && interact(me, r, false).clicked;
        if (in.pressed[platform::kMouseLeft] && inputAllowed())
        {
            if (over && !state.touch)
                g_focused = me;
            else if (!over && g_focused == me)
                g_focused = 0;
        }
        if (tapped)
            g_focused = me;
        bool focused = g_focused == me;
        FieldEvent event = FieldEvent::None;
        if (focused && inputAllowed())
        {
            if (takeTyping(text, maxBytes))
                event = FieldEvent::Changed;
            if (in.key(platform::kKeyEnter))
                event = FieldEvent::Enter;
            if (in.key(platform::kKeyEscape))
            {
                g_focused = 0;
                focused = false;
            }
        }
        render::rectEx(r, theme::kWell, theme::kWellBottom, px(10), focused ? theme::kPink : theme::ink(0.10f), px(1.2f));
        if (over)
            ui::setCursor(platform::Cursor::Text);
        const Rect inner{r.x + px(12), r.y, r.w - px(24), r.h};
        const float size = px(theme::bodyText());
        if (text.empty())
            label(render::kFontBody, size, inner, theme::kFaint, placeholder);
        else
            label(render::kFontBody, size, inner, theme::kText, fieldTail(size, text, inner.w));
        if (focused)
        {
            platform::wantTextInput(true);
            if (std::fmod(state.wall, 1.0) < 0.55)
            {
                const float w = text.empty() ? 0 : std::min(render::measure(render::kFontBody, size, text), inner.w);
                render::rect({inner.x + w + px(1), r.y + px(9), px(1.5f), r.h - px(18)}, theme::kText);
            }
            wakeAt(state.wall + 0.3);
        }
        return event;
    }
}
