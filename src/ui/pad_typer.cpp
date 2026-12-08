// See pad_typer.h.
#include "ui/pad_typer.h"

#include "ui/prompts.h"
#include "ui/prompts_menus.h"
#include "ui/theme.h"

#include "imgui.h"

#include <algorithm>
#include <chrono>
#include <cstring>

namespace ui::padtype
{
    void Buttons::begin()
    {
        t = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        const bool on = platform::gamepadConnected();
        for (int b = 0; b < platform::GAMEPAD_BUTTON_COUNT; ++b)
        {
            prev[b] = now[b];
            now[b] = on && platform::gamepadButton(static_cast<platform::GamepadButton>(b));
            if (now[b] && !prev[b])
                next[b] = t + 0.38;
        }
    }
    bool Buttons::repeat(platform::GamepadButton b)
    {
        if (edge(b))
            return true;
        if (now[b] && t >= next[b])
        {
            next[b] = t + 0.07;
            return true;
        }
        return false;
    }

    const char *Typer::chars(int s)
    {
        static const char *k[4] = {"abcdefghijklmnopqrstuvwxyz", "ABCDEFGHIJKLMNOPQRSTUVWXYZ", "0123456789", "./-_~:\\'()+,=@#"};
        return k[s & 3];
    }
    int Typer::len() const { return static_cast<int>(std::strlen(chars(set))); }
    char Typer::cur() const { return chars(set)[std::clamp(pos, 0, len() - 1)]; }
    Out Typer::update(Buttons &pad)
    {
        Out o;
        if (pad.repeat(platform::GAMEPAD_DPAD_LEFT))
            pos = (pos + len() - 1) % len();
        if (pad.repeat(platform::GAMEPAD_DPAD_RIGHT))
            pos = (pos + 1) % len();
        if (pad.edge(platform::GAMEPAD_DPAD_UP))
            set = (set + 3) & 3, pos = 0;
        if (pad.edge(platform::GAMEPAD_DPAD_DOWN))
            set = (set + 1) & 3, pos = 0;
        if (pad.edge(platform::GAMEPAD_SOUTH))
            o.add = cur();
        if (pad.edge(platform::GAMEPAD_WEST))
            o.add = ' ';
        o.back = pad.repeat(platform::GAMEPAD_EAST);
        o.toggle = pad.edge(platform::GAMEPAD_NORTH);
        o.done = pad.edge(platform::GAMEPAD_START);
        o.cancel = pad.edge(platform::GAMEPAD_BACK);
        return o;
    }

    bool padActive()
    {
        const ui::prompts::Device d = ui::prompts::device();
        return platform::gamepadConnected() && d != ui::prompts::Device::Keyboard && d != ui::prompts::Device::Touch;
    }

    void draw(const Typer &typer, ImDrawList *dl, ImFont *font, float fs, float x, float yBottom, float w, bool pathPrompt)
    {
        const ui::theme::Palette &P = ui::theme::palette();
        const std::vector<ui::prompts::Item> items = ui::prompts::items(ui::prompts::padTypeHints(pathPrompt));
        const float hs = fs * 0.68f, hw = w - fs;
        const float hintH = ui::prompts::linesHeight(std::min(2, ui::prompts::lineCount(items, hs, hw)), hs);
        const float cw = fs * 1.5f, rowH = fs * 1.9f;
        const float bh = fs * 0.5f + rowH + fs * 0.3f + hintH + fs * 0.4f, y = yBottom - bh;
        dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + bh), P.header, fs * 0.4f);
        dl->AddRect(ImVec2(x, y), ImVec2(x + w, y + bh), P.accent, fs * 0.4f, 0, 1.5f);
        static const char *setNames[4] = {"letters", "capitals", "digits", "signs"};
        const int len = typer.len();
        const int cells = std::max(3, std::min(len, static_cast<int>((w - fs * 8.0f) / cw) | 1));
        dl->AddText(font, fs * 0.7f, ImVec2(x + fs * 0.5f, y + fs * 0.55f + rowH * 0.5f - fs * 0.35f), P.dim, setNames[typer.set & 3]);
        const float gx = x + fs * 5.2f;
        for (int i = 0; i < cells; ++i)
        {
            const int off = i - cells / 2;
            if (len < cells && (off + typer.pos < 0 || off + typer.pos >= len))
                continue;
            const int idx = ((typer.pos + off) % len + len) % len;
            const char ch[2] = {Typer::chars(typer.set)[idx], 0};
            const float cx = gx + static_cast<float>(i) * cw;
            const bool sel = off == 0;
            if (sel)
                dl->AddRectFilled(ImVec2(cx, y + fs * 0.5f), ImVec2(cx + cw - 2.0f, y + fs * 0.5f + rowH), P.accent, fs * 0.3f);
            const ImVec2 ts = font->CalcTextSizeA(fs * 1.1f, 1e9f, 0.0f, ch);
            dl->AddText(font, fs * 1.1f, ImVec2(cx + (cw - 2.0f - ts.x) * 0.5f, y + fs * 0.5f + (rowH - ts.y) * 0.5f), sel ? P.onAccent : P.text, ch);
        }
        ui::prompts::draw(dl, x + fs * 0.5f, y + fs * 0.5f + rowH + fs * 0.3f + hs * 0.75f, x + w - fs * 0.5f, hs, items, P.dim, 2);
    }
}
