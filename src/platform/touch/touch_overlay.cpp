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
// the line goes white-hot, then fades back). The layout editor adds its panel (touch_editor.h), the selection's frame and, while
// dragging with snapping on, the grid.
#include "platform/touch/touch.h"
#include "platform/touch/touch_internal.h"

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

            ImU32 c(float a, uint32_t rgb) const
            {
                const float al = std::clamp(a, 0.0f, 1.0f);
                return IM_COL32(rgb >> 16 & 0xFF, rgb >> 8 & 0xFF, rgb & 0xFF, static_cast<int>(al * 255.0f + 0.5f));
            }
            // the state's strength: faint while idle, bright while held (t: the press animation)
            float alpha(float t) const
            {
                const float idle = opacity * 0.85f, held = std::min(1.0f, opacity + 0.3f);
                return idle + (held - idle) * t;
            }
            bool glows() const { return style != Minimal; }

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

        // a round button: the glass, the neon ring in its colour, the face symbol or the button's mark (R1, L3 ...)
        void disc(const Pen &p, const ControlSpec &c, const Placed &k, float t)
        {
            const float sink = 1.0f - 0.05f * t; // a press sinks it a little
            const float x = k.cx, y = k.cy, r = k.r * sink, a = p.alpha(t);
            const Glyph gl = controlGlyph(c.bits);
            const uint32_t rgb = neonRgb(gl);
            p.glassDisc(x, y, r, rgb, a, t);
            const float th = std::max(p.line * 1.2f, r * 0.07f);
            p.ring(x, y, r - th, rgb, a, t, th);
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

        // a shoulder button (L1 / L2 / R1 / R2, both triggers): a rounded tab with its mark
        void pill(const Pen &p, const ControlSpec &c, const Placed &k, float t)
        {
            const float sink = 1.0f - 0.04f * t;
            const float x = k.cx, y = k.cy, hw = k.halfW() * sink, hh = k.halfH() * sink, a = p.alpha(t);
            const Glyph gl = controlGlyph(c.bits);
            const uint32_t rgb = neonRgb(gl);
            const float round = hh * 0.9f, th = std::max(p.line * 1.2f, hh * 0.1f);
            p.glassRect(x - hw, y - hh, x + hw, y + hh, round, rgb, a, t);
            p.frame(x - hw + th, y - hh + th, x + hw - th, y + hh - th, round - th, rgb, a, t, th);
            // a trigger (L2 / R2) has a second, inner line along its top: the PS2's deeper trigger
            if (gl == Glyph::L2 || gl == Glyph::R2 || gl == Glyph::L2R2)
                p.seg(ImVec2(x - hw * 0.55f, y - hh * 0.62f), ImVec2(x + hw * 0.55f, y - hh * 0.62f), rgb, a * 0.5f, t, p.line);
            p.word(controlGlyphName(gl), x, y + hh * 0.04f, hw * 1.45f, hh * 1.05f, p.c(std::min(1.0f, a + 0.3f), rgb));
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

        // the top row: small glass pills with a neon outline, each with our own glyph - three dots (hide / show), the
        // Start mark (pause: a right-pointing triangle), the Select mark (camera: a flat bar), a gear (settings), a
        // four-point spark (trainer), a pencil (edit)
        void topRow(const Pen &p, const Layout &l, const Schema &s, const Controller &ctl)
        {
            const float hw = l.topHalfW, hh = l.topHalfH, tr = hh * 1.15f, ta = ctl.hidden() ? 0.7f : 1.0f, y = l.topY;
            const float th = std::max(p.line, 1.5f * p.dp);
            for (size_t i = 0; i < l.topX.size(); ++i)
            {
                const float x = l.topX[i], t = i < 16 ? g_top[i] : 0.0f;
                const std::string &id = s.top[i].id;
                const uint32_t rgb = id == "hide"       ? kNeonL1
                                     : id == "settings" ? kNeonL2
                                     : id == "trainer"  ? kNeonR1
                                     : id == "edit"     ? kNeonR2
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
                    if (ctl.hidden())
                        p.dl->AddLine(ImVec2(x - hw * 0.6f, y + hh * 0.55f), ImVec2(x + hw * 0.6f, y - hh * 0.55f), p.c(0.85f, kNeonWhite), th);
                }
                else if (id == "pause") // Start
                    p.dl->AddTriangleFilled(ImVec2(x - tr * 0.3f, y - tr * 0.36f), ImVec2(x + tr * 0.38f, y), ImVec2(x - tr * 0.3f, y + tr * 0.36f), inkc);
                else if (id == "camera") // Select
                    p.dl->AddRectFilled(ImVec2(x - tr * 0.42f, y - tr * 0.15f), ImVec2(x + tr * 0.42f, y + tr * 0.15f), inkc, tr * 0.15f);
                else if (id == "settings")
                {
                    p.dl->AddCircle(ImVec2(x, y), tr * 0.3f, inkc, 20, th);
                    for (int k = 0; k < 8; ++k)
                    {
                        const float a = k * kPi / 4.0f, ca = std::cos(a), sa = std::sin(a);
                        p.dl->AddLine(ImVec2(x + ca * tr * 0.36f, y + sa * tr * 0.36f), ImVec2(x + ca * tr * 0.52f, y + sa * tr * 0.52f), inkc, th * 1.2f);
                    }
                }
                else if (id == "edit")
                {
                    // a pencil: a slanted body, its tip and a short line under it
                    const ImVec2 a(x + tr * 0.36f, y - tr * 0.36f), b(x - tr * 0.22f, y + tr * 0.22f);
                    p.dl->AddLine(a, b, inkc, th * 2.2f);
                    p.dl->AddTriangleFilled(ImVec2(b.x - tr * 0.2f, b.y + tr * 0.2f), ImVec2(b.x - tr * 0.02f, b.y - tr * 0.1f),
                                            ImVec2(b.x + tr * 0.1f, b.y + tr * 0.02f), inkc);
                    p.dl->AddLine(ImVec2(x - tr * 0.1f, y + tr * 0.42f), ImVec2(x + tr * 0.4f, y + tr * 0.42f), inkc, th);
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

        // the editor's panel (touch_editor.h)
        void panel(const Pen &p, const EditorPanel &ep)
        {
            if (ep.items.empty())
                return;
            const float rr = ep.target * 0.22f;
            const PanelRect &f = ep.frame;
            p.dl->AddRectFilled(ImVec2(f.x0, f.y0), ImVec2(f.x1, f.y1), p.c(0.9f, kGlass), rr * 1.4f);
            p.dl->AddRect(ImVec2(f.x0, f.y0), ImVec2(f.x1, f.y1), p.c(0.5f, kGold), rr * 1.4f, 0, p.line);
            for (const PanelItem &it : ep.items)
            {
                const PanelRect &r = it.r;
                const float cx = (r.x0 + r.x1) / 2.0f, cy = (r.y0 + r.y1) / 2.0f;
                if (it.field)
                {
                    p.dl->AddRectFilled(ImVec2(r.x0, r.y0), ImVec2(r.x1, r.y1), p.c(0.95f, kInk), rr);
                    continue;
                }
                if (it.act == PanelAct::None)
                {
                    p.word(it.label.c_str(), cx, cy, r.w(), ep.fontSize, p.c(0.95f, kInk));
                    continue;
                }
                const float a = it.enabled ? 1.0f : 0.35f;
                const uint32_t fill = it.primary ? kGreen : it.on ? kOrange : 0x3A3442;
                p.dl->AddRectFilled(ImVec2(r.x0, r.y0), ImVec2(r.x1, r.y1), p.c(0.95f * a, fill), rr);
                p.dl->AddRect(ImVec2(r.x0, r.y0), ImVec2(r.x1, r.y1), p.c(0.45f * a, kInk), rr, 0, p.line * 0.8f);
                const ImU32 col = it.primary || it.on ? p.c(a, kGlass) : p.c(a, kInk);
                const float g = ep.target * 0.18f, th = std::max(p.line * 1.4f, ep.target * 0.06f);
                switch (it.icon)
                {
                case PanelIcon::Minus: p.dl->AddLine(ImVec2(cx - g, cy), ImVec2(cx + g, cy), col, th); break;
                case PanelIcon::Plus:
                    p.dl->AddLine(ImVec2(cx - g, cy), ImVec2(cx + g, cy), col, th);
                    p.dl->AddLine(ImVec2(cx, cy - g), ImVec2(cx, cy + g), col, th);
                    break;
                case PanelIcon::Left:
                case PanelIcon::Right:
                {
                    const float d = it.icon == PanelIcon::Left ? -1.0f : 1.0f;
                    const ImVec2 pts[3] = {ImVec2(cx - d * g * 0.5f, cy - g), ImVec2(cx + d * g * 0.5f, cy), ImVec2(cx - d * g * 0.5f, cy + g)};
                    p.dl->AddPolyline(pts, 3, col, 0, th);
                    break;
                }
                default: p.word(it.label.c_str(), cx, cy, r.w() - ep.pad, ep.fontSize, col); break;
                }
            }
        }

        // The layout name's text field (the panel in its rename mode): an ImGui input, which raises the platform's keyboard
        // (SDL text input) on a phone. Enter keeps the name like OK.
        void nameField(const Pen &p, detail::State &s)
        {
            if (!s.renaming)
                return;
            for (const PanelItem &it : s.panel.items)
            {
                if (!it.field)
                    continue;
                const PanelRect &r = it.r;
                const float fs = s.panel.fontSize * 1.1f;
                ImGui::SetNextWindowPos(ImVec2(r.x0, r.y0));
                ImGui::SetNextWindowSize(ImVec2(r.w(), r.h()));
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
                ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(s.panel.pad, std::max(0.0f, (r.h() - fs) / 2.0f)));
                ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, s.panel.target * 0.22f);
                ImGui::PushStyleColor(ImGuiCol_FrameBg, ImGui::ColorConvertU32ToFloat4(p.c(1.0f, kInk)));
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(p.c(1.0f, kGlass)));
                const ImGuiWindowFlags wf = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                            ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoNav;
                if (ImGui::Begin("##touch_layout_name", nullptr, wf))
                {
                    ImGui::PushFont(g_font, fs);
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
        animate(ctl, l.controls.size(), l.topX.size());
        if (ctl.topRowShown())
        {
            topRow(p, l, s.schema, ctl);
            debugButton(p, ctl);
        }
        const int ctx = ctl.context();
        if (ctl.visible() && !ctl.hidden())
        {
            for (size_t i = 0; i < l.controls.size(); ++i)
            {
                if (!l.shownIn(static_cast<int>(i), ctx))
                    continue;
                const ControlSpec &c = s.schema.controls[i];
                const Placed &k = l.controls[i];
                const float t = g_press[i];
                switch (c.shape)
                {
                case Shape::Stick: stick(p, c, k, ctl, t); break;
                case Shape::Disc: disc(p, c, k, t); break;
                case Shape::Pill: pill(p, c, k, t); break;
                case Shape::Dpad: dpad(p, k, ctl.held(static_cast<int>(i)), t); break;
                }
            }
        }
        if (!ctl.editing())
            return;
        ImDrawList *fg = ImGui::GetForegroundDrawList();
        Pen e = p;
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
        // the selection: its frame, its name and size
        const int sel = ctl.editControl(), g = ctl.editGroup();
        if (sel >= 0 || g >= 0)
        {
            const Box b = ctl.editWhole() || sel < 0 ? l.groupBox(g, 1u << ctx) : l.controlBox(sel);
            if (b.valid)
            {
                const float m = 5.0f * u;
                fg->AddRect(ImVec2(b.l - m, b.t - m), ImVec2(b.r + m, b.b + m), e.c(0.95f, kGold), 8.0f * u, 0, e.line * 1.4f);
                char text[96];
                std::snprintf(text, sizeof text, "%s  %d %%", ctl.editWhole() || sel < 0 ? s.schema.groups[g].name.c_str() : s.schema.controls[sel].id.c_str(),
                              static_cast<int>(std::lround(ctl.selectionSize() * 100.0f)));
                const float fs = 13.0f * u, ty = b.t - m - fs * 0.8f;
                e.word(text, (b.l + b.r) * 0.5f, ty > fs ? ty : b.b + m + fs * 0.8f, 400.0f * u, fs, e.c(1.0f, kGold));
            }
        }
        panel(e, s.panel);
        nameField(e, s);
        if (g_editorOverlay)
            g_editorOverlay();
    }
}
