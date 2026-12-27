// See menu_touch.h. The Dear ImGui half: touch mode, the pointer, and the drawn arrows / switches / buttons.
#include "ui/menu_touch.h"
#include "ui/menu_fit.h"
#include "ui/gametext.h"

#include "platform/second_screen.h"
#include "platform/touch/touch.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "ui/pad_nav.h"
#include "ui/theme.h"

#include "imgui.h"

#include <algorithm>
#include <cmath>

namespace ui::touchmenu
{
    namespace
    {
        // the shared look (ui/theme.h)
        const theme::Palette &P() { return theme::palette(); }
        ImU32 alpha(ImU32 c, float a) { return theme::withAlpha(c, a); }

        void text(ImDrawList *dl, float size, const Rect &r, ImU32 c, const char *s, float align) // align 0 left .. 1 right
        {
            const float sz = theme::snap(size);
            dl->PushClipRect(ImVec2(r.x0, r.y0), ImVec2(r.x1, r.y1), true);
            theme::text(dl, sz, r.x0, r.cy() - sz * 0.5f - theme::metrics().px, r.x1, c, s ? s : "", align);
            dl->PopClipRect();
        }
    }

    namespace
    {
        Rect g_lastClose;
        int g_lastCloseFrame = -100;
    }

    bool lastCloseButton(float &fx, float &fy)
    {
        if (ImGui::GetFrameCount() - g_lastCloseFrame > 3 || g_lastClose.empty())
            return false;
        const ImGuiViewport *vp = ImGui::GetMainViewport();
        fx = (g_lastClose.cx() - vp->Pos.x) / std::max(1.0f, vp->Size.x);
        fy = (g_lastClose.cy() - vp->Pos.y) / std::max(1.0f, vp->Size.y);
        return true;
    }

    bool touchMode()
    {
        const int forced = settings::value("touch.menus"); // 0 auto, 1 on, 2 off
        if (forced == 1)
            return true;
        if (forced == 2)
            return false;
        // a menu laid out for the mouse changes to finger sizes only after the first finger is up: the tap hits what it saw
        // (with the change on touch down, a tap on the close button landed on A+)
        const ImGuiIO &io = ImGui::GetIO();
        static double mouseAt = 0.0;
        static bool fingers = false;
        if (io.MouseSource != ImGuiMouseSource_TouchScreen)
            mouseAt = ImGui::GetTime(), fingers = false;
        else if (!io.MouseDown[0] && !io.MouseReleased[0] && io.MouseReleasedTime[0] > mouseAt)
            fingers = true;
        return touch::touchPrimary() || fingers;
    }

    float targetSize(float scale)
    {
        // 44 points (the platforms' guideline); about 7 mm where a UI coordinate is a small pixel (Android)
        const theme::Metrics &m = theme::metrics();
        const bool touch = touchMode();
        float t = platform::second::inScope() ? std::max(40.0f, 44.0f * touch::uiUnit()) :
                  touch && menufit::responsiveOn() ? menufit::touchTarget(touch::uiUnit(), m.x1 - m.x0, m.y1 - m.y0) :
                  std::max(40.0f, 32.0f * touch::uiUnit());
        if (!touch) // a mouse needs no finger target: the arrows follow the text, so small menus keep room for labels
            t = std::min(t, theme::metrics().body * 2.4f);
        return t * std::max(0.5f, scale);
    }

    float barWidth(float pad) { return touchMode() ? std::round(pad * 0.55f) : 0.0f; }
    float barGrip(float pad) { return touchMode() ? std::max(pad, targetSize(0.5f)) : 0.0f; }

    float rowHeight(float rowH) { return touchMode() ? std::max(rowH, std::round(targetSize())) : rowH; }

    float topInset()
    {
        const float b = touch::topRowBottom();
        return b > 0.0f ? b + 4.0f : 0.0f;
    }

