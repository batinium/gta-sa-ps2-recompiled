// Floating outlines for the DiscTailor library backdrop.
#pragma once

#include "scene.h"
#include "ui/theme.h"

#include <algorithm>
#include <cmath>

namespace screens
{
    inline void fallingSymbols(render::Rect panel, float seconds)
    {
        if (panel.w <= 0 || panel.h <= 0)
            return;

        struct Symbol
        {
            float x, phase, revolution, size; // position, initial travel, seconds per pass, relative size
            int shape;
        };
        constexpr Symbol symbols[]{
            {.06f, .15f, 120, .030f, 1}, {.15f, .53f, 72, .046f, 0},
            {.24f, .76f, 90, .023f, 3},  {.33f, .30f, 100, .031f, 2},
            {.42f, .95f, 120, .039f, 1}, {.53f, .08f, 72, .020f, 3},
            {.61f, .62f, 90, .045f, 2},  {.70f, .87f, 100, .027f, 0},
            {.78f, .43f, 120, .032f, 3}, {.87f, .13f, 72, .039f, 1},
            {.94f, .71f, 90, .029f, 2},
        };
        constexpr float triangle[][2]{{0, -1}, {.90f, .58f}, {-.90f, .58f}};
        constexpr float square[][2]{{-.73f, -.73f}, {.73f, -.73f}, {.73f, .73f}, {-.73f, .73f}};
        constexpr float cross[][2]{{-.19f, -.97f}, {.19f, -.97f}, {.19f, -.19f}, {.97f, -.19f}, {.97f, .19f}, {.19f, .19f},
                                    {.19f, .97f}, {-.19f, .97f}, {-.19f, .19f}, {-.97f, .19f}, {-.97f, -.19f}, {-.19f, -.19f}};
        constexpr unsigned light[]{0x9D5379, 0x435FA3, 0x876296, 0x34827C};
        constexpr unsigned dark[]{0xFFD0E4, 0xBACBFF, 0xEBD1FF, 0xB6F6E8};
        const float span = std::min(panel.w, panel.h);

        render::pushClip(panel);
        for (const Symbol &symbol : symbols)
        {
            const float travel = seconds / symbol.revolution + symbol.phase;
            const float progress = travel - std::floor(travel);
            const float fade = scene::smooth(0, .13f, progress) * (1.0f - scene::smooth(.87f, 1, progress));
            if (fade <= 0)
                continue;
            const float phase = progress * (2 * core::kPi) + symbol.x * 7.0f;
            const float depth = core::clamp01((symbol.size - .020f) / .026f);
            const float radius = span * symbol.size;
            const float x = panel.x + (symbol.x + (.012f + .019f * depth) * std::sin(phase)) * panel.w;
            const float y = panel.y - radius * 2 + progress * (panel.h + radius * 4);
            const float tilt = .32f * std::sin(phase + symbol.phase * 3) + (symbol.shape == 1 ? core::kPi * .25f : 0.0f);
            const float c = std::cos(tilt), s = std::sin(tilt);
            const float stroke = std::clamp(radius * .068f, .85f, 2.6f);
            const float opacity = fade * core::lerp(.46f, 1.0f, depth) * core::lerp(.18f, .34f, theme::darkness);
            const auto ink = core::mix(core::rgb(light[symbol.shape]), core::rgb(dark[symbol.shape]), theme::darkness);

            const auto paintStroke = [&](float width, float alpha) {
                const auto color = core::withAlpha(ink, opacity * alpha);
                if (symbol.shape == 0)
                {
                    render::arc(x, y, radius, width, 0, 2 * core::kPi, color);
                    return;
                }
                const auto *vertices = symbol.shape == 1 ? cross : symbol.shape == 2 ? square : triangle;
                const int count = symbol.shape == 1 ? 12 : symbol.shape == 2 ? 4 : 3;
                int previous = count - 1;
                for (int i = 0; i < count; ++i)
                {
                    const auto &a = vertices[previous];
                    const auto &b = vertices[i];
                    render::line(x + radius * (c * a[0] - s * a[1]), y + radius * (s * a[0] + c * a[1]),
                                 x + radius * (c * b[0] - s * b[1]), y + radius * (s * b[0] + c * b[1]), width, color);
                    previous = i;
                }
            };
            paintStroke(stroke * 4.2f, .14f);
            paintStroke(stroke * 2.3f, .26f);
            paintStroke(stroke, 1.0f);
        }
        render::popClip();
    }
}
