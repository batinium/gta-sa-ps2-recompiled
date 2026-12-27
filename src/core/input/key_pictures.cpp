#include "core/input/key_pictures.h"

#include "platform/platform.h"
#include "ui/theme.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

namespace
{
    using core::keypictures::KeyPicture;
    using namespace platform; // the key names

    constexpr float kHigh = static_cast<float>(core::keypictures::kKeyPictureHeight);

    struct Colour
    {
        float r, g, b;
    };
    constexpr Colour kRim{0.80f, 0.80f, 0.82f}, kTop{0.24f, 0.24f, 0.27f}, kSide{0.12f, 0.12f, 0.14f}, kSign{0.97f, 0.97f, 0.97f}, kMarked{1.0f, 0.66f, 0.20f};

    struct Point
    {
        float x, y;
    };
    struct Box
    {
        float x0, y0, x1, y1;
    };

    // ---- a canvas: each shape is a function that says how far outside of it a point is (negative: inside) ----
    struct Canvas
    {
        uint32_t width;
        struct Dot
        {
            Colour c;
            float alpha;
        };
        std::vector<Dot> dots;

        explicit Canvas(float wide) : width(static_cast<uint32_t>(std::ceil(std::max(wide, kHigh)))), dots(size_t(width) * core::keypictures::kKeyPictureHeight, Dot{kSide, 0.0f}) {}

        void put(uint32_t x, uint32_t y, const Colour &c, float cover)
        {
            if (cover <= 0.0f)
                return;
            Dot &d = dots[size_t(y) * width + x];
            const float alpha = cover + d.alpha * (1.0f - cover), share = cover / alpha;
            d.c = {d.c.r + (c.r - d.c.r) * share, d.c.g + (c.g - d.c.g) * share, d.c.b + (c.b - d.c.b) * share};
            d.alpha = alpha;
        }
        template <typename Distance>
        void fill(const Colour &c, Distance outside)
        {
            for (uint32_t y = 0; y < core::keypictures::kKeyPictureHeight; ++y)
                for (uint32_t x = 0; x < width; ++x)
                    put(x, y, c, std::clamp(0.5f - outside(Point{x + 0.5f, y + 0.5f}), 0.0f, 1.0f));
        }
        KeyPicture finish() const
        {
            KeyPicture p;
            p.width = width;
            p.pixels.reserve(dots.size());
            const auto byte = [](float v) { return static_cast<uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
            for (const Dot &d : dots)
                p.pixels.push_back(byte(d.c.r) | byte(d.c.g) << 8 | byte(d.c.b) << 16 | byte(d.alpha) << 24);
            return p;
        }
    };

    float roundBox(Point p, const Box &b, float radius)
    {
        const float dx = std::fabs(p.x - (b.x0 + b.x1) * 0.5f) - (b.x1 - b.x0) * 0.5f + radius;
        const float dy = std::fabs(p.y - (b.y0 + b.y1) * 0.5f) - (b.y1 - b.y0) * 0.5f + radius;
        return std::hypot(std::max(dx, 0.0f), std::max(dy, 0.0f)) + std::min(std::max(dx, dy), 0.0f) - radius;
    }

    // an arrow head around `middle` that points to (dx, dy), one of the four directions
    void drawHead(Canvas &c, Point middle, float size, int dx, int dy, const Colour &colour)
    {
        c.fill(colour, [=](Point p) {
            const float along = (p.x - middle.x) * dx + (p.y - middle.y) * dy, across = std::fabs((p.x - middle.x) * dy - (p.y - middle.y) * dx);
            return std::max((along + across - size) * 0.7071f, -along - size * 0.35f);
        });
    }

