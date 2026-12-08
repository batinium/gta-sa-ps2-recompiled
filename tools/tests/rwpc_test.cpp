// Unit test for src/game/sa_rwpc.cpp (the RenderWare clump / texture dictionary reader). Standalone:
//   clang++ -std=c++17 -O1 -I src tools/tests/rwpc_test.cpp src/game/sa_rwpc.cpp -o <out>/rwpc_test
//   <out>/rwpc_test [--dump <dir>] file.dff|file.txd ...
// Prints counts and bounds and checks them for sanity (finite, indices in range, every texture decoded); --dump writes
// each texture as a PPM (and its alpha) to <dir>. Exit code 1 on any failure. Test files are mod files you own; none ship here.
#include "game/sa_rwpc.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace sa::rwpc;

static int g_fail = 0;
#define CHECK(c, ...) do { if (!(c)) { ++g_fail; std::printf("  FAIL: " __VA_ARGS__); std::printf("\n"); } } while (0)

static void writePpm(const std::string &path, const Texture &t, bool alpha)
{
    std::ofstream o(path, std::ios::binary);
    o << "P6\n" << t.width << " " << t.height << "\n255\n";
    for (uint32_t v : t.rgba)
    {
        unsigned char px[3] = {uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16)};
        if (alpha) px[0] = px[1] = px[2] = uint8_t(v >> 24);
        o.write(reinterpret_cast<char *>(px), 3);
    }
}

static void selfTest()
{
    // DXT1 block: c0 = pure red, c1 = pure blue, indices 0,1,2,3 in the first row
    const uint8_t blk[8] = {0x00, 0xF8, 0x1F, 0x00, 0xE4, 0xE4, 0xE4, 0xE4};
    std::vector<uint32_t> px;
    decodeDxt(blk, 8, 4, 4, 1, px);
    CHECK(px[0] == 0xFF0000FFu, "dxt1 texel 0 = %08x", px[0]);
    CHECK(px[1] == 0xFFFF0000u, "dxt1 texel 1 = %08x", px[1]);
    Mat m;
    m.right[0] = 0; m.right[1] = 1; m.up[0] = -1; m.up[1] = 0; m.pos[0] = 3; m.pos[2] = -2;
    const Mat i = mul(m, inverse(m));
    CHECK(std::fabs(i.right[0] - 1) < 1e-5f && std::fabs(i.pos[0]) < 1e-5f && std::fabs(i.pos[2]) < 1e-5f, "matrix inverse");

    // [sa] TRACTOR: a D3D9 X8R8G8B8 raster (format 0x0600, D3D 22) written with depth 24 and 4 bytes a texel
    std::vector<uint8_t> tx;
    auto u32 = [&](uint32_t v) { for (int k = 0; k < 4; ++k) tx.push_back(uint8_t(v >> (8 * k))); };
    auto chunk = [&](uint32_t type, uint32_t size) { u32(type); u32(size); u32(0x1803FFFFu); };
    const uint32_t texStruct = 88 + 4 + 16, native = 12 + texStruct + 12;
    chunk(0x16, 12 + 4 + native);
    chunk(1, 4);
    u32(1); // 1 texture, device 0
    chunk(0x15, native);
    chunk(1, texStruct);
    const size_t h0 = tx.size();
    tx.resize(h0 + 88, 0);
    tx[h0] = 9; // platform D3D9
    std::memcpy(&tx[h0 + 8], "d24", 3);
    tx[h0 + 73] = 0x06; // raster format 0x0600 (888)
    tx[h0 + 76] = 22; // D3DFMT_X8R8G8B8
    tx[h0 + 80] = 2; tx[h0 + 82] = 2; tx[h0 + 84] = 24; tx[h0 + 85] = 1; tx[h0 + 86] = 4;
    u32(16);
    for (uint32_t k = 0; k < 4; ++k)
        u32(0x00000000u | (uint32_t(30 + k) << 16) | (20u << 8) | 10u); // stored B G R X
    chunk(3, 0);
    std::vector<Texture> ts;
    std::string err;
    CHECK(parseTxd(tx.data(), tx.size(), ts, err) && ts.size() == 1, "depth-24 dictionary: %s", err.c_str());
    if (ts.size() == 1)
    {
        CHECK(ts[0].format == "0600/32", "depth-24 X8R8G8B8 read as %s", ts[0].format.c_str());
        CHECK(ts[0].rgba[0] == 0xFF0A141Eu && ts[0].rgba[3] == 0xFF0A1421u, "depth-24 texels %08x %08x", ts[0].rgba[0], ts[0].rgba[3]);
    }
}

