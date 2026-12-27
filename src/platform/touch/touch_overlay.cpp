// The touch controls drawn with Dear ImGui (touch::draw): over the game's picture on the background draw list, the same
// shapes the hit test uses (touch_layout.h). Everything is drawn as anti-aliased vector shapes at the screen's own
// density: sizes come from the layout (a control is the same size under the thumb on every screen), line widths from
// the screen's density (never a 1-pixel hairline), the button marks in a scalable font (a system sans where there is
// one, else Dear ImGui's vector font; never the 13-pixel bitmap font scaled up), the PlayStation symbols as drawn paths.
//
// [sa] TOUCHNEON: every control shows the PS2 button it holds (touch::glyphFor), never its job as a word: the face
// symbols (a green triangle, a red circle, a blue cross, a pink square, each in a ring of its colour), the shoulder
// marks L1 / L2 / R1 / R2 on rounded tabs, L3 / R3 on discs, the D-pad as a cross with four arrows, Start / Select in
// the top row. Styles (Settings::style): Neon (the default) - dark translucent glass, a glowing neon outline in the
// button's own colour; Minimal - faint glass, thin lines, no glow; Outline - the neon lines only, no fill. Every style:
// faint while idle, bright while held, a short press animation (the control sinks, its glass fills with its colour and
// the line goes white-hot, then fades back). The layout editor adds its bar, tools and sheet (touch_editor.h), the selection's frame and, while
// dragging with snapping on, the grid.
#include "platform/touch/touch.h"
#include "platform/touch/touch_icons.h"
#include "platform/touch/touch_internal.h"

#include <map>
#include <cstring>
#include <string>
#include <vector>
#include "imgui.h"
#include "imgui_internal.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>

namespace touch
{
    namespace
    {
        // the app's colours (the launcher's theme): roles, not hues
        constexpr uint32_t kGlass = 0x19141E, kOrange = 0xFF8A2A, kGreen = 0x4CC27A, kGold = 0xF2D04B, kInk = 0xF7F2EC;
        // [sa] TOUCHNEON: the controls' neon colours, one per PS2 button (our own palette, no artwork): the face buttons in
        // their symbols' colours, every shoulder its own, the body a dark translucent glass
        constexpr uint32_t kBody = 0x070912, kNeonTri = 0x2BFFA0, kNeonCircle = 0xFF4A3D, kNeonCross = 0x4C9DFF, kNeonSquare = 0xFF4FD8,
                           kNeonL1 = 0x1EE8FF, kNeonL2 = 0x9C7CFF, kNeonR1 = 0xB6FF3C, kNeonR2 = 0xFFD23C, kNeonL3 = 0x7CFFE4,
                           kNeonR3 = 0xFFA6F2, kNeonBoth = 0xE4EAFF, kNeonDpad = 0x63E6FF, kNeonStick = 0x1EE8FF, kNeonWhite = 0xF2F6FF;
        constexpr float kPi = 3.14159265f;

        ImFont *g_font = nullptr; // the controls' font (detail::prepareFont)
        bool g_fontDone = false;

        std::vector<float> g_press; // per control: the press animation, 0 idle .. 1 held
        float g_top[16] = {};

        enum Style
        {
            Neon, // the file's "neon" (version 2's "classic")
            Minimal,
            Outline,
        };

        // a glyph's colour, in touch::Glyph's order
        uint32_t neonRgb(Glyph g)
        {
            static const uint32_t kByGlyph[] = {kNeonWhite, kNeonTri,  kNeonCircle, kNeonCross, kNeonSquare, kNeonL1,    kNeonL2,   kNeonR1,
                                                kNeonR2,    kNeonL3,   kNeonR3,     kNeonBoth,  kNeonDpad,   kNeonWhite, kNeonWhite, kNeonStick};
            const size_t i = static_cast<size_t>(g);
            return i < sizeof kByGlyph / sizeof *kByGlyph ? kByGlyph[i] : kNeonWhite;
        }

        struct Pen
        {
            ImDrawList *dl = nullptr;
            ImFont *font = nullptr;
            float opacity = 0.65f, line = 1.5f, dp = 1.0f;
            int style = Neon;
            bool muted = false; // [sa] TOUCHICONS: with action icons the button colours are faded and nothing glows

            ImU32 c(float a, uint32_t rgb) const
            {
                const float al = std::clamp(a, 0.0f, 1.0f);
                if (muted) // most of the way to a soft grey; white and the dark glass hardly move
                {
                    const uint32_t r = rgb >> 16 & 0xFF, g = rgb >> 8 & 0xFF, b = rgb & 0xFF;
                    const uint32_t grey = (r * 30 + g * 59 + b * 11) / 100;
                    const auto fade = [grey](uint32_t v) { return (v * 35 + grey * 65) / 100; };
                    rgb = fade(r) << 16 | fade(g) << 8 | fade(b);
                }
                return IM_COL32(rgb >> 16 & 0xFF, rgb >> 8 & 0xFF, rgb & 0xFF, static_cast<int>(al * 255.0f + 0.5f));
            }
            // the state's strength: faint while idle, bright while held (t: the press animation)
            float alpha(float t) const
            {
                const float idle = opacity * 0.85f, held = std::min(1.0f, opacity + 0.3f);
                return idle + (held - idle) * t;
            }
            bool glows() const { return style != Minimal && !muted; }

            // a word centred at (x, y), shrunk to fit maxW (the shoulder marks: L1, R2 ...)
            void word(const char *s, float x, float y, float maxW, float size, ImU32 col) const
            {
                if (!s || !*s)
                    return;
                ImFont *f = font ? font : ImGui::GetFont();
                ImVec2 ts = f->CalcTextSizeA(size, FLT_MAX, 0.0f, s);
                if (ts.x > maxW && ts.x > 0.0f)
                {
                    size *= maxW / ts.x;
                    ts = f->CalcTextSizeA(size, FLT_MAX, 0.0f, s);
                }
                // whole pixels for the baseline: crisper glyphs
                dl->AddText(f, size, ImVec2(std::round(x - ts.x * 0.5f), std::round(y - ts.y * 0.5f)), col, s);
            }

            // the same from x on
            void wordLeft(const char *s, float x, float y, float maxW, float size, ImU32 col) const
            {
                const float w = (font ? font : ImGui::GetFont())->CalcTextSizeA(size, FLT_MAX, 0.0f, s).x;
                word(s, x + std::min(w, maxW) * 0.5f, y, maxW, size, col);
            }

            int segments(float r) const { return std::clamp(static_cast<int>(r * 0.5f), 24, 96); }

