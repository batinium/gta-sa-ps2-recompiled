// RenderWare 3.6 clump / texture dictionary reader (see rwpc.h).
#include "core/rw/rwpc.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "util/str.h" // sa_util::lower

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>

namespace core::rw::pc
{
    namespace
    {
        enum : uint32_t
        {
            kStruct = 0x01,
            kString = 0x02,
            kExtension = 0x03,
            kTexture = 0x06,
            kMaterial = 0x07,
            kMaterialList = 0x08,
            kFrameList = 0x0E,
            kGeometry = 0x0F,
            kClump = 0x10,
            kAtomic = 0x14,
            kTextureNative = 0x15,
            kTexDictionary = 0x16,
            kGeometryList = 0x1A,
            kSkin = 0x116,
            kHAnim = 0x11E,
            kMatFx = 0x120,
            kUvAnimDict = 0x2B,
            kAnimAnimation = 0x1B,
            kUvAnimPlugin = 0x135,
            kBinMesh = 0x50E,
            kNativeData = 0x510,
            kNightColors = 0x253F2F9,
            kSpecMat = 0x253F2F6, // [sa] CARSHINE: specularity (float), then a texture name
            kReflMat = 0x253F2FC, // [sa] PCLOOK: env scale x / y, offset x / y, intensity (floats), a texture slot (int)
            kFrameName = 0x253F2FE,
        };

        struct Reader
        {
            const uint8_t *d;
            size_t n;
            bool ok = true;
            uint32_t u32(size_t o)
            {
                if (o + 4 > n) { ok = false; return 0; }
                uint32_t v; std::memcpy(&v, d + o, 4); return v;
            }
            uint16_t u16(size_t o)
            {
                if (o + 2 > n) { ok = false; return 0; }
                uint16_t v; std::memcpy(&v, d + o, 2); return v;
            }
            uint8_t u8(size_t o)
            {
                if (o + 1 > n) { ok = false; return 0; }
                return d[o];
            }
            float f32(size_t o)
            {
                if (o + 4 > n) { ok = false; return 0; }
                float v; std::memcpy(&v, d + o, 4); return v;
            }
            bool has(size_t o, size_t bytes) const { return o <= n && bytes <= n - o; }
        };

        struct Chunk
        {
            uint32_t type = 0, size = 0;
            size_t body = 0, end = 0; // body offset, end offset (clipped to the parent)
        };

        // the chunks inside [o, end)
        // dup-ok: the sorted children of a folder in this module; the launcher and RenderWare ones list other trees
        std::vector<Chunk> children(Reader &r, size_t o, size_t end)
        {
            std::vector<Chunk> out;
            while (o + 12 <= end && r.ok)
            {
                Chunk c;
                c.type = r.u32(o);
                c.size = r.u32(o + 4);
                c.body = o + 12;
                if (c.size > end - c.body)
                {
                    r.ok = false;
                    break;
                }
                c.end = c.body + c.size;
                out.push_back(c);
                o = c.end;
            }
            return out;
        }

        // a dictionary's texture chunks: some files declare the dictionary shorter than its textures (the last one runs past
        // the declared end, into the rest of the file); those are read up to the file's end, and trailing bytes that are
        // no chunk end the list instead of failing it
        std::vector<Chunk> txdChildren(Reader &r, size_t size)
        {
            const size_t declared = std::min<size_t>(size, 12ull + r.u32(4));
            std::vector<Chunk> cs = children(r, 12, declared);
            if (r.ok)
                return cs;
            r.ok = true;
            std::vector<Chunk> out;
            size_t o = 12;
            while (o + 12 <= size)
            {
                Chunk c;
                c.type = r.u32(o);
                c.size = r.u32(o + 4);
                c.body = o + 12;
                if (c.size > size - c.body) // (chunks of other types between the textures - 0x127 in some tools' files - are skipped)
                    break;
                c.end = c.body + c.size;
                out.push_back(c);
                o = c.end;
            }
            return out;
        }

        const Chunk *first(const std::vector<Chunk> &cs, uint32_t type)
        {
            for (const auto &c : cs)
                if (c.type == type)
                    return &c;
            return nullptr;
        }

        using sa_util::lower; // util/str.h

        std::string cstr(const uint8_t *p, size_t max)
        {
            size_t l = 0;
            while (l < max && p[l])
                ++l;
            return std::string(reinterpret_cast<const char *>(p), l);
        }

