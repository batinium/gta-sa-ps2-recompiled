// Unit test for src/game/sa_teximage.cpp (texture mod images and the PS2 dictionary walker). Standalone, all inputs made
// here (no game data):
//   clang++ -std=c++20 -O1 -I src tools/tests/teximage_test.cpp src/game/sa_teximage.cpp src/game/sa_rwpc.cpp -lz -o <out>/teximage_test
//   <out>/teximage_test [image files ...]
// Without arguments it checks PNG (RGBA, palette 4 bit, grey + tRNS), TGA (plain and RLE, bottom-up), DDS (BGRA masks, DXT1)
// and a two-texture PS2 dictionary with GIF headers (level-0 and palette payloads found at the right offsets, mip count).
// With files it decodes each and prints its size and first pixel (tools/tests/make_texmod_test.py writes test pictures).
// Exit code 1 on any failure.
#include "game/sa_teximage.h"
#include "platform/platform.h"
#include "util/bytes.h" // putBe32 / putLe16 / putLe32 / putLe64

#include <zlib.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

// the game's inflate lives in the SDL platform layer: zlib's here
namespace platform
{
    bool inflate(const uint8_t *data, size_t size, bool raw, size_t limit, std::vector<uint8_t> &out)
    {
        z_stream z{};
        if (inflateInit2(&z, raw ? -15 : 15) != Z_OK)
            return false;
        out.resize(limit);
        z.next_in = const_cast<Bytef *>(data);
        z.avail_in = static_cast<uInt>(size);
        z.next_out = out.data();
        z.avail_out = static_cast<uInt>(limit);
        const int r = ::inflate(&z, Z_FINISH);
        out.resize(z.total_out);
        inflateEnd(&z);
        return r == Z_STREAM_END;
    }
}

using namespace sa::teximage;

static int g_fail = 0;
#define CHECK(c, ...) do { if (!(c)) { ++g_fail; std::printf("  FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

using sa_util::putBe32; // x appended big endian (src/util/bytes.h)
using sa_util::putLe16; // x appended little endian (src/util/bytes.h)
using sa_util::putLe32;
using sa_util::putLe64;

static std::vector<uint8_t> png(uint32_t w, uint32_t h, int depth, int ctype, const std::vector<uint8_t> &rows,
                                const std::vector<uint8_t> &plte = {}, const std::vector<uint8_t> &trns = {})
{
    std::vector<uint8_t> f = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    auto chunk = [&](const char *t, const std::vector<uint8_t> &d) {
        putBe32(f, uint32_t(d.size()));
        std::vector<uint8_t> td(t, t + 4);
        td.insert(td.end(), d.begin(), d.end());
        f.insert(f.end(), td.begin(), td.end());
        putBe32(f, uint32_t(crc32(0, td.data(), uInt(td.size()))));
    };
    std::vector<uint8_t> ihdr;
    putBe32(ihdr, w);
    putBe32(ihdr, h);
    ihdr.insert(ihdr.end(), {uint8_t(depth), uint8_t(ctype), 0, 0, 0});
    chunk("IHDR", ihdr);
    if (!plte.empty())
        chunk("PLTE", plte);
    if (!trns.empty())
        chunk("tRNS", trns);
    uLongf n = compressBound(uLong(rows.size()));
    std::vector<uint8_t> z(n);
    compress(z.data(), &n, rows.data(), uLong(rows.size()));
    z.resize(n);
    chunk("IDAT", z);
    chunk("IEND", {});
    return f;
}

static uint32_t px(uint32_t r, uint32_t g, uint32_t b, uint32_t a) { return r | (g << 8) | (b << 16) | (a << 24); }

