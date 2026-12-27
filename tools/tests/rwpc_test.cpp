// Unit test for src/core/rw/rwpc.cpp (the RenderWare clump / texture dictionary reader). Standalone:
//   clang++ -std=c++17 -O1 -I src tools/tests/rwpc_test.cpp src/core/rw/rwpc.cpp -o <out>/rwpc_test
//   <out>/rwpc_test [--dump <dir>] file.dff|file.txd ...
// Prints counts and bounds and checks them for sanity (finite, indices in range, every texture decoded); --dump writes
// each texture as a PPM (and its alpha) to <dir>. Exit code 1 on any failure. Test files are mod files you own; none ship here.
#include "core/rw/rwpc.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace core::rw::pc;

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

    // [sa] moving textures: a stepped v offset (two keys a moment apart) and a linear scroll, the parameter form (0x1C1)
    UvAnim a;
    a.type = 0x1C1;
    a.duration = 3.0f;
    a.keys = {{0.0f, {0, 1, 1, 0, 0, 0}}, {1.0f, {0, 1, 1, 0, 0, 0}}, {1.001f, {0, 1, 1, 0, 0, -0.25f}}, {3.0f, {0, 1, 1, 0, 0, -0.25f}}};
    float um[6];
    CHECK(uvAnimMatrix(a, 0.5, um) && std::fabs(um[5]) < 1e-6f && std::fabs(um[0] - 1) < 1e-6f && std::fabs(um[3] - 1) < 1e-6f, "uv step before: %f", um[5]);
    CHECK(uvAnimMatrix(a, 2.0, um) && std::fabs(um[5] + 0.25f) < 1e-6f, "uv step after: %f", um[5]);
    CHECK(uvAnimMatrix(a, 3.5, um) && std::fabs(um[5]) < 1e-6f, "uv wraps by the duration: %f", um[5]);
    a.keys = {{0.0f, {0, 1, 1, 0, 0, 0}}, {1.0f, {0, 1, 1, 0, 0, 1}}};
    a.duration = 1.0f;
    CHECK(uvAnimMatrix(a, 0.25, um) && std::fabs(um[5] - 0.25f) < 1e-5f, "uv scroll: %f", um[5]);
    a.type = 0x1C0; // the matrix form
    a.keys = {{0.0f, {2, 0, 0, 3, 0.5f, 0.75f}}};
    CHECK(uvAnimMatrix(a, 0.3, um) && um[0] == 2 && um[3] == 3 && um[4] == 0.5f && um[5] == 0.75f, "uv matrix form");
    a.keys.clear();
    CHECK(!uvAnimMatrix(a, 0.3, um) && um[0] == 1 && um[5] == 0, "uv no keys: identity");

    // [sa] PCLOOK: a material with MatFX BUMPENVMAP (bump slot with one bump texture, then the env slot), the reflection and the
    // specular plugins: the env coefficient behind the bump slot, the reflection values, the specular level
    std::vector<uint8_t> mt;
    auto w32 = [&](uint32_t v) { for (int k = 0; k < 4; ++k) mt.push_back(uint8_t(v >> (8 * k))); };
    auto wf = [&](float f) { uint32_t v; std::memcpy(&v, &f, 4); w32(v); };
    auto hdr = [&](uint32_t type, uint32_t size) { w32(type); w32(size); w32(0x1803FFFFu); };
    const uint32_t texChunk = 12 + 12 + 4;                          // texture (6): one string chunk of 4 bytes
    const uint32_t fx = 4 + (4 + 4 + 4 + texChunk + 4) + (4 + 4 + 4 + 4); // type, bump slot, env slot
    const uint32_t ext = (12 + fx) + (12 + 24) + (12 + 28);
    hdr(7, (12 + 28) + (12 + ext));
    hdr(1, 28);
    w32(0); w32(0xFF204080u); w32(0); w32(0); wf(1); wf(0); wf(1);
    hdr(3, ext);
    hdr(0x120, fx);
    w32(4);                          // BUMPENVMAP
    w32(1); wf(0.3f); w32(1);        // bump slot: coefficient, a bumped texture ...
    hdr(6, 12 + 4); hdr(2, 4); w32(0x00706d62u); // ("bmp")
    w32(0);                          // ... and no bump texture
    w32(2); wf(0.75f); w32(0); w32(0); // env slot: coefficient, frame buffer alpha, no texture
    hdr(0x253F2FCu, 24);
    wf(0.5f); wf(0.25f); wf(0.1f); wf(0.2f); wf(0.6f); w32(0);
    hdr(0x253F2F6u, 28);
    wf(0.4f);
    for (int k = 0; k < 6; ++k) w32(0);
    Material mat;
    CHECK(parseMaterialChunk(mt.data(), mt.size(), mat), "material chunk parsed");
    CHECK(mat.envMap && std::fabs(mat.envCoef - 0.75f) < 1e-6f, "env slot behind the bump slot: env %d coef %f", int(mat.envMap), mat.envCoef);
    CHECK(std::fabs(mat.reflIntensity - 0.6f) < 1e-6f && mat.reflScale[0] == 0.5f && mat.reflScale[1] == 0.25f && std::fabs(mat.reflOffset[1] - 0.2f) < 1e-6f,
          "reflection plugin: intensity %f", mat.reflIntensity);
    CHECK(std::fabs(mat.specLevel - 0.4f) < 1e-6f, "specular plugin: %f", mat.specLevel);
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
                {
                    std::printf("      material %3u %3u %3u %3u tex '%s'", m.color[0], m.color[1], m.color[2], m.color[3], m.texture.c_str());
                    if (m.envMap) std::printf(" env %.2f", m.envCoef);
                    if (m.specLevel >= 0.0f) std::printf(" spec %.3f", m.specLevel); // [sa] CARSHINE
                    if (m.reflIntensity >= 0.0f) std::printf(" refl %.2f", m.reflIntensity); // [sa] PCLOOK
                    std::printf("%s%s\n", m.uvTransform ? " uvfx" : "", m.uvAnim >= 0 ? (" uvanim '" + c.uvAnims[size_t(m.uvAnim)].name + "'").c_str() : "");
                    CHECK(m.uvAnim < int(c.uvAnims.size()) && (m.uvAnimName[0].empty() || m.uvAnim >= 0), "uv animation '%s' not found", m.uvAnimName[0].c_str());
                    CHECK(m.specLevel < 0.0f || std::isfinite(m.specLevel), "specular level");
                }
            }
            std::printf("  triangles in atomics: %zu, uv animations %zu\n", tris, c.uvAnims.size());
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