    Pointer pointer()
    {
        const ImGuiIO &io = ImGui::GetIO();
        Pointer p;
        p.t = ImGui::GetTime();
        p.touch = io.MouseSource == ImGuiMouseSource_TouchScreen;
        if (!ImGui::IsMousePosValid(&io.MousePos))
        {
            p.x = p.y = kNowhere;
            return p;
        }
        if (ps2control::hiddenMode() && !p.touch) // a hidden run has no real mouse: only the `touch` command's fingers
            return p;
        p.x = io.MousePos.x;
        p.y = io.MousePos.y;
        p.down = io.MouseDown[0];
        p.wheel = io.MouseWheel;
        p.moved = io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f;
        return p;
    }

    void feed(Gesture &g, const Pointer &p)
    {
        const float slop = std::max(8.0f, 7.0f * touch::uiUnit());
        g.update(p.down, p.x, p.y, p.t, p.touch ? slop : slop * 0.6f, p.touch);
    }

    void drawArrow(const Rect &r, bool right, uint32_t accent, bool enabled, bool selected)
    {
        ImDrawList *dl = ImGui::GetForegroundDrawList();
        const float s = std::min(r.x1 - r.x0, r.y1 - r.y0) * 0.8f;
        const ImVec2 c(r.cx(), r.cy());
        const ImVec2 a(c.x - s * 0.5f, c.y - s * 0.5f), b(c.x + s * 0.5f, c.y + s * 0.5f);
        dl->AddRectFilled(a, b, selected ? alpha(accent, 0.22f) : P().control, s * 0.26f);
        dl->AddRect(a, b, selected ? alpha(accent, 0.8f) : P().controlLine, s * 0.26f, 0, std::max(1.0f, theme::metrics().px));
        const float t = s * 0.2f, d = right ? 1.0f : -1.0f;
        const ImU32 ink = enabled ? (selected ? accent : P().text) : alpha(P().dim, 0.5f);
        dl->AddTriangleFilled(ImVec2(c.x + d * t * 1.1f, c.y), ImVec2(c.x - d * t * 0.8f, c.y - t * 1.3f), ImVec2(c.x - d * t * 0.8f, c.y + t * 1.3f), ink);
    }

    void drawSwitch(const Rect &r, bool on, uint32_t accent, bool locked)
    {
        ImDrawList *dl = ImGui::GetForegroundDrawList();
        const float ph = std::min({(r.y1 - r.y0) * 0.6f, (r.x1 - r.x0) * 0.5f, theme::metrics().body * 1.3f}), pw = ph * 2.0f; // the same pill in a tall row
        const ImVec2 p0(r.x1 - pw, r.cy() - ph * 0.5f);
        dl->AddRectFilled(p0, ImVec2(p0.x + pw, p0.y + ph), on ? (locked ? alpha(accent, 0.45f) : accent) : P().control, ph * 0.5f);
        if (!on)
            dl->AddRect(p0, ImVec2(p0.x + pw, p0.y + ph), P().controlLine, ph * 0.5f, 0, std::max(1.0f, theme::metrics().px));
        const float kx = on ? p0.x + pw - ph * 0.5f : p0.x + ph * 0.5f;
        dl->AddCircleFilled(ImVec2(kx, p0.y + ph * 0.5f), ph * 0.36f, on ? P().textSel : P().dim);
    }

    void drawGo(const Rect &r, uint32_t accent, const char *label)
    {
        ImDrawList *dl = ImGui::GetForegroundDrawList();
        const float h = std::min(r.y1 - r.y0, (r.x1 - r.x0)) * 0.78f;
        const Rect b{r.x0 + 2.0f, r.cy() - h * 0.5f, r.x1 - 2.0f, r.cy() + h * 0.5f};
        dl->AddRectFilled(ImVec2(b.x0, b.y0), ImVec2(b.x1, b.y1), accent, h * 0.3f);
        const std::string &word = gametext::tr(label); // another language's word may be longer than "Go"
        const float size = h * 0.48f, w = theme::font()->CalcTextSizeA(size, 1e9f, 0.0f, word.c_str()).x, room = b.x1 - b.x0 - 4.0f;
        text(dl, w > room ? size * room / w : size, b, P().onAccent, word.c_str(), 0.5f);
    }