static void testPng()
{
    std::printf("png\n");
    { // 2x2 RGBA, filter 1 (sub) on the second row
        std::vector<uint8_t> rows = {0, 255, 0, 0, 255, 0, 255, 0, 128, 1, 0, 0, 255, 10, 0, 0, 0, 20};
        Image im;
        std::string err;
        CHECK(decode(png(2, 2, 8, 6, rows).data(), png(2, 2, 8, 6, rows).size(), "a.png", im, err), "rgba: %s", err.c_str());
        CHECK(im.width == 2 && im.height == 2, "size");
        if (im.rgba.size() == 4)
        {
            CHECK(im.rgba[0] == px(255, 0, 0, 255) && im.rgba[1] == px(0, 255, 0, 128), "row 0 %08x %08x", im.rgba[0], im.rgba[1]);
            CHECK(im.rgba[2] == px(0, 0, 255, 10) && im.rgba[3] == px(0, 0, 255, 30), "row 1 (sub filter) %08x %08x", im.rgba[2], im.rgba[3]);
            CHECK(im.hasAlpha, "alpha");
        }
    }
    { // 4 bit palette, 3 pixels: indices 0 1 2 + tRNS on index 1
        std::vector<uint8_t> rows = {0, 0x01, 0x20};
        std::vector<uint8_t> plte = {10, 20, 30, 40, 50, 60, 70, 80, 90};
        Image im;
        std::string err;
        const auto f = png(3, 1, 4, 3, rows, plte, {255, 0});
        CHECK(decode(f.data(), f.size(), "p.png", im, err), "palette: %s", err.c_str());
        if (im.rgba.size() == 3)
            CHECK(im.rgba[0] == px(10, 20, 30, 255) && im.rgba[1] == px(40, 50, 60, 0) && im.rgba[2] == px(70, 80, 90, 255),
                  "palette pixels %08x %08x %08x", im.rgba[0], im.rgba[1], im.rgba[2]);
    }
    { // 8 bit grey with a tRNS key
        std::vector<uint8_t> rows = {0, 7, 200};
        Image im;
        std::string err;
        const auto f = png(2, 1, 8, 0, rows, {}, {0, 7});
        CHECK(decode(f.data(), f.size(), "g.png", im, err), "grey: %s", err.c_str());
        if (im.rgba.size() == 2)
            CHECK(im.rgba[0] == px(7, 7, 7, 0) && im.rgba[1] == px(200, 200, 200, 255), "grey pixels %08x %08x", im.rgba[0], im.rgba[1]);
    }
    { // header only
        const auto f = png(640, 480, 8, 2, std::vector<uint8_t>(481 * 0));
        uint32_t w = 0, h = 0;
        std::string fmt, err;
        CHECK(probe(f.data(), 40, "x.png", w, h, fmt, err) && w == 640 && h == 480 && fmt == "PNG", "probe %ux%u %s %s", w, h, fmt.c_str(), err.c_str());
    }
}