    // ---- letters, from the font of our menus ----
    struct Font
    {
        ImFontBaked *baked = nullptr;
        float middle = 0.0f; // of a capital letter, from the top of the line
    };
    Font fontOf(float size)
    {
        Font f;
        if (ImFont *font = ui::theme::font())
            f.baked = font->GetFontBaked(size);
        if (const ImFontGlyph *h = f.baked ? f.baked->FindGlyph('H') : nullptr)
            f.middle = (h->Y0 + h->Y1) * 0.5f;
        return f;
    }
    float textWidth(const std::string &text, float size)
    {
        const Font f = fontOf(size);
        float w = 0.0f;
        for (const unsigned char ch : text)
            if (const ImFontGlyph *g = f.baked ? f.baked->FindGlyph(ch) : nullptr)
                w += g->AdvanceX;
        return w;
    }
    void drawLine(Canvas &c, const std::string &text, float size, Point middle)
    {
        const Font f = fontOf(size);
        float pen = middle.x - textWidth(text, size) * 0.5f;
        for (const unsigned char ch : text)
        {
            const ImFontGlyph *found = f.baked ? f.baked->FindGlyph(ch) : nullptr; // may make the font's picture anew, so that is asked for after it
            if (!found)
                continue;
            const ImFontGlyph g = *found;
            const ImTextureData *tex = ImGui::GetIO().Fonts->TexData;
            if (g.Visible && tex && tex->Pixels && g.X1 > g.X0 && g.Y1 > g.Y0)
            {
                const auto at = [tex](int x, int y) {
                    x = std::clamp(x, 0, tex->Width - 1), y = std::clamp(y, 0, tex->Height - 1);
                    const unsigned char *p = tex->Pixels + (static_cast<size_t>(y) * tex->Width + x) * tex->BytesPerPixel;
                    return static_cast<float>(p[tex->BytesPerPixel - 1]) / 255.0f;
                };
                const float left = pen + g.X0, top = middle.y - f.middle + g.Y0, wide = g.X1 - g.X0, high = g.Y1 - g.Y0;
                for (int y = std::max(0, static_cast<int>(top)); y < std::min<int>(core::keypictures::kKeyPictureHeight, static_cast<int>(top + high) + 1); ++y)
                    for (int x = std::max(0, static_cast<int>(left)); x < std::min<int>(c.width, static_cast<int>(left + wide) + 1); ++x)
                    {
                        const float u = (x + 0.5f - left) / wide, v = (y + 0.5f - top) / high;
                        if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f)
                            continue;
                        const float tx = (g.U0 + (g.U1 - g.U0) * u) * tex->Width - 0.5f, ty = (g.V0 + (g.V1 - g.V0) * v) * tex->Height - 0.5f;
                        const int ix = static_cast<int>(std::floor(tx)), iy = static_cast<int>(std::floor(ty));
                        const float fx = tx - ix, fy = ty - iy;
                        c.put(static_cast<uint32_t>(x), static_cast<uint32_t>(y), kSign,
                              (at(ix, iy) * (1 - fx) + at(ix + 1, iy) * fx) * (1 - fy) + (at(ix, iy + 1) * (1 - fx) + at(ix + 1, iy + 1) * fx) * fy);
                    }
            }
            pen += g.AdvanceX;
        }
    }

    void drawKeyText(Canvas &c, const std::string &text, float size, Point middle) // twice: the font has one weight, too thin for a small picture
    {
        const float apart = size * 0.02f;
        drawLine(c, text, size, {middle.x - apart, middle.y});
        drawLine(c, text, size, {middle.x + apart, middle.y});
    }

    // ---- keys ----
    std::string shortName(int key)
    {
        switch (key)
        {
        case KEY_ESCAPE: return "Esc";
        case KEY_BACKSPACE: return "Back";
        case KEY_INSERT: return "Ins";
        case KEY_DELETE: return "Del";
        case KEY_PAGE_UP: return "PgUp";
        case KEY_PAGE_DOWN: return "PgDn";
        case KEY_CAPS_LOCK: return "Caps";
        case KEY_RIGHT_SHIFT: return "R Shift";
        case KEY_RIGHT_CONTROL: return "R Ctrl";
        case KEY_RIGHT_ALT: return "R Alt";
        case KEY_MOUSE_LEFT: return "LMB"; // these five only among the keys to walk with, else they are drawn as a mouse
        case KEY_MOUSE_RIGHT: return "RMB";
        case KEY_MOUSE_MIDDLE: return "MMB";
        case KEY_WHEEL_UP: return "Wh+";
        case KEY_WHEEL_DOWN: return "Wh-";
        default: break;
        }
        std::string name = platform::keyName(key);
        if (const std::string pad = "Keypad "; name.rfind(pad, 0) == 0)
            name = "Num " + name.substr(pad.size());
        return name;
    }