            // the neon tube: soft wide strokes fading out under a bright core (`a` strength, `t` the press: brighter, wider)
            template <class Stroke> void tube(uint32_t rgb, float a, float t, float width, Stroke stroke) const
            {
                if (glows())
                    for (int i = 3; i >= 1; --i)
                        stroke(c(a * (0.07f + 0.09f * t) * (4 - i) / 3.0f, rgb), width + line * (1.4f + 1.5f * i) * (1.0f + 0.5f * t));
                stroke(c(std::min(1.0f, a + 0.25f + 0.3f * t), rgb), width);
                if (t > 0.3f) // held: a white-hot core
                    stroke(c(0.55f * t, kNeonWhite), width * 0.45f);
            }
            void ring(float x, float y, float r, uint32_t rgb, float a, float t, float width) const
            {
                tube(rgb, a, t, width, [&](ImU32 col, float w) { dl->AddCircle(ImVec2(x, y), r, col, segments(r), w); });
            }
            void frame(float x0, float y0, float x1, float y1, float round, uint32_t rgb, float a, float t, float width) const
            {
                tube(rgb, a, t, width, [&](ImU32 col, float w) { dl->AddRect(ImVec2(x0, y0), ImVec2(x1, y1), col, round, 0, w); });
            }
            void poly(const ImVec2 *pts, int n, bool closed, uint32_t rgb, float a, float t, float width) const
            {
                tube(rgb, a, t, width, [&](ImU32 col, float w) { dl->AddPolyline(pts, n, col, closed ? ImDrawFlags_Closed : 0, w); });
            }
            void seg(ImVec2 p0, ImVec2 p1, uint32_t rgb, float a, float t, float width) const
            {
                tube(rgb, a, t, width, [&](ImU32 col, float w) { dl->AddLine(p0, p1, col, w); });
            }
            // the dark glass under a control (none in Outline), tinted in its colour while held
            void glassDisc(float x, float y, float r, uint32_t rgb, float a, float t) const
            {
                if (style != Outline)
                    dl->AddCircleFilled(ImVec2(x, y), r, c((style == Neon ? 0.6f : 0.22f) * a, kBody), segments(r));
                if (t > 0.01f)
                    dl->AddCircleFilled(ImVec2(x, y), r, c(0.3f * t * a, rgb), segments(r));
            }
            void glassRect(float x0, float y0, float x1, float y1, float round, uint32_t rgb, float a, float t) const
            {
                if (style != Outline)
                    dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), c((style == Neon ? 0.6f : 0.22f) * a, kBody), round);
                if (t > 0.01f)
                    dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), c(0.3f * t * a, rgb), round);
            }
        };

        // the PlayStation face symbols as neon paths, g = their half size, th the stroke
        void faceSymbol(const Pen &p, Glyph gl, float x, float y, float g, float a, float t, float th)
        {
            const uint32_t rgb = neonRgb(gl);
            switch (gl)
            {
            case Glyph::Triangle:
            {
                const ImVec2 pts[3] = {ImVec2(x, y - g * 0.9f), ImVec2(x + g * 0.95f, y + g * 0.68f), ImVec2(x - g * 0.95f, y + g * 0.68f)};
                p.poly(pts, 3, true, rgb, a, t, th);
                break;
            }
            case Glyph::Circle: p.ring(x, y, g * 0.78f, rgb, a, t, th); break;
            case Glyph::Cross:
                p.seg(ImVec2(x - g * 0.7f, y - g * 0.7f), ImVec2(x + g * 0.7f, y + g * 0.7f), rgb, a, t, th);
                p.seg(ImVec2(x - g * 0.7f, y + g * 0.7f), ImVec2(x + g * 0.7f, y - g * 0.7f), rgb, a, t, th);
                break;
            default: p.frame(x - g * 0.68f, y - g * 0.68f, x + g * 0.68f, y + g * 0.68f, g * 0.06f, rgb, a, t, th); break;
            }
        }

        // [sa] TOUCHICONS: every icon in one texture, made on first use
        constexpr int kIconPx = 128, kIconCols = 10;
        struct Icon
        {
            ImVec2 uv0, uv1;
        };
        struct IconAtlas
        {
            ImGuiContext *owner = nullptr;
            std::string pack;
            int version = 0;
            ImTextureData *tex = nullptr;
            std::map<std::string, Icon> icons;
        } g_atlas;

        std::vector<ImTextureData *> g_oldAtlases; // until the renderer is done with them

        void buildIcons(const std::string &pack)
        {
            for (size_t i = 0; i < g_oldAtlases.size();)
                if (g_oldAtlases[i]->Status == ImTextureStatus_Destroyed)
                {
                    ImGui::UnregisterUserTexture(g_oldAtlases[i]);
                    IM_DELETE(g_oldAtlases[i]);
                    g_oldAtlases.erase(g_oldAtlases.begin() + static_cast<long>(i));
                }
                else
                    ++i;
            const bool sameContext = g_atlas.owner == ImGui::GetCurrentContext();
            if (sameContext && g_atlas.pack == pack && g_atlas.version == detail::iconVersion)
                return;
            if (sameContext && g_atlas.tex) // another pack: the old texture goes
            {
                ImTextureData *t = g_atlas.tex;
                t->Status = t->Status == ImTextureStatus_WantCreate ? ImTextureStatus_Destroyed : ImTextureStatus_WantDestroy;
                t->UnusedFrames = 1;
                g_oldAtlases.push_back(t);
            }
            if (!sameContext)
                g_oldAtlases.clear();
            g_atlas = IconAtlas{};
            g_atlas.owner = ImGui::GetCurrentContext();
            g_atlas.pack = pack;
            g_atlas.version = detail::iconVersion;
            const std::vector<std::string> &names = touch::icons::builtinNames();
            if (names.empty())
                return;
            const int w = kIconCols * kIconPx, h = (static_cast<int>(names.size()) + kIconCols - 1) / kIconCols * kIconPx;
            ImTextureData *td = IM_NEW(ImTextureData)();
            td->Create(ImTextureFormat_RGBA32, w, h);
            std::memset(td->Pixels, 0, static_cast<size_t>(w) * h * 4);
            const std::string packs = pack.empty() ? std::string() : iconPacksDir();
            const std::string dir = packs.empty() ? std::string() : packs + "/" + pack;
            std::vector<uint8_t> a;
            constexpr int kInner = kIconPx - 4; // a clear edge, so neighbours never bleed in
            for (size_t i = 0; i < names.size(); ++i)
            {
                if (!touch::icons::load(names[i], dir, kInner, a))
                    continue;
                const int ox = static_cast<int>(i) % kIconCols * kIconPx + 2, oy = static_cast<int>(i) / kIconCols * kIconPx + 2;
                for (int y = 0; y < kIconPx - 4; ++y)
                {
                    uint8_t *to = static_cast<uint8_t *>(td->GetPixelsAt(ox - 2, oy + y));
                    std::memset(to, 0, 8);
                    for (int x = 0; x < kInner; ++x)
                    {
                        uint8_t *px = to + (x + 2) * 4;
                        px[0] = px[1] = px[2] = 255;
                        px[3] = a[static_cast<size_t>(y) * kInner + x];
                    }
                }
                g_atlas.icons[names[i]] = {ImVec2(static_cast<float>(ox) / w, static_cast<float>(oy) / h),
                                           ImVec2(static_cast<float>(ox + kInner) / w, static_cast<float>(oy + kInner) / h)};
            }
            ImGui::RegisterUserTexture(td);
            g_atlas.tex = td;
        }

        const Icon *iconFor(const std::string &label)
        {
            const auto it = g_atlas.icons.find(touch::icons::iconName(label));
            return it == g_atlas.icons.end() ? nullptr : &it->second;
        }

        // g = half its size
        void drawButtonIcon(const Pen &p, const Icon &ic, float x, float y, float g, ImU32 col, bool mirrored = false)
        {
            ImVec2 uv0 = ic.uv0, uv1 = ic.uv1;
            if (mirrored)
                std::swap(uv0.x, uv1.x);
            p.dl->AddImage(g_atlas.tex->GetTexRef(), ImVec2(x - g, y - g), ImVec2(x + g, y + g), uv0, uv1, col);
        }

        // a round button: the glass, the neon ring in its colour, the face symbol or the button's mark (R1, L3 ...)
        void disc(const Pen &p, const ControlSpec &c, const Placed &k, float t, const Icon *ic)
        {
            const float sink = 1.0f - 0.05f * t; // a press sinks it a little
            const float x = k.cx, y = k.cy, r = k.r * sink, a = p.alpha(t);
            const Glyph gl = controlGlyph(c.bits);
            const uint32_t rgb = neonRgb(gl);
            p.glassDisc(x, y, r, rgb, a, t);
            const float th = std::max(p.line * 1.2f, r * 0.07f);
            p.ring(x, y, r - th, rgb, a, t, th);
            if (ic) // the ring keeps the button's colour, so a "press triangle" tip still finds it
            {
                drawButtonIcon(p, *ic, x, y, r * 0.58f, p.c(std::min(1.0f, a + 0.3f), kNeonWhite));
                return;
            }
            if (c.word)
            {
                p.word(c.label.c_str(), x, y, r * 1.6f, r * 0.5f, p.c(std::min(1.0f, a + 0.3f), rgb));
                return;
            }
            switch (gl)
            {
            case Glyph::Triangle:
            case Glyph::Circle:
            case Glyph::Cross:
            case Glyph::Square: faceSymbol(p, gl, x, y + (gl == Glyph::Triangle ? r * 0.06f : 0.0f), r * 0.5f, a, t, std::max(p.line * 1.3f, r * 0.09f)); break;
            case Glyph::L3:
            case Glyph::R3: // a stick pressed in: a small inner ring under the mark
                p.ring(x, y, r * 0.62f, rgb, a * 0.45f, t, p.line);
                p.word(controlGlyphName(gl), x, y, r * 1.0f, r * 0.62f, p.c(std::min(1.0f, a + 0.3f), rgb));
                break;
            default: p.word(controlGlyphName(gl), x, y, r * 1.4f, r * 0.72f, p.c(std::min(1.0f, a + 0.3f), rgb)); break;
            }
        }

        // the glass and the lit frame of a button that is not round; its colour
        uint32_t plate(const Pen &p, Glyph gl, float x, float y, float hw, float hh, float round, float th, float t)
        {
            const uint32_t rgb = neonRgb(gl);
            const float a = p.alpha(t);
            p.glassRect(x - hw, y - hh, x + hw, y + hh, round, rgb, a, t);
            p.frame(x - hw + th, y - hh + th, x + hw - th, y + hh - th, round - th, rgb, a, t, th);
            return rgb;
        }

        // a shoulder button (L1 / L2 / R1 / R2, both triggers): a rounded tab with its mark
        void pill(const Pen &p, const ControlSpec &c, const Placed &k, float t, const Icon *ic, int ctx)
        {
            const float sink = 1.0f - 0.04f * t;
            const float x = k.cx, y = k.cy, hw = k.halfW() * sink, hh = k.halfH() * sink, a = p.alpha(t);
            const Glyph gl = controlGlyph(c.bits);
            const uint32_t rgb = plate(p, gl, x, y, hw, hh, hh * 0.9f, std::max(p.line * 1.2f, hh * 0.1f), t);
            // a trigger (L2 / R2) has a second, inner line along its top: the PS2's deeper trigger
            if (gl == Glyph::L2 || gl == Glyph::R2 || gl == Glyph::L2R2)
                p.seg(ImVec2(x - hw * 0.55f, y - hh * 0.62f), ImVec2(x + hw * 0.55f, y - hh * 0.62f), rgb, a * 0.5f, t, p.line);
            const ImU32 ink = p.c(std::min(1.0f, a + 0.3f), rgb);
            if (ic)
            {
                const bool left = touch::icons::iconName(c.label) == "look_l";
                if (c.arrow) // the weapon buttons: the arrow at the outer end, the icon beside it
                {
                    const float ax = x + c.arrow * hw * 0.55f, s = hh * 0.34f;
                    const ImVec2 pts[3] = {ImVec2(ax - c.arrow * s * 0.5f, y - s), ImVec2(ax + c.arrow * s * 0.5f, y), ImVec2(ax - c.arrow * s * 0.5f, y + s)};
                    p.dl->AddPolyline(pts, 3, ink, 0, p.line * 1.4f);
                }
                drawButtonIcon(p, *ic, x - c.arrow * hw * 0.16f, y, hh * 0.82f, p.c(std::min(1.0f, a + 0.3f), kNeonWhite), left);
            }
            else if (c.word)
                p.word(detail::state().tr(c.labelIn(ctx)).c_str(), x, y + hh * 0.04f, hw * 1.45f, hh * 1.05f, ink);
            else if (gl == Glyph::Start) // the marks on the PS2's own buttons: a right-pointing triangle, a flat bar
                p.dl->AddTriangleFilled(ImVec2(x - hh * 0.36f, y - hh * 0.44f), ImVec2(x + hh * 0.46f, y), ImVec2(x - hh * 0.36f, y + hh * 0.44f), ink);
            else if (gl == Glyph::Select)
                p.dl->AddRectFilled(ImVec2(x - hh * 0.52f, y - hh * 0.2f), ImVec2(x + hh * 0.52f, y + hh * 0.2f), ink, hh * 0.15f);
            else
                p.word(controlGlyphName(gl), x, y + hh * 0.04f, hw * 1.45f, hh * 1.05f, ink);
        }

        // [stories] a pedal: a tall plate with its picture and three grip lines, sinking at the foot while held
        void pedal(const Pen &p, const ControlSpec &c, const Placed &k, float t, const Icon *ic)
        {
            const float x = k.cx, hw = k.halfW() * (1.0f - 0.04f * t), hh = k.halfH() * (1.0f - 0.04f * t), y = k.cy + k.halfH() * 0.03f * t, a = p.alpha(t);
            const Glyph gl = controlGlyph(c.bits);
            const float th = std::max(p.line * 1.2f, hw * 0.07f);
            const uint32_t rgb = plate(p, gl, x, y, hw, hh, hw * 0.4f, th, t);
            for (int i = 0; i < 3; ++i)
                p.dl->AddLine(ImVec2(x - hw * 0.5f, y + hh * (0.42f + 0.17f * i)), ImVec2(x + hw * 0.5f, y + hh * (0.42f + 0.17f * i)), p.c(0.5f * a, rgb), th * 0.8f);
            if (ic)
                drawButtonIcon(p, *ic, x, y - hh * 0.28f, hw * 0.55f, p.c(std::min(1.0f, a + 0.3f), kNeonWhite));
            else
                faceSymbol(p, gl, x, y - hh * 0.28f, hw * 0.5f, a, t, std::max(p.line * 1.3f, hw * 0.09f));
        }

        void stick(const Pen &p, const ControlSpec &c, const Placed &k, const Controller &ctl, float t)
        {
            (void)c;
            const bool held = ctl.stickHeld();
            const float x = held ? ctl.stickCx() : k.cx, y = held ? ctl.stickCy() : k.cy, r = k.r;
            const float a = p.alpha(t), travel = r * 0.75f;
            // the base: a glass well, a neon rim, the travel ring and the dead zone, four direction ticks
            if (p.style != Outline)
                p.dl->AddCircleFilled(ImVec2(x, y), r, p.c((p.style == Neon ? 0.42f : 0.16f) * a, kBody), p.segments(r));
            p.ring(x, y, r - p.line * 1.2f, kNeonStick, a * 0.85f, 0.0f, p.line * 1.3f);
            p.dl->AddCircle(ImVec2(x, y), travel, p.c(0.18f * a, kNeonStick), p.segments(r), p.line * 0.8f);
            p.dl->AddCircle(ImVec2(x, y), std::max(travel * ctl.options().stickDeadZone, r * 0.1f), p.c(0.22f * a, kNeonWhite), 24, p.line * 0.8f);
            for (int i = 0; i < 4; ++i)
            {
                const float an = i * kPi / 2.0f, ca = std::cos(an), sa = std::sin(an), w = r * 0.07f, rr = r * 0.86f;
                const ImVec2 tip(x + ca * (rr + w), y + sa * (rr + w));
                const ImVec2 pts[3] = {ImVec2(x + ca * rr - sa * w, y + sa * rr + ca * w), tip, ImVec2(x + ca * rr + sa * w, y + sa * rr - ca * w)};
                p.dl->AddPolyline(pts, 3, p.c(0.5f * a, kNeonStick), 0, p.line);
            }
            // the thumb: a glowing knob where the stick points
            const float kr = r * 0.42f, kx = x + ctl.stickX() * travel, ky = y + ctl.stickY() * travel;
            if (held)
                p.dl->AddLine(ImVec2(x, y), ImVec2(kx, ky), p.c(0.35f * a, kNeonStick), p.line * 2.2f);
            if (p.style != Outline)
                p.dl->AddCircleFilled(ImVec2(kx, ky), kr, p.c(0.75f * a, kBody), p.segments(kr));
            p.dl->AddCircleFilled(ImVec2(kx, ky), kr, p.c((0.12f + 0.3f * t) * a, kNeonStick), p.segments(kr));
            p.ring(kx, ky, kr - p.line, kNeonStick, a, t, p.line * 1.5f);
            p.dl->AddCircle(ImVec2(kx, ky), kr * 0.5f, p.c(0.35f * a, kNeonStick), 24, p.line);
        }

        // [stories] the camera's stick, there only while a thumb is on it
        void lookStick(const Pen &p, const Controller &ctl, float r)
        {
            const float x = ctl.lookStickCx(), y = ctl.lookStickCy(), a = p.alpha(0.0f), kr = r * 0.42f;
            const float kx = x + ctl.lookStickX() * r * 0.75f, ky = y + ctl.lookStickY() * r * 0.75f;
            if (p.style != Outline)
                p.dl->AddCircleFilled(ImVec2(x, y), r, p.c((p.style == Neon ? 0.3f : 0.12f) * a, kBody), p.segments(r));
            p.ring(x, y, r - p.line * 1.2f, kNeonStick, a * 0.85f, 0.0f, p.line * 1.3f);
            p.dl->AddCircleFilled(ImVec2(kx, ky), kr, p.c(0.35f * a, kNeonStick), p.segments(kr));
            p.ring(kx, ky, kr - p.line, kNeonStick, a, 0.6f, p.line * 1.5f);
        }

        // the D-pad: a glass cross with a neon outline, a filled arrow in each arm; a held arm lights up
        void dpad(const Pen &p, const Placed &k, uint32_t held, float t)
        {
            const float x = k.cx, y = k.cy, r = k.r, w = r * 0.36f, a = p.alpha(0.0f);
            const float e = r * 0.96f; // the arms' ends
            const ImVec2 outline[12] = {ImVec2(x - w, y - e), ImVec2(x + w, y - e), ImVec2(x + w, y - w), ImVec2(x + e, y - w),
                                        ImVec2(x + e, y + w), ImVec2(x + w, y + w), ImVec2(x + w, y + e), ImVec2(x - w, y + e),
                                        ImVec2(x - w, y + w), ImVec2(x - e, y + w), ImVec2(x - e, y - w), ImVec2(x - w, y - w)};
            if (p.style != Outline)
            {
                p.dl->AddRectFilled(ImVec2(x - w, y - e), ImVec2(x + w, y + e), p.c((p.style == Neon ? 0.6f : 0.22f) * a, kBody), w * 0.3f);
                p.dl->AddRectFilled(ImVec2(x - e, y - w), ImVec2(x - w, y + w), p.c((p.style == Neon ? 0.6f : 0.22f) * a, kBody), w * 0.3f);
                p.dl->AddRectFilled(ImVec2(x + w, y - w), ImVec2(x + e, y + w), p.c((p.style == Neon ? 0.6f : 0.22f) * a, kBody), w * 0.3f);
            }
            struct Key
            {
                uint32_t bit;
                float dx, dy;
            };
            const Key keys[4] = {{BIT_UP, 0, -1}, {BIT_RIGHT, 1, 0}, {BIT_DOWN, 0, 1}, {BIT_LEFT, -1, 0}};
            for (const Key &key : keys)
            {
                const float kt = (held & key.bit) ? std::max(t, 0.85f) : 0.0f;
                const float mx = x + key.dx * (w + e) * 0.5f, my = y + key.dy * (w + e) * 0.5f, hl = (e - w) * 0.5f;
                if (kt > 0.01f) // the held arm fills in its colour
                    p.dl->AddRectFilled(ImVec2(mx - (key.dx ? hl : w), my - (key.dy ? hl : w)), ImVec2(mx + (key.dx ? hl : w), my + (key.dy ? hl : w)),
                                        p.c(0.35f * kt, kNeonDpad), w * 0.3f);
                // a filled arrow pointing outwards
                const float s = w * 0.55f, nx = key.dx, ny = key.dy, tx = -ny, ty = nx;
                const ImVec2 tip(mx + nx * s * 0.6f, my + ny * s * 0.6f), b0(mx - nx * s * 0.5f + tx * s * 0.75f, my - ny * s * 0.5f + ty * s * 0.75f),
                    b1(mx - nx * s * 0.5f - tx * s * 0.75f, my - ny * s * 0.5f - ty * s * 0.75f);
                p.dl->AddTriangleFilled(tip, b0, b1, p.c(std::min(1.0f, a + 0.25f + 0.5f * kt), kt > 0.3f ? kNeonWhite : kNeonDpad));
            }
            p.poly(outline, 12, true, kNeonDpad, a, held ? std::max(t, 0.5f) : 0.0f, std::max(p.line * 1.2f, r * 0.045f));
        }

        // [stories] quick save and quick load: an arrow into a tray, an arrow out of it (way: 1 down, -1 up)
        void trayGlyph(const Pen &p, float x, float y, float tr, float way, ImU32 ink, float th)
        {
            const ImVec2 tray[4] = {ImVec2(x - tr * 0.5f, y + tr * 0.1f), ImVec2(x - tr * 0.5f, y + tr * 0.5f), ImVec2(x + tr * 0.5f, y + tr * 0.5f), ImVec2(x + tr * 0.5f, y + tr * 0.1f)};
            p.dl->AddPolyline(tray, 4, ink, 0, th);
            const float mid = y - tr * 0.16f, tip = mid + way * tr * 0.36f, base = mid + way * tr * 0.02f;
            p.dl->AddLine(ImVec2(x, mid - way * tr * 0.36f), ImVec2(x, base), ink, th * 1.2f);
            p.dl->AddTriangleFilled(ImVec2(x, tip), ImVec2(x - tr * 0.28f, base), ImVec2(x + tr * 0.28f, base), ink);
        }

        // the top row: small glass pills with a neon outline, each with our own glyph - three dots (hide / show), a gear
        // (settings), a four-point spark (trainer), two people (multiplayer)
        void topRow(const Pen &p, const Layout &l, const Schema &s, const Controller &ctl, bool fast)
        {
            const float th = std::max(p.line, 1.5f * p.dp);
            for (size_t i = 0; i < l.tops.size(); ++i)
            {
                if (!l.topShown(static_cast<int>(i), ctl.editing() ? -1 : ctl.context()))
                    continue;
                const float hw = l.tops[i].halfW(), hh = l.tops[i].halfH(), tr = hh * 1.15f, x = l.tops[i].cx, y = l.tops[i].cy;
                const float ta = (l.topsOff[i] ? 0.3f : !ctl.buttonsOn() ? 0.7f : 1.0f) * std::min(1.0f, ctl.options().topOpacity * (i < ctl.edits().tops.size() ? ctl.edits().tops[i].opacity : 1.0f));
                const std::string &id = s.top[i].id;
                const float t = std::max(i < 16 ? g_top[i] : 0.0f, fast && id == "fast_forward" ? 0.7f : 0.0f);
                const uint32_t rgb = id == "hide"       ? kNeonL1
                                     : id == "settings" ? kNeonL2
                                     : id == "trainer"  ? kNeonR1
                                     : id == "multiplayer" ? kNeonR2
                                     : id == "quick_save" ? kNeonTri
                                     : id == "quick_load" ? kNeonCross
                                     : id == "fast_forward" ? kNeonR3
                                                        : kNeonWhite;
                p.dl->AddRectFilled(ImVec2(x - hw, y - hh), ImVec2(x + hw, y + hh), p.c(0.5f * ta, kBody), hh);
                if (t > 0.01f)
                    p.dl->AddRectFilled(ImVec2(x - hw, y - hh), ImVec2(x + hw, y + hh), p.c(0.4f * t, rgb), hh);
                p.frame(x - hw + th / 2, y - hh + th / 2, x + hw - th / 2, y + hh - th / 2, hh, rgb, 0.45f * ta, t, th);
                const ImU32 inkc = p.c(0.95f * ta, rgb);
                if (id == "hide")
                {
                    for (int d = -1; d <= 1; ++d)
                        p.dl->AddCircleFilled(ImVec2(x + d * tr * 0.5f, y), tr * 0.13f, inkc, 16);
                    if (!ctl.buttonsOn())
                        p.dl->AddLine(ImVec2(x - hw * 0.6f, y + hh * 0.55f), ImVec2(x + hw * 0.6f, y - hh * 0.55f), p.c(0.85f, kNeonWhite), th);
                }
                else if (id == "settings")
                {
                    p.dl->AddCircle(ImVec2(x, y), tr * 0.3f, inkc, 20, th);
                    for (int k = 0; k < 8; ++k)
                    {
                        const float a = k * kPi / 4.0f, ca = std::cos(a), sa = std::sin(a);
                        p.dl->AddLine(ImVec2(x + ca * tr * 0.36f, y + sa * tr * 0.36f), ImVec2(x + ca * tr * 0.52f, y + sa * tr * 0.52f), inkc, th * 1.2f);
                    }
                }
                else if (id == "trainer")
                {
                    const float so = tr * 0.48f, si = tr * 0.12f, sx = x - tr * 0.1f, sy = y + tr * 0.04f;
                    ImVec2 pts[8];
                    for (int k = 0; k < 8; ++k)
                    {
                        const float a = -kPi / 2.0f + k * kPi / 4.0f, rad = (k & 1) == 0 ? so : si;
                        pts[k] = ImVec2(sx + std::cos(a) * rad, sy + std::sin(a) * rad);
                    }
                    p.dl->AddConcavePolyFilled(pts, 8, inkc);
                    p.dl->AddCircleFilled(ImVec2(x + tr * 0.42f, y - tr * 0.34f), tr * 0.1f, p.c(0.95f * ta, kNeonR2), 12);
                }
                else if (id == "quick_save" || id == "quick_load")
                    trayGlyph(p, x, y, tr, id == "quick_save" ? 1.0f : -1.0f, inkc, th);
                else if (id == "fast_forward")
                    for (int d = -1; d <= 1; d += 2)
                    {
                        const float px = x + d * tr * 0.3f;
                        p.dl->AddTriangleFilled(ImVec2(px - tr * 0.28f, y - tr * 0.36f), ImVec2(px + tr * 0.28f, y), ImVec2(px - tr * 0.28f, y + tr * 0.36f), inkc);
                    }
                else if (id == "multiplayer")
                    for (int d = -1; d <= 1; d += 2) // a head and shoulders each
                    {
                        const float px = x + d * tr * 0.36f, foot = y + tr * 0.46f, sh = tr * 0.29f;
                        p.dl->AddCircleFilled(ImVec2(px, y - tr * 0.2f), tr * 0.2f, inkc, 16);
                        p.dl->PathArcTo(ImVec2(px, foot), sh, kPi, 2.0f * kPi, 12);
                        p.dl->PathFillConvex(inkc);
                    }
            }
        }

        // [sa] The Debug button: a small faint disc in the top-left corner with a bug (a body, two feelers, three legs a side)
        void debugButton(const Pen &p, const Controller &ctl)
        {
            float x = 0.0f, y = 0.0f, r = 0.0f;
            if (!ctl.debugButton(x, y, r))
                return;
            const float held = ctl.debugHeld() ? 1.0f : 0.0f, th = std::max(p.line, 1.5f * p.dp);
            p.dl->AddCircleFilled(ImVec2(x, y), r, p.c(0.4f * (1.0f - held), kGlass), 28);
            if (held > 0.0f)
                p.dl->AddCircleFilled(ImVec2(x, y), r, p.c(0.85f, kOrange), 28);
            p.dl->AddCircle(ImVec2(x, y), r - th / 2, p.c(0.4f, kInk), 28, th);
            const ImU32 ink = p.c(0.9f, kInk);
            p.dl->AddEllipse(ImVec2(x, y + r * 0.08f), ImVec2(r * 0.26f, r * 0.38f), ink, 0.0f, 16, th);
            for (int k = -1; k <= 1; ++k)
            {
                const float ly = y + r * 0.08f + k * r * 0.22f;
                p.dl->AddLine(ImVec2(x - r * 0.26f, ly), ImVec2(x - r * 0.5f, ly + k * r * 0.1f), ink, th);
                p.dl->AddLine(ImVec2(x + r * 0.26f, ly), ImVec2(x + r * 0.5f, ly + k * r * 0.1f), ink, th);
            }
            p.dl->AddLine(ImVec2(x - r * 0.08f, y - r * 0.3f), ImVec2(x - r * 0.22f, y - r * 0.5f), ink, th);
            p.dl->AddLine(ImVec2(x + r * 0.08f, y - r * 0.3f), ImVec2(x + r * 0.22f, y - r * 0.5f), ink, th);
        }

        // ---- the layout editor (touch_editor.h), in the menus' colours (ui/theme.h's palette) ----
        constexpr uint32_t kPanel = 0x120E16, kControl = 0x2A2231, kControlLine = 0x4A3E52, kDim = 0xB0A69F, kOnAccent = 0x1E0F04, kRed = 0xF0605A;

        // an arc from a0 to a1 (radians, clockwise) with an arrow head at its end
        void arcArrow(const Pen &p, float x, float y, float r, float a0, float a1, ImU32 col, float th)
        {
            p.dl->PathArcTo(ImVec2(x, y), r, a0, a1, 24);
            p.dl->PathStroke(col, 0, th);
            const float d = a1 > a0 ? 1.0f : -1.0f, ex = x + std::cos(a1) * r, ey = y + std::sin(a1) * r;
            const float tx = -std::sin(a1) * d, ty = std::cos(a1) * d, nx = std::cos(a1), ny = std::sin(a1), h = r * 0.62f;
            p.dl->AddTriangleFilled(ImVec2(ex + tx * h, ey + ty * h), ImVec2(ex + nx * h * 0.85f, ey + ny * h * 0.85f),
                                    ImVec2(ex - nx * h * 0.85f, ey - ny * h * 0.85f), col);
        }

        // g: half the icon's size
        void editorIcon(const Pen &p, PanelIcon icon, float cx, float cy, float g, ImU32 col)
        {
            const float th = std::max(1.5f, g * 0.24f);
            auto line = [&](float x0, float y0, float x1, float y1) { p.dl->AddLine(ImVec2(cx + x0 * g, cy + y0 * g), ImVec2(cx + x1 * g, cy + y1 * g), col, th); };
            auto chevron = [&](float dx, float dy) {
                const ImVec2 pts[3] = {ImVec2(cx - dx * g * 0.35f - dy * g * 0.7f, cy - dy * g * 0.35f - dx * g * 0.7f), ImVec2(cx + dx * g * 0.35f, cy + dy * g * 0.35f),
                                       ImVec2(cx - dx * g * 0.35f + dy * g * 0.7f, cy - dy * g * 0.35f + dx * g * 0.7f)};
                p.dl->AddPolyline(pts, 3, col, 0, th);
            };
            switch (icon)
            {
            case PanelIcon::Grip:
                for (int k = 0; k < 6; ++k)
                    p.dl->AddCircleFilled(ImVec2(cx + (k % 2 ? 0.3f : -0.3f) * g, cy + static_cast<float>(k / 2 - 1) * 0.62f * g), g * 0.13f, col, 12);
                break;
            case PanelIcon::Minus: line(-0.8f, 0, 0.8f, 0); break;
            case PanelIcon::Plus: line(-0.8f, 0, 0.8f, 0), line(0, -0.8f, 0, 0.8f); break;
            case PanelIcon::Left: chevron(-1, 0); break;
            case PanelIcon::Right: chevron(1, 0); break;
            case PanelIcon::Down: chevron(0, 1); break;
            case PanelIcon::Undo: // back along an arch
                p.dl->PathLineTo(ImVec2(cx - g * 0.5f, cy - g * 0.4f));
                p.dl->PathArcTo(ImVec2(cx + g * 0.3f, cy + g * 0.15f), g * 0.55f, -kPi / 2.0f, kPi / 2.0f, 20);
                p.dl->PathLineTo(ImVec2(cx - g * 0.45f, cy + g * 0.7f));
                p.dl->PathStroke(col, 0, th);
                p.dl->AddTriangleFilled(ImVec2(cx - g, cy - g * 0.4f), ImVec2(cx - g * 0.35f, cy - g * 0.9f), ImVec2(cx - g * 0.35f, cy + g * 0.1f), col);
                break;
            case PanelIcon::More: // sliders
                for (int k = 0; k < 2; ++k)
                {
                    const float y = k ? 0.42f : -0.42f, knob = k ? -0.35f : 0.35f;
                    line(-0.9f, y, knob - 0.28f, y), line(knob + 0.28f, y, 0.9f, y);
                    p.dl->AddCircle(ImVec2(cx + knob * g, cy + y * g), g * 0.26f, col, 20, th);
                }
                break;
            case PanelIcon::Group: // four buttons held together
                for (int k = 0; k < 4; ++k)
                    p.dl->AddCircleFilled(ImVec2(cx + (k % 2 ? 0.38f : -0.38f) * g, cy + (k / 2 ? 0.38f : -0.38f) * g), g * 0.24f, col, 16);
                p.dl->AddRect(ImVec2(cx - g * 0.95f, cy - g * 0.95f), ImVec2(cx + g * 0.95f, cy + g * 0.95f), col, g * 0.35f, 0, th * 0.8f);
                break;
            case PanelIcon::Eye:
            case PanelIcon::EyeOff:
                p.dl->PathArcTo(ImVec2(cx, cy + g * 0.62f), g * 1.15f, -kPi * 0.82f, -kPi * 0.18f, 20);
                p.dl->PathArcTo(ImVec2(cx, cy - g * 0.62f), g * 1.15f, kPi * 0.18f, kPi * 0.82f, 20);
                p.dl->PathStroke(col, ImDrawFlags_Closed, th * 0.9f);
                p.dl->AddCircleFilled(ImVec2(cx, cy), g * 0.28f, col, 20);
                if (icon == PanelIcon::EyeOff)
                    line(-0.8f, 0.8f, 0.8f, -0.8f);
                break;
            case PanelIcon::Fade: // [stories] half full, half clear
                p.dl->PathArcTo(ImVec2(cx, cy), g * 0.8f, kPi * 0.5f, kPi * 1.5f, 24);
                p.dl->PathFillConvex(col);
                p.dl->AddCircle(ImVec2(cx, cy), g * 0.8f, col, 32, th * 0.8f);
                break;
            case PanelIcon::Reset: arcArrow(p, cx, cy, g * 0.68f, -kPi * 0.35f, -kPi * 1.95f, col, th); break;
            default: break;
            }
        }

        void editorCard(const Pen &p, const PanelRect &r, float round, float solid, float a)
        {
            for (int i = 1; i <= 3; ++i) // a soft shadow
                p.dl->AddRect(ImVec2(r.x0 - i * p.dp, r.y0 - i * p.dp), ImVec2(r.x1 + i * p.dp, r.y1 + i * p.dp), p.c((0.2f - 0.05f * i) * a, 0), round + i * p.dp, 0, p.dp * 1.5f);
            p.dl->AddRectFilled(ImVec2(r.x0, r.y0), ImVec2(r.x1, r.y1), p.c(solid * a, kPanel), round);
            p.dl->AddRect(ImVec2(r.x0, r.y0), ImVec2(r.x1, r.y1), p.c(0.14f * a, 0xFFFFFF), round, 0, std::max(1.0f, p.dp * 0.8f));
        }

        // `a`: the bar while a finger moves a control: faint
        void panel(const Pen &p, const EditorPanel &ep, float a, int held)
        {
            if (ep.items.empty())
                return;
            const float rr = ep.target * 0.22f;
            if (ep.toast.shown() && !ep.status.empty())
            {
                editorCard(p, ep.toast, ep.toast.h() * 0.5f, 0.92f, a);
                p.word(ep.status.c_str(), (ep.toast.x0 + ep.toast.x1) * 0.5f, (ep.toast.y0 + ep.toast.y1) * 0.5f, ep.toast.w() - ep.target * 0.5f, ep.target * 0.36f,
                       p.c(a, kInk));
            }
            for (const PanelRect *r : {&ep.bar, &ep.tools})
                if (r->shown())
                    editorCard(p, *r, rr * 1.3f, 0.92f, a);
            const float accentLine = std::max(1.5f, p.dp * 1.4f);
            for (size_t i = 0; i < ep.items.size(); ++i)
            {
                if (i == ep.sheetFrom)
                    editorCard(p, ep.sheet, rr * 1.3f, 1.0f, a);
                const PanelItem &it = ep.items[i];
                const PanelRect &r = it.r;
                const float cy = (r.y0 + r.y1) / 2.0f, t = r.h(), size = t * 0.4f, g = t * 0.24f, side = t * 0.3f;
                float cx = (r.x0 + r.x1) / 2.0f;
                if (it.field)
                {
                    p.dl->AddRectFilled(ImVec2(r.x0, r.y0), ImVec2(r.x1, r.y1), p.c(0.95f, kInk), rr);
                    continue;
                }
                const float on = a * (it.enabled ? 1.0f : 0.35f);
                const bool plain = it.act == PanelAct::None || it.act == PanelAct::Grip;
                const bool filled = it.primary || it.danger || (it.on && !it.toggle);
                if (!plain)
                {
                    const uint32_t fill = it.danger ? kRed : it.primary ? kGreen : it.on && !it.toggle ? kOrange : kControl;
                    p.dl->AddRectFilled(ImVec2(r.x0, r.y0), ImVec2(r.x1, r.y1), p.c((filled ? 1.0f : 0.85f) * on, fill), rr);
                    if (static_cast<int>(i) == held)
                        p.dl->AddRectFilled(ImVec2(r.x0, r.y0), ImVec2(r.x1, r.y1), p.c(0.16f, 0xFFFFFF), rr);
                    if (it.picked && !it.on)
                        p.dl->AddRect(ImVec2(r.x0, r.y0), ImVec2(r.x1, r.y1), p.c(on, kOrange), rr, 0, accentLine);
                }
                const ImU32 col = p.c(on, filled ? kOnAccent : it.act == PanelAct::Grip ? kDim : kInk);
                float room = r.w() - t * 0.3f;
                if (it.toggle) // the switch at the right
                {
                    const float sw = t * 0.78f, sh = t * 0.42f, x1 = r.x1 - side, x0 = x1 - sw, k = it.on ? x1 - sh / 2.0f : x0 + sh / 2.0f;
                    p.dl->AddRectFilled(ImVec2(x0, cy - sh / 2.0f), ImVec2(x1, cy + sh / 2.0f), p.c(on, it.on ? kGreen : kControlLine), sh / 2.0f);
                    p.dl->AddCircleFilled(ImVec2(k, cy), sh * 0.38f, p.c(on, kInk), 24);
                    room = x0 - r.x0 - 2.0f * side;
                }
                else if (it.icon != PanelIcon::None && !it.label.empty()) // a word and a chevron
                {
                    editorIcon(p, it.icon, r.x1 - side - g * 0.4f, cy, g * 0.75f, col);
                    room = r.w() - 2.2f * side - g;
                    cx = r.x0 + side * 0.7f + room / 2.0f;
                }
                else if (it.icon != PanelIcon::None)
                {
                    editorIcon(p, it.icon, cx, cy, g, col);
                    continue;
                }
                if (it.left)
                    p.wordLeft(it.label.c_str(), r.x0 + (plain ? side * 0.4f : side), cy, room, size, col);
                else
                    p.word(it.label.c_str(), cx, cy, room, size, col);
            }
        }

        // The layout name's text field (the sheet's rename page): an ImGui input, which raises the platform's keyboard
        // (SDL text input) on a phone. Enter keeps the name like OK.
        void nameField(const Pen &p, detail::State &s)
        {
            if (s.panelPage != PanelPage::Rename)
                return;
            for (const PanelItem &it : s.panel.items)
            {
                if (!it.field)
                    continue;
                const PanelRect &r = it.r;
                const float fs = r.h() * 0.44f;
                ImGui::SetNextWindowPos(ImVec2(r.x0, r.y0));
                ImGui::SetNextWindowSize(ImVec2(r.w(), r.h()));
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
                ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(r.h() * 0.25f, std::max(0.0f, (r.h() - fs) / 2.0f)));
                ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, r.h() * 0.22f);
                ImGui::PushStyleColor(ImGuiCol_FrameBg, ImGui::ColorConvertU32ToFloat4(p.c(1.0f, kInk)));
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(p.c(1.0f, kGlass)));
                const ImGuiWindowFlags wf = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                            ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoNav;
                if (ImGui::Begin("##touch_layout_name", nullptr, wf))
                {
                    ImGui::PushFont(p.font, fs);
                    ImGui::SetNextItemWidth(r.w());
                    if (s.renameFocus)
                        ImGui::SetKeyboardFocusHere();
                    const bool enter = ImGui::InputText("##name", s.renameText, kNameMax + 1,
                                                        ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
                    if (ImGui::IsItemActive())
                        s.renameFocus = false;
                    ImGui::PopFont();
                    if (enter)
                        detail::renameCommit();
                }
                ImGui::End();
                ImGui::PopStyleColor(2);
                ImGui::PopStyleVar(4);
            }
        }

        // the press animations: up at once, down over about 120 ms
        void animate(const Controller &ctl, size_t n, size_t nTop)
        {
            const float dt = std::clamp(ImGui::GetIO().DeltaTime, 0.0f, 0.1f), fall = 1.0f - std::exp(-dt / 0.06f);
            g_press.resize(n, 0.0f);
            for (size_t i = 0; i < n; ++i)
            {
                const bool held = ctl.held(static_cast<int>(i)) != 0 || (ctl.layout().controls[i].shape == Shape::Stick && ctl.stickHeld());
                g_press[i] = held ? 1.0f : g_press[i] * (1.0f - fall);
            }
            for (size_t i = 0; i < nTop && i < 16; ++i)
                g_top[i] = ctl.topHeld(static_cast<int>(i)) ? 1.0f : g_top[i] * (1.0f - fall);
        }
    }

    // A scalable font for the controls' words, added to Dear ImGui's atlas between frames (the menus keep theirs).
    void detail::prepareFont()
    {
        if (g_fontDone || !ImGui::GetCurrentContext() || GImGui->WithinFrameScope)
            return;
        ImGuiIO &io = ImGui::GetIO();
        if (!(io.BackendFlags & ImGuiBackendFlags_RendererHasTextures)) // the renderer adds fonts at any time: not yet started
            return;
        g_fontDone = true;
        if (io.Fonts->Fonts.empty())
            io.Fonts->AddFontDefault(); // the UI's default stays the first font (it would be ours otherwise)
        static const char *const candidates[] = {
#if defined(__ANDROID__)
            "/system/fonts/Roboto-Medium.ttf", "/system/fonts/Roboto-Regular.ttf", "/system/fonts/RobotoStatic-Regular.ttf",
#elif defined(__APPLE__)
            "/System/Library/Fonts/Supplemental/Arial Bold.ttf", "/Library/Fonts/Arial Bold.ttf", "/System/Library/Fonts/Supplemental/Arial.ttf",
#elif defined(_WIN32)
            "C:\\Windows\\Fonts\\segoeuib.ttf", "C:\\Windows\\Fonts\\arialbd.ttf", "C:\\Windows\\Fonts\\segoeui.ttf",
#else
            "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
            "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans-Bold.ttf",
#endif
            nullptr};
        ImFontConfig cfg;
        cfg.OversampleH = 2;
        for (const char *const *c = candidates; *c && !g_font; ++c)
            if (FILE *f = std::fopen(*c, "rb"))
            {
                std::fclose(f);
                g_font = io.Fonts->AddFontFromFileTTF(*c, 32.0f, &cfg);
                if (g_font)
                    std::fprintf(stderr, "[touch] the controls' font: %s\n", *c);
            }
        if (!g_font)
        {
            g_font = io.Fonts->AddFontDefaultVector();
            std::fprintf(stderr, "[touch] the controls' font: Dear ImGui's vector font\n");
        }
    }

    namespace
    {
        void (*g_editorOverlay)() = nullptr;
    }
    void setEditorOverlay(void (*fn)()) { g_editorOverlay = fn; }

    void draw()
    {
        detail::State &s = detail::state();
        if (!enabled() || !s.schemaLoaded || !ImGui::GetCurrentContext() || s.host.w <= 0.0f)
            return;
        const Controller &ctl = s.ctl;
        const Layout &l = ctl.layout();
        if (l.controls.size() != s.schema.controls.size())
            return;
        // a dp (1/160 inch) in UI coordinates: line widths follow the screen's density
        const float u = l.screen.u > 0.0f ? l.screen.u : s.host.unit, dp = u * 135.0f / 160.0f;
        Pen p;
        p.dl = ImGui::GetBackgroundDrawList(); // over the game, under our menus
        p.font = g_font;
        p.opacity = ctl.options().opacity;
        p.dp = dp;
        p.line = std::max(1.5f, 1.4f * dp);
        p.style = std::clamp(s.settings.style, 0, 2);
        p.muted = s.settings.icons == 0;
        animate(ctl, l.controls.size(), l.tops.size());
        if (ctl.topRowShown() || ctl.editing())
            topRow(p, l, s.schema, ctl, s.game.fast);
        if (ctl.topRowShown())
            debugButton(p, ctl);
        const int ctx = ctl.context();
        // [sa] TOUCHICONS: menus keep the PS2 marks, their own prompts name those
        const bool actions = s.settings.icons == 0 &&
                             !(ctx >= 0 && ctx < static_cast<int>(s.schema.contexts.size()) && s.schema.contexts[ctx].symbols);
        // [sa] Composite stunt inputs have no single PS2 symbol: retain their explicit action icon.
        if (actions || (ctl.options().extras & extraBit(Extra::VehicleStunts)))
            buildIcons(s.settings.iconPack);
        if (ctl.drawn())
        {
            for (size_t i = 0; i < l.controls.size(); ++i)
            {
                if (!l.shownIn(static_cast<int>(i), ctx))
                    continue;
                const ControlSpec &c = s.schema.controls[i];
                const Placed &k = l.controls[i];
                const float t = g_press[i];
                p.opacity = std::min(1.0f, ctl.options().opacity * ctl.edits().opacityOf(s.schema, i)) * (l.off[i] ? 0.3f : 1.0f); // off: only the editor gets here
                const bool onFoot = ctx >= 0 && ctx < static_cast<int>(s.schema.contexts.size()) && s.schema.contexts[ctx].id == "on_foot";
                if (ctl.always()) // it comes and goes with a scene: not as faint as what the player knows by heart
                    p.opacity = std::max(p.opacity, 0.85f);
                const Icon *ic = nullptr;
                if ((actions || c.extra == static_cast<int>(Extra::VehicleStunts)) && g_atlas.tex)
                {
                    if (onFoot && c.weapon && s.game.weaponIcon)
                        ic = iconFor(s.game.weaponIcon);
                    if (!ic)
                        ic = iconFor(c.iconIn(ctx));
                }
                switch (k.shape)
                {
                case Shape::Pedal: pedal(p, c, k, t, ic); break;
                case Shape::Stick: stick(p, c, k, ctl, t); break;
                case Shape::Disc: disc(p, c, k, t, ic); break;
                case Shape::Pill: pill(p, c, k, t, ic, ctx); break;
                case Shape::Dpad:
                    dpad(p, k, ctl.held(static_cast<int>(i)), t);
                    if (ic) // in a vehicle: the radio, in the middle of the cross
                        drawButtonIcon(p, *ic, k.cx, k.cy, k.r * 0.3f, p.c(std::min(1.0f, p.alpha(0.0f) + 0.3f), kNeonWhite));
                    break;
                }
            }
        }
        if (ctl.lookStickHeld() && ctl.visible())
            for (const Placed &k : l.controls)
                if (k.shape == Shape::Stick)
                {
                    p.opacity = ctl.options().opacity;
                    lookStick(p, ctl, k.r);
                    break;
                }
        if (!ctl.editing())
            return;
        ImDrawList *fg = ImGui::GetForegroundDrawList();
        Pen e = p;
        e.muted = false; // the editor keeps its own colours
        e.dl = fg;
        // the grid while a drag snaps to it, the fold to keep clear
        if (ctl.snap() && ctl.editDragging())
        {
            const float step = Controller::kSnap * l.d;
            for (float x = std::fmod(l.safeL, step); x < l.screen.w && step > 4.0f; x += step)
                fg->AddLine(ImVec2(x, 0), ImVec2(x, l.screen.h), e.c(0.08f, kInk), 1.0f);
            for (float y = std::fmod(l.safeT, step); y < l.screen.h && step > 4.0f; y += step)
                fg->AddLine(ImVec2(0, y), ImVec2(l.screen.w, y), e.c(0.08f, kInk), 1.0f);
        }
        if (l.screen.hasFold())
            fg->AddRectFilled(ImVec2(l.screen.foldL, l.screen.foldT), ImVec2(l.screen.foldR, l.screen.foldB), e.c(0.18f, kGold));
        // the selection: its frame; its size while two fingers pinch (else the tools show it)
        if (const Box b = ctl.editBox(); b.valid)
        {
            const float m = 4.0f * u;
            fg->AddRect(ImVec2(b.l - m, b.t - m), ImVec2(b.r + m, b.b + m), e.c(0.95f, kOrange), 8.0f * u, 0, e.line * 1.3f);
            if (ctl.editPinching())
            {
                char text[16];
                std::snprintf(text, sizeof text, "%d %%", static_cast<int>(std::lround(ctl.selectionSize() * 100.0f)));
                const float fs = 16.0f * u, ty = b.t - m - fs * 0.8f;
                e.word(text, (b.l + b.r) * 0.5f, ty > fs ? ty : b.b + m + fs * 0.8f, 100.0f * u, fs, e.c(1.0f, kInk));
            }
        }
        if (s.translated)
            e.font = ImGui::GetFont(); // in the game: the menus' font
        if (s.panelPage == PanelPage::Rename)
            e.dl = p.dl; // the name field is an ImGui window: on the foreground list the panel would hide its text
        panel(e, s.panel, ctl.editDragging() || ctl.editPinching() ? 0.35f : 1.0f, s.panelFingerDown && !s.barDragged ? s.panelItem : -1);
        nameField(e, s);
        if (g_editorOverlay)
            g_editorOverlay();
    }
}
