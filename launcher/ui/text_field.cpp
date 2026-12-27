#include "text_field.h"

#include "render/draw.h"
#include "ui/theme.h"
#include "ui/widgets.h"
#include "util/https.h" // wipe
#include "util/str.h" // appendUtf8

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ui
{
    namespace
    {
        Id g_focused = 0; // the field with the focus (0: none)
        std::string (*g_paste)() = nullptr;
        bool g_maskSecrets = false;
        struct PadTyping
        {
            Id field = 0;
            int column = 0, row = 0;
            bool upper = false;
            float fieldY = 0;
            uint64_t frame = 0;
        };
        PadTyping typing;
        // Printable ASCII. Keep both pages the same size for predictable navigation.
        constexpr std::string_view lowerKeys = "1234567890qwertyuiopasdfghjkl;zxcvbnm,./-_=+@[]':?";
        constexpr std::string_view upperKeys = "!@#$%^&*()QWERTYUIOPASDFGHJKL:ZXCVBNM<>?~`{}|\\\"_+=";
        static_assert(lowerKeys.size() == 50 && upperKeys.size() == 50);

        // what a paste may bring: the first line, no control characters, no more than fits
        void takePaste(std::string &text, size_t maxBytes, bool secret, bool whole)
        {
            if (!g_paste)
                return;
            std::string clip = g_paste();
            if (whole)
            {
                for (char &c : clip)
                    c = c == '\r' || c == '\n' ? ' ' : c;
                text.clear();
            }
            const size_t nl = clip.find_first_of("\r\n");
            if (nl != std::string::npos)
                clip.resize(nl);
            for (char c : clip)
            {
                if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F)
                    continue;
                if (text.size() + 1 > maxBytes)
                    break;
                text += c;
            }
            if (secret)
                sa_https::wipe(clip);
            // a cut in the middle of a character would leave invalid UTF-8: back to the last whole one
            while (!text.empty() && (static_cast<unsigned char>(text.back()) & 0x80))
            {
                size_t start = text.size() - 1;
                while (start > 0 && (static_cast<unsigned char>(text[start]) & 0xC0) == 0x80)
                    --start;
                const unsigned char lead = static_cast<unsigned char>(text[start]);
                const size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
                if (text.size() - start >= need)
                    break;
                text.resize(start);
            }
        }

        // The typed characters of this frame go in, in place and with no copy of the text; Backspace takes the last code point off.
        // True when the text changed. The frame's typed-characters list is overwritten once a field has used it.
        bool takeTypingInPlace(std::string &text, size_t maxBytes, bool secret)
        {
            platform::Input &in = platform::input;
            bool changed = false;
            for (char32_t &c : in.text)
            {
                if (c >= 32 && c != 127)
                {
                    std::string tmp;
                    sa_util::appendUtf8(tmp, uint32_t(c));
                    if (text.size() + tmp.size() <= maxBytes)
                    {
                        text += tmp;
                        changed = true;
                    }
                    if (secret)
                        sa_https::wipe(tmp);
                }
                c = 0; // taken: a field the page focuses in this same frame (Tab, Enter) must not type it again
            }
            if (in.key(platform::kKeyBackspace) && !text.empty())
            {
                size_t cut = text.size() - 1;
                for (; cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80; --cut)
                {
                }
                if (secret)
                    std::memset(text.data() + cut, 0, text.size() - cut);
                text.resize(cut);
                changed = true;
            }
            return changed;
        }
    }

    void routePadTyping()
    {
        if (!typing.field)
            return;
        auto &in = platform::input;
        if (typing.field != g_focused || typing.frame != state.frame || !platform::window.focused ||
            in.pressed[platform::kMouseLeft] || !in.text.empty() || in.key(platform::kKeyEscape))
        {
            if (in.key(platform::kKeyEscape))
            {
                in.keyPressed[platform::kKeyEscape] = false;
                g_focused = 0;
            }
            typing = {};
            return;
        }
        int &x = typing.column, &y = typing.row;
        const int across = y == 5 ? 4 : 10;
        if (in.padDirection == platform::kKeyLeft || in.padDirection == platform::kKeyRight)
            x = (x + (in.padDirection == platform::kKeyLeft ? across - 1 : 1)) % across;
        if (in.padDirection == platform::kKeyUp || in.padDirection == platform::kKeyDown)
        {
            y = (y + (in.padDirection == platform::kKeyUp ? 5 : 1)) % 6;
            x = int((x + 0.5f) * (y == 5 ? 4 : 10) / across);
        }
        in.padDirection = 0;
        if (in.padStep)
        {
            if (in.shift)
                typing.upper = !typing.upper;
            else
                in.keyPressed[platform::kKeyBackspace] = true;
            in.padStep = in.keyPressed[platform::kKeyTab] = false;
        }
        if (!in.key(platform::kKeyEnter))
            return;
        if (y == 5 && x == 3)
        {
            in.padActivate = false; // do not reopen the grid with the same press
            typing = {}; // let the field receive Enter
            return;
        }
        in.padActivate = in.keyPressed[platform::kKeyEnter] = false;
        if (y < 5)
            in.text.push_back((typing.upper ? upperKeys : lowerKeys)[10 * y + x]);
        else if (x == 0)
            typing.upper = !typing.upper;
        else if (x == 1)
            in.text.push_back(' ');
        else
            in.keyPressed[platform::kKeyBackspace] = true;
    }

    void drawPadTyping()
    {
        if (!typing.field || typing.frame != state.frame || typing.field != g_focused)
            return;
        const float width = std::max(px(10), std::min(render::draw.width - px(16), px(500)));
        const float height = std::min(render::draw.height * 0.46f, px(260));
        const Rect panel{(render::draw.width - width) * 0.5f,
                         typing.fieldY < render::draw.height * 0.5f ? render::draw.height - height - px(6) : px(6),
                         width, height};
        const auto layer = render::setLayer(render::Layer::Overlay);
        render::rect(panel, theme::kSurfaceTop, px(10));
        const float line = height / 6;
        const float size = std::min(px(17), line * 0.55f);
        const std::string_view keys = typing.upper ? upperKeys : lowerKeys;
        constexpr std::string_view actions[] = {"LB  Aa", "[     ]", "RB  <-", "OK"};
        for (int y = 0; y < 6; ++y)
        {
            const float step = width / (y == 5 ? 4 : 10);
            for (int x = 0; x < (y == 5 ? 4 : 10); ++x)
            {
                const bool on = y == typing.row && x == typing.column;
                const Rect cell{panel.x + x * step, panel.y + y * line, step, line};
                render::rect(cell.inset(px(2)), on ? theme::kPink : theme::kWell, px(6));
                label(render::kFontSemibold, size, cell, on ? theme::kBase : theme::kText,
                      y == 5 ? actions[x] : keys.substr(y * 10 + x, 1), Align::Centre);
            }
        }
        render::setLayer(layer);
    }

    void focusField(std::string_view idLabel)
    {
        g_focused = id(idLabel);
        // A form may advance from one field to the next on Enter. Move the ring
        // after this frame so the same confirm cannot also activate that field.
        if (state.focusVisible)
            requestFocus(g_focused);
    }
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

    void setPasteSource(std::string (*source)()) { g_paste = source; }
    void setSecretsMasked(bool on) { g_maskSecrets = on; }

    void wipeText(std::string &text)
    {
        sa_https::wipe(text);
        text.clear();
    }

    FieldEvent textField(std::string_view idLabel, Rect r, std::string &text, std::string_view placeholder, size_t maxBytes)
    {
        return textFieldEx(idLabel, r, text, placeholder, maxBytes, FieldOptions());
    }

    FieldEvent textFieldEx(std::string_view idLabel, Rect r, std::string &text, std::string_view placeholder, size_t maxBytes, const FieldOptions &opt)
    {
        const Id me = id(idLabel);
        const platform::Input &in = platform::input;
        const Rect box = r;
        const Rect hit{r.x, r.y, std::max(0.0f, r.w - opt.rightRoom), r.h}; // the show button has the rest
        const bool over = mouseOver(hit);
        // a finger: the field takes the focus on a tap (a drag that starts on it scrolls the page and opens no keyboard)
        const Interaction field = interact(me, hit, true);
        const bool tapped = state.touch && field.clicked;
        if (in.padDirection || in.padStep)
            g_focused = 0;
        const bool startTyping = in.padActivate && in.key(platform::kKeyEnter) && !typing.field;
        if (field.focused && state.focusVisible && field.clicked && (g_focused != me || startTyping))
        {
            if (startTyping)
                typing.field = me;
            g_focused = me;
            platform::input.keyPressed[platform::kKeyEnter] = false;
        }
        if (in.pressed[platform::kMouseLeft] && inputAllowed())
        {
            if (over && !state.touch)
                g_focused = me;
            else if (!over && g_focused == me && !mouseOver(box))
                g_focused = 0;
        }
        if (tapped)
            g_focused = me;
        bool focused = g_focused == me;
        FieldEvent event = FieldEvent::None;
        if (focused && inputAllowed())
        {
            const bool paste = in.ctrl && in.key('V');
            if (opt.secret)
            {
                if (takeTypingInPlace(text, maxBytes, true))
                    event = FieldEvent::Changed;
            }
            else
            {
                const std::string before = text;
                takeTypingInPlace(text, maxBytes, false);
                if (text != before)
                    event = FieldEvent::Changed;
            }
            if (paste)
            {
                const size_t was = text.size();
                takePaste(text, maxBytes, opt.secret, opt.wholePaste);
                if (text.size() != was || opt.wholePaste)
                    event = FieldEvent::Changed;
            }
            if (in.key(platform::kKeyEnter))
            {
                event = FieldEvent::Enter;
                platform::input.keyPressed[platform::kKeyEnter] = false; // taken: a field the page focuses in this same frame must not see the same press
            }
            else if (in.key(platform::kKeyTab))
            {
                event = FieldEvent::Tab;
                platform::input.keyPressed[platform::kKeyTab] = false;
                ui::state.focus = 0; // the page moves between its fields itself: the toolkit's Tab (to the next button) must not also act, nor a later Enter press it
                ui::state.focusVisible = false;
            }
            if (in.key(platform::kKeyEscape))
            {
                g_focused = 0;
                focused = false;
            }
        }
        render::rectEx(r, theme::kWell, theme::kWellBottom, px(10), focused ? theme::kPink : theme::ink(0.10f), px(1.2f));
        if (over)
            ui::setCursor(platform::Cursor::Text);
        focusRing(hit, field.w->focus, px(10));
        const Rect inner{r.x + px(12), r.y, r.w - px(24) - opt.rightRoom, r.h};
        const float size = px(theme::bodyText());
        const bool dots = opt.secret && (!opt.reveal || g_maskSecrets);
        if (text.empty())
            label(render::kFontBody, size, inner, theme::kFaint, placeholder);
        else if (dots)
        {
            // one dot (U+2022) for each character; never the text
            size_t chars = 0;
            for (unsigned char c : text)
                chars += (c & 0xC0) != 0x80;
            std::string shown;
            for (size_t i = 0; i < std::min<size_t>(chars, 64); ++i)
                shown += "\xE2\x80\xA2";
            label(render::kFontBody, size, inner, theme::kText, fieldTail(size, shown, inner.w));
        }
        else
            label(render::kFontBody, size, inner, theme::kText, fieldTail(size, text, inner.w));
        if (focused)
        {
            if (typing.field == me && inputAllowed())
            {
                typing.frame = state.frame;
                typing.fieldY = r.cy() + render::draw.dy;
            }
            else
                platform::wantTextInput(true, opt.kind);
            if (std::fmod(state.wall, 1.0) < 0.55 && !g_maskSecrets)
            {
                float w = 0;
                if (!text.empty())
                {
                    if (dots)
                    {
                        size_t chars = 0;
                        for (unsigned char c : text)
                            chars += (c & 0xC0) != 0x80;
                        std::string shown;
                        for (size_t i = 0; i < std::min<size_t>(chars, 64); ++i)
                            shown += "\xE2\x80\xA2";
                        w = std::min(render::measure(render::kFontBody, size, shown), inner.w);
                    }
                    else
                        w = std::min(render::measure(render::kFontBody, size, text), inner.w);
                }
                render::rect({inner.x + w + px(1), r.y + px(9), px(1.5f), r.h - px(18)}, theme::kText);
            }
            wakeAt(state.wall + 0.3);
        }
        return event;
    }
}
