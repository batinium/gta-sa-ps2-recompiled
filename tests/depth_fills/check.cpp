// Clears of the depth buffer left out because the ones right before did the same (gs_depth_fills.h): the buffer must end up as with all of
// them.   python3 tools/depth_fills_check.py            (builds and runs it; no game, no disc)
#include "gs_depth_fills.h"

#include <cstdio>
#include <map>
#include <random>
#include <vector>

struct Clear
{
    uint32_t zbp, width, y0, y1;
    float value;
};

using Buffers = std::map<uint32_t, std::vector<float>>; // by address, 8 columns x 16 rows

static void apply(Buffers &b, const Clear &c)
{
    auto &px = b.try_emplace(c.zbp, 128, -1.0f).first->second;
    for (uint32_t y = c.y0; y < c.y1; ++y)
        for (uint32_t x = 0; x < c.width; ++x)
            px[y * 8 + x] = c.value;
}

static size_t clearsKept(const std::vector<Clear> &all, uint32_t look, Buffers &out) // how many are left; as fillDepthPages does it
{
    std::vector<Clear> kept;
    for (const Clear &c : all)
    {
        const uint32_t run = static_cast<uint32_t>(std::min<size_t>(kept.size(), look));
        if (!depthfills::repeats(c, run, [&](uint32_t i) -> const Clear & { return kept[kept.size() - 1 - i]; }))
            kept.push_back(c), apply(out, c);
    }
    return kept.size();
}

int main()
{
    std::vector<Clear> strips; // the games' clear: 40 strips, each both halves
    for (int i = 0; i < 40; ++i)
        strips.push_back({280, 8, 0, 8, 0.0f}), strips.push_back({280, 8, 8, 16, 0.0f});
    Buffers a, b;
    for (const Clear &c : strips)
        apply(a, c);
    int failed = 0;
    if (const size_t n = clearsKept(strips, 128, b); n != 2 || a != b)
        std::printf("FAILED  40 strips: %zu clears left, expected 2\n", n), ++failed;
    std::mt19937 rng(24);
    size_t left = 0, total = 0;
    for (int round = 0; round < 200000; ++round)
    {
        std::vector<Clear> all;
        for (unsigned i = 0, n = 2 + rng() % 10; i < n; ++i)
        {
            const uint32_t y0 = rng() % 4 * 4, y1 = y0 + 4 + rng() % ((16 - y0) / 4) * 4;
            all.push_back({280 + rng() % 2, 4 + rng() % 2 * 4, y0, y1, static_cast<float>(rng() % 2)});
        }
        Buffers x, y;
        for (const Clear &c : all)
            apply(x, c);
        left += clearsKept(all, 128, y), total += all.size();
        if (x != y && failed++ < 3)
            std::printf("FAILED  round %d: another buffer\n", round);
    }
    std::printf("%s  depth clears: 40 strips make 2; 200000 random rows of clears, %zu of %zu drawn\n", failed ? "FAILED" : "ok    ", left, total);
    return failed ? 1 : 0;
}
