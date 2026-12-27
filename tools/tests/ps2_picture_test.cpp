// Unit test for src/core/rw/ps2_picture.cpp (a console texture as plain RGBA). Standalone, all inputs made here (no game data).
//   clang++ -std=c++20 -O1 -I src -I third_party/PS2Recomp/ps2xRuntime/include tools/tests/ps2_picture_test.cpp \
//       src/core/rw/ps2_picture.cpp src/core/rw/teximage.cpp src/core/rw/rwpc.cpp src/game/sa_clothestex.cpp \
//       third_party/PS2Recomp/ps2xRuntime/src/lib/gs/ps2_gs_memory.cpp -o <out>/ps2_picture_test
// Exit code 1 on any failure. With pairs of files (a console dictionary, the PC game's of that name) it says how far apart the pictures of
// the same names are.
#include "core/rw/ps2_picture.h"
#include "core/rw/rwpc.h"
#include "game/sa_clothestex.h" // swizzle8: the 8-bit layout worked out on its own
#include "platform/platform.h"
#include "runtime/gs/ps2_gs_memory.h"
#include "util/file_io.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace platform
{
    // dup-ok: link stub of platform::inflate for this test (it reads no PNG)
    bool inflate(const uint8_t *, size_t, bool, size_t, std::vector<uint8_t> &) { return false; }
}

using namespace core::rw::teximage;
static int g_fail = 0;
#define CHECK(c, ...) do { if (!(c)) { ++g_fail; std::printf("  FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static uint32_t indexAt(uint32_t x, uint32_t y, uint32_t depth) { return (x * 7 + y * 12 + (x & y)) & ((1u << depth) - 1); }

// a texture of `depth` bits sent as a rw x rh rectangle of `unit` bytes a pixel (0: as it is), with the upload's registers before it
static Ps2Texture madeTexture(std::vector<uint8_t> &d, uint32_t w, uint32_t h, uint32_t depth, uint32_t rw, uint32_t rh, uint32_t unit)
{
    Ps2Texture t;
    t.width = w, t.height = h, t.depth = depth, t.rasterFormat = 0x20000u;
    d.assign(80, 0);
    const uint64_t rect = uint64_t(rw) | (uint64_t(rh) << 32);
    std::memcpy(&d[32], &rect, 8);
    d[40] = 0x52;
    t.pixelOffset = 80, t.pixelBytes = unit ? size_t(rw) * rh * unit : size_t(w) * h * depth / 8;
    d.resize(80 + t.pixelBytes);
    if (!unit)
        for (uint32_t i = 0; i < w * h; ++i)
        {
            const uint32_t v = indexAt(i % w, i / w, depth);
            depth == 8 ? void(d[80 + i] = uint8_t(v)) : void(d[80 + i / 2] |= uint8_t(v << (i & 1 ? 4 : 0)));
        }
    else if (depth == 8)
        for (uint32_t y = 0; y < h; ++y)
            for (uint32_t x = 0; x < w; ++x)
                d[80 + sa::clothes::swizzle8(x, y, w)] = uint8_t(indexAt(x, y, 8));
    else // 4-bit: put as indices, taken out as the 16-bit rectangle
    {
        std::vector<uint8_t> vram(GSMem::MEMORY_SIZE);
        for (uint32_t y = 0; y < h; ++y)
            for (uint32_t x = 0; x < w; ++x)
                GSMem::WriteP4(vram.data(), 0, 8, x, y, indexAt(x, y, 4));
        for (uint32_t y = 0; y < rh; ++y)
            for (uint32_t x = 0; x < rw; ++x)
            {
                const uint32_t v = GSMem::ReadCT16(vram.data(), 0, 4, x, y);
                std::memcpy(&d[80 + (size_t(y) * rw + x) * 2], &v, 2);
            }
    }
    t.clutOffset = d.size(), t.clutBytes = 4u << depth;
    d.resize(d.size() + t.clutBytes);
    for (uint32_t i = 0; i < (1u << depth); ++i)
    {
        const uint32_t slot = depth == 8 ? (i & ~0x18u) | ((i & 8u) << 1) | ((i & 16u) >> 1) : i;
        uint8_t *c = &d[t.clutOffset + slot * 4];
        c[0] = uint8_t(i), c[1] = uint8_t(255 - i), c[2] = uint8_t(i * 3), c[3] = i == 1 ? 0 : 0x80;
    }
    return t;
}