        bool parseMaterial(Reader &r, const Chunk &mc, Material &m)
        {
            const auto cs = children(r, mc.body, mc.end);
            const Chunk *st = first(cs, kStruct);
            if (!st || st->size < 16)
                return false;
            std::memcpy(m.color, r.d + st->body + 4, 4);
            const bool textured = r.u32(st->body + 12) != 0;
            if (st->size >= 28)
            {
                m.ambient = r.f32(st->body + 16);
                m.specular = r.f32(st->body + 20);
                m.diffuse = r.f32(st->body + 24);
            }
            for (const auto &c : cs)
            {
                if (c.type == kTexture && textured)
                {
                    const auto ts = children(r, c.body, c.end);
                    int s = 0;
                    for (const auto &t : ts)
                        if (t.type == kString)
                        {
                            const std::string v = lower(cstr(r.d + t.body, t.size));
                            if (s == 0) m.texture = v;
                            else if (s == 1) m.mask = v;
                            ++s;
                        }
                }
                else if (c.type == kExtension)
                {
                    for (const auto &e : children(r, c.body, c.end))
                        if (e.type == kUvAnimPlugin) // [sa] the UV animation plugin: struct (set mask, a 32-byte name per set bit)
                        {
                            for (const auto &us : children(r, e.body, e.end))
                                if (us.type == kStruct && us.size >= 4)
                                {
                                    const uint32_t mask = r.u32(us.body);
                                    size_t p = us.body + 4;
                                    for (int set = 0; set < 8; ++set)
                                        if (mask & (1u << set))
                                        {
                                            if (p + 32 > us.end)
                                                break;
                                            if (set < 2)
                                                m.uvAnimName[set] = lower(cstr(r.d + p, 32));
                                            p += 32;
                                        }
                                    break;
                                }
                        }
                        else if (e.type == kSpecMat && e.size >= 4) // [sa] CARSHINE
                        {
                            const float v = r.f32(e.body);
                            if (std::isfinite(v) && v >= 0.0f)
                                m.specLevel = v;
                        }
                        else if (e.type == kReflMat && e.size >= 20) // [sa] PCLOOK
                        {
                            float v[5];
                            for (int k = 0; k < 5; ++k)
                                v[k] = r.f32(e.body + size_t(k) * 4);
                            if (std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]) && std::isfinite(v[3]) && std::isfinite(v[4]))
                            {
                                m.reflScale[0] = v[0];
                                m.reflScale[1] = v[1];
                                m.reflOffset[0] = v[2];
                                m.reflOffset[1] = v[3];
                                m.reflIntensity = std::clamp(v[4], 0.0f, 1.0f);
                            }
                        }
                        else if (e.type == kMatFx && e.size >= 4)
                        {
                            // effect type, then per effect slot: id + data; env map = 2: coefficient, frame buffer alpha, texture
                            const uint32_t type = r.u32(e.body);
                            if (type == 5 || type == 6) // [sa] UV transform (dual): the matrix of the material's UV animation
                                m.uvTransform = true;
                            if (type == 2 || type == 4 || type == 5) // ENVMAP, BUMPENVMAP, DUAL? (2: env)
                            {
                                size_t p = e.body + 4;
                                // [sa] PCLOOK: a texture slot (flag, then the texture chunk when set) passed over
                                auto skipTexture = [&](size_t &q) {
                                    if (q + 4 > e.end)
                                        return false;
                                    const bool has = r.u32(q) != 0;
                                    q += 4;
                                    if (!has)
                                        return true;
                                    if (q + 12 > e.end || r.u32(q + 4) > e.end - q - 12)
                                        return false;
                                    q += 12 + r.u32(q + 4);
                                    return true;
                                };
                                for (int slot = 0; slot < 2 && p + 4 <= e.end; ++slot)
                                {
                                    const uint32_t id = r.u32(p);
                                    p += 4;
                                    if (id == 0) // [sa] PCLOOK: an empty slot carries no data
                                        continue;
                                    if (id == 1) // [sa] PCLOOK: the bump slot of BUMPENVMAP (coefficient, two texture slots): the env slot follows
                                    {
                                        p += 4;
                                        if (p <= e.end && skipTexture(p) && skipTexture(p))
                                            continue;
                                        break;
                                    }
                                    if (id == 2 && p + 8 <= e.end)
                                    {
                                        m.envMap = true;
                                        m.envCoef = r.f32(p);
                                        // [sa] the effect's own texture: coefficient, frame buffer alpha, has-texture flag, then the
                                        // texture chunk (struct, name, mask)
                                        if (p + 12 <= e.end && r.u32(p + 8) != 0)
                                            for (const auto &tc : children(r, p + 12, e.end))
                                                if (tc.type == kTexture)
                                                {
                                                    for (const auto &ts : children(r, tc.body, tc.end))
                                                        if (ts.type == kString)
                                                        {
                                                            m.envTexture = lower(cstr(r.d + ts.body, ts.size));
                                                            break;
                                                        }
                                                    break;
                                                }
                                        break;
                                    }
                                    break; // other effect data: not walked further
                                }
                            }
                        }
                }
            }
            return true;
        }

        void computeNormals(Geometry &g)
        {
            g.normals.assign(size_t(g.numVertices) * 3, 0.0f);
            auto addTri = [&](uint32_t a, uint32_t b, uint32_t c) {
                if (a >= g.numVertices || b >= g.numVertices || c >= g.numVertices)
                    return;
                const float *pa = &g.positions[a * 3], *pb = &g.positions[b * 3], *pc = &g.positions[c * 3];
                const float e1[3] = {pb[0] - pa[0], pb[1] - pa[1], pb[2] - pa[2]};
                const float e2[3] = {pc[0] - pa[0], pc[1] - pa[1], pc[2] - pa[2]};
                const float n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
                for (uint32_t v : {a, b, c})
                    for (int i = 0; i < 3; ++i)
                        g.normals[v * 3 + i] += n[i];
            };
            for (const auto &t : g.triangles)
                addTri(t.v[0], t.v[1], t.v[2]);
            for (uint32_t v = 0; v < g.numVertices; ++v)
            {
                float *n = &g.normals[v * 3];
                if (!normalize3(n)) { n[0] = 0; n[1] = 0; n[2] = 1; }
            }
        }

        Mat matrix16(Reader &r, size_t o)
        {
            Mat m;
            for (int k = 0; k < 3; ++k)
            {
                m.right[k] = r.f32(o + k * 4);
                m.up[k] = r.f32(o + 16 + k * 4);
                m.at[k] = r.f32(o + 32 + k * 4);
                m.pos[k] = r.f32(o + 48 + k * 4);
            }
            return m;
        }

        // RpSkin. PC: bone count, used-bone count, max weights, pad; the used bones; 4 index bytes and 4 weights per vertex;
        // per bone its inverse rest matrix (files before RenderWare 3.4: no used bones, a 0xDEADDEAD word before each
        // matrix). Console: a struct chunk, platform 4, the same header and used bones, the matrices; no per-vertex data.
        // Left empty (numBones 0) when the sizes do not add up.
        void readSkin(Reader &r, const Chunk &e, Geometry &g)
        {
            Skin s;
            size_t p = e.body;
            const uint32_t ver = r.u32(e.body - 4);
            const uint32_t lib = (ver & 0xFFFF0000u) ? ((((ver >> 14) & 0x3FF00u) + 0x30000u) | ((ver >> 16) & 0x3Fu)) : (ver << 8);
            const bool oldFormat = lib < 0x34000u;
            if (g.native)
            {
                if (e.size < 20 || r.u32(p) != kStruct)
                    return;
                p += 16; // struct header, platform
            }
            if (!r.has(p, 4) || p + 4 > e.end)
                return;
            s.numBones = r.u8(p);
            const uint32_t used = r.u8(p + 1);
            s.maxWeights = r.u8(p + 2);
            p += 4;
            if (s.numBones == 0 || s.numBones > 128)
                return;
            if (!oldFormat)
            {
                if (p + used > e.end) return;
                s.usedBones.assign(r.d + p, r.d + p + used);
                p += used;
            }
            if (!g.native)
            {
                const size_t nv = g.numVertices;
                if (p + nv * 20 > e.end) return;
                s.indices.assign(r.d + p, r.d + p + nv * 4);
                p += nv * 4;
                s.weights.resize(nv * 4);
                std::memcpy(s.weights.data(), r.d + p, nv * 16);
                p += nv * 16;
            }
            const size_t per = oldFormat ? 68 : 64;
            if (p + size_t(s.numBones) * per > e.end)
                return;
            for (uint32_t b = 0; b < s.numBones; ++b)
            {
                if (oldFormat)
                    p += 4;
                s.inverseBind.push_back(matrix16(r, p));
                p += 64;
            }
            for (uint8_t &i : s.indices)
                if (i >= s.numBones)
                    i = 0;
            g.skin = std::move(s);
        }

        bool parseGeometry(Reader &r, const Chunk &gc, Geometry &g, std::string &err)
        {
            const auto cs = children(r, gc.body, gc.end);
            const Chunk *st = first(cs, kStruct);
            if (!st || st->size < 16)
            {
                err = "geometry without its struct";
                return false;
            }
            size_t p = st->body;
            g.flags = r.u32(p);
            g.numTriangles = r.u32(p + 4);
            g.numVertices = r.u32(p + 8);
            const uint32_t numMorph = r.u32(p + 12);
            p += 16;
            g.native = (g.flags & 0x01000000u) != 0;
            uint32_t texSets = (g.flags >> 16) & 0xFFu;
            if (texSets == 0)
                texSets = (g.flags & 0x80u) ? 2u : (g.flags & 0x04u) ? 1u : 0u;
            if (g.numVertices > 1000000u || g.numTriangles > 2000000u || numMorph > 64u)
            {
                err = "geometry counts out of range";
                return false;
            }
            if (!g.native)
            {
                if (g.flags & 0x08u) // prelit
                {
                    if (!r.has(p, size_t(g.numVertices) * 4)) { err = "prelit colours cut off"; return false; }
                    g.prelit.assign(r.d + p, r.d + p + size_t(g.numVertices) * 4);
                    p += size_t(g.numVertices) * 4;
                }
                for (uint32_t s = 0; s < texSets; ++s)
                {
                    const size_t bytes = size_t(g.numVertices) * 8;
                    if (!r.has(p, bytes)) { err = "texture coordinates cut off"; return false; }
                    if (s < 2)
                    {
                        g.uv[s].resize(size_t(g.numVertices) * 2);
                        std::memcpy(g.uv[s].data(), r.d + p, bytes);
                    }
                    p += bytes;
                }
                if (!r.has(p, size_t(g.numTriangles) * 8)) { err = "triangles cut off"; return false; }
                g.triangles.resize(g.numTriangles);
                for (uint32_t t = 0; t < g.numTriangles; ++t)
                {
                    const uint32_t w0 = r.u32(p + t * 8), w1 = r.u32(p + t * 8 + 4);
                    g.triangles[t].v[0] = static_cast<uint16_t>(w0 >> 16);
                    g.triangles[t].v[1] = static_cast<uint16_t>(w0 & 0xFFFFu);
                    g.triangles[t].v[2] = static_cast<uint16_t>(w1 >> 16);
                    g.triangles[t].material = static_cast<uint16_t>(w1 & 0xFFFFu);
                }
                p += size_t(g.numTriangles) * 8;
            }
            // morph target 0 (the others are not used by the game)
            for (uint32_t m = 0; m < numMorph; ++m)
            {
                if (!r.has(p, 24)) { err = "morph target cut off"; return false; }
                if (m == 0)
                    for (int i = 0; i < 4; ++i)
                        g.sphere[i] = r.f32(p + i * 4);
                const bool hasV = r.u32(p + 16) != 0, hasN = r.u32(p + 20) != 0;
                p += 24;
                const size_t bytes = size_t(g.numVertices) * 12;
                if (hasV)
                {
                    if (!r.has(p, bytes)) { err = "vertices cut off"; return false; }
                    if (m == 0)
                    {
                        g.positions.resize(size_t(g.numVertices) * 3);
                        std::memcpy(g.positions.data(), r.d + p, bytes);
                    }
                    p += bytes;
                }
                if (hasN)
                {
                    if (!r.has(p, bytes)) { err = "normals cut off"; return false; }
                    if (m == 0)
                    {
                        g.normals.resize(size_t(g.numVertices) * 3);
                        std::memcpy(g.normals.data(), r.d + p, bytes);
                    }
                    p += bytes;
                }
            }
            if (!g.native && g.positions.size() != size_t(g.numVertices) * 3)
            {
                err = "geometry without vertex positions";
                return false;
            }
            // materials
            if (const Chunk *ml = first(cs, kMaterialList))
            {
                const auto mcs = children(r, ml->body, ml->end);
                const Chunk *ms = first(mcs, kStruct);
                if (!ms || ms->size < 4) { err = "material list without its struct"; return false; }
                const uint32_t count = r.u32(ms->body);
                if (count > 4096 || ms->size < 4 + size_t(count) * 4) { err = "material count out of range"; return false; }
                std::vector<Material> unique;
                for (const auto &c : mcs)
                    if (c.type == kMaterial)
                    {
                        Material m;
                        if (!parseMaterial(r, c, m)) { err = "bad material"; return false; }
                        unique.push_back(std::move(m));
                    }
                size_t next = 0;
                for (uint32_t i = 0; i < count; ++i)
                {
                    const int32_t ref = static_cast<int32_t>(r.u32(ms->body + 4 + i * 4));
                    if (ref < 0)
                    {
                        if (next >= unique.size()) { err = "material list shorter than its count"; return false; }
                        g.materials.push_back(unique[next++]);
                    }
                    else
                    {
                        if (size_t(ref) >= g.materials.size()) { err = "bad material reference"; return false; }
                        g.materials.push_back(g.materials[size_t(ref)]);
                    }
                }
            }
            // extensions: BinMesh, native data, night colours, skin
            if (const Chunk *ext = first(cs, kExtension))
            {
                for (const auto &e : children(r, ext->body, ext->end))
                {
                    if (e.type == kBinMesh && e.size >= 12)
                    {
                        g.strip = (r.u32(e.body) & 1u) != 0;
                        const uint32_t nm = r.u32(e.body + 4);
                        size_t q = e.body + 12;
                        for (uint32_t i = 0; i < nm && q + 8 <= e.end; ++i)
                        {
                            const uint32_t ni = r.u32(q), mat = r.u32(q + 4);
                            q += 8;
                            if (g.native)
                            {
                                g.nativeMeshMaterial.push_back(mat);
                                continue;
                            }
                            if (!r.has(q, size_t(ni) * 4) || q + size_t(ni) * 4 > e.end) { err = "BinMesh indices cut off"; return false; }
                            Mesh m;
                            m.material = mat;
                            m.indices.resize(ni);
                            std::memcpy(m.indices.data(), r.d + q, size_t(ni) * 4);
                            q += size_t(ni) * 4;
                            g.meshes.push_back(std::move(m));
                        }
                    }
                    else if (e.type == kNativeData && g.native)
                    {
                        const auto ns = children(r, e.body, e.end);
                        // the struct's own size field is not reliable (the console writes the in-memory size): read up to the
                        // chunk's end instead
                        size_t q = e.body + 12;
                        if (q + 4 > e.end || r.u32(e.body) != kStruct) continue;
                        (void)ns;
                        q += 4; // platform (4 = PS2)
                        while (q + 8 <= e.end)
                        {
                            const uint32_t sz = r.u32(q);
                            q += 8;
                            if (sz > e.end - q) break;
                            g.nativePackets.emplace_back(r.d + q, r.d + q + sz);
                            q += sz;
                        }
                        r.ok = true; // the struct size made children() fail; harmless here
                    }
                    else if (e.type == kNightColors && e.size >= 4 && !g.native)
                    {
                        if (r.u32(e.body) != 0 && r.has(e.body + 4, size_t(g.numVertices) * 4) && e.size >= 4 + size_t(g.numVertices) * 4)
                            g.nightPrelit.assign(r.d + e.body + 4, r.d + e.body + 4 + size_t(g.numVertices) * 4);
                    }
                    else if (e.type == kSkin)
                    {
                        g.skinned = true;
                        readSkin(r, e, g);
                    }
                }
            }
            if (!g.native)
            {
                if (g.meshes.empty())
                {
                    // no BinMesh: a list per material from the triangles
                    std::vector<Mesh> per(std::max<size_t>(1, g.materials.size()));
                    for (size_t i = 0; i < per.size(); ++i)
                        per[i].material = static_cast<uint32_t>(i);
                    for (const auto &t : g.triangles)
                    {
                        const size_t m = t.material < per.size() ? t.material : 0;
                        per[m].indices.insert(per[m].indices.end(), {t.v[0], t.v[1], t.v[2]});
                    }
                    for (auto &m : per)
                        if (!m.indices.empty())
                            g.meshes.push_back(std::move(m));
                    g.strip = false;
                }
                for (auto &m : g.meshes)
                {
                    if (m.material >= g.materials.size())
                        m.material = 0;
                    for (uint32_t &i : m.indices)
                        if (i >= g.numVertices)
                            i = 0;
                }
                if (g.normals.size() != size_t(g.numVertices) * 3)
                    computeNormals(g);
                // bounds of the vertices the meshes use (files carry stray unused vertices)
                bool any = false;
                for (const auto &m : g.meshes)
                    for (uint32_t v : m.indices)
                        for (int i = 0; i < 3; ++i)
                        {
                            const float x = g.positions[size_t(v) * 3 + i];
                            if (!any || x < g.boundsMin[i]) g.boundsMin[i] = any ? std::min(g.boundsMin[i], x) : x;
                            if (!any || x > g.boundsMax[i]) g.boundsMax[i] = any ? std::max(g.boundsMax[i], x) : x;
                            if (i == 2) any = true;
                        }
            }
            return true;
        }
    }

    // dup-ok: multiplies RenderWare matrices; the interpreter test one multiplies other values
    Mat mul(const Mat &a, const Mat &b)
    {
        Mat o;
        applyDir(a, b.right, o.right);
        applyDir(a, b.up, o.up);
        applyDir(a, b.at, o.at);
        apply(a, b.pos, o.pos);
        return o;
    }

    void apply(const Mat &m, const float *in, float *out)
    {
        float t[3];
        for (int i = 0; i < 3; ++i)
            t[i] = m.right[i] * in[0] + m.up[i] * in[1] + m.at[i] * in[2] + m.pos[i];
        std::memcpy(out, t, sizeof(t));
    }

    void applyDir(const Mat &m, const float *in, float *out)
    {
        float t[3];
        for (int i = 0; i < 3; ++i)
            t[i] = m.right[i] * in[0] + m.up[i] * in[1] + m.at[i] * in[2];
        std::memcpy(out, t, sizeof(t));
    }

    bool normalize3(float *v)
    {
        const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        if (!(l > 1e-12f))
            return false;
        v[0] /= l; v[1] /= l; v[2] /= l;
        return true;
    }

    Mat inverse(const Mat &m)
    {
        // columns c0 = right, c1 = up, c2 = at
        const float *c0 = m.right, *c1 = m.up, *c2 = m.at;
        const float det = det3(m);
        if (!(std::fabs(det) > 1e-20f))
            return Mat{};
        const float id = 1.0f / det;
        float inv[3][3]; // inv[row][col]
        inv[0][0] = (c1[1] * c2[2] - c2[1] * c1[2]) * id;
        inv[0][1] = (c1[2] * c2[0] - c2[2] * c1[0]) * id;
        inv[0][2] = (c1[0] * c2[1] - c2[0] * c1[1]) * id;
        inv[1][0] = (c0[2] * c2[1] - c2[2] * c0[1]) * id;
        inv[1][1] = (c0[0] * c2[2] - c2[0] * c0[2]) * id;
        inv[1][2] = (c0[1] * c2[0] - c2[1] * c0[0]) * id;
        inv[2][0] = (c0[1] * c1[2] - c1[1] * c0[2]) * id;
        inv[2][1] = (c0[2] * c1[0] - c1[2] * c0[0]) * id;
        inv[2][2] = (c0[0] * c1[1] - c1[0] * c0[1]) * id;
        Mat o;
        for (int i = 0; i < 3; ++i)
        {
            o.right[i] = inv[i][0];
            o.up[i] = inv[i][1];
            o.at[i] = inv[i][2];
        }
        float t[3];
        applyDir(o, m.pos, t);
        for (int i = 0; i < 3; ++i)
            o.pos[i] = -t[i];
        return o;
    }

    namespace
    {
        // [sa] the UV animation dictionaries in [0, end): per animation (chunk 0x1B) a header (version, type, key count, flags,
        // duration), 4 unused bytes, the name (32 bytes), 8 node-to-UV-set words, then 32-byte keys (time, six numbers, previous)
        std::vector<UvAnim> parseUvAnims(const uint8_t *data, size_t end)
        {
            std::vector<UvAnim> out;
            Reader r{data, end};
            for (const Chunk &d : children(r, 0, end))
            {
                if (d.type != kUvAnimDict)
                    continue;
                for (const Chunk &a : children(r, d.body, d.end))
                {
                    if (a.type != kAnimAnimation || a.size < 88)
                        continue;
                    UvAnim ua;
                    ua.type = r.u32(a.body + 4);
                    const uint32_t count = r.u32(a.body + 8);
                    ua.duration = r.f32(a.body + 16);
                    ua.name = lower(cstr(r.d + a.body + 24, 32));
                    if ((ua.type != 0x1C0u && ua.type != 0x1C1u) || count > (a.size - 88) / 32 || !(ua.duration > 0.0f) || !std::isfinite(ua.duration))
                        continue;
                    bool finite = true;
                    for (uint32_t k = 0; k < count; ++k)
                    {
                        const size_t o = a.body + 88 + size_t(k) * 32;
                        UvAnim::Key key;
                        key.time = r.f32(o);
                        for (int i = 0; i < 6; ++i)
                            key.p[i] = r.f32(o + 4 + size_t(i) * 4);
                        finite = finite && std::isfinite(key.time);
                        for (float v : key.p)
                            finite = finite && std::isfinite(v);
                        ua.keys.push_back(key);
                    }
                    if (!finite || !r.ok)
                        continue;
                    std::stable_sort(ua.keys.begin(), ua.keys.end(), [](const UvAnim::Key &x, const UvAnim::Key &y) { return x.time < y.time; });
                    out.push_back(std::move(ua));
                }
            }
            return out;
        }
    }

    bool uvAnimMatrix(const UvAnim &a, double seconds, float m[6])
    {
        m[0] = 1; m[1] = 0; m[2] = 0; m[3] = 1; m[4] = 0; m[5] = 0;
        if (a.keys.empty())
            return false;
        const double dur = a.duration > 0.0f ? a.duration : 1.0;
        double t = std::fmod(seconds, dur);
        if (t < 0)
            t += dur;
        // the last key at or before t and the next one: linear between them (a step is two keys a moment apart)
        size_t i = 0;
        while (i + 1 < a.keys.size() && a.keys[i + 1].time <= t)
            ++i;
        float p[6];
        const UvAnim::Key &k0 = a.keys[i];
        if (i + 1 < a.keys.size() && a.keys[i + 1].time > k0.time)
        {
            const UvAnim::Key &k1 = a.keys[i + 1];
            const float f = static_cast<float>((t - k0.time) / (k1.time - k0.time));
            for (int c = 0; c < 6; ++c)
                p[c] = k0.p[c] + (k1.p[c] - k0.p[c]) * std::clamp(f, 0.0f, 1.0f);
        }
        else
            std::memcpy(p, k0.p, sizeof p);
        if (a.type == 0x1C0u) // the matrix itself: right (a, b), up (c, d), position (x, y)
        {
            std::memcpy(m, p, sizeof p);
            return true;
        }
        // rotation theta, scale (s0, s1), skew, position: scale, then skew, then rotation, then the position
        const float c = std::cos(p[0]), s = std::sin(p[0]), s0 = p[1], s1 = p[2], k = p[3];
        m[0] = c * s0;
        m[1] = s * s0;
        m[2] = c * k * s0 - s * s1;
        m[3] = s * k * s0 + c * s1;
        m[4] = p[4];
        m[5] = p[5];
        return true;
    }

    // dup-ok: looks a frame up by name in a clump; the others look up touch and tab ids
    int Clump::findFrame(const std::string &lowerName) const
    {
        for (size_t i = 0; i < frames.size(); ++i)
            if (frames[i].name == lowerName)
                return static_cast<int>(i);
        return -1;
    }

    bool parseMaterialChunk(const uint8_t *data, size_t size, Material &out) // [sa] PCLOOK: for the test
    {
        Reader r{data, size};
        const std::vector<Chunk> cs = children(r, 0, size);
        return r.ok && cs.size() == 1 && cs[0].type == 7 && parseMaterial(r, cs[0], out) && r.ok;
    }

    bool parseDff(const uint8_t *data, size_t size, Clump &out, std::string &err)
    {
        out = Clump{};
        if (const size_t at = clumpStart(data, size); at > 0 && at < size) // a UV animation dictionary first ([sa] read: moving textures)
        {
            std::vector<UvAnim> anims = parseUvAnims(data, at);
            if (!parseDff(data + at, size - at, out, err))
                return false;
            out.uvAnims = std::move(anims);
            for (Geometry &g : out.geometries)
                for (Material &m : g.materials)
                    if (!m.uvAnimName[0].empty())
                        for (size_t i = 0; i < out.uvAnims.size(); ++i)
                            if (out.uvAnims[i].name == m.uvAnimName[0])
                            {
                                m.uvAnim = static_cast<int>(i);
                                break;
                            }
            return true;
        }
        Reader r{data, size};
        if (size < 12 || r.u32(0) != kClump)
        {
            err = "not a RenderWare clump";
            return false;
        }
        const size_t end = std::min<size_t>(size, 12ull + r.u32(4));
        // "protected" files: the clump's struct size has a high bit set (0x0100000C) that the game's reader ignores
        if (size >= 24 && r.u32(12) == kStruct && 24ull + r.u32(16) > end && 24ull + (r.u32(16) & 0xFFFFu) <= end)
        {
            std::vector<uint8_t> fixed(data, data + size);
            const uint32_t real = r.u32(16) & 0xFFFFu;
            std::memcpy(fixed.data() + 16, &real, 4);
            return parseDff(fixed.data(), fixed.size(), out, err);
        }
        const auto cs = children(r, 12, end);
        if (!r.ok)
        {
            err = "chunk sizes out of range";
            return false;
        }
        const Chunk *fl = first(cs, kFrameList);
        const Chunk *gl = first(cs, kGeometryList);
        if (!fl || !gl)
        {
            err = "clump without frame or geometry list";
            return false;
        }
        // frames
        {
            const auto fcs = children(r, fl->body, fl->end);
            const Chunk *st = first(fcs, kStruct);
            if (!st || st->size < 4) { err = "frame list without its struct"; return false; }
            const uint32_t n = r.u32(st->body);
            if (n > 4096 || st->size < 4 + size_t(n) * 56) { err = "frame count out of range"; return false; }
            out.frames.resize(n);
            for (uint32_t i = 0; i < n; ++i)
            {
                const size_t p = st->body + 4 + size_t(i) * 56;
                Frame &f = out.frames[i];
                for (int k = 0; k < 3; ++k)
                {
                    f.local.right[k] = r.f32(p + k * 4);
                    f.local.up[k] = r.f32(p + 12 + k * 4);
                    f.local.at[k] = r.f32(p + 24 + k * 4);
                    f.local.pos[k] = r.f32(p + 36 + k * 4);
                }
                f.parent = static_cast<int32_t>(r.u32(p + 48));
                if (f.parent >= static_cast<int>(i) || f.parent < -1)
                    f.parent = -1;
            }
            uint32_t fi = 0;
            for (const auto &c : fcs)
                if (c.type == kExtension)
                {
                    if (fi < n)
                        for (const auto &e : children(r, c.body, c.end))
                        {
                            if (e.type == kFrameName)
                                out.frames[fi].name = lower(cstr(r.d + e.body, e.size));
                            else if (e.type == kHAnim && e.size >= 12)
                            {
                                // version, node id, node count; the hierarchy's frame: flags, key frame size, then per node
                                // (id, index, flags)
                                out.frames[fi].hanimId = static_cast<int32_t>(r.u32(e.body + 4));
                                const uint32_t nodes = r.u32(e.body + 8);
                                if (nodes > 0 && nodes <= 256 && e.size >= 20 + size_t(nodes) * 12 && out.hanimNodes.empty())
                                    for (uint32_t k = 0; k < nodes; ++k)
                                        out.hanimNodes.push_back(static_cast<int32_t>(r.u32(e.body + 20 + k * 12)));
                            }
                        }
                    ++fi;
                }
            for (uint32_t i = 0; i < n; ++i)
            {
                Frame &f = out.frames[i];
                // the root's own matrix is the clump's placement, not part of the model
                f.ltm = f.parent < 0 ? Mat{} : mul(out.frames[size_t(f.parent)].ltm, f.local);
            }
        }
        // geometries
        {
            const auto gcs = children(r, gl->body, gl->end);
            for (const auto &c : gcs)
                if (c.type == kGeometry)
                {
                    Geometry g;
                    if (!parseGeometry(r, c, g, err))
                    {
                        err = "geometry " + std::to_string(out.geometries.size()) + ": " + err;
                        return false;
                    }
                    out.geometries.push_back(std::move(g));
                }
        }
        // atomics
        for (const auto &c : cs)
            if (c.type == kAtomic)
            {
                const auto acs = children(r, c.body, c.end);
                const Chunk *st = first(acs, kStruct);
                if (!st || st->size < 12)
                    continue;
                Atomic a;
                a.frame = static_cast<int32_t>(r.u32(st->body));
                a.geometry = static_cast<int32_t>(r.u32(st->body + 4));
                a.flags = r.u32(st->body + 8);
                if (a.frame < 0 || size_t(a.frame) >= out.frames.size() || a.geometry < 0 || size_t(a.geometry) >= out.geometries.size())
                    continue;
                out.atomics.push_back(a);
            }
        if (!r.ok)
        {
            err = "file cut off";
            return false;
        }
        return true;
    }

    std::string dffPlatform(const uint8_t *data, size_t size)
    {
        Clump c;
        std::string err;
        const size_t at = clumpStart(data, size);
        if (at >= size)
            return {};
        data += at;
        size -= at;
        // cheap: the first geometry's native flag
        Reader r{data, size};
        if (size >= 24 && r.u32(12) == kStruct && 24ull + r.u32(16) > size && 24ull + (r.u32(16) & 0xFFFFu) <= size)
        {
            std::vector<uint8_t> fixed(data, data + size); // a "protected" clump struct size
            const uint32_t real = r.u32(16) & 0xFFFFu;
            std::memcpy(fixed.data() + 16, &real, 4);
            Reader f{fixed.data(), fixed.size()};
            const auto cs = children(f, 12, std::min<size_t>(fixed.size(), 12ull + f.u32(4)));
            if (const Chunk *gl = first(cs, kGeometryList))
                for (const auto &g : children(f, gl->body, std::min<size_t>(gl->end, fixed.size())))
                    if (g.type == kGeometry)
                    {
                        const auto gs = children(f, g.body, std::min<size_t>(g.end, fixed.size()));
                        if (const Chunk *st = first(gs, kStruct))
                            return (f.u32(st->body) & 0x01000000u) ? "PS2" : "PC";
                    }
            return "PC";
        }
        const auto cs = children(r, 12, std::min<size_t>(size, 12ull + r.u32(4)));
        if (const Chunk *gl = first(cs, kGeometryList))
            for (const auto &g : children(r, gl->body, gl->end))
                if (g.type == kGeometry)
                {
                    const auto gs = children(r, g.body, g.end);
                    if (const Chunk *st = first(gs, kStruct))
                        return (r.u32(st->body) & 0x01000000u) ? "PS2" : "PC";
                }
        return {};
    }

    std::string txdPlatform(const uint8_t *data, size_t size)
    {
        Reader r{data, size};
        if (size < 12 || r.u32(0) != kTexDictionary)
            return {};
        const auto cs = txdChildren(r, size);
        for (const auto &c : cs)
            if (c.type == kTextureNative && c.size >= 16)
            {
                const uint32_t p = r.u32(c.body + 12);
                if (p == 0x00325350u)
                    return "PS2";
                if (p == 8 || p == 9)
                    return "PC";
                return "other";
            }
        return {};
    }

    namespace
    {
        // dup-ok: packs an RGBA colour for RenderWare data; theme.cpp's rgba is the UI colour
        inline uint32_t rgba(uint32_t r, uint32_t g, uint32_t b, uint32_t a) { return r | (g << 8) | (b << 16) | (a << 24); }

        void decodeColorBlock(const uint8_t *b, uint32_t out[16], bool dxt1)
        {
            uint16_t c0, c1;
            std::memcpy(&c0, b, 2);
            std::memcpy(&c1, b + 2, 2);
            uint32_t pal[4][4];
            auto ex = [](uint16_t c, uint32_t *o) {
                o[0] = ((c >> 11) & 31) * 255 / 31;
                o[1] = ((c >> 5) & 63) * 255 / 63;
                o[2] = (c & 31) * 255 / 31;
                o[3] = 255;
            };
            ex(c0, pal[0]);
            ex(c1, pal[1]);
            if (!dxt1 || c0 > c1)
            {
                for (int i = 0; i < 3; ++i)
                {
                    pal[2][i] = (2 * pal[0][i] + pal[1][i]) / 3;
                    pal[3][i] = (pal[0][i] + 2 * pal[1][i]) / 3;
                }
                pal[2][3] = pal[3][3] = 255;
            }
            else
            {
                for (int i = 0; i < 3; ++i)
                {
                    pal[2][i] = (pal[0][i] + pal[1][i]) / 2;
                    pal[3][i] = 0;
                }
                pal[2][3] = 255;
                pal[3][3] = 0; // DXT1 1-bit alpha
            }
            uint32_t bits;
            std::memcpy(&bits, b + 4, 4);
            for (int i = 0; i < 16; ++i)
            {
                const uint32_t *p = pal[(bits >> (2 * i)) & 3];
                out[i] = rgba(p[0], p[1], p[2], p[3]);
            }
        }
    }

    void decodeDxt(const uint8_t *src, size_t srcBytes, uint32_t w, uint32_t h, int dxt, std::vector<uint32_t> &out)
    {
        out.assign(size_t(w) * h, 0xFFFF00FFu);
        const uint32_t bw = (w + 3) / 4, bh = (h + 3) / 4;
        const size_t blockBytes = dxt == 1 ? 8 : 16;
        for (uint32_t by = 0; by < bh; ++by)
            for (uint32_t bx = 0; bx < bw; ++bx)
            {
                const size_t o = (size_t(by) * bw + bx) * blockBytes;
                if (o + blockBytes > srcBytes)
                    return;
                const uint8_t *b = src + o;
                uint32_t px[16];
                decodeColorBlock(dxt == 1 ? b : b + 8, px, dxt == 1);
                if (dxt == 3)
                {
                    for (int i = 0; i < 16; ++i)
                    {
                        const uint32_t a4 = (b[i / 2] >> ((i & 1) * 4)) & 15u;
                        px[i] = (px[i] & 0x00FFFFFFu) | ((a4 * 17u) << 24);
                    }
                }
                else if (dxt == 5)
                {
                    const uint32_t a0 = b[0], a1 = b[1];
                    uint32_t ap[8];
                    ap[0] = a0;
                    ap[1] = a1;
                    if (a0 > a1)
                        for (int i = 1; i < 7; ++i)
                            ap[i + 1] = ((7 - i) * a0 + i * a1) / 7;
                    else
                    {
                        for (int i = 1; i < 5; ++i)
                            ap[i + 1] = ((5 - i) * a0 + i * a1) / 5;
                        ap[6] = 0;
                        ap[7] = 255;
                    }
                    uint64_t bits = 0;
                    for (int i = 0; i < 6; ++i)
                        bits |= uint64_t(b[2 + i]) << (8 * i);
                    for (int i = 0; i < 16; ++i)
                        px[i] = (px[i] & 0x00FFFFFFu) | (ap[(bits >> (3 * i)) & 7] << 24);
                }
                for (int y = 0; y < 4; ++y)
                    for (int x = 0; x < 4; ++x)
                    {
                        const uint32_t X = bx * 4 + x, Y = by * 4 + y;
                        if (X < w && Y < h)
                            out[size_t(Y) * w + X] = px[y * 4 + x];
                    }
            }
    }

    bool listTxdNames(const uint8_t *data, size_t size, std::vector<std::string> &out)
    {
        out.clear();
        Reader r{data, size};
        if (size < 12 || r.u32(0) != kTexDictionary)
            return false;
        const auto cs = txdChildren(r, size);
        if (!r.ok)
            return false;
        for (const auto &c : cs)
        {
            if (c.type != kTextureNative)
                continue;
            Reader rt = r; // (a texture whose extension runs past its chunk - some tools' files - does not end the dictionary)
            const auto tcs = children(rt, c.body, c.end);
            const Chunk *st = first(tcs, kStruct);
            if (st && st->size >= 40)
                out.push_back(lower(cstr(r.d + st->body + 8, 32)));
        }
        return true;
    }

    bool parseTxd(const uint8_t *data, size_t size, std::vector<Texture> &out, std::string &err, std::vector<std::string> *skipped,
                  const std::unordered_set<std::string> *only)
    {
        out.clear();
        Reader r{data, size};
        if (size < 12 || r.u32(0) != kTexDictionary)
        {
            err = "not a RenderWare texture dictionary";
            return false;
        }
        const auto cs = txdChildren(r, size);
        if (!r.ok)
        {
            err = "chunk sizes out of range";
            return false;
        }
        for (const auto &c : cs)
        {
            if (c.type != kTextureNative)
                continue;
            Reader rt = r; // (a texture whose extension runs past its chunk - some tools' files - does not end the dictionary)
            const auto tcs = children(rt, c.body, c.end);
            const Chunk *st = first(tcs, kStruct);
            if (!st || st->size < 88)
                continue;
            const size_t p = st->body;
            const uint32_t platform = r.u32(p);
            Texture t;
            t.filter = r.u8(p + 4);
            const uint8_t addr = r.u8(p + 5);
            t.addressU = addr & 15u;
            t.addressV = (addr >> 4) & 15u;
            t.name = lower(cstr(r.d + p + 8, 32));
            t.mask = lower(cstr(r.d + p + 40, 32));
            if (only && !only->count(t.name)) // [sa] reload of single textures: the rest of the dictionary is not decoded
                continue;
            if (platform != 8 && platform != 9)
            {
                if (skipped) skipped->push_back(t.name + " (platform " + std::to_string(platform) + ")");
                continue;
            }
            const uint32_t rasterFormat = r.u32(p + 72);
            const uint32_t d3d = r.u32(p + 76); // D3D9: format; D3D8: hasAlpha
            const uint32_t w = r.u16(p + 80), h = r.u16(p + 82);
            const uint32_t depth = r.u8(p + 84), levels = r.u8(p + 85);
            const uint8_t flags = r.u8(p + 87); // D3D9: bit 3 compressed; D3D8: the DXT number
            (void)levels;
            // (16-bit sides; a size its data cannot fill is damage: half a byte a pixel is the least a format has)
            if (w == 0 || h == 0 || (std::max(w, h) > 4096 && uint64_t(w) * h > 2ull * st->size))
            {
                if (skipped) skipped->push_back(t.name + " (size)");
                continue;
            }
            t.width = w;
            t.height = h;
            size_t q = p + 88;
            int dxt = 0;
            if (platform == 9 && (flags & 8u))
                dxt = d3d == 0x31545844u ? 1 : d3d == 0x33545844u ? 3 : d3d == 0x35545844u ? 5 : d3d == 0x32545844u ? 3 : d3d == 0x34545844u ? 5 : -1;
            else if (platform == 8 && flags)
                dxt = flags == 1 ? 1 : flags == 3 ? 3 : flags == 5 ? 5 : -1;
            if (dxt < 0)
            {
                if (skipped) skipped->push_back(t.name + " (compression)");
                continue;
            }
            const uint32_t fmt = rasterFormat & 0x0F00u;
            const bool pal8 = (rasterFormat & 0x2000u) != 0, pal4 = (rasterFormat & 0x4000u) != 0;
            std::vector<uint32_t> palette;
            if (pal8 || pal4)
            {
                const uint32_t n = pal8 ? 256 : 32; // a 4-bit palette is stored with 32 entries in SA's files
                const uint32_t stored = pal8 ? 256 : (platform == 9 ? 32 : 16);
                (void)n;
                if (!r.has(q, size_t(stored) * 4)) { err = t.name + ": palette cut off"; return false; }
                palette.resize(stored);
                for (uint32_t i = 0; i < stored; ++i)
                    palette[i] = r.u32(q + i * 4); // R G B A bytes
                q += size_t(stored) * 4;
            }
            const uint32_t dataSize = r.u32(q);
            q += 4;
            if (!r.has(q, dataSize)) { err = t.name + ": pixels cut off"; return false; }
            const uint8_t *src = r.d + q;
            t.rgba.assign(size_t(w) * h, 0);
            bool ok = true;
            if (dxt > 0)
            {
                decodeDxt(src, dataSize, w, h, dxt, t.rgba);
                t.format = "DXT" + std::to_string(dxt);
            }
            else if (pal8 || pal4)
            {
                t.format = pal8 ? "PAL8" : "PAL4";
                for (uint32_t i = 0; i < w * h; ++i)
                {
                    uint32_t idx;
                    if (pal8)
                        idx = i < dataSize ? src[i] : 0;
                    else
                        idx = (i / 2) < dataSize ? ((src[i / 2] >> ((i & 1) * 4)) & 15u) : 0;
                    t.rgba[i] = idx < palette.size() ? palette[idx] : 0;
                }
            }
            else
            {
                uint32_t bpp = depth ? depth : 32;
                // [sa] TRACTOR: some tools write X8R8G8B8 (D3D 22) rasters with depth 24 but 4 bytes a texel (171 textures
                // of one car pack); read 3 bytes a texel they came out as rainbow stripes. A 24-bit raster whose data
                // holds 4 bytes a texel is read as 32-bit (as the game does: D3D reads by format, not depth).
                // SA_TXD_DEPTH24=0: the depth as written (old)
                static const bool depth24Fix = sa_env::defaultOn("SA_TXD_DEPTH24");
                if (depth24Fix && bpp == 24 && fmt == 0x0600 && size_t(w) * 4 * h <= dataSize)
                    bpp = 32;
                const size_t pitch = dataSize / h;
                auto px = [&](uint32_t x, uint32_t y) -> const uint8_t * { return src + size_t(y) * pitch + size_t(x) * (bpp / 8); };
                if (size_t(w) * (bpp / 8) * h > dataSize || bpp % 8)
                    ok = false;
                for (uint32_t y = 0; ok && y < h; ++y)
                    for (uint32_t x = 0; x < w; ++x)
                    {
                        const uint8_t *s = px(x, y);
                        uint32_t v = 0;
                        if (fmt == 0x0500 && bpp == 32) // 8888, stored B G R A
                            v = rgba(s[2], s[1], s[0], s[3]);
                        else if ((fmt == 0x0600 || fmt == 0x0500) && bpp == 32) // 888 as X8R8G8B8
                            v = rgba(s[2], s[1], s[0], 255);
                        else if (fmt == 0x0600 && bpp == 24)
                            v = rgba(s[2], s[1], s[0], 255);
                        else if (bpp == 16)
                        {
                            const uint32_t c = uint32_t(s[0]) | (uint32_t(s[1]) << 8);
                            if (fmt == 0x0200) // 565
                                v = rgba(((c >> 11) & 31) * 255 / 31, ((c >> 5) & 63) * 255 / 63, (c & 31) * 255 / 31, 255);
                            else if (fmt == 0x0100) // 1555
                                v = rgba(((c >> 10) & 31) * 255 / 31, ((c >> 5) & 31) * 255 / 31, (c & 31) * 255 / 31, (c & 0x8000) ? 255 : 0);
                            else if (fmt == 0x0A00) // 555
                                v = rgba(((c >> 10) & 31) * 255 / 31, ((c >> 5) & 31) * 255 / 31, (c & 31) * 255 / 31, 255);
                            else if (fmt == 0x0300) // 4444
                                v = rgba(((c >> 8) & 15) * 17, ((c >> 4) & 15) * 17, (c & 15) * 17, ((c >> 12) & 15) * 17);
                            else
                                ok = false;
                        }
                        else if (bpp == 8 && fmt == 0x0400) // LUM8
                            v = rgba(s[0], s[0], s[0], 255);
                        else
                            ok = false;
                        t.rgba[size_t(y) * w + x] = v;
                    }
                char f[16];
                std::snprintf(f, sizeof(f), "%04X/%u", fmt, bpp);
                t.format = f;
            }
            if (!ok)
            {
                if (skipped) skipped->push_back(t.name + " (format " + t.format + ")");
                continue;
            }
            for (uint32_t v : t.rgba)
                if ((v >> 24) != 255u)
                {
                    t.hasAlpha = true;
                    break;
                }
            out.push_back(std::move(t));
        }
        return true;
    }
}
