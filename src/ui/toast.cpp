// See toast.h. Moved here from San Andreas' trainer (game/sa_trainer.cpp).
#include "ui/toast.h"
#include "ui/gametext.h"
#include "ui/theme.h"

#include "imgui.h"

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <chrono>
#include <deque>
#include <mutex>
#include <vector>

namespace ui::toast
{
    namespace
    {
        struct Toast
        {
            std::string text;
            std::chrono::steady_clock::time_point born;
            float seconds = kSeconds; // [sa] longer prompts (two-player mode)
        };
        std::mutex g_toastMutex;
        std::deque<Toast> g_toasts;
        constexpr float kToastFade = 0.8f;
        std::atomic<bool> g_toastShown{false};
        float g_toastBox[4] = {};
    }

    // dup-ok: shows a toast; the launcher show() functions show windows and screens
    void show(const std::string &text, float seconds)
    {
        std::lock_guard<std::mutex> lock(g_toastMutex);
        g_toasts.push_back({text, std::chrono::steady_clock::now(), seconds}); // drawn through gametext::tr()
        while (g_toasts.size() > 6)
            g_toasts.pop_front();
    }

    // right edge, top to bottom; newest at the bottom of the stack
    void draw(float (*freeTop)(float x0, float x1, float y, float h), bool wholeStack)
    {
        std::lock_guard<std::mutex> lock(g_toastMutex);
        const auto now = std::chrono::steady_clock::now();
        g_toasts.erase(std::remove_if(g_toasts.begin(), g_toasts.end(),
                                      [&](const Toast &t) { return std::chrono::duration<float>(now - t.born).count() > t.seconds; }),
                       g_toasts.end());
        g_toastShown.store(!g_toasts.empty(), std::memory_order_relaxed);
        if (g_toasts.empty())
            return;
        // [sa] drawn on the foreground list in the Field Kit look (slate card, amber stripe), the same for the trainer and the F2 menu
        // [uipolish] the shared look and text size (ui/theme.h), inside the safe area
        const theme::Metrics &m = theme::metrics();
        const theme::Palette &P = theme::palette();
        ImDrawList *dl = ImGui::GetForegroundDrawList();
        ImFont *font = ImGui::GetFont();
        const float fs = theme::bodySize(0.95f);
        const float padX = fs * 0.8f, padY = fs * 0.5f, gap = fs * 0.35f, bar = std::max(3.0f * m.px, theme::snap(fs * 0.16f));
        const float maxW = std::max(fs * 14.0f, (m.x1 - m.x0) * 0.4f);
        struct Line
        {
            std::string text;
            float alpha, w, h;
        };
        std::vector<Line> lines;
        float wide = 0.0f, high = 0.0f;
        for (const Toast &t : g_toasts)
        {
            const float age = std::chrono::duration<float>(now - t.born).count();
            const std::string &shown = gametext::tr(t.text); // [sa] looked up where it is drawn
            const ImVec2 ts = font->CalcTextSizeA(fs, FLT_MAX, maxW, shown.c_str());
            lines.push_back({shown, std::clamp((t.seconds - age) / kToastFade, 0.0f, 1.0f), ts.x + padX * 2.0f + bar, ts.y + padY * 2.0f});
            wide = std::max(wide, lines.back().w), high += lines.back().h + gap;
        }
        const float x1 = m.x1 - fs * 0.7f;
        // below the HUD's money / health block; without room for all the oldest are left out
        float y = m.y0 + (m.y1 - m.y0) * 0.28f;
        if (freeTop)
            y = freeTop(x1 - wide, x1, y, wholeStack ? high : lines.back().h);
        while (lines.size() > 1 && y + high > m.y1)
            high -= lines.front().h + gap, lines.erase(lines.begin());
        g_toastBox[0] = m.x1, g_toastBox[1] = y, g_toastBox[2] = m.x1, g_toastBox[3] = y;
        for (const auto &[shown, a, w, h] : lines)
        {
            const float x0 = x1 - w;
            const float r = theme::snap(fs * 0.4f);
            dl->AddRectFilled(ImVec2(x0, y + fs * 0.08f), ImVec2(x1, y + h + fs * 0.16f), theme::rgba(0, 0, 0, 0.25f * a), r);
            dl->AddRectFilled(ImVec2(x0, y), ImVec2(x1, y + h), theme::withAlpha(P.panel, 0.94f * a), r);
            dl->AddRect(ImVec2(x0, y), ImVec2(x1, y + h), theme::withAlpha(P.edge, a), r, 0, std::max(1.0f, m.px));
            dl->AddRectFilled(ImVec2(x0, y), ImVec2(x0 + bar, y + h), theme::withAlpha(P.accent, a), r, ImDrawFlags_RoundCornersLeft);
            dl->AddText(font, fs, ImVec2(x0 + bar + padX, y + padY), theme::withAlpha(P.text, a), shown.c_str(), nullptr, maxW);
            g_toastBox[0] = std::min(g_toastBox[0], x0);
            g_toastBox[3] = y + h;
            g_toastBox[2] = std::max(g_toastBox[2] == m.x1 ? x1 : g_toastBox[2], x1);
            y += h + gap;
        }
    }

    // dup-ok: the toast's rectangle; the launcher ones are the draw helpers of the launcher renderer
    bool rect(float &l, float &t, float &r, float &b)
    {
        if (!g_toastShown.load(std::memory_order_relaxed))
            return false;
        l = g_toastBox[0], t = g_toastBox[1], r = g_toastBox[2], b = g_toastBox[3];
        return true;
    }
}
