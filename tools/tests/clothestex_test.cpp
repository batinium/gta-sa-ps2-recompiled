// Unit test for src/game/sa_clothestex.cpp (CJ's clothes from a PC player.img). Standalone, all inputs made here (no game
// data): a console dictionary with GIF headers in a VER2 archive on a fake disc, patched with synthetic PC textures.
//   clang++ -std=c++20 -O1 -I src -I third_party/PS2Recomp/ps2xRuntime/include tools/tests/clothestex_test.cpp \
//       src/game/sa_clothestex.cpp src/game/sa_clothesmesh.cpp src/core/rw/teximage.cpp src/core/rw/rwpc.cpp -o <out>/clothestex_test
// Exit code 1 on any failure. With two files (a piece of the disc's PLAYER.IMG, a PC piece) it converts them and says what came out.
#include "game/sa_clothesmesh.h"
#include "game/sa_clothestex.h"
#include "core/rw/rwpc.h"
#include "core/rw/teximage.h"
#include "platform/platform.h"
#include "util/bytes.h" // putLe16 / putLe32 / putLe64
#include "util/file_io.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// the game's inflate lives in the SDL platform layer: no PNG is read here
namespace platform
{
    // dup-ok: link stub of platform::inflate for this test (it reads no PNG)
    bool inflate(const uint8_t *, size_t, bool, size_t, std::vector<uint8_t> &) { return false; }
}

static int g_fail = 0;
#define CHECK(c, ...) do { if (!(c)) { ++g_fail; std::printf("  FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

using Bytes = std::vector<uint8_t>;
using sa_util::putLe16;
using sa_util::putLe32;
using sa_util::putLe64;
using sa_util::putLeF32;

// dup-ok: a test's own chunk writer; uvdict_test.cpp, another program, has the like
static Bytes rwChunk(uint32_t type, const Bytes &body)
{
    Bytes c;
    putLe32(c, type);
    putLe32(c, uint32_t(body.size()));
    putLe32(c, 0x1803FFFFu);
    c.insert(c.end(), body.begin(), body.end());
    return c;
}
static void addBytes(Bytes &a, const Bytes &b) { a.insert(a.end(), b.begin(), b.end()); }
static Bytes chunkText(const char *s)
{
    Bytes b(s, s + std::strlen(s) + 1);
    b.resize((b.size() + 3) & ~size_t(3));
    return b;
}
// a GIF upload: tag, TRXPOS / TRXREG / TRXDIR, image tag, payload
static void upload(Bytes &out, uint32_t rw, uint32_t rh, uint8_t fill)
{
    putLe64(out, 3ull | (1ull << 60));
    putLe64(out, 0x0E);
    putLe64(out, 0), putLe64(out, 0x51);
    putLe64(out, uint64_t(rw) | (uint64_t(rh) << 32)), putLe64(out, 0x52);
    putLe64(out, 0), putLe64(out, 0x53);
    const uint32_t bytes = rw * rh * 4;
    putLe64(out, uint64_t(bytes / 16) | (2ull << 58));
    putLe64(out, 0);
    out.insert(out.end(), bytes, fill);
}

struct Tex
{
    const char *name;
    uint32_t w, h, levels;
};
static Bytes ps2Txd(const std::vector<Tex> &texs, uint8_t index = 0xEE)
{
    Bytes info;
    putLe16(info, uint16_t(texs.size())), putLe16(info, 0);
    Bytes dict = rwChunk(1, info);
    for (const Tex &t : texs)
    {
        Bytes pixels, pal;
        for (uint32_t l = 0; l < t.levels; ++l)
        {
            const uint32_t w = std::max(16u, t.w >> l), h = std::max(8u, t.h >> l);
            upload(pixels, w / 2, h / 2, index);
        }
        upload(pal, 16, 16, 0xEE);
        Bytes head;
        putLe32(head, t.w), putLe32(head, t.h), putLe32(head, 8), putLe32(head, 0x22504);
        putLe64(head, uint64_t(0x13) << 20);
        head.resize(48);
        putLe32(head, uint32_t(pixels.size())), putLe32(head, uint32_t(pal.size()));
        head.resize(64);
        Bytes data = pixels;
        addBytes(data, pal);
        Bytes raster = rwChunk(1, head);
        addBytes(raster, rwChunk(1, data));
        Bytes platform;
        putLe32(platform, 0x00325350u), putLe32(platform, 0x1106);
        Bytes native = rwChunk(1, platform);
        addBytes(native, rwChunk(2, chunkText(t.name)));
        addBytes(native, rwChunk(2, chunkText("")));
        addBytes(native, rwChunk(1, raster));
        addBytes(dict, rwChunk(0x15, native));
    }
    return rwChunk(0x16, dict);
}

