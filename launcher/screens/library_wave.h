// DiscTailor's own animated background, behind the library cards and header.
#pragma once

#include "scene.h"
#include "library_symbols.h"
#include <string_view>
#include "ui/theme.h"

#include <algorithm>
#include <cmath>

namespace screens
{
    struct LibraryColors { core::Color top, bottom, surface, accent; };

    inline LibraryColors libraryColors(std::string_view palette)
    {
        auto tone = [](unsigned light, unsigned dark) {
            return core::mix(core::rgb(light), core::rgb(dark), theme::darkness);
        };
        if (palette == "rose")
            return {tone(0xfff7fb, 0x290e24), tone(0xf8c5d8, 0x9c3864), tone(0xfff2f7, 0x412038), tone(0x92244f, 0xff9bc1)};
        if (palette == "amber")
            return {tone(0xfffaf0, 0x2c1909), tone(0xffe2a6, 0x9c5819), tone(0xfff7e7, 0x402b15), tone(0x79500a, 0xffd381)};
        if (palette == "slate")
            return {tone(0xf4f7f9, 0x19212b), tone(0xc8d2dc, 0x49596b), tone(0xe8edf2, 0x293442), tone(0x3d5368, 0xb6cee5)};
        if (palette == "midnight")
            return {tone(0xf1f2ff, 0x0c102b), tone(0xc4c9fa, 0x263476), tone(0xe8eaff, 0x1b2453), tone(0x353e99, 0xb6c2ff)};
        if (palette == "violet")
            return {tone(0xfff8ff, 0x170d31), tone(0xe7d7ff, 0x8552ce), tone(0xfaf4ff, 0x342056), tone(0x6536a4, 0xd1adff)};
        if (palette == "emerald")
            return {tone(0xf6fffc, 0x041f24), tone(0xc1f4e3, 0x098f81), tone(0xf0fcf9, 0x0e363e), tone(0x056254, 0x62ead1)};
        return {tone(0xf5f9ff, 0x051233), tone(0xd6e7ff, 0x2e75f5), tone(0xf4f7fc, 0x13284a), tone(0x2356ac, 0x98caff)};
    }

    inline void libraryWave(render::Rect panel, bool active, std::string_view palette, std::string_view motion)
    {
        if (panel.w <= 0 || panel.h <= 0)
            return;

        using core::mix;
        using core::rgb;
        using core::withAlpha;

        const float dark = theme::darkness;
        const float seconds = active ? scene::begin(panel).t : 20.f;
        const float phase = seconds * (2 * core::kPi / 24.0f);
        const auto colors = libraryColors(palette);
        const auto top = colors.top, bottom = colors.bottom;
        const auto pearl = mix(colors.accent, rgb(0xFFFFFF), .48f + .40f * dark);
        const auto silk = mix(colors.bottom, colors.accent, .35f + .20f * dark);
        render::pushClip(panel);
        render::gradient(panel, top, bottom);

        // Leave the header at the darker end and soften the cobalt behind card labels.
        render::gradient({panel.x, panel.y + panel.h * .60f, panel.w, panel.h * .40f},
                         withAlpha(top, 0), withAlpha(top, dark * .31f));

        if (motion != "waves")
        {
            if (motion == "symbols")
                fallingSymbols(panel, seconds);
            render::popClip();
            scene::nextFrame(active && motion == "symbols");
            return;
        }

        struct Ribbon
        {
            float center, width, bend, phase, drift, opacity;
        };
        constexpr Ribbon ribbons[]{
            {.473f, .036f, .061f, 1.8f, -.5f, .49f},
            {.450f, .025f, .050f, 3.5f,  .5f, .71f},
            {.457f, .032f, .057f, 0.1f, 1.0f, 1.0f},
            {.492f, .021f, .043f, 2.5f, -1.0f, .58f},
        };
        const int segments = std::clamp(int(panel.w / 23.0f), 32, 64);
        const float step = panel.w / float(segments);
        constexpr int bands = 10;
        struct Shade { core::Color ink; float opacity; };
        Shade shades[bands];
        for (int i = 0; i < bands; ++i)
        {
            // Across the ribbon, a pearly crest rolls into a cool translucent tail.
            const float v = (i + .5f) / bands;
            const float highlight = std::exp(-36.0f * (v - .17f) * (v - .17f));
            shades[i] = {mix(silk, pearl, highlight), .275f * highlight + .085f * (1 - v) * std::sin(core::kPi * v)};
        }

        for (const Ribbon &ribbon : ribbons)
        {
            const auto edges = [&](float u, float &edge, float &height) {
                const float angle = u * 5.5f + ribbon.phase + phase * ribbon.drift;
                const float fold = .63f + .37f * std::cos(angle + .36f);
                edge = panel.y + panel.h * (ribbon.center + ribbon.bend * std::sin(angle)
                             + .014f * std::sin(u * 10.4f - phase * .5f + ribbon.phase));
                height = panel.h * ribbon.width * fold;
            };

            float y0, h0;
            edges(0, y0, h0);
            for (int i = 0; i < segments; ++i)
            {
                const float u = float(i) / float(segments);
                const float x = panel.x + i * step;
                float y1, h1;
                edges(u + 1.0f / float(segments), y1, h1);
                const float gleam = .65f + .35f * std::cos(u * 5.0f + phase * .5f + ribbon.phase);
                const float strength = ribbon.opacity * core::lerp(.64f, 1.0f, dark) * gleam;
                for (int j = 0; j < bands; ++j)
                {
                    const float a = float(j) / bands, b = float(j + 1) / bands;
                    const float corners[]{x, y0 + h0 * a, x + step, y1 + h1 * a,
                                          x + step, y1 + h1 * b, x, y0 + h0 * b};
                    render::quad(corners, withAlpha(shades[j].ink, strength * shades[j].opacity));
                }
                render::line(x, y0 + h0 * .13f, x + step, y1 + h1 * .13f,
                             .8f, withAlpha(pearl, strength * .31f));
                y0 = y1;
                h0 = h1;
            }
        }
        render::popClip();
        scene::nextFrame(active);
    }
}
