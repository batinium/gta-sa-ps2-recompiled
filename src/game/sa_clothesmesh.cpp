// [sa] CJ's clothing shapes from a PC player.img: see sa_clothesmesh.h.
#include "game/sa_clothesmesh.h"
#include "core/rw/rwpc.h"
#include "util/bytes.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace sa::clothes
{
    namespace pc = core::rw::pc;
    using sa_util::le32;
    using sa_util::putLe16;
    using sa_util::putLe32;
    using sa_util::putLeF32;
    using Bytes = std::vector<uint8_t>;
    namespace
    {
        enum : uint32_t { kStruct = 1, kExtension = 3, kCamera = 5, kMaterialList = 8, kFrameList = 0xE, kGeometry = 0xF, kClump = 0x10,
                          kLight = 0x12, kAtomic = 0x14, kGeometryList = 0x1A, kUvAnims = 0x2B, kSkin = 0x116, kBinMesh = 0x50E, kNightColours = 0x253F2F9 };
        constexpr uint32_t kVersion = 0x1803FFFFu; // of every file in the disc's PLAYER.IMG
        constexpr uint32_t kMostBones = 64;        // of a piece: the size of the game's bone table

        struct Part // a chunk inside a file
        {
            uint32_t type = 0;
            size_t at = 0, body = 0, end = 0;
        };
        bool partAt(const Bytes &d, size_t at, size_t end, Part &p)
        {
            if (at + 12 > end)
                return false;
            const size_t size = le32(&d[at + 4]);
            p = {le32(&d[at]), at, at + 12, at + 12 + size};
            return size <= end - at - 12;
        }
        bool findPart(const Bytes &d, const Part &in, uint32_t type, Part &p)
        {
            for (size_t o = in.body; partAt(d, o, in.end, p); o = p.end)
                if (p.type == type)
                    return true;
            return false;
        }

        // The disc's shirt.dff, and what was made from it: a "no night colours" chunk (a zero, 4 bytes) with the size of a full list, counted
        // in all chunks around it, past the end of the file at last. The game reads the zero and goes on behind it. Puts the sizes of
        // the clump at `at` right
        void repairSizes(Bytes &d, size_t at)
        {
            const auto find = [&](size_t from, uint32_t type) -> size_t { // 0: none
                for (size_t o = from; o + 16 <= d.size(); o += 12 + size_t(le32(&d[o + 4])))
                    if (le32(&d[o]) == type)
                        return o;
                return 0;
            };
            const size_t list = find(at + 12, kGeometryList), geometry = list ? find(list + 12, kGeometry) : 0;
            const size_t ext = geometry ? find(geometry + 12, kExtension) : 0, night = ext ? find(ext + 12, kNightColours) : 0;
            if (!night || le32(&d[night + 4]) <= 4 || le32(&d[night + 12]) != 0)
                return;
            const uint32_t extra = le32(&d[night + 4]) - 4;
            for (const size_t o : {list, geometry, ext, night})
                if (const uint32_t size = le32(&d[o + 4]); size > extra)
                {
                    const uint32_t less = size - extra;
                    std::memcpy(&d[o + 4], &less, 4);
                }
        }

        // The clumps of a file, each as a file of its own. A clump ends behind its extension, whatever its size field says: the game
        // reads it that way, and files carry wrong sizes
        std::vector<Bytes> splitClumps(Bytes d)
        {
            std::vector<Bytes> out;
            for (size_t o = 0; o + 12 <= d.size() && out.size() < 16;)
            {
                const uint32_t type = le32(&d[o]);
                Part p;
                if (type == kUvAnims && partAt(d, o, d.size(), p))
                {
                    o = p.end;
                    continue;
                }
                if (type != kClump)
                    break;
                repairSizes(d, o);
                size_t end = std::min(d.size(), o + 12 + size_t(le32(&d[o + 4])));
                for (size_t c = o + 12; partAt(d, c, d.size(), p); c = p.end)
                {
                    if (p.type == kExtension)
                    {
                        end = p.end;
                        break;
                    }
                    if (p.type != kStruct && p.type != kFrameList && p.type != kGeometryList && p.type != kAtomic && p.type != kLight && p.type != kCamera)
                        break;
                }
                Bytes one(d.begin() + std::ptrdiff_t(o), d.begin() + std::ptrdiff_t(end));
                const uint32_t size = uint32_t(one.size() - 12);
                std::memcpy(&one[4], &size, 4);
                out.push_back(std::move(one));
                o = end;
            }
            return out;
        }

        size_t openChunk(Bytes &out, uint32_t type)
        {
            putLe32(out, type);
            putLe32(out, 0);
            putLe32(out, kVersion);
            return out.size();
        }
        void closeChunk(Bytes &out, size_t body)
        {
            const uint32_t size = uint32_t(out.size() - body);
            std::memcpy(&out[body - 8], &size, 4);
        }
        void copyPart(Bytes &out, const Bytes &from, const Part &p) { out.insert(out.end(), from.begin() + std::ptrdiff_t(p.at), from.begin() + std::ptrdiff_t(p.end)); }

        struct Shape // one build of the PC piece, its bones as nodes of the disc piece's skeleton
        {
            std::string name;
            const pc::Geometry *g = nullptr;
            std::vector<uint8_t> bones; // 4 per vertex
            std::vector<float> weights;
        };

        // The atomic's geometry with bone weights the game can use; empty `why`: good
        std::string shapeOf(const pc::Clump &c, const pc::Atomic &a, const std::vector<int> &nodes, Shape &s)
        {
            if (a.geometry < 0 || size_t(a.geometry) >= c.geometries.size() || a.frame < 0 || size_t(a.frame) >= c.frames.size())
                return "a shape without geometry";
            const pc::Geometry &g = c.geometries[size_t(a.geometry)];
            s.g = &g;
            s.name = c.frames[size_t(a.frame)].name;
            if (g.native)
                return "not a PC model";
            if (!g.numVertices || g.numVertices > 0xFFFFu || g.triangles.empty())
                return "no usable triangles";
            if (g.normals.size() != size_t(g.numVertices) * 3)
                return "no normals";
            for (const float x : g.positions)
                if (!std::isfinite(x) || std::fabs(x) > 10.0f)
                    return "vertices far off the body";
            const pc::Skin &k = g.skin;
            if (!g.skinned || !k.numBones || k.weights.size() != size_t(g.numVertices) * 4)
                return "no bone weights";
            if (c.hanimNodes.size() != k.numBones)
                return "its bones and its skeleton do not match";
            // PC bone -> node of the disc piece: by HAnim id, a bone it lacks (a jaw, a finger) by its nearest parent that it has
            std::vector<int> to(k.numBones, -1);
            for (uint32_t b = 0; b < k.numBones; ++b)
            {
                int frame = -1;
                for (size_t f = 0; f < c.frames.size(); ++f)
                    if (c.frames[f].hanimId == c.hanimNodes[b])
                        frame = int(f);
                int id = c.hanimNodes[b];
                while (true)
                {
                    if (const auto n = std::find(nodes.begin(), nodes.end(), id); n != nodes.end())
                    {
                        to[b] = int(n - nodes.begin());
                        break;
                    }
                    if (frame < 0 || (frame = c.frames[size_t(frame)].parent) < 0)
                        break;
                    id = c.frames[size_t(frame)].hanimId;
                }
            }
            s.bones.assign(size_t(g.numVertices) * 4, 0);
            s.weights.assign(size_t(g.numVertices) * 4, 0.0f);
            for (size_t v = 0; v < g.numVertices; ++v)
            {
                float sum = 0.0f;
                for (size_t i = v * 4; i < v * 4 + 4; ++i)
                {
                    const float w = k.weights[i];
                    if (!(w > 0.0f) || !std::isfinite(w))
                        continue;
                    if (to[k.indices[i]] < 0)
                        return "a bone CJ does not have";
                    s.bones[i] = uint8_t(to[k.indices[i]]);
                    s.weights[i] = w;
                    sum += w;
                }
                if (!(sum > 0.0f))
                    return "vertices without a bone";
                for (size_t i = v * 4; i < v * 4 + 4; ++i)
                    s.weights[i] /= sum;
            }
            return {};
        }

        // `disc` (one clump of the disc's piece) with the shape's geometry. false: the disc's piece is not as known
        // `triangles` false: the game reads the triangles of the normal shape only; the others carry one, to stay small
        bool writeClump(const Bytes &disc, const Shape &s, bool triangles, Bytes &out)
        {
            Part clump, clumpStruct, frames, list, listStruct, geometry, geoStruct, materials, geoExt, skin, atomic, ext;
            if (!partAt(disc, 0, disc.size(), clump) || !findPart(disc, clump, kStruct, clumpStruct) || !findPart(disc, clump, kFrameList, frames) ||
                !findPart(disc, clump, kGeometryList, list) || !findPart(disc, clump, kAtomic, atomic) || !findPart(disc, clump, kExtension, ext) ||
                !findPart(disc, list, kStruct, listStruct) || !findPart(disc, list, kGeometry, geometry) || !findPart(disc, geometry, kStruct, geoStruct) ||
                !findPart(disc, geometry, kMaterialList, materials) || !findPart(disc, geometry, kExtension, geoExt) || !findPart(disc, geoExt, kSkin, skin))
                return false;
            if (geoStruct.end - geoStruct.body < 16 || skin.end - skin.body < 4 || listStruct.end - listStruct.body != 4 || le32(&disc[listStruct.body]) != 1u)
                return false;
            const uint32_t flags = le32(&disc[geoStruct.body]);
            const size_t discVertices = le32(&disc[geoStruct.body + 8]);
            if ((flags & 0xFFFF00BEu) != 0x00010036u) // one set of texture coordinates, normals, lit, no colours, not native (0x40: tinted by the material)
                return false;
            const uint32_t bones = disc[skin.body], used = disc[skin.body + 1];
            const size_t rest = skin.body + 4 + used + discVertices * 20;
            if (!bones || bones > kMostBones || rest + size_t(bones) * 64 > skin.end)
                return false;

            const pc::Geometry &g = *s.g;
            const size_t nv = g.numVertices;
            std::vector<pc::Geometry::Tri> tris;
            for (const pc::Geometry::Tri &t : g.triangles)
                if (t.v[0] < nv && t.v[1] < nv && t.v[2] < nv && (triangles || tris.empty()))
                    tris.push_back(t);
            if (tris.empty())
                return false;

            const size_t c = openChunk(out, kClump);
            copyPart(out, disc, clumpStruct);
            copyPart(out, disc, frames);
            const size_t l = openChunk(out, kGeometryList);
            copyPart(out, disc, listStruct);
            const size_t geo = openChunk(out, kGeometry);
            {
                const size_t b = openChunk(out, kStruct);
                putLe32(out, flags);
                putLe32(out, uint32_t(tris.size()));
                putLe32(out, uint32_t(nv));
                putLe32(out, 1); // morph targets
                const bool uv = g.uv[0].size() == nv * 2;
                for (size_t i = 0; i < nv * 2; ++i)
                    putLeF32(out, uv && std::isfinite(g.uv[0][i]) ? g.uv[0][i] : 0.0f);
                for (const pc::Geometry::Tri &t : tris)
                {
                    putLe16(out, t.v[1]), putLe16(out, t.v[0]);
                    putLe16(out, 0), putLe16(out, t.v[2]); // material 0: the game gives the piece its slot's texture
                }
                float mid[3], radius = 0.0f;
                for (int k = 0; k < 3; ++k)
                {
                    float lo = g.positions[size_t(k)], hi = lo;
                    for (size_t v = 0; v < nv; ++v)
                        lo = std::min(lo, g.positions[v * 3 + size_t(k)]), hi = std::max(hi, g.positions[v * 3 + size_t(k)]);
                    mid[k] = (lo + hi) * 0.5f;
                }
                for (size_t v = 0; v < nv; ++v)
                    radius = std::max(radius, std::hypot(g.positions[v * 3] - mid[0], g.positions[v * 3 + 1] - mid[1], g.positions[v * 3 + 2] - mid[2]));
                for (const float x : {mid[0], mid[1], mid[2], radius})
                    putLeF32(out, x);
                putLe32(out, 1), putLe32(out, 1); // has positions, normals
                for (const float x : g.positions)
                    putLeF32(out, x);
                for (const float x : g.normals)
                    putLeF32(out, std::isfinite(x) ? x : 0.0f);
                closeChunk(out, b);
            }
            copyPart(out, disc, materials);
            {
                const size_t e = openChunk(out, kExtension);
                size_t b = openChunk(out, kBinMesh); // one triangle: the game sorts the joined model's triangles itself
                putLe32(out, 0), putLe32(out, 1), putLe32(out, 3);
                putLe32(out, 3), putLe32(out, 0);
                for (const uint16_t v : tris[0].v)
                    putLe32(out, v);
                closeChunk(out, b);
                b = openChunk(out, kSkin);
                bool have[kMostBones] = {};
                uint32_t most = 1;
                for (size_t v = 0; v < nv; ++v)
                {
                    uint32_t n = 0;
                    for (size_t i = v * 4; i < v * 4 + 4; ++i)
                        if (s.weights[i] > 0.0f)
                            ++n, have[s.bones[i]] = true;
                    most = std::max(most, n);
                }
                out.push_back(uint8_t(bones));
                out.push_back(uint8_t(std::count(have, have + kMostBones, true)));
                out.push_back(uint8_t(most));
                out.push_back(0);
                for (uint32_t i = 0; i < kMostBones; ++i)
                    if (have[i])
                        out.push_back(uint8_t(i));
                out.insert(out.end(), s.bones.begin(), s.bones.end());
                for (const float w : s.weights)
                    putLeF32(out, w);
                out.insert(out.end(), disc.begin() + std::ptrdiff_t(rest), disc.begin() + std::ptrdiff_t(rest + size_t(bones) * 64));
                for (int i = 0; i < 3; ++i)
                    putLe32(out, 0); // not split for a bone limit
                closeChunk(out, b);
                closeChunk(out, e);
            }
            closeChunk(out, geo);
            closeChunk(out, l);
            copyPart(out, disc, atomic);
            copyPart(out, disc, ext);
            closeChunk(out, c);
            return true;
        }
    }

    bool convertPiece(const std::vector<uint8_t> &disc, const std::vector<uint8_t> &pcFile, size_t most, std::vector<uint8_t> &out, std::string &note)
    {
        out.clear();
        const auto fail = [&](std::string why) {
            out.clear();
            note = std::move(why);
            return false;
        };
        // the disc's piece: three clumps, each one shape on the same skeleton
        const std::vector<Bytes> pieces = splitClumps(disc);
        std::vector<pc::Clump> discs(pieces.size());
        std::string err;
        for (size_t i = 0; i < pieces.size(); ++i)
            if (!pc::parseDff(pieces[i].data(), pieces[i].size(), discs[i], err) || discs[i].atomics.size() != 1 || discs[i].atomics[0].frame < 0 ||
                size_t(discs[i].atomics[0].frame) >= discs[i].frames.size() || discs[i].hanimNodes.empty() || discs[i].hanimNodes.size() > kMostBones)
                return fail("the disc's piece is not as expected");
        if (discs.size() != 3)
            return fail("the disc's piece has not three shapes");

        const std::vector<Bytes> files = splitClumps(pcFile);
        std::vector<pc::Clump> clumps(files.size()); // the shapes point into it
        std::vector<Shape> shapes;
        std::string why;
        for (size_t i = 0; i < files.size(); ++i)
        {
            if (!pc::parseDff(files[i].data(), files[i].size(), clumps[i], err))
            {
                why = why.empty() ? err : why;
                continue;
            }
            for (const pc::Atomic &a : clumps[i].atomics)
            {
                Shape s;
                if (const std::string bad = shapeOf(clumps[i], a, discs[0].hanimNodes, s); bad.empty())
                    shapes.push_back(std::move(s));
                else if (why.empty())
                    why = bad;
            }
        }
        if (shapes.empty())
            return fail(why.empty() ? "not a readable PC model" : why);
        const auto named = [&](const std::string &name) -> const Shape * {
            for (const Shape &s : shapes)
                if (s.name == name)
                    return &s;
            return nullptr;
        };
        const Shape *normal = named("normal");
        if (!normal)
            normal = &shapes.front();
        const Shape *use[3];
        bool all = true;
        for (size_t i = 0; i < 3; ++i)
        {
            if (discs[i].hanimNodes != discs[0].hanimNodes)
                return fail("the disc's piece has more than one skeleton");
            use[i] = named(discs[i].frames[size_t(discs[i].atomics[0].frame)].name);
            all = all && use[i] && use[i]->g->numVertices == normal->g->numVertices;
        }
        for (size_t i = 0; i < 3; ++i)
        {
            const std::string &name = discs[i].frames[size_t(discs[i].atomics[0].frame)].name;
            if (!writeClump(pieces[i], all ? *use[i] : *normal, name == "normal", out))
                return fail("the disc's piece is not as expected");
        }
        if (out.size() > most)
            return fail("too big for the game: " + std::to_string((out.size() + 1023) / 1024) + " KB, it can stream " + std::to_string(most / 1024) + " KB");
        note = std::to_string(normal->g->numVertices) + " vertices" + (all ? "" : ", one shape for thin, fat and muscular");
        return true;
    }
}
