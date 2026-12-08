// [sa] Paints what Lua scripts drew (hud.text, hud.rect, ui.menu, free-text hud.print / hud.big / hud.help): on Dear ImGui's
// foreground list, which is drawn after the upscaler and the frame generation at the window's resolution, like the
// toasts. It follows display.hud (Keep 4:3 / Stretch / Screen edges) and the safe area. SA_LUA_HUD=0 draws nothing.
#include "game/sa_lua_hud.h"

#include "game/sa_hud.h"
#include "game/sa_lua.h"
#include "ui/theme.h"
#include "util/clock.h"
#include "util/env.h"

#include "imgui.h"

#include <algorithm>
#include <atomic>
#include <cfloat>

namespace gtasa::luahud
{
    namespace
    {
        std::atomic<uint32_t> g_frame{0};
        Model g_model;

        ImU32 rgbaOf(uint8_t r, uint8_t g, uint8_t b, float alpha)
        {
            return IM_COL32(r, g, b, static_cast<int>(std::clamp(alpha, 0.0f, 1.0f) * 255.0f + 0.5f));
        }
        float messageAlpha(const Message &m, uint64_t age)
        {
            const float left = static_cast<float>(m.ms) - static_cast<float>(age);
            return std::clamp(left / 300.0f, 0.0f, 1.0f); // the last 0.3 s
        }
    } // namespace

    Model &scriptHudModel() { return g_model; }
    void setFrame(uint32_t frame) { g_frame.store(frame, std::memory_order_relaxed); }
} // namespace gtasa::luahud

namespace gtasa::lua
{
    void drawScriptHud()
    {
        using namespace gtasa::luahud;
        static const bool enabled = sa_env::defaultOn("SA_LUA_HUD");
        if (!enabled || !hud::hudShown())
            return;
        const ui::theme::Metrics &m = ui::theme::metrics();
        const int layout = hud::layout();
        Box boxes[3];
        for (int a = 0; a < 3; ++a)
            boxes[a] = boxFor(m.x0, m.y0, m.x1, m.y1, layout, a);
        ImDrawList *dl = ImGui::GetForegroundDrawList();
        ImFont *font = ImGui::GetFont();

        // one text: x, y script units; alpha scales the colour (messages fade)
        auto drawText = [&](const Box &b, float x, float y, float size, float wrapW, uint8_t align, bool shadow, ImU32 col, ImU32 shadowCol,
                            const std::string &text) {
            const float px = ui::theme::snap(std::max(6.0f, mapSize(b, size)));
            const float wrap = wrapW > 0.0f ? wrapW * b.w / kW : 0.0f;
            const ImVec2 ts = font->CalcTextSizeA(px, FLT_MAX, wrap, text.c_str());
            float sx = mapX(b, x);
            sx -= align == AlignCentre ? ts.x * 0.5f : align == AlignRight ? ts.x : 0.0f;
            const float sy = mapY(b, y);
            if (shadow)
            {
                const float o = std::max(1.0f, m.px);
                dl->AddText(font, px, ImVec2(sx + o, sy + o), shadowCol, text.c_str(), nullptr, wrap);
            }
            dl->AddText(font, px, ImVec2(sx, sy), col, text.c_str(), nullptr, wrap);
            return ts;
        };

        g_model.forEach(
            g_frame.load(std::memory_order_relaxed), static_cast<uint64_t>(sa_clock::nowMs()),
            [&](const Item &it) {
                const Box &b = boxes[it.anchor > 2 ? 0 : it.anchor];
                if (it.kind == Item::Rect)
                {
                    const ImVec2 p0(mapX(b, it.x), mapY(b, it.y)), p1(mapX(b, it.x + it.w), mapY(b, it.y + it.h));
                    const float r = mapSize(b, it.round);
                    if (it.size > 0.0f)
                        dl->AddRect(p0, p1, rgbaOf(it.r, it.g, it.b, it.a / 255.0f), r, 0, std::max(1.0f, mapSize(b, it.size)));
                    else
                        dl->AddRectFilled(p0, p1, rgbaOf(it.r, it.g, it.b, it.a / 255.0f), r);
                }
                else
                    drawText(b, it.x, it.y, it.size, it.w, it.align, it.shadow, rgbaOf(it.r, it.g, it.b, it.a / 255.0f), rgbaOf(0, 0, 0, 0.75f * it.a / 255.0f), it.text);
            },
            [&](const Message &msg, uint64_t age) {
                const float a = messageAlpha(msg, age);
                if (a <= 0.0f)
                    return;
                if (msg.kind == Message::Print)
                    drawText(boxes[AnchorCentre], kW * 0.5f, 392.0f, 20.0f, 520.0f, AlignCentre, true, rgbaOf(255, 255, 255, a), rgbaOf(0, 0, 0, 0.8f * a), msg.text);
                else if (msg.kind == Message::Big)
                    drawText(boxes[AnchorCentre], kW * 0.5f, 150.0f, 38.0f, 560.0f, AlignCentre, true, rgbaOf(232, 190, 64, a), rgbaOf(0, 0, 0, 0.8f * a), msg.text);
                else
                {
                    const Box &b = boxes[AnchorLeft];
                    const float px = ui::theme::snap(std::max(6.0f, mapSize(b, 15.0f)));
                    const float wrap = 230.0f * b.w / kW;
                    const ImVec2 ts = font->CalcTextSizeA(px, FLT_MAX, wrap, msg.text.c_str());
                    const float pad = px * 0.6f, x0 = mapX(b, 22.0f), y0 = mapY(b, 24.0f);
                    dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + ts.x + pad * 2.0f, y0 + ts.y + pad * 2.0f), rgbaOf(0, 0, 0, 0.72f * a), px * 0.4f);
                    dl->AddText(font, px, ImVec2(x0 + pad, y0 + pad), rgbaOf(255, 255, 255, a), msg.text.c_str(), nullptr, wrap);
                }
            });
    }
} // namespace gtasa::lua