int main(int argc, char **argv)
{
    std::string dump;
    selfTest();
    for (int a = 1; a < argc; ++a)
    {
        if (!std::strcmp(argv[a], "--dump") && a + 1 < argc) { dump = argv[++a]; continue; }
        const std::string path = argv[a];
        std::ifstream f(path, std::ios::binary);
        std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), {});
        std::printf("%s (%zu bytes)\n", path.c_str(), d.size());
        CHECK(!d.empty(), "unreadable");
        std::string err;
        if (path.size() > 4 && path.compare(path.size() - 4, 4, ".dff") == 0)
        {
            Clump c;
            const bool ok = parseDff(d.data(), d.size(), c, err);
            CHECK(ok, "parseDff: %s", err.c_str());
            std::printf("  platform %s: %zu frames, %zu geometries, %zu atomics\n", dffPlatform(d.data(), d.size()).c_str(), c.frames.size(), c.geometries.size(), c.atomics.size());
            CHECK(!c.atomics.empty(), "no atomics");
            size_t tris = 0;
            for (const auto &at : c.atomics)
            {
                const Geometry &g = c.geometries[size_t(at.geometry)];
                const Frame &fr = c.frames[size_t(at.frame)];
                size_t idx = 0;
                for (const auto &m : g.meshes) idx += m.indices.size();
                tris += g.numTriangles;
                std::printf("  atomic %-22s geom: %6u verts %6u tris %2zu mats %2zu meshes (%s, %zu idx) %s bounds [%.2f %.2f %.2f]..[%.2f %.2f %.2f] at (%.2f %.2f %.2f)%s%s\n",
                            fr.name.c_str(), g.numVertices, g.numTriangles, g.materials.size(), g.native ? g.nativePackets.size() : g.meshes.size(),
                            g.strip ? "strip" : "list", idx, g.native ? "native" : "", g.boundsMin[0], g.boundsMin[1], g.boundsMin[2], g.boundsMax[0], g.boundsMax[1], g.boundsMax[2],
                            fr.ltm.pos[0], fr.ltm.pos[1], fr.ltm.pos[2], g.uv[1].empty() ? "" : " uv2", g.nightPrelit.empty() ? "" : " night");
                if (!g.native)
                {
                    CHECK(g.positions.size() == size_t(g.numVertices) * 3 && g.normals.size() == g.positions.size(), "vertex arrays");
                    for (float v : g.positions) if (!std::isfinite(v)) { CHECK(false, "non-finite position"); break; }
                    for (const auto &m : g.meshes) { CHECK(m.material < g.materials.size(), "mesh material"); for (uint32_t i : m.indices) if (i >= g.numVertices) { CHECK(false, "index range"); break; } }
                }
                else
                    CHECK(g.nativePackets.size() == g.nativeMeshMaterial.size(), "native packets %zu vs meshes %zu", g.nativePackets.size(), g.nativeMeshMaterial.size());
                for (const auto &m : g.materials)
                    std::printf("      material %3u %3u %3u %3u tex '%s'%s\n", m.color[0], m.color[1], m.color[2], m.color[3], m.texture.c_str(), m.envMap ? " env" : "");
            }
            std::printf("  triangles in atomics: %zu\n", tris);
        }
        else
        {
            std::vector<Texture> ts;
            std::vector<std::string> skipped;
            const bool ok = parseTxd(d.data(), d.size(), ts, err, &skipped);
            CHECK(ok, "parseTxd: %s", err.c_str());
            CHECK(skipped.empty(), "%zu textures skipped (%s)", skipped.size(), skipped.empty() ? "" : skipped[0].c_str());
            std::printf("  platform %s: %zu textures\n", txdPlatform(d.data(), d.size()).c_str(), ts.size());
            for (const auto &t : ts)
            {
                uint64_t sum[3] = {0, 0, 0};
                for (uint32_t v : t.rgba) { sum[0] += v & 255; sum[1] += (v >> 8) & 255; sum[2] += (v >> 16) & 255; }
                const double n = double(t.rgba.size());
                std::printf("    %-32s %4ux%-4u %-6s alpha=%d mean rgb %.0f %.0f %.0f\n", t.name.c_str(), t.width, t.height, t.format.c_str(), t.hasAlpha, sum[0] / n, sum[1] / n, sum[2] / n);
                CHECK(t.rgba.size() == size_t(t.width) * t.height, "texture size");
                if (!dump.empty())
                {
                    writePpm(dump + "/" + t.name + ".ppm", t, false);
                    if (t.hasAlpha) writePpm(dump + "/" + t.name + "_alpha.ppm", t, true);
                }
            }
        }
    }
    std::printf(g_fail ? "FAILED (%d)\n" : "ok\n", g_fail);
    return g_fail ? 1 : 0;
}
