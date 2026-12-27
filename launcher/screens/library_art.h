// DiscTailor's offline covers. All scene coordinates are fractions of a tile.
// Only simple shared drawing primitives, including on phones and the software renderer.
#pragma once

#include "core/library.h"
#include "render/draw.h"
#include "render/font.h"
#include "util/str.h"
#include <algorithm>
#include <cmath>

namespace screens::posters
{
    using namespace render;
    using core::Color;
    using core::Rect;
    using core::rgb;

    struct Scene
    {
        Rect r;
        float x(float u) const { return r.x + r.w * u; }
        float y(float v) const { return r.y + r.h * v; }
        void block(float u, float v, float w, float h, Color c) const
        {
            rect({x(u), y(v), w * r.w, h * r.h}, c);
        }
        void stroke(float a, float b, float c, float d, float t, Color ink) const
        {
            line(x(a), y(b), x(c), y(d), std::max(0.65f, r.w * t), ink);
        }
        void disc(float u, float v, float radius, Color c) const
        {
            circle(x(u), y(v), r.w * radius, c);
        }
        void plane(float a, float b, float c, float d, float e, float f, float g, float h, Color ink) const
        {
            const float corners[]{x(a), y(b), x(c), y(d), x(e), y(f), x(g), y(h)};
            quad(corners, ink);
        }
        void skyline(float base, float height, Color ink, Color lights) const
        {
            constexpr float floors[]{.32f,.48f,.41f,.68f,.89f,.65f,.39f,.52f,.43f,.75f,1,.71f,.49f,.27f,.39f,.42f};
            for (int i = 0; i < 16; ++i)
            {
                const float u = i / 16.f, top = base - height * floors[i];
                block(u, top, .065f, base - top, ink);
                if (i % 3 == 1)
                    stroke(u + .03f, top, u + .03f, top - .04f, .004f, ink);
                for (int j = 1; j <= 4 && top + j * .022f < base; ++j)
                    if ((j * 7 + i) % 3)
                        block(u + .012f, top + j * .022f, .025f, .005f, lights);
            }
        }
        void palm(float u, float v, float scale, Color ink) const
        {
            const float shift = u > .5f ? .11f : -.11f;
            plane(u - .009f, v, u + .009f, v, u + shift + .036f, .79f, u + shift - .036f, .79f, ink);
            for (int i = 0; i < 11; ++i)
            {
                const float a = i * .5712f;
                const float dx = std::cos(a) * scale * (.235f + .026f * (i % 3)), dy = std::sin(a) * scale * .125f;
                for (int j = 0; j < 7; ++j)
                {
                    const float t = j / 7.f, s = (j + 1) / 7.f;
                    auto tip = [&](float k){ return v + dy * k + scale * .095f * k * k; };
                    stroke(u + dx * t, tip(t), u + dx * s, tip(s), .014f * scale * (1 - .7f * t), ink);
                    if (j > 0)
                        plane(u + dx * t, tip(t), u + dx * s, tip(s), u + dx * (s + .15f),
                              tip(s) + .08f * scale * (1 - t), u + dx * (t + .1f), tip(t) + .035f * scale * (1 - t), ink);
                }
            }
        }
        void pine(float u, float base, float height, Color ink, Color edge) const
        {
            stroke(u, base - height * .80f, u, base, .016f, ink);
            for (int i = 0; i < 5; ++i)
            {
                const float top = base - height + i * height * .145f;
                const float bottom = top + height * .34f;
                const float half = height * .26f * (i + 2) / 6;
                plane(u, top, u + half, bottom, u, bottom - height * .035f, u - half, bottom, ink);
                stroke(u, top, u - half * .78f, bottom - height * .035f, .004f, edge);
            }
        }
        void forest(Color ink, Color mid, Color light, float radius) const
        {
            // Overlapping hills and firs surround a winding path through the woods.
            for (int i = 0; i < 12; ++i)
                disc(i * .10f, .78f + .035f * std::sin(float(i)), .15f, mid);
            for (int i = 0; i < 12; ++i)
                pine(i * .095f, .85f, .18f + .055f * (i % 3), ink, mid);
            rect({r.x, y(.85f), r.w, r.h * .15f}, ink, {0, 0, radius, radius});
            plane(.46f, .83f, .53f, .83f, .77f, 1.02f, .21f, 1.02f, mid);
            for (int i = 0; i < 8; ++i)
            {
                const float u = i < 4 ? .025f + .052f * i : .82f + .052f * (i - 4);
                pine(u, .99f, .33f + .085f * (i % 3), ink, mid);
            }
            for (int i = 0; i < 5; ++i)
                stroke(.43f - .027f * i, .865f + .025f * i, .53f + .034f * i, .865f + .025f * i,
                       .003f, core::withAlpha(light, .45f));
        }
        void enchantedSword(Color ink, Color mid, Color light, float radius) const
        {
            // A faceted blade, guard and jewel above a mountain horizon.
            for (int i = 0; i < 7; ++i)
            {
                const float u = -.12f + i * .20f;
                plane(u, .86f, u + .12f, .65f + .045f * (i % 3), u + .28f, .86f, u + .12f, .90f, mid);
            }
            rect({r.x, y(.88f), r.w, r.h * .12f}, ink, {0, 0, radius, radius});
            for (int i = 0; i < 15; ++i)
            {
                const float u = .045f + .065f * i, v = .34f + .26f * float((i * 7) % 11) / 11;
                disc(u, v, .005f + .002f * (i % 3), light);
            }
            // Blade facets meet at the tip. The darker edge remains visible against the sky.
            plane(.36f, .72f, .77f, .33f, .57f, .63f, .42f, .77f, ink);
            plane(.39f, .70f, .77f, .33f, .49f, .71f, .43f, .76f, light);
            plane(.49f, .71f, .77f, .33f, .57f, .63f, .43f, .76f, rgb(0x79c9ef));
            stroke(.42f, .72f, .23f, .90f, .043f, ink);
            stroke(.42f, .72f, .23f, .90f, .020f, mid);
            stroke(.24f, .64f, .53f, .81f, .038f, ink);
            stroke(.24f, .64f, .53f, .81f, .018f, light);
            disc(.39f, .72f, .036f, ink);
            disc(.39f, .72f, .023f, rgb(0x56dfff));
            disc(.22f, .91f, .032f, light);
        }
        void academy(Color ink, Color light, float radius) const
        {
            rect({r.x, y(.7f), r.w, r.h * .3f}, ink, {0, 0, radius, radius});
            for (int i = 0; i < 5; ++i)
            {
                const float u = .1f + .2f * i, top = i == 2 ? .43f : i % 2 ? .66f : .57f;
                block(u - .086f, top, .172f, .85f - top, ink);
                plane(u - .10f, top, u - .01f, top - .11f, u + .01f, top - .11f, u + .10f, top, ink);
                stroke(u, top - .10f, u, top - .14f, .007f, ink);
                for (int j = -1; j <= 1; ++j)
                {
                    const float left = u + .047f * j;
                    block(left - .011f, top + .12f, .022f, .058f, light);
                    disc(left, top + .12f, .011f, light);
                    block(left - .011f, .814f, .022f, .04f, light);
                }
            }
            disc(.5f, .491f, .052f, light);
            stroke(.5f, .49f, .48f, .469f, .008f, ink);
            stroke(.5f, .49f, .52f, .48f, .008f, ink);
            disc(.5f, .766f, .048f, light);
            block(.452f, .766f, .096f, .105f, light);
            for (int i = 0; i < 4; ++i)
                block(.42f - i * .041f, .88f + .029f * i, .16f + i * .082f, .007f, light);
        }
    };