// texel (x, y) of a level as the game would see it: unswizzled, through the CSM1 palette
static uint32_t texel(const Bytes &d, const core::rw::teximage::Ps2Texture &t, size_t levelOffset, uint32_t bufW, uint32_t x, uint32_t y)
{
    const uint32_t i = d[levelOffset + sa::clothes::swizzle8(x, y, bufW)];
    const uint32_t slot = (i & ~0x18u) | ((i & 0x08u) << 1) | ((i & 0x10u) >> 1);
    uint32_t c;
    std::memcpy(&c, &d[t.clutOffset + slot * 4], 4);
    return c;
}

static core::rw::pc::Texture pcTex(const char *name, uint32_t w, uint32_t h, uint32_t (*f)(uint32_t, uint32_t))
{
    core::rw::pc::Texture t;
    t.name = name, t.width = w, t.height = h;
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x)
            t.rgba.push_back(f(x, y));
    return t;
}
static uint32_t quarters(uint32_t x, uint32_t y) // four colours, one of them see-through
{
    static const uint32_t c[4] = {0xFF0000FFu, 0xFF00FF00u, 0xFFFF0000u, 0x00000000u};
    return c[(x >= 32) + 2 * (y >= 32)];
}
static uint32_t manyColours(uint32_t x, uint32_t y) { return 0xFF000000u | (x * 4) | ((y * 4) << 8); } // 4096 colours

