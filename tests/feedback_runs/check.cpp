// Draws that read their own render target (gs_feedback_runs.h): sprites that share one copy of the target must give the picture one copy per
// sprite gives. A small software renderer draws both ways, with the texture reads of gs_draw.hlsl (fetchTexel, sampleBilinear, sampleRtFull),
// scissor and write mask, on known cases and on random sprites.
//   python3 tools/feedback_runs_check.py          (builds and runs it; no game, no disc)
#include "gs_feedback_runs.h"

#include <cstdio>
#include <cstdlib>
#include <random>

using namespace feedbackruns;

namespace
{
    struct V
    {
        float x, y, s, t, q;
    };
    struct Scissor
    {
        int x0, y0, x1, y1; // target pixels, the ends outside
    };
    struct Image
    {
        int w, h;
        std::vector<float> px; // two channels
        Image(int w_, int h_) : w(w_), h(h_), px(size_t(w_) * h_ * 2) {}
        // outside the target a texture load gives 0
        float at(int x, int y, int c) const { return x < 0 || y < 0 || x >= w || y >= h ? 0.0f : px[(size_t(y) * w + x) * 2 + c]; }
    };

    int wrapc(int c, int size, const Axis &a)
    {
        if (a.wrap == 0u) return ((c % size) + size) % size;
        if (a.wrap == 1u) return std::clamp(c, 0, size - 1);
        if (a.wrap == 2u) return std::max(static_cast<int>(a.mn), std::min(c, static_cast<int>(a.mx)));
        return (c & static_cast<int>(a.mn)) | static_cast<int>(a.mx);
    }
    int texelPixel(int t, const Axis &a) { return static_cast<int>((float(wrapc(t, a.size, a)) + a.origin + 0.5f) * a.scale); }
    int fullPixel(int c, const Axis &a)
    {
        const int w = wrapc(static_cast<int>(std::floor((float(c) + 0.5f) / a.scale - a.origin)), a.size, a);
        const int lo = static_cast<int>(std::ceil((float(w) + a.origin) * a.scale - 0.5f));
        const int hi = static_cast<int>(std::ceil((float(w) + a.origin + 1.0f) * a.scale - 0.5f)) - 1;
        return std::clamp(c, lo, std::max(lo, hi));
    }
    float shaderRead(const Image &im, const State &st, float u, float v, int c)
    {
        const auto fetch = [&](int x, int y) {
            return st.full ? im.at(fullPixel(x, st.x), fullPixel(y, st.y), c) : im.at(texelPixel(x, st.x), texelPixel(y, st.y), c);
        };
        if (st.full)
            u = (u + st.x.origin) * st.x.scale, v = (v + st.y.origin) * st.y.scale;
        if (!st.linear)
            return fetch(static_cast<int>(std::floor(u)), static_cast<int>(std::floor(v)));
        const float px = u - 0.5f, py = v - 0.5f, fx = px - std::floor(px), fy = py - std::floor(py);
        const int x = static_cast<int>(std::floor(px)), y = static_cast<int>(std::floor(py));
        return (fetch(x, y) * (1 - fx) + fetch(x + 1, y) * fx) * (1 - fy) + (fetch(x, y + 1) * (1 - fx) + fetch(x + 1, y + 1) * fx) * fy;
    }

    // one draw call: every sprite reads `copy`. snap: edges on 1/snap pixels, a tie to the right / lower sprite (0: exact)
    void drawCall(Image &im, const Image &copy, const State &st, const V *v, uint32_t n, const Scissor &sc, int mask, bool blend, int snap)
    {
        for (uint32_t k = 0; k < n; k += 6u)
        {
            Sprite s;
            if (!spriteOf(v + k, st, s))
                std::abort();
            const auto edge = [&](float e, const Axis &a) {
                double p = (double(e) + a.centre) * a.scale;
                if (snap)
                    p = std::floor(p * snap + 0.5) / snap;
                return static_cast<int>(std::ceil(p - 0.5));
            };
            const int x0 = std::max({edge(s.x.a, st.x), sc.x0, 0}), x1 = std::min({edge(s.x.b, st.x), sc.x1, im.w});
            const int y0 = std::max({edge(s.y.a, st.y), sc.y0, 0}), y1 = std::min({edge(s.y.b, st.y), sc.y1, im.h});
            for (int y = y0; y < y1; ++y)
                for (int x = x0; x < x1; ++x)
                {
                    const float gx = (x + 0.5f) / st.x.scale - st.x.centre, gy = (y + 0.5f) / st.y.scale - st.y.centre;
                    const float u = s.x.ta + (s.x.tb - s.x.ta) * (gx - s.x.a) / (s.x.b - s.x.a);
                    const float w = s.y.ta + (s.y.tb - s.y.ta) * (gy - s.y.a) / (s.y.b - s.y.a);
                    for (int c = 0; c < 2; ++c)
                        if (mask & (1 << c))
                        {
                            float &d = im.px[(size_t(y) * im.w + x) * 2 + c];
                            const float r = shaderRead(copy, st, u, w, c) + 0.125f;
                            d = blend ? d * 0.5f + r * 0.5f : r;
                        }
                }
        }
    }