static void checkLayout(uint32_t w, uint32_t h, uint32_t depth, uint32_t rw, uint32_t rh, uint32_t unit)
{
    std::vector<uint8_t> d;
    const Ps2Texture t = madeTexture(d, w, h, depth, rw, rh, unit);
    Image img;
    CHECK(decodePs2(d.data(), d.size(), t, img), "%ux%u, %u bits: refused", w, h, depth);
    size_t bad = 0;
    for (size_t i = 0; i < img.rgba.size(); ++i)
    {
        const uint32_t n = indexAt(uint32_t(i) % w, uint32_t(i) / w, depth);
        bad += img.rgba[i] != (n | ((255 - n) << 8) | ((n * 3 & 255) << 16) | (n == 1 ? 0u : 0xFF000000u));
    }
    CHECK(img.rgba.size() == size_t(w) * h && !bad, "%ux%u, %u bits, rectangle %ux%u: %zu texels wrong", w, h, depth, rw, rh, bad);
    CHECK(img.hasAlpha, "see-through colour not noticed");
    CHECK(!decodePs2(d.data(), d.size() - 1, t, img), "a cut file is read");
}

static void compareFiles(const char *ps2, const char *pc)
{
    std::vector<uint8_t> a, b;
    std::vector<Ps2Texture> list;
    std::vector<core::rw::pc::Texture> other;
    std::string err;
    a = sa_util::readBytes(ps2), b = sa_util::readBytes(pc);
    if (!listPs2Txd(a.data(), a.size(), list) || !core::rw::pc::parseTxd(b.data(), b.size(), other, err))
        return;
    for (const Ps2Texture &t : list)
        for (const auto &o : other)
        {
            if (o.name != t.name)
                continue;
            Image img, small;
            if (!decodePs2(a.data(), a.size(), t, img))
            {
                std::printf("REFUSED %s %ux%u %u bits, %zu bytes, format %x\n", t.name.c_str(), t.width, t.height, t.depth, t.pixelBytes, t.rasterFormat);
                continue;
            }
            Image big;
            big.width = o.width, big.height = o.height, big.rgba = o.rgba;
            resample(big, img.width, img.height, small);
            double sum = 0;
            for (size_t i = 0; i < img.rgba.size(); ++i)
                for (int c = 0; c < 24; c += 8)
                    sum += std::abs(int((img.rgba[i] >> c) & 255) - int((small.rgba[i] >> c) & 255));
            std::printf("%6.1f %s %ux%u %u bits\n", sum / double(img.rgba.size() * 3), t.name.c_str(), t.width, t.height, t.depth);
        }
}

int main(int argc, char **argv)
{
    GSMem::InitLookupTables(); // the game does it when it starts
    for (const uint32_t s : {32u, 64u, 128u, 256u})
    {
        checkLayout(s, s, 8, s / 2, s / 2, 4);
        checkLayout(s, s, 8, s, s, 0);
        checkLayout(s, s, 4, s, s, 0);
    }
    checkLayout(256, 64, 8, 128, 32, 4);
    checkLayout(64, 256, 8, 32, 128, 4);
    checkLayout(512, 512, 4, 256, 256, 2);
    for (int i = 1; i + 1 < argc; i += 2)
        compareFiles(argv[i], argv[i + 1]);
    std::printf("ps2_picture_test: %s\n", g_fail ? "FAILED" : "all ok");
    return g_fail ? 1 : 0;
}