    void headerRects(float x0, float y0, float x1, float headH, bool back, Rect &backRect, Rect &closeRect)
    {
        const float s = std::min(headH - 6.0f, targetSize());
        const float y = y0 + (headH - s) * 0.5f;
        closeRect = {x1 - s - 4.0f, y, x1 - 4.0f, y + s};
        backRect = back ? Rect{x0 + 4.0f, y, x0 + 4.0f + s, y + s} : Rect{};
    }

    float headerTextRight(const Rect &closeRect) { return closeRect.x0 - (closeRect.x1 - closeRect.x0) * 2.0f; }

    void stepMenuSize(int dir)
    {
        const settings::Spec *spec = settings::byKey("ui.scale");
        if (!spec || spec->choices.empty())
            return;
        const int now = settings::value("ui.scale");
        int next = now;
        for (const settings::Choice &c : spec->choices) // in ascending order
        {
            if (dir > 0 && c.value > now)
            {
                next = c.value;
                break;
            }
            if (dir < 0 && c.value < now)
                next = c.value;
        }
        if (next != now)
            settings::set("ui.scale", next);
    }

    namespace
    {
        // the size buttons' input, once per frame whichever menu drew them
        void sizeInput(const Rect &minus, const Rect &plus, bool padSticks)
        {
            static Gesture gesture;
            static int lastFrame = -100;
            static unsigned padWas = 0;
            const int frame = ImGui::GetFrameCount();
            if (frame == lastFrame)
                return;
            const bool fresh = frame - lastFrame > 1; // the menu just opened: nothing held counts
            lastFrame = frame;
            const unsigned buttons = padnav::readPlatform().buttons;
            const unsigned sticks = !padSticks || (buttons & padnav::pbit(platform::GAMEPAD_BACK)) // Select + R3 is Capture now
                                        ? 0u
                                        : buttons & (padnav::pbit(platform::GAMEPAD_LEFT_STICK) | padnav::pbit(platform::GAMEPAD_RIGHT_STICK));
            const unsigned edge = fresh ? 0u : sticks & ~padWas;
            padWas = sticks;
            if (fresh)
                gesture.reset();
            feed(gesture, pointer());
            int dir = 0;
            if (!fresh && gesture.tapped())
                dir = minus.contains(gesture.downX(), gesture.downY()) ? -1 : plus.contains(gesture.downX(), gesture.downY()) ? 1 : 0;
            if (edge)
                dir = edge & padnav::pbit(platform::GAMEPAD_RIGHT_STICK) ? 1 : -1;
            if (dir)
                stepMenuSize(dir);
        }
    }

    void headerButtons(float x0, float y0, float x1, float headH, bool back, uint32_t accent, Rect &backRect, Rect &closeRect,
                       bool padSticks)
    {
        ImDrawList *dl = ImGui::GetForegroundDrawList();
        headerRects(x0, y0, x1, headH, back, backRect, closeRect);
        g_lastClose = closeRect;
        g_lastCloseFrame = ImGui::GetFrameCount();
        const float s = closeRect.x1 - closeRect.x0;
        auto key = [&](const Rect &r) {
            dl->AddRectFilled(ImVec2(r.x0 + 3.0f, r.y0 + 3.0f), ImVec2(r.x1 - 3.0f, r.y1 - 3.0f), P().control, s * 0.22f);
            dl->AddRect(ImVec2(r.x0 + 3.0f, r.y0 + 3.0f), ImVec2(r.x1 - 3.0f, r.y1 - 3.0f), P().controlLine, s * 0.22f, 0, std::max(1.0f, theme::metrics().px));
        };
        const float k = s * 0.17f, th = std::max(2.0f, s * 0.06f);
        const Rect plus{closeRect.x0 - s, closeRect.y0, closeRect.x0, closeRect.y1}, minus{plus.x0 - s, plus.y0, plus.x0, plus.y1};
        key(minus);
        key(plus);
        text(dl, s * 0.4f, minus, accent, "A-", 0.5f);
        text(dl, s * 0.5f, plus, accent, "A+", 0.5f);
        sizeInput(minus, plus, padSticks);
        key(closeRect);
        dl->AddLine(ImVec2(closeRect.cx() - k, closeRect.cy() - k), ImVec2(closeRect.cx() + k, closeRect.cy() + k), accent, th);
        dl->AddLine(ImVec2(closeRect.cx() + k, closeRect.cy() - k), ImVec2(closeRect.cx() - k, closeRect.cy() + k), accent, th);
        if (back)
        {
            key(backRect);
            dl->AddLine(ImVec2(backRect.cx() + k * 0.5f, backRect.cy() - k), ImVec2(backRect.cx() - k * 0.6f, backRect.cy()), accent, th);
            dl->AddLine(ImVec2(backRect.cx() - k * 0.6f, backRect.cy()), ImVec2(backRect.cx() + k * 0.5f, backRect.cy() + k), accent, th);
        }
    }