    void addSprite(std::vector<V> &v, float x0, float y0, float x1, float y1, float s0, float t0, float s1, float t1)
    {
        const V a{x0, y0, s0, t0, 1}, b{x1, y0, s1, t0, 1}, c{x0, y1, s0, t1, 1}, d{x1, y1, s1, t1, 1};
        v.insert(v.end(), {a, c, b, c, b, d});
    }

    struct Case
    {
        State st;
        std::vector<V> v;
        int w = 64, h = 64;
        Scissor sc{0, 0, 1 << 20, 1 << 20};
        int mask = 3;
        bool blend = false;
    };

    // draws the case both ways; the calls the shared way took, 0 when the pictures differ
    int calls(const Case &c, int snap)
    {
        Image a(c.w, c.h);
        std::mt19937 rng(7);
        for (float &p : a.px)
            p = static_cast<float>(rng() % 4096u);
        Image b = a;
        const uint32_t n = static_cast<uint32_t>(c.v.size());
        for (uint32_t k = 0; k < n; k += 6u)
        {
            const Image copy = a;
            drawCall(a, copy, c.st, c.v.data() + k, 6u, c.sc, c.mask, c.blend, snap);
        }
        std::vector<Sprite> seen;
        int count = 0;
        for (uint32_t k = 0, r = 0; k < n; k += r, ++count)
        {
            r = runLength(c.v.data() + k, n - k, c.st, seen);
            const Image copy = b;
            drawCall(b, copy, c.st, c.v.data() + k, r, c.sc, c.mask, c.blend, snap);
        }
        return a.px == b.px ? count : 0;
    }

    int g_failed = 0;
    void expectCalls(const char *what, const Case &c, int want) // want 0: any number, the picture only
    {
        for (int snap : {0, 16, 256})
        {
            const int got = calls(c, snap);
            if (!got || (want && got != want))
            {
                std::printf("FAILED  %s (snap %d): %s, %d calls, expected %d\n", what, snap, got ? "same picture" : "another picture", got, want);
                ++g_failed;
                return;
            }
        }
        std::printf("ok      %s\n", what);
    }

    Case cityStrips(float sx, float sy, bool full, bool linear) // the full-screen self-copy of Liberty City: 32 wide, read a pixel further on (24 rows of it)
    {
        Case c;
        c.st.x = {sx, 0.5f, 0, 1024, 2, 0, 639}, c.st.y = {sy, 0.5f, 0, 512, 2, 0, 447};
        c.st.full = full, c.st.linear = linear;
        for (int k = 0; k < 20; ++k)
            addSprite(c.v, k * 32.f, 0, k * 32.f + 32, 24, k * 32.f + (k < 2 ? 0.9375f : 1.0f), 0.9375f, k * 32.f + (k < 1 ? 32.9375f : 33.0f), 25.046875f);
        c.w = static_cast<int>(std::ceil(640 * sx)), c.h = static_cast<int>(std::ceil(24 * sy));
        return c;
    }
    Case twoSprites(float s0, float s1, uint32_t wrap = 1) // the second sprite (8..16) reads from s0 to s1
    {
        Case c;
        c.st.x = {1, 0.5f, 0, 64, wrap, 0, 63}, c.st.y = {1, 0.5f, 0, 64, 1, 0, 63};
        addSprite(c.v, 0, 0, 8, 16, 32, 0, 40, 16);
        addSprite(c.v, 8, 0, 16, 16, s0, 0, s1, 16);
        return c;
    }
}