// A piece of clothing: three clumps (Ripped, Normal, Fat), a skeleton of `ids` (each bone the child of the one before), one square
// per 4 vertices at height z, all on bone number `bone`. `shift` moves the fat shape. `badSize`: as the disc's shirt.dff, a "no night colours"
// chunk that claims 2136 bytes, counted in every size above it
static Bytes piece(const std::vector<int> &ids, uint32_t squares, float z, uint8_t bone, float shift = 0.1f, bool badSize = false,
                   const std::vector<const char *> &names = {"Ripped", "Normal", "Fat"}, bool skin = true)
{
    Bytes file;
    for (const char *name : names)
    {
        const uint32_t nv = squares * 4;
        Bytes frames, exts;
        putLe32(frames, uint32_t(ids.size()) + 1);
        for (size_t f = 0; f <= ids.size(); ++f)
        {
            for (const float x : {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f})
                putLeF32(frames, x);
            putLe32(frames, uint32_t(int(f) - 1)), putLe32(frames, 0);
            Bytes ext;
            if (f)
            {
                Bytes h;
                putLe32(h, 0x100), putLe32(h, uint32_t(ids[f - 1])), putLe32(h, f == 1 ? uint32_t(ids.size()) : 0u);
                if (f == 1)
                {
                    putLe32(h, 0), putLe32(h, 36);
                    for (size_t i = 0; i < ids.size(); ++i)
                        putLe32(h, uint32_t(ids[i])), putLe32(h, uint32_t(i)), putLe32(h, 0);
                }
                addBytes(ext, rwChunk(0x11E, h));
            }
            else
                addBytes(ext, rwChunk(0x253F2FE, Bytes(name, name + std::strlen(name))));
            addBytes(exts, rwChunk(3, ext));
        }
        Bytes frameList = rwChunk(1, frames);
        addBytes(frameList, exts);

        Bytes g;
        putLe32(g, 0x10036), putLe32(g, squares * 2), putLe32(g, nv), putLe32(g, 1);
        for (uint32_t v = 0; v < nv; ++v)
            putLeF32(g, float(v & 1)), putLeF32(g, float((v >> 1) & 1));
        for (uint32_t q = 0; q < squares; ++q)
            for (const auto &t : {std::array<uint32_t, 3>{0, 1, 2}, std::array<uint32_t, 3>{1, 3, 2}})
                putLe16(g, uint16_t(q * 4 + t[1])), putLe16(g, uint16_t(q * 4 + t[0])), putLe16(g, 0), putLe16(g, uint16_t(q * 4 + t[2]));
        for (int i = 0; i < 4; ++i)
            putLeF32(g, 1.0f);
        putLe32(g, 1), putLe32(g, 1);
        for (uint32_t v = 0; v < nv; ++v)
            putLeF32(g, float(v & 1) * 0.1f + (std::strcmp(name, "Fat") ? 0.0f : shift)), putLeF32(g, float(v >> 2) * 0.001f), putLeF32(g, z + float((v >> 1) & 1) * 0.1f);
        for (uint32_t v = 0; v < nv; ++v)
            putLeF32(g, 0.0f), putLeF32(g, 1.0f), putLeF32(g, 0.0f);
        Bytes matCount, mat, sk;
        putLe32(matCount, 1), putLe32(matCount, 0xFFFFFFFFu);
        putLe32(mat, 0), putLe32(mat, 0xFFFFFFFFu), putLe32(mat, 0), putLe32(mat, 0), putLeF32(mat, 1), putLeF32(mat, 0), putLeF32(mat, 1);
        Bytes material = rwChunk(1, mat);
        addBytes(material, rwChunk(3, {}));
        Bytes materials = rwChunk(1, matCount);
        addBytes(materials, rwChunk(7, material));
        sk = {uint8_t(ids.size()), 1, 1, 0, bone};
        for (uint32_t v = 0; v < nv; ++v)
            sk.insert(sk.end(), {bone, 0, 0, 0});
        for (uint32_t v = 0; v < nv; ++v)
            putLeF32(sk, 1.0f), putLeF32(sk, 0.0f), putLeF32(sk, 0.0f), putLeF32(sk, 0.0f);
        for (size_t b = 0; b < ids.size(); ++b)
            for (int i = 0; i < 16; ++i)
                putLeF32(sk, i % 5 ? 0.0f : 1.0f);
        sk.resize(sk.size() + 12, 0);
        Bytes geometry = rwChunk(1, g);
        addBytes(geometry, rwChunk(8, materials));
        Bytes geoExt = skin ? rwChunk(0x116, sk) : Bytes{};
        const uint32_t extra = badSize ? 2132 : 0;
        const auto claim = [&](Bytes &chunk, size_t at = 0) {
            const uint32_t size = sa_util::le32(&chunk[at + 4]) + extra;
            std::memcpy(&chunk[at + 4], &size, 4);
        };
        if (badSize)
        {
            Bytes fx = rwChunk(0x253F2F9, Bytes(4, 0));
            claim(fx);
            addBytes(geoExt, fx);
        }
        geoExt = rwChunk(3, geoExt);
        claim(geoExt);
        addBytes(geometry, geoExt);
        Bytes one, count, atomic;
        putLe32(count, 1);
        Bytes list = rwChunk(1, count);
        geometry = rwChunk(0xF, geometry);
        claim(geometry);
        addBytes(list, geometry);
        putLe32(count, 0), putLe32(count, 0);
        addBytes(one, rwChunk(1, count));
        addBytes(one, rwChunk(0xE, frameList));
        list = rwChunk(0x1A, list);
        claim(list);
        addBytes(one, list);
        putLe32(atomic, 0), putLe32(atomic, 0), putLe32(atomic, 5), putLe32(atomic, 0);
        Bytes at = rwChunk(1, atomic);
        addBytes(at, rwChunk(3, {}));
        addBytes(one, rwChunk(0x14, at));
        addBytes(one, rwChunk(3, {}));
        Bytes clump = rwChunk(0x10, one);
        claim(clump);
        addBytes(file, clump);
    }
    return file;
}
// the shapes of a converted piece, in file order
static std::vector<core::rw::pc::Clump> shapes(const Bytes &d)
{
    std::vector<core::rw::pc::Clump> out;
    for (size_t o = 0; o + 12 < d.size() && d[o] == 0x10;)
    {
        std::string err;
        out.emplace_back();
        CHECK(core::rw::pc::parseDff(&d[o], d.size() - o, out.back(), err), "converted clump: %s", err.c_str());
        o += 12 + sa_util::le32(&d[o + 4]);
    }
    return out;
}
static void meshTests()
{
    using sa::clothes::convertPiece;
    constexpr size_t kMost = 400000;
    Bytes out;
    std::string note;
    const Bytes disc = piece({0, 1, 5, 21}, 2, 0.0f, 2, 0.1f, true); // with a wrong size, as the disc's shirt.dff
    { // more vertices, another skeleton order, an id the disc's piece lacks (5001 under the head 5)
        CHECK(convertPiece(disc, piece({0, 1, 4, 5, 5001}, 50, 0.5f, 4), kMost, out, note), "convert: %s", note.c_str());
        const auto s = shapes(out);
        CHECK(s.size() == 3, "three shapes, not %zu", s.size());
        for (const auto &c : s)
        {
            const auto &g = c.geometries[0];
            CHECK(g.numVertices == 200 && g.skin.numBones == 4 && g.skin.weights.size() == 800, "vertices and weights");
            bool ok = true;
            for (size_t v = 0; v < 200; ++v)
                ok = ok && g.skin.indices[v * 4] == 2 && g.skin.weights[v * 4] == 1.0f && g.positions[v * 3 + 2] >= 0.5f;
            CHECK(ok, "on the head's node of the disc's skeleton, PC positions");
            CHECK(c.hanimNodes == std::vector<int>({0, 1, 5, 21}), "the disc's skeleton");
        }
        CHECK(s[0].frames[0].name == "ripped" && s[1].frames[0].name == "normal" && s[2].frames[0].name == "fat", "the disc's names");
        CHECK(s[1].geometries[0].triangles.size() == 100 && s[1].geometries[0].triangles[1].v[0] == 1 && s[1].geometries[0].triangles[1].v[1] == 3, "triangles kept");
        CHECK(s[2].geometries[0].positions[0] == 0.1f && s[1].geometries[0].positions[0] == 0.0f, "the fat shape is the mod's");
    }
    { // one shape only: it stands for all three
        CHECK(convertPiece(disc, piece({0, 1, 5}, 3, 0.5f, 2, 0.1f, false, {"Normal"}), kMost, out, note) && note.find("one shape") != std::string::npos, "one shape: %s", note.c_str());
        const auto s = shapes(out);
        CHECK(s.size() == 3 && s[2].geometries[0].numVertices == 12 && s[2].geometries[0].positions[0] == 0.0f, "in the place of the fat one");
    }
    // refused, with the reason
    CHECK(!convertPiece(disc, piece({0, 1, 5}, 3, 0.5f, 2, 0.1f, false, {"Normal"}, false), kMost, out, note) && note == "no bone weights" && out.empty(), "no skin: %s", note.c_str());
    CHECK(!convertPiece(disc, piece({900, 901}, 3, 0.5f, 1), kMost, out, note) && note == "a bone CJ does not have", "foreign bones: %s", note.c_str());
    CHECK(!convertPiece(disc, piece({0, 1, 5}, 50, 0.5f, 2), 5000, out, note) && note.rfind("too big", 0) == 0, "too big: %s", note.c_str());
    CHECK(!convertPiece(disc, Bytes(500, 3), kMost, out, note), "junk");
    CHECK(!convertPiece(Bytes(500, 3), piece({0, 1, 5}, 3, 0.5f, 2), kMost, out, note), "junk on the disc");
    Bytes cut = piece({0, 1, 5}, 50, 0.5f, 2);
    for (size_t n = 0; n < cut.size(); n += 997) // cut off anywhere: refused or whole, never a crash
        convertPiece(disc, Bytes(cut.begin(), cut.begin() + std::ptrdiff_t(n)), kMost, out, note);
}