    namespace
    {
        // the ">" of a row that opens a page
        void drawChevron(const Rect &go, ImU32 col, float fs)
        {
            ImDrawList *dl = ImGui::GetForegroundDrawList();
            const float c = go.cy(), s2 = fs * 0.26f, x = go.x1 - std::max(0.0f, (go.x1 - go.x0 - s2) * 0.5f);
            const float lw = std::max(2.0f, fs * 0.09f);
            dl->AddLine(ImVec2(x - s2, c - s2), ImVec2(x, c), col, lw);
            dl->AddLine(ImVec2(x, c), ImVec2(x - s2, c + s2), col, lw);
        }
    }

    void drawFold(float x, float cy, bool open, uint32_t col, float fs)
    {
        const float s = fs * 0.3f, w = fs * 0.75f; // the sign's half size, the room it stands in
        const ImVec2 c(x + w * 0.5f, cy);
        ImDrawList *dl = ImGui::GetForegroundDrawList();
        if (open)
            dl->AddTriangleFilled(ImVec2(c.x - s, c.y - s * 0.6f), ImVec2(c.x + s, c.y - s * 0.6f), ImVec2(c.x, c.y + s * 0.8f), col);
        else
            dl->AddTriangleFilled(ImVec2(c.x - s * 0.6f, c.y - s), ImVec2(c.x + s * 0.8f, c.y), ImVec2(c.x - s * 0.6f, c.y + s), col);
    }

    void drawControls(const RowRects &r, Kind kind, const char *value, bool on, bool selected, bool locked, uint32_t accent,
                      uint32_t textCol, float fs)
    {
        ImDrawList *dl = ImGui::GetForegroundDrawList();
        const ImU32 teal = P().green; // a switch that is on
        const char *v = value ? value : "";
        switch (kind)
        {
        case Kind::Toggle:
            drawSwitch(r.sw, on, teal, locked);
            break;
        case Kind::Value:
        case Kind::ValueAction:
            if (!r.left.empty())
            {
                drawArrow(r.left, false, accent, !locked, selected);
                drawArrow(r.right, true, accent, !locked, selected);
                text(dl, fs, r.value, locked ? P().dim : (selected ? P().accentHi : textCol), v, 0.5f);
            }
            else
                text(dl, fs, r.value, locked ? P().dim : (selected ? P().accentHi : textCol), v, 1.0f);
            if (!r.go.empty())
                drawGo(r.go, locked ? alpha(P().dim, 0.45f) : accent); // greyed: nothing to run now
            break;
        case Kind::ToggleGo:
            drawSwitch(r.sw, on, teal, locked);
            drawChevron(r.go, selected ? accent : P().dim, fs);
            break;
        case Kind::Sub:
            drawChevron(r.go, selected ? accent : P().dim, fs);
            if (!r.value.empty())
                text(dl, fs * 0.84f, r.value, P().dim, v, 1.0f);
            break;
        case Kind::Action:
        case Kind::Key:
        case Kind::Info:
            if (!r.value.empty())
                text(dl, fs * 0.84f, r.value, kind == Kind::Info ? textCol : (selected ? P().accentHi : P().dim), v, 1.0f);
            if (!r.go.empty())
                drawGo(r.go, locked ? alpha(P().dim, 0.45f) : accent); // greyed: nothing to run now
            break;
        }
    }
}
