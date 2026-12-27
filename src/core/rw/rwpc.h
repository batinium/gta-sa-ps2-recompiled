// RenderWare 3.6 model / texture file reader for the host-side model drawer (docs/MODS.md "PC-format models").
//
// Reads what a PC mod ships - a clump (.dff: frames with their names, geometries with vertex arrays, materials, BinMesh
// strips or lists, atomics) and a Direct3D 8 / 9 texture dictionary (.txd: DXT1 / 3 / 5, 8888 / 888 / 565 / 1555 / 4444 /
// 555, luminance, 8 and 4 bit palettes, mip levels) - and, of the console clump the disc holds, what the drawer needs to
// recognise it at draw time (frame names, materials, the meshes' pre-instanced VIF packets).
// No game code, no runtime: the unit test (tools/tests/rwpc_test.cpp) builds it alone.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_set>
#include <vector>

namespace core::rw::pc
{
    // a RenderWare frame matrix: p' = right * x + up * y + at * z + pos
    struct Mat
    {
        float right[3] = {1, 0, 0};
        float up[3] = {0, 1, 0};
        float at[3] = {0, 0, 1};
        float pos[3] = {0, 0, 0};
    };
    Mat mul(const Mat &a, const Mat &b); // a * b: b first, then a
    Mat inverse(const Mat &m);           // general affine inverse (identity if singular)
    void apply(const Mat &m, const float *in, float *out);       // point
    void applyDir(const Mat &m, const float *in, float *out);    // direction (no translation)
    bool normalize3(float *v); // v scaled to length 1; false (v unchanged) when its length is not above 1e-12
    // the determinant of m's 3 x 3 part (columns right, up, at): the one inverse() divides by
    inline float det3(const Mat &m)
    {
        const float *c0 = m.right, *c1 = m.up, *c2 = m.at;
        return c0[0] * (c1[1] * c2[2] - c2[1] * c1[2]) - c1[0] * (c0[1] * c2[2] - c2[1] * c0[2]) + c2[0] * (c0[1] * c1[2] - c1[1] * c0[2]);
    }

    struct Frame
    {
        Mat local;
        int parent = -1;
        std::string name; // lowercase
        Mat ltm;          // relative to the root frame
        int hanimId = -1; // the HAnim plugin's node id (a ped skeleton's bone id: 1 pelvis, 5 head, 24 right hand ...), -1 none
    };

    // RpSkin of a geometry: per vertex up to 4 bone indices (hierarchy node indices) and weights, per bone the inverse of its
    // rest pose in the geometry's space. A console (PS2) geometry carries the bone list and matrices only (its weights are
    // inside the native packets)
    struct Skin
    {
        uint32_t numBones = 0, maxWeights = 0;
        std::vector<uint8_t> usedBones;
        std::vector<uint8_t> indices; // 4 per vertex
        std::vector<float> weights;   // 4 per vertex
        std::vector<Mat> inverseBind; // per bone
    };

    struct Material
    {
        uint8_t color[4] = {255, 255, 255, 255};
        std::string texture; // lowercase, "" = untextured
        std::string mask;
        float ambient = 1, specular = 0, diffuse = 1;
        bool envMap = false;  // MatFX environment map effect
        float envCoef = 0;    // its strength
        std::string envTexture; // [sa] its own texture (lowercase, "" = none)
        // [sa] moving textures: the MatFX UV transform effect (5, or 6 dual) and the UV animation plugin's names (per texture
        // coordinate set, lowercase, "" = none); uvAnim: index into Clump::uvAnims of set 0's animation, -1 none (resolved by parseDff)
        bool uvTransform = false;
        std::string uvAnimName[2];
        int uvAnim = -1;
        float specLevel = -1; // [sa] CARSHINE: San Andreas' specular material plugin (0x253F2F6) level, -1 = the file has none
        // [sa] PCLOOK: San Andreas' reflection material plugin (0x253F2FC): env map scale x / y, offset x / y, intensity (-1 = the
        // file has none). Read for MatFX ENVMAP and BUMPENVMAP alike (the env slot behind a bump slot is walked too)
        float reflScale[2] = {1, 1}, reflOffset[2] = {0, 0};
        float reflIntensity = -1;
    };
    // [sa] PCLOOK: one material chunk (type 7, at data[0]) on its own, as parseDff reads it (exposed for the test)
    bool parseMaterialChunk(const uint8_t *data, size_t size, Material &out);

    // [sa] a UV animation of the file's animation dictionary (chunk 0x2B in front of the clump): key frames of a 2 x 3 matrix
    // that moves a material's texture coordinates. Type 0x1C0: the six numbers are the matrix (a b c d x y, see uvAnimMatrix);
    // 0x1C1: rotation, scale u, scale v, skew, x, y
    struct UvAnim
    {
        std::string name; // lowercase
        uint32_t type = 0;
        float duration = 0;
        struct Key { float time; float p[6]; };
        std::vector<Key> keys; // by time
    };
    // The matrix of `a` at `seconds` (wrapped by its duration, key frames interpolated): u' = m[0] u + m[2] v + m[4],
    // v' = m[1] u + m[3] v + m[5]. false (m = identity) when it has no key frames.
    bool uvAnimMatrix(const UvAnim &a, double seconds, float m[6]);