    bool isArrowKey(int key, int &dx, int &dy)
    {
        dx = key == KEY_RIGHT ? 1 : key == KEY_LEFT ? -1 : 0;
        dy = key == KEY_DOWN ? 1 : key == KEY_UP ? -1 : 0;
        return dx || dy;
    }

    constexpr float kBig = 56.0f, kWord = 46.0f; // size of one letter and of a word on a whole key

    // the cap of a key that fills `b`, with what is written on it
    void drawCap(Canvas &c, const Box &b, int key)
    {
        const float high = b.y1 - b.y0, rim = std::max(high * 0.045f, 2.0f), lip = high * 0.10f, radius = high * 0.2f;
        c.fill(kRim, [&](Point p) { return roundBox(p, b, radius); });
        c.fill(kSide, [&](Point p) { return roundBox(p, {b.x0 + rim, b.y0 + rim, b.x1 - rim, b.y1 - rim}, radius - rim); });
        c.fill(kTop, [&](Point p) { return roundBox(p, {b.x0 + rim, b.y0 + rim, b.x1 - rim, b.y1 - rim - lip}, radius - rim); });
        const Point middle{(b.x0 + b.x1) * 0.5f, (b.y0 + b.y1 - lip) * 0.5f};
        int dx = 0, dy = 0;
        if (isArrowKey(key, dx, dy))
        {
            const float size = high * 0.21f;
            return drawHead(c, {middle.x - dx * size * 0.3f, middle.y - dy * size * 0.3f}, size, dx, dy, kSign);
        }
        const std::string name = shortName(key);
        float size = (name.size() > 1 ? kWord : kBig) * high / kHigh;
        const float room = b.x1 - b.x0 - 4.0f * rim;
        if (const float w = textWidth(name, size); w > room) // only the small caps
            size = std::max(size * room / w, 8.0f);
        drawKeyText(c, name, std::floor(size), middle);
    }

    bool onMouse(int key) { return key >= KEY_MOUSE_LEFT && key <= KEY_WHEEL_DOWN; }

    // the mouse around `middle`, `high` tall, with the part that is meant in another colour (key 0: none)
    void drawMouse(Canvas &c, Point middle, float high, int key)
    {
        const float wide = high * 0.68f, rim = high * 0.05f, radius = wide * 0.46f;
        const Box b{middle.x - wide * 0.5f, middle.y - high * 0.5f, middle.x + wide * 0.5f, middle.y + high * 0.5f};
        const float split = b.y0 + high * 0.46f, half = rim * 0.5f;
        const auto inside = [=](Point p) { return roundBox(p, {b.x0 + rim, b.y0 + rim, b.x1 - rim, b.y1 - rim}, radius - rim); };
        c.fill(kRim, [=](Point p) { return roundBox(p, b, radius); });
        c.fill(kTop, inside);
        if (key == KEY_MOUSE_LEFT || key == KEY_MOUSE_RIGHT)
        {
            const float side = key == KEY_MOUSE_LEFT ? 1.0f : -1.0f;
            c.fill(kMarked, [=](Point p) { return std::max({inside(p), p.y - split, (p.x - middle.x) * side}); });
        }
        c.fill(kRim, [=](Point p) { return std::max(inside(p), std::fabs(p.y - split) - half); });
        c.fill(kRim, [=](Point p) { return std::max({inside(p), std::fabs(p.x - middle.x) - half, p.y - split}); });
        const bool wheel = key == KEY_MOUSE_MIDDLE || key == KEY_WHEEL_UP || key == KEY_WHEEL_DOWN;
        const float thick = high * (wheel ? 0.085f : 0.06f), y0 = b.y0 + high * 0.13f, y1 = b.y0 + high * 0.37f;
        c.fill(kSide, [=](Point p) { return roundBox(p, {middle.x - thick - rim * 0.6f, y0 - rim * 0.6f, middle.x + thick + rim * 0.6f, y1 + rim * 0.6f}, thick); });
        c.fill(wheel ? kMarked : kRim, [=](Point p) { return roundBox(p, {middle.x - thick, y0, middle.x + thick, y1}, thick); });
        if (key == KEY_MOUSE_X1 || key == KEY_MOUSE_X2)
            drawKeyText(c, key == KEY_MOUSE_X1 ? "4" : "5", high * 0.42f, {middle.x, (split + b.y1 - rim) * 0.5f});
    }
}