int main(int argc, char **argv)
{
    for (float s : {1.0f, 1.3328125f, 2.0f, 2.6671875f, 3.0f, 4.0f})
    {
        char name[80];
        std::snprintf(name, sizeof(name), "Liberty City's 20 strips at %.2fx: one copy", s);
        expectCalls(name, cityStrips(s, std::floor(s), true, false), 1);
    }
    expectCalls("20 strips read once per PS2 texel", cityStrips(2, 2, false, false), 0);
    expectCalls("20 strips, bilinear", cityStrips(2, 2, true, true), 0);

    expectCalls("reads elsewhere: one copy", twoSprites(24, 32), 1);
    expectCalls("reads what the first sprite wrote: two copies", twoSprites(0, 8), 2);
    expectCalls("reads the last column the first sprite wrote: two copies", twoSprites(7, 15), 2);
    expectCalls("nearest, half a texel into its own column: one copy", twoSprites(8.5f, 16.5f), 1);
    {
        Case c = twoSprites(8.25f, 16.25f);
        c.st.linear = true;
        expectCalls("bilinear from the column beside it touches the neighbour: two copies", c, 2);
        c = twoSprites(8.75f, 16.75f);
        c.st.linear = true;
        expectCalls("bilinear half a texel further: one copy", c, 1);
        c.st.full = true;
        expectCalls("the same at the target's resolution", c, 1);
    }
    expectCalls("clamped back into the first sprite: two copies", twoSprites(-20, -12), 2);
    expectCalls("repeated: not followed, two copies", twoSprites(68, 76, 0), 2);
    {
        Case c = twoSprites(24, 32);
        c.st.x.wrap = 2, c.st.x.mn = 0, c.st.x.mx = 5;
        expectCalls("a region that ends in the first sprite: two copies", c, 2);
        c = twoSprites(0, 8);
        c.sc = {4, 0, 64, 64};
        expectCalls("scissor: part of the first sprite is cut, two copies", c, 2);
        c.sc = {8, 0, 64, 64};
        expectCalls("scissor: all of the first sprite is cut, still right", c, 0);
        c = twoSprites(0, 8);
        c.mask = 1;
        expectCalls("mask: one channel written, two copies", c, 2);
        c = twoSprites(24, 32);
        c.mask = 2, c.blend = true;
        expectCalls("mask and blend, reads elsewhere: one copy", c, 1);
        c = {};
        c.st = twoSprites(24, 32).st, c.blend = true;
        addSprite(c.v, 0, 0, 8, 8, 32, 32, 40, 40);
        addSprite(c.v, 4, 4, 12, 12, 48, 48, 56, 56);
        expectCalls("sprites that lie over each other: two copies", c, 2);
    }

    // random sprites: the picture, always; and the shared way must be taken often enough to mean something
    std::mt19937 rng(argc > 1 ? std::strtoul(argv[1], nullptr, 0) : 20261224u);
    const auto pick = [&](int n) { return static_cast<int>(rng() % static_cast<unsigned>(n)); };
    long sprites = 0, took = 0, bad = 0;
    const int rounds = argc > 2 ? std::atoi(argv[2]) : 20000;
    for (int r = 0; r < rounds; ++r)
    {
        Case c;
        const float scales[] = {0.5f, 0.75f, 1.0f, 1.3328125f, 1.5f, 2.0f, 2.6671875f, 3.0f};
        const float sx = scales[pick(8)], sy = scales[pick(8)];
        const uint32_t wx = pick(3), wy = pick(3);
        const uint32_t ax = pick(20), ay = pick(20);
        c.st.x = {sx, pick(8) ? 0.5f : 0.0f, float(pick(3) ? 0 : pick(8)), 32, wx, ax, ax + pick(12)};
        c.st.y = {sy, c.st.x.centre, float(pick(3) ? 0 : pick(8)), 32, wy, ay, ay + pick(12)};
        c.st.full = pick(2), c.st.linear = pick(2);
        c.w = int(40 * sx), c.h = int(40 * sy);
        c.mask = 1 + pick(3), c.blend = pick(2);
        if (!pick(3))
            c.sc = {pick(10), pick(10), 20 + pick(40), 20 + pick(40)};
        const int n = 2 + pick(4);
        const bool grid = pick(2);
        const float du = pick(33) / 16.f, dv = pick(33) / 16.f;
        for (int k = 0; k < n; ++k)
        {
            const float x = grid ? k * 6.f : pick(256) / 8.f, y = grid ? 0.f : pick(256) / 8.f;
            const float w = grid ? 6.f : 1 + pick(64) / 8.f, h = 1 + pick(64) / 8.f;
            if (grid)
                addSprite(c.v, x, y, x + w, y + h, x + du, y + dv, x + w + du, y + h + dv);
            else
            {
                const float s = pick(640) / 16.f - 4, t = pick(640) / 16.f - 4, zoom = pick(2) ? 1.f : (pick(3) - 1) + 0.5f;
                addSprite(c.v, x, y, x + w, y + h, s, t, s + w * zoom, t + h * zoom);
            }
        }
        const int snaps[] = {0, 16, 256};
        const int got = calls(c, snaps[pick(3)]);
        sprites += n, took += got;
        if (!got && bad++ < 3)
            std::printf("FAILED  random case %d: another picture\n", r);
    }
    std::printf("%s  %d random cases: %ld other pictures, %ld copies for %ld sprites\n", bad ? "FAILED" : "ok    ", rounds, bad, took, sprites);
    if (took * 10 > sprites * 9)
        std::printf("FAILED  the random cases hardly ever share a copy\n"), ++g_failed;
    return g_failed || bad ? 1 : 0;
}