    struct Mesh
    {
        uint32_t material = 0;
        std::vector<uint32_t> indices; // a strip (Geometry::strip) or a triangle list
    };

    struct Geometry
    {
        uint32_t flags = 0;
        uint32_t numVertices = 0, numTriangles = 0;
        bool native = false; // console geometry: no vertex arrays, nativePackets instead
        std::vector<float> positions; // xyz per vertex
        std::vector<float> normals;   // xyz per vertex (empty: none in the file)
        std::vector<float> uv[2];     // uv per vertex, per set
        std::vector<uint8_t> prelit;  // rgba per vertex
        std::vector<uint8_t> nightPrelit; // SA's extra vertex colours (night), rgba per vertex
        struct Tri { uint16_t v[3]; uint16_t material; };
        std::vector<Tri> triangles;
        std::vector<Material> materials;
        bool strip = false; // BinMesh type
        std::vector<Mesh> meshes;
        std::vector<uint32_t> nativeMeshMaterial;            // console: material index per mesh (BinMesh without indices)
        std::vector<std::vector<uint8_t>> nativePackets;     // console: per mesh, the VIF DMA packet as stored (relative REFs)
        float sphere[4] = {0, 0, 0, 0};
        bool skinned = false;
        Skin skin; // (skinned: read; numBones 0 when the plugin data was not readable)
        float boundsMin[3] = {0, 0, 0}, boundsMax[3] = {0, 0, 0};
    };

    struct Atomic
    {
        int frame = -1, geometry = -1;
        uint32_t flags = 0;
    };

    struct Clump
    {
        std::vector<Frame> frames;
        std::vector<Geometry> geometries;
        std::vector<Atomic> atomics;
        std::vector<int> hanimNodes; // the HAnim hierarchy's node ids in node order (= skin bone order), empty: none
        std::vector<UvAnim> uvAnims; // [sa] the file's UV animation dictionaries (moving textures)
        int findFrame(const std::string &lowerName) const;
    };

    // Where the clump of a model file starts: 0, or behind the UV animation dictionaries (chunk 0x2B: moving textures) some files begin
    // with, on the PC and on the disc alike. The game's loader skips them too. `size` when no clump follows.
    inline size_t clumpStart(const uint8_t *data, size_t size)
    {
        size_t o = 0;
        while (o + 12 <= size)
        {
            uint32_t type, bytes;
            std::memcpy(&type, data + o, 4);
            std::memcpy(&bytes, data + o + 4, 4);
            if (type == 0x10u)
                return o;
            if (type != 0x2Bu || bytes > size - o - 12)
                break;
            o += 12 + static_cast<size_t>(bytes);
        }
        return size;
    }

    // The bytes of a .dff or .txd in an archive entry of `entry` bytes (whole sectors), from the entry's first `size` bytes: without the
    // padding behind its first chunk. When a sector or more would go, a model file holds more than one clump (CJ's clothes: thin, fat and
    // muscular in a row) and is kept whole.
    inline uint64_t entryBytes(const uint8_t *data, size_t size, uint64_t entry, bool model)
    {
        const size_t at = model ? clumpStart(data, size) : 0;
        if (at + 12 > size)
            return entry;
        uint32_t chunk;
        std::memcpy(&chunk, data + at + 4, 4);
        const uint64_t own = uint64_t(at) + chunk + 12u;
        return own <= entry && (!model || entry - own < 2048u) ? own : entry;
    }

    // false + err on a malformed file. Normals are made from the triangles when the file has none.
    bool parseDff(const uint8_t *data, size_t size, Clump &out, std::string &err);

    struct Texture
    {
        std::string name, mask; // lowercase
        uint32_t width = 0, height = 0;
        std::vector<uint32_t> rgba; // level 0, R G B A bytes (little-endian word: A << 24 | B << 16 | G << 8 | R)
        bool hasAlpha = false;      // any texel with alpha < 255
        uint8_t filter = 0, addressU = 1, addressV = 1; // RenderWare filter mode, addressing (1 wrap, 2 mirror, 3 clamp)
        std::string format;         // "DXT1", "8888", "PAL8" ... (diagnostics)
    };
    // Texture dictionary of the PC (Direct3D 8 / 9 platform ids 8 / 9). Textures of a format it cannot read are skipped
    // (named in `skipped`); err only for a malformed file.
    // `only`: decode just the textures of these (lowercase) names - the others are not read (a reload of one texture of a big dictionary).
    bool parseTxd(const uint8_t *data, size_t size, std::vector<Texture> &out, std::string &err, std::vector<std::string> *skipped = nullptr,
                  const std::unordered_set<std::string> *only = nullptr);

    // The names of a dictionary's textures (any platform), without decoding them. false: not a dictionary.
    bool listTxdNames(const uint8_t *data, size_t size, std::vector<std::string> &out);

    // "PC" / "PS2" / "" (not a clump / dictionary): what the file says it is, without parsing all of it
    std::string dffPlatform(const uint8_t *data, size_t size);
    std::string txdPlatform(const uint8_t *data, size_t size);

    // the DXT block decoders (exposed for the test)
    void decodeDxt(const uint8_t *src, size_t srcBytes, uint32_t w, uint32_t h, int dxt, std::vector<uint32_t> &out);
}