    inline void landscapeCover(Rect r, const core::library::Entry &entry, float radius)
    {
        struct Palette { unsigned sky, haze, sun, ink, mid; };
        constexpr Palette palettes[] = {
            {0xaa3951, 0xffb85a, 0xffdf87, 0x301c3c, 0xb85047},
            {0x113969, 0x74b8ca, 0xf7d179, 0x0d2343, 0x386488},
            {0x143f4d, 0x96cfb9, 0xffebac, 0x102738, 0x386d77},
            {0x49228a, 0xff6299, 0xffc986, 0x1f164c, 0x7e3b87},
            {0x57253f, 0xf5ab83, 0xffc89e, 0x173c39, 0x35645a},
            {0x102e62, 0x619fce, 0xb9efff, 0x122944, 0x345b86}
        };
        const int style = entry.art >= 0 && entry.art < 6 ? entry.art : 2;
        const auto &p = palettes[style];
        const Scene s{r};
        const Color ink = rgb(p.ink), light = rgb(p.sun), mid = rgb(p.mid);
        gradient(r, rgb(p.sky), rgb(p.haze), radius);
        pushClip(r);
        const float sun = style == 0 ? .63f : style == 2 ? .68f : .5f;
        s.disc(sun, .57f, .23f, core::withAlpha(light, .13f));
        s.disc(sun, .57f, .205f, light);
        if (style == 4)
            s.forest(ink, mid, light, radius);
        else if (style == 5)
            s.enchantedSword(ink, mid, light, radius);
        else if (style == 1)
        {
            for (int i = 0; i < 10; ++i)
                s.disc(i * .108f, .745f, .15f - .023f * (i % 4), mid);
            s.academy(ink, light, radius);
        }
        else
        {
            if (style == 3)
                for (int i = 0; i < 5; ++i)
                    s.block(.29f, .56f + i * .029f, .42f, .005f + i * .002f, rgb(p.haze));
            s.skyline(.78f, style == 2 ? .36f : .18f, mid, light);
            rect({r.x, s.y(.78f), r.w, r.h * .22f}, ink, {0, 0, radius, radius});
            for (int i = 0; i < 9; ++i)
            {
                const float w = .11f + .032f * (i % 4);
                s.block(sun - w * .5f + .025f * std::sin(float(i * 2)), .792f + .021f * i,
                        w, .006f, core::withAlpha(light, .8f - i * .08f));
            }
            if (style == 2)
            {
                for (float u : {.18f, .79f})
                {
                    s.block(u - .028f, .435f, .056f, .47f, ink);
                    s.block(u - .045f, .46f, .09f, .022f, ink);
                    s.block(u - .045f, .83f, .09f, .09f, ink);
                }
                for (int i = 0; i < 30; ++i)
                {
                    auto suspension = [](float u){ return .654f - 2.1f * (u - .485f) * (u - .485f); };
                    const float u = .18f + i * .61f / 30, v = u + .61f / 30;
                    s.stroke(u, suspension(u), v, suspension(v), .011f, ink);
                    if (i % 2 == 0)
                        s.stroke(u, suspension(u), u, .71f, .004f, ink);
                }
                s.stroke(0, .66f, .18f, .46f, .011f, ink);
                s.stroke(.79f, .46f, 1, .66f, .011f, ink);
                s.block(0, .69f, 1, .032f, ink);
            }
            else
            {
                s.palm(.15f, style == 0 ? .4f : .56f, style == 0 ? 1.2f : .78f, ink);
                s.palm(.88f, style == 0 ? .61f : .39f, style == 0 ? .66f : 1.18f, ink);
                if (style == 3)
                    s.stroke(.26f, .36f, .37f, .31f, .009f, light);
            }
        }
        popClip();
        // Shared lettering, distinct from any game's wordmark.
        const std::string title = sa_util::upper(entry.name);
        size_t cut = title.find(" PS2");
        const std::string name = title.substr(0, cut);
        const auto split = name.rfind(' ');
        const std::string first = style == 4 ? "PIGLET'S" : style == 5 ? "THE SWORD" : name.substr(0, split);
        const std::string second = style == 4 ? "BIG GAME" : style == 5 ? "OF ETHERIA" :
                                   split == std::string::npos ? "" : name.substr(split + 1);
        float size = std::min(r.w * .17f, r.h * .138f);
        const float need = std::max(measure(kFontSemibold, size, first), measure(kFontSemibold, size, second));
        if (need > r.w * .85f)
            size *= r.w * .85f / need;
        const float baseline = s.y(.065f) + metrics(kFontSemibold, size).ascent;
        drawText(kFontSemibold, size, s.x(.066f), baseline, rgb(0xfff8e6), first);
        drawText(kFontSemibold, size, s.x(.066f), baseline + size * .97f, rgb(0xfff8e6), second);
    }
}