static void testTga()
{
    std::printf("tga\n");
    // 2x2 32-bit, bottom-up (descriptor 8): file rows bottom first
    std::vector<uint8_t> f = {0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    putLe16(f, 2);
    putLe16(f, 2);
    f.push_back(32);
    f.push_back(8);
    const uint8_t bottom[] = {1, 2, 3, 255, 4, 5, 6, 255}, top[] = {7, 8, 9, 100, 10, 11, 12, 0};
    f.insert(f.end(), bottom, bottom + 8);
    f.insert(f.end(), top, top + 8);
    Image im;
    std::string err;
    CHECK(decode(f.data(), f.size(), "t.TGA", im, err), "plain: %s", err.c_str());
    if (im.rgba.size() == 4)
    {
        CHECK(im.rgba[0] == px(9, 8, 7, 100) && im.rgba[3] == px(6, 5, 4, 255), "orientation / BGR %08x %08x", im.rgba[0], im.rgba[3]);
    }
    // RLE 24 bit, top-down: a run of 3 + one raw pixel
    std::vector<uint8_t> r = {0, 0, 10, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    putLe16(r, 4);
    putLe16(r, 1);
    r.push_back(24);
    r.push_back(0x20);
    r.insert(r.end(), {0x82, 30, 20, 10, 0x00, 60, 50, 40});
    CHECK(decode(r.data(), r.size(), "r.tga", im, err), "rle: %s", err.c_str());
    if (im.rgba.size() == 4)
        CHECK(im.rgba[0] == px(10, 20, 30, 255) && im.rgba[2] == px(10, 20, 30, 255) && im.rgba[3] == px(40, 50, 60, 255), "rle pixels");
    CHECK(!decode(r.data(), r.size(), "r.bmp", im, err), "a TGA is told by its name only");
}

static std::vector<uint8_t> ddsHeader(uint32_t w, uint32_t h, uint32_t pfFlags, uint32_t fourcc, uint32_t bits, uint32_t rm, uint32_t gm,
                                      uint32_t bm, uint32_t am)
{
    std::vector<uint8_t> f = {'D', 'D', 'S', ' '};
    putLe32(f, 124);
    putLe32(f, 0x1007);
    putLe32(f, h);
    putLe32(f, w);
    putLe32(f, 0);
    putLe32(f, 0);
    putLe32(f, 1);
    f.resize(f.size() + 44, 0);
    putLe32(f, 32);
    putLe32(f, pfFlags);
    putLe32(f, fourcc);
    putLe32(f, bits);
    putLe32(f, rm);
    putLe32(f, gm);
    putLe32(f, bm);
    putLe32(f, am);
    putLe32(f, 0x1000);
    f.resize(128, 0);
    return f;
}

static void testDds()
{
    std::printf("dds\n");
    auto f = ddsHeader(2, 1, 0x41, 0, 32, 0x00FF0000, 0x0000FF00, 0x000000FF, 0xFF000000);
    f.insert(f.end(), {3, 2, 1, 4, 30, 20, 10, 40}); // BGRA
    Image im;
    std::string err;
    CHECK(decode(f.data(), f.size(), "a.dds", im, err), "bgra: %s", err.c_str());
    if (im.rgba.size() == 2)
        CHECK(im.rgba[0] == px(1, 2, 3, 4) && im.rgba[1] == px(10, 20, 30, 40), "bgra pixels %08x", im.rgba[0]);
    // DXT1, 4x4: colour0 = white (0xFFFF), colour1 = black, every index 1 (black)
    auto d = ddsHeader(4, 4, 0x4, 0x31545844u, 0, 0, 0, 0, 0);
    d.insert(d.end(), {0xFF, 0xFF, 0x00, 0x00, 0x55, 0x55, 0x55, 0x55});
    CHECK(decode(d.data(), d.size(), "b.dds", im, err), "dxt1: %s", err.c_str());
    if (im.rgba.size() == 16)
        CHECK((im.rgba[5] & 0xFFFFFFu) == 0 && (im.rgba[5] >> 24) == 255, "dxt1 pixel %08x", im.rgba[5]);
}

// a PS2 dictionary: two textures, the first 8 bit with a palette (GIF headers), the second 4 bit with two mip levels
static void rw(std::vector<uint8_t> &v, uint32_t type, const std::vector<uint8_t> &body)
{
    putLe32(v, type);
    putLe32(v, uint32_t(body.size()));
    putLe32(v, 0x1803FFFF);
    v.insert(v.end(), body.begin(), body.end());
}
static void gifRegs(std::vector<uint8_t> &v)
{
    putLe64(v, 3ull | (1ull << 60)); // NLOOP 3, PACKED, NREG 1
    putLe64(v, 0x0E);
    for (int i = 0; i < 3; ++i)
    {
        putLe64(v, 0);
        putLe64(v, 0x51 + i);
    }
}
static void gifImage(std::vector<uint8_t> &v, uint32_t qwords, uint8_t fill)
{
    putLe64(v, qwords | (2ull << 58));
    putLe64(v, 0);
    v.insert(v.end(), size_t(qwords) * 16u, fill);
}
static std::vector<uint8_t> nativeTex(const char *name, uint32_t w, uint32_t h, uint32_t depth, uint32_t psm, uint32_t levels,
                                      uint32_t pixQw, uint32_t palQw)
{
    std::vector<uint8_t> pix, pal;
    for (uint32_t l = 0; l < levels; ++l)
    {
        gifRegs(pix);
        gifImage(pix, pixQw >> l, uint8_t(0x10 + l));
    }
    if (palQw)
    {
        gifRegs(pal);
        gifImage(pal, palQw, 0xCC);
    }
    std::vector<uint8_t> hdr;
    putLe32(hdr, w);
    putLe32(hdr, h);
    putLe32(hdr, depth);
    putLe32(hdr, 0x20000u | 0x500u);
    putLe64(hdr, uint64_t(psm) << 20);
    putLe64(hdr, 0);
    putLe64(hdr, 0);
    putLe64(hdr, 0);
    putLe32(hdr, uint32_t(pix.size()));
    putLe32(hdr, uint32_t(pal.size()));
    putLe32(hdr, 0);
    putLe32(hdr, 0);
    std::vector<uint8_t> data = pix;
    data.insert(data.end(), pal.begin(), pal.end());
    std::vector<uint8_t> raster;
    rw(raster, 1, hdr);
    rw(raster, 1, data);
    std::vector<uint8_t> body;
    std::vector<uint8_t> plat;
    putLe32(plat, 0x00325350u);
    putLe32(plat, 0x1101);
    rw(body, 1, plat);
    std::string n(name);
    n.resize((n.size() + 4) & ~size_t(3), '\0');
    rw(body, 2, std::vector<uint8_t>(n.begin(), n.end()));
    rw(body, 2, {0, 0, 0, 0});
    rw(body, 1, raster);
    rw(body, 3, {});
    return body;
}

static void testPs2Txd()
{
    std::printf("ps2 txd\n");
    std::vector<uint8_t> dict;
    std::vector<uint8_t> count;
    putLe16(count, 2);
    putLe16(count, 6);
    rw(dict, 1, count);
    rw(dict, 0x15, nativeTex("Road128", 128, 128, 8, 19, 1, 1024, 64));
    rw(dict, 0x15, nativeTex("tyre", 64, 32, 4, 20, 2, 64, 6));
    std::vector<uint8_t> file;
    rw(file, 0x16, dict);
    std::vector<Ps2Texture> out;
    CHECK(listPs2Txd(file.data(), file.size(), out), "not read");
    CHECK(out.size() == 2, "count %zu", out.size());
    if (out.size() == 2)
    {
        const Ps2Texture &a = out[0], &b = out[1];
        CHECK(a.name == "road128" && a.width == 128 && a.psm == 19 && a.depth == 8, "first: %s %u psm %u", a.name.c_str(), a.width, a.psm);
        CHECK(a.pixelBytes == 1024u * 16u && a.clutBytes == 64u * 16u && a.mipLevels == 1, "first payloads %zu %zu", a.pixelBytes, a.clutBytes);
        CHECK(a.pixelOffset + a.pixelBytes <= file.size() && file[a.pixelOffset] == 0x10 && file[a.pixelOffset - 1] == 0,
              "first level-0 offset");
        CHECK(file[a.clutOffset] == 0xCC && file[a.clutOffset + a.clutBytes - 1] == 0xCC, "first palette offset");
        CHECK(b.name == "tyre" && b.mipLevels == 2 && b.pixelBytes == 64u * 16u && file[b.pixelOffset] == 0x10, "second: levels %u", b.mipLevels);
    }
    std::vector<uint8_t> pc = file;
    pc[12 + 12 + 4 + 12 + 12] = 9; // the first texture's platform -> 9 (D3D9): not a PS2 texture
    out.clear();
    listPs2Txd(pc.data(), pc.size(), out);
    CHECK(out.size() == 1, "a PC texture is left out (%zu)", out.size());
}

static void testResample()
{
    std::printf("resample\n");
    Image a;
    a.width = 4, a.height = 4;
    a.rgba.assign(16, px(100, 0, 0, 255));
    a.rgba[0] = px(200, 0, 0, 255);
    Image b;
    resample(a, 2, 2, b);
    CHECK(b.rgba.size() == 4 && (b.rgba[0] & 0xFF) == 125 && (b.rgba[3] & 0xFF) == 100, "box %08x", b.rgba.empty() ? 0 : b.rgba[0]);
    resample(a, 8, 8, b);
    CHECK(b.rgba.size() == 64 && (b.rgba[63] & 0xFF) == 100, "bilinear");
}

int main(int argc, char **argv)
{
    if (argc > 1)
    {
        for (int i = 1; i < argc; ++i)
        {
            std::ifstream in(argv[i], std::ios::binary);
            std::vector<uint8_t> d((std::istreambuf_iterator<char>(in)), {});
            Image im;
            std::string err;
            const bool ok = decode(d.data(), d.size(), argv[i], im, err);
            std::printf("%s: %s %ux%u first %08x alpha %d\n", argv[i], ok ? "ok" : err.c_str(), im.width, im.height,
                        im.rgba.empty() ? 0u : im.rgba[0], im.hasAlpha ? 1 : 0);
            g_fail += ok ? 0 : 1;
        }
        return g_fail ? 1 : 0;
    }
    testPng();
    testTga();
    testDds();
    testPs2Txd();
    testResample();
    std::printf(g_fail ? "%d FAILED\n" : "all passed\n", g_fail);
    return g_fail ? 1 : 0;
}