class FakeDisc : public IPS2DiscImage
{
public:
    Bytes data; // the whole disc
    uint32_t first = 2, tail = 0; // the archive's sector, bytes behind it
    bool findFile(std::string_view p, uint32_t &lsn, uint32_t &size, bool &dir) const override
    {
        lsn = first, size = uint32_t(data.size() - 2048u * first - tail), dir = false;
        return p == "MODELS/PLAYER.IMG";
    }
    bool readBytes(uint64_t o, size_t n, void *dst) const override
    {
        if (o + n > data.size())
            return false;
        std::memcpy(dst, data.data() + o, n);
        return true;
    }
    uint32_t totalSectors() const override { return uint32_t(data.size() / 2048); }
    bool listDirectory(std::string_view, std::vector<DirEntry> &) const override { return false; }
};

// one ISO 9660 directory record
static void isoEntry(Bytes &out, const char *name, uint32_t at, uint32_t size, bool dir)
{
    const size_t n = std::strlen(name), from = out.size();
    out.push_back(uint8_t((33 + n + 1) & ~size_t(1))), out.push_back(0);
    putLe32(out, at), sa_util::putBe32(out, at), putLe32(out, size), sa_util::putBe32(out, size);
    out.resize(from + 25, 0);
    out.push_back(dir ? 2 : 0);
    out.resize(from + 32, 0);
    out.push_back(uint8_t(n));
    out.insert(out.end(), name, name + n);
    out.resize(from + out[from], 0);
}
static void windowTests() // an entry bigger than its place
{
    using namespace sa::clothes;
    FakeDisc disc;
    disc.data.assign(16 * 2048, 0);
    Bytes sector = {1, 'C', 'D', '0', '0', '1'};
    sector.resize(156, 0);
    isoEntry(sector, "\1", 17, 2048, true);
    sector.resize(2048, 0);
    addBytes(disc.data, sector);
    sector.clear();
    isoEntry(sector, "SYSTEM.CNF;1", 50, 10, false), isoEntry(sector, "MODELS", 18, 2048, true);
    sector.resize(2048, 0);
    addBytes(disc.data, sector);
    sector.clear();
    isoEntry(sector, "OTHER.IMG;1", 60, 10, false), isoEntry(sector, "PLAYER.IMG;1", 19, 4 * 2048, false);
    sector.resize(2048, 0);
    addBytes(disc.data, sector);
    Bytes img = {'V', 'E', 'R', '2'};
    putLe32(img, 3);
    const char *names[3] = {"a.dff", "b.dff", "c.txd"};
    for (uint32_t i = 0; i < 3; ++i)
    {
        putLe32(img, 1 + i), putLe16(img, 1), putLe16(img, 0);
        Bytes n(names[i], names[i] + 5);
        n.resize(24, 0);
        addBytes(img, n);
    }
    img.resize(2048, 0);
    for (uint8_t i = 0; i < 3; ++i)
        img.insert(img.end(), 2048, uint8_t(0xA0 + i));
    addBytes(disc.data, img);
    disc.first = 19;
    bool on = true;
    uint64_t gen = 0;
    constexpr uint32_t kAt = 14u << 20;
    OverlayDisc over(disc, "MODELS/PLAYER.IMG", [&] { return gen; }, [&](const std::string &name, Bytes &b) {
        if (on && name == "b.dff")
            b.assign(5000, 0x77);
        else if (on && name == "a.dff")
            b.assign(100, 0x55);
        else
            return false;
        return true;
    }, {kAt, [&] { return on ? std::unordered_set<std::string>{"a.dff", "b.dff"} : std::unordered_set<std::string>{}; }});
    CHECK(over.moved() && over.totalSectors() == kAt + Window::kSectors, "moved");
    Bytes dir(2048), entry(3 * 2048);
    uint32_t lsn = 0, size = 0;
    bool isDir = true;
    CHECK(over.readBytes(18 * 2048, 2048, dir.data()), "ISO directory");
    const size_t rec = dir[0];
    CHECK(sa_util::le32(&dir[2]) == 60 && sa_util::le32(&dir[rec + 2]) == kAt && sa_util::be32(&dir[rec + 6]) == kAt && sa_util::le32(&dir[rec + 10]) == 4 * 2048, "its record");
    CHECK(over.findFile("MODELS/PLAYER.IMG", lsn, size, isDir) && lsn == kAt && size == 4 * 2048, "findFile");
    const auto row = [&](int i) { return std::pair<uint32_t, uint32_t>(sa_util::le32(&dir[8 + 32 * size_t(i)]), sa_util::le16(&dir[12 + 32 * size_t(i)])); };
    CHECK(over.readBytes(uint64_t(kAt) * 2048, 2048, dir.data()), "directory");
    CHECK(row(0) == std::make_pair(1u, 1u) && row(2) == std::make_pair(3u, 1u) && row(1).second == 3 && row(1).first >= 4 && row(1).first + 3 < Window::kSectors, "b.dff moved: %u", row(1).first);
    CHECK(over.readBytes((uint64_t(kAt) + row(1).first) * 2048, entry.size(), entry.data()) && entry[0] == 0x77 && entry[4999] == 0x77 && entry[5000] == 0, "b.dff whole");
    CHECK(over.readBytes((uint64_t(kAt) + 1) * 2048, entry.size(), entry.data()) && entry[0] == 0x55 && entry[100] == 0 && entry[4096] == 0xA2, "the others in place");
    const uint32_t moved = row(1).first;
    on = false, gen = 1; // the mod is switched off between the directory and the entry
    CHECK(over.readBytes((uint64_t(kAt) + moved) * 2048, entry.size(), entry.data()) && entry[0] == 0xA1 && entry[2048] == 0, "the disc's own b.dff");
    CHECK(over.readBytes(uint64_t(kAt) * 2048, 2048, dir.data()) && row(1) == std::make_pair(2u, 1u), "and its place");
}