namespace core::keypictures
{
    KeyPicture drawKey(int key)
    {
        if (onMouse(key))
        {
            const bool turn = key == KEY_WHEEL_UP || key == KEY_WHEEL_DOWN;
            Canvas c(turn ? 112.0f : kHigh);
            drawMouse(c, {turn ? 38.0f : kHigh * 0.5f, kHigh * 0.5f}, kHigh - 4.0f, key);
            if (turn)
                drawHead(c, {90.0f, kHigh * 0.5f}, 15.0f, 0, key == KEY_WHEEL_UP ? -1 : 1, kMarked);
            return c.finish();
        }
        int dx = 0, dy = 0;
        const std::string name = shortName(key);
        Canvas c(isArrowKey(key, dx, dy) || name.size() < 2 ? kHigh : textWidth(name, kWord) + 40.0f);
        drawCap(c, {2.0f, 2.0f, c.width - 2.0f, kHigh - 2.0f}, key);
        return c.finish();
    }

    KeyPicture drawMoveKeys(const std::array<int, 4> &keys)
    {
        if (!keys[0] && !keys[2])
        {
            Canvas c(kHigh * 1.5f);
            const float size = c.width * 0.5f - 3.0f, top = (kHigh - size) * 0.5f;
            drawCap(c, {1.0f, top, 1.0f + size, top + size}, keys[1]);
            drawCap(c, {c.width - 1.0f - size, top, c.width - 1.0f, top + size}, keys[3]);
            return c.finish();
        }
        constexpr float kSize = 46.0f, kGap = 2.0f;
        Canvas c(3.0f * kSize + 2.0f * kGap + 2.0f);
        for (size_t i = 0; i < keys.size(); ++i)
        {
            const float x = 1.0f + (i == 0 ? 1.0f : static_cast<float>(i) - 1.0f) * (kSize + kGap), y = 1.0f + (i == 0 ? 0.0f : kSize + kGap);
            if (keys[i])
                drawCap(c, {x, y, x + kSize, y + kSize}, keys[i]);
        }
        return c.finish();
    }

    KeyPicture drawTouchButton(const std::vector<uint8_t> &alpha, int size, uint32_t rgb, int arrow)
    {
        Canvas c(kHigh);
        const float middle = kHigh * 0.5f, radius = middle - 3.0f;
        const Colour ring{static_cast<float>(rgb >> 16 & 0xFFu) / 255.0f, static_cast<float>(rgb >> 8 & 0xFFu) / 255.0f, static_cast<float>(rgb & 0xFFu) / 255.0f};
        c.fill(ring, [=](Point p) { return std::hypot(p.x - middle, p.y - middle) - radius; });
        c.fill(kSide, [=](Point p) { return std::hypot(p.x - middle, p.y - middle) - radius + 6.0f; });
        const uint32_t from = (kKeyPictureHeight - static_cast<uint32_t>(std::clamp(size, 0, static_cast<int>(kKeyPictureHeight)))) / 2u;
        if (size > 0 && size <= static_cast<int>(kKeyPictureHeight) && alpha.size() >= size_t(size) * size_t(size))
            for (uint32_t y = 0; y < static_cast<uint32_t>(size); ++y)
                for (uint32_t x = 0; x < static_cast<uint32_t>(size); ++x)
                    c.put(from + x, from + y, kSign, static_cast<float>(alpha[size_t(y) * size + x]) / 255.0f);
        if (arrow)
            drawHead(c, {middle + static_cast<float>(arrow) * (radius - 13.0f), middle}, 9.0f, arrow, 0, ring);
        return c.finish();
    }

    KeyPicture drawMouseMove()
    {
        Canvas c(116.0f);
        const Point middle{58.0f, kHigh * 0.5f};
        drawMouse(c, middle, 62.0f, 0);
        drawHead(c, {middle.x, 10.0f}, 9.0f, 0, -1, kSign);
        drawHead(c, {middle.x, kHigh - 10.0f}, 9.0f, 0, 1, kSign);
        drawHead(c, {22.0f, middle.y}, 9.0f, -1, 0, kSign);
        drawHead(c, {94.0f, middle.y}, 9.0f, 1, 0, kSign);
        return c.finish();
    }
}