int main(int argc, char **argv)
{
    using namespace sa::clothes;
    if (argc == 3)
    {
        Bytes out;
        std::string note;
        const bool ok = convertPiece(sa_util::readBytes(argv[1]), sa_util::readBytes(argv[2]), 212 * 2048, out, note);
        std::printf("%s: %s, %zu bytes\n", ok ? "converted" : "refused", note.c_str(), out.size());
        for (const auto &c : ok ? shapes(out) : std::vector<core::rw::pc::Clump>{})
            std::printf("  %s: %u vertices, %zu triangles, %u bones, %zu used\n", c.frames[size_t(c.atomics[0].frame)].name.c_str(), c.geometries[0].numVertices,
                        c.geometries[0].triangles.size(), c.geometries[0].skin.numBones, c.geometries[0].skin.usedBones.size());
        return ok && !g_fail ? 0 : 1;
    }
    meshTests();
    windowTests();
    { // an archive entry is whole sectors: the padding goes, the clumps behind the first one stay
        Bytes three = piece({0, 1, 5, 21}, 40, 0.0f, 2), one = piece({0, 1, 5, 21}, 40, 0.0f, 2, 0.1f, false, {"Normal"});
        for (Bytes *b : {&three, &one})
        {
            const size_t own = b->size();
            b->resize((own + 2047) / 2048 * 2048, 0);
            const uint64_t kept = core::rw::pc::entryBytes(b->data(), b->size(), b->size(), true);
            CHECK(b == &one ? kept == own : kept >= own, "%zu clump bytes in an entry of %zu: %zu kept", own, b->size(), size_t(kept));
        }
    }
    { // the swizzle is a permutation of the buffer
        for (uint32_t w : {16u, 64u, 128u, 256u})
            for (uint32_t h : {8u, 32u, 64u})
            {
                std::vector<uint8_t> seen(size_t(w) * h, 0);
                bool ok = true;
                for (uint32_t y = 0; y < h; ++y)
                    for (uint32_t x = 0; x < w; ++x)
                    {
                        const size_t i = swizzle8(x, y, w);
                        ok = ok && i < seen.size() && !seen[i]++;
                    }
                CHECK(ok, "swizzle %ux%u", w, h);
            }
    }
    std::vector<std::string> notes;
    { // one texture, another name on the PC side, a mip level, four colours
        Bytes d = ps2Txd({{"shirt", 32, 32, 2}});
        const Bytes before = d;
        CHECK(patchPs2Txd(d, {pcTex("othername", 64, 64, quarters)}, notes) == 1 && notes.empty(), "patched");
        CHECK(d.size() == before.size() && d != before, "same size, new content");
        std::vector<core::rw::teximage::Ps2Texture> l;
        CHECK(core::rw::teximage::listPs2Txd(d.data(), d.size(), l) && l.size() == 1, "still a dictionary");
        const size_t level0 = l[0].pixelOffset, level1 = level0 + l[0].pixelBytes + 80;
        CHECK(texel(d, l[0], level0, 32, 3, 3) == 0x800000FFu, "red, alpha 128: %08x", texel(d, l[0], level0, 32, 3, 3));
        CHECK(texel(d, l[0], level0, 32, 20, 3) == 0x8000FF00u, "green");
        CHECK(texel(d, l[0], level0, 32, 3, 20) == 0x80FF0000u, "blue");
        CHECK(texel(d, l[0], level0, 32, 31, 31) == 0u, "see-through");
        CHECK(texel(d, l[0], level1, 16, 12, 2) == 0x8000FF00u, "mip level");
    }
    { // more colours than the palette holds: close to the original
        Bytes d = ps2Txd({{"shirt", 64, 64, 1}});
        CHECK(patchPs2Txd(d, {pcTex("shirt", 64, 64, manyColours)}, notes) == 1, "manyColours patched");
        std::vector<core::rw::teximage::Ps2Texture> l;
        core::rw::teximage::listPs2Txd(d.data(), d.size(), l);
        int worst = 0;
        for (uint32_t y = 0; y < 64; ++y)
            for (uint32_t x = 0; x < 64; ++x)
            {
                const uint32_t c = texel(d, l[0], l[0].pixelOffset, 64, x, y);
                worst = std::max({worst, std::abs(int(c & 255) - int(x * 4)), std::abs(int((c >> 8) & 255) - int(y * 4))});
            }
        CHECK(worst <= 16, "quantization error %d", worst);
    }
    // pictures of the torso or the legs are laid on each other by index: clothes stay within 108 colours, a tattoo (16 on the disc) within 16,
    // what is used alone (a hat) has the whole palette
    for (const auto &[w, index, most] : {std::array<uint32_t, 3>{256, 131, 108}, std::array<uint32_t, 3>{256, 15, 16}, std::array<uint32_t, 3>{64, 15, 256}})
    {
        Bytes d = ps2Txd({{"shirt", w, w, 1}}, uint8_t(index));
        CHECK(patchPs2Txd(d, {pcTex("shirt", 256, 256, [](uint32_t x, uint32_t y) { return 0xFF000000u | x | (y << 8); })}, notes) == 1, "layer patched");
        std::vector<core::rw::teximage::Ps2Texture> l;
        core::rw::teximage::listPs2Txd(d.data(), d.size(), l);
        const uint8_t *p = &d[l[0].pixelOffset];
        const uint32_t used = 1u + *std::max_element(p, p + size_t(w) * w);
        CHECK(used <= most && used > most / 2, "%u wide, disc index %u: %u colours, not up to %u", w, index, used, most);
    }
    { // two textures: by name only; what has no PC picture keeps the disc's and is reported
        Bytes d = ps2Txd({{"torso", 64, 64, 1}, {"torso_fat", 64, 64, 1}});
        const Bytes before = d;
        notes.clear();
        CHECK(patchPs2Txd(d, {pcTex("else", 8, 8, quarters)}, notes) == 0 && notes.size() == 2 && d == before, "no names match");
        notes.clear();
        CHECK(patchPs2Txd(d, {pcTex("torso_fat", 8, 8, quarters)}, notes) == 1 && notes.size() == 1 && d != before, "by name");
        Bytes junk(64, 7);
        notes.clear();
        CHECK(patchPs2Txd(junk, {pcTex("torso", 8, 8, quarters)}, notes) == 0 && junk == Bytes(64, 7), "not a dictionary");
    }
    { // the disc overlay: only the archive's patched entry changes, whatever the read's boundaries; a new generation asks again
        const Bytes txd = ps2Txd({{"shirt", 64, 64, 1}});
        const uint32_t sectors = uint32_t((txd.size() + 2047) / 2048);
        FakeDisc disc;
        disc.data.assign(2 * 2048, 0x11);
        Bytes img = {'V', 'E', 'R', '2'};
        putLe32(img, 2);
        const char *names[2] = {"Shirt.txd", "keep.txd"};
        for (uint32_t i = 0; i < 2; ++i)
        {
            putLe32(img, 1 + i * sectors), putLe16(img, uint16_t(sectors)), putLe16(img, 0);
            Bytes n(24, 0);
            std::memcpy(n.data(), names[i], std::strlen(names[i]));
            addBytes(img, n);
        }
        img.resize(2048);
        for (int i = 0; i < 2; ++i)
        {
            Bytes e = txd;
            e.resize(sectors * 2048);
            addBytes(img, e);
        }
        addBytes(disc.data, img);
        disc.data.resize(disc.data.size() + 4096, 0x22);
        disc.tail = 4096;

        uint64_t gen = 1;
        int calls = 0;
        bool on = true;
        OverlayDisc over(disc, "MODELS/PLAYER.IMG", [&] { return gen; }, [&](const std::string &name, Bytes &b) {
            ++calls;
            std::vector<std::string> n;
            return on && name == "shirt.txd" && patchPs2Txd(b, {pcTex("shirt", 64, 64, quarters)}, n) == 1;
        });
        CHECK(over.entries().size() == 2 && over.entries()[0].name == "shirt.txd", "directory");
        Bytes whole(disc.data.size());
        CHECK(over.readBytes(0, whole.size(), whole.data()), "read");
        const size_t lo = 3 * 2048, hi = lo + sectors * 2048;
        CHECK(!std::memcmp(whole.data(), disc.data.data(), lo) && !std::memcmp(&whole[hi], &disc.data[hi], whole.size() - hi), "outside untouched");
        CHECK(std::memcmp(&whole[lo], &disc.data[lo], hi - lo) != 0, "entry patched");
        Bytes pieces(whole.size());
        for (size_t o = 0; o < pieces.size(); o += 1000)
            over.readBytes(o, std::min<size_t>(1000, pieces.size() - o), &pieces[o]);
        CHECK(pieces == whole && calls == 2, "pieces and cache (%d calls)", calls);
        gen = 2, on = false;
        CHECK(over.readBytes(0, whole.size(), whole.data()) && whole == disc.data, "new generation: the disc again");
        OverlayDisc none(disc, "MODELS/OTHER.IMG", [] { return 1ull; }, [](const std::string &, Bytes &) { return true; });
        CHECK(none.entries().empty() && none.readBytes(0, whole.size(), whole.data()) && whole == disc.data, "no archive");
    }
    std::printf(g_fail ? "clothestex_test: %d FAILED\n" : "clothestex_test: ok\n", g_fail);
    return g_fail ? 1 : 0;
}
