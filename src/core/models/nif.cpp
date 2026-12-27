// See nif.h.
#include "nif.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>

namespace core::nif
{
    namespace
    {
        constexpr char kStart[] = "Gamebryo File Format, Version 20.3.0.9\n";
        constexpr uint32_t kMostBlocks = 200000, kMostTexts = 200000;

        class Reader
        {
          public:
            Reader(const uint8_t *data, size_t size) : m_data(data), m_size(size) {}
            size_t at = 0;
            bool ok = true, big = false;

            uint32_t u(size_t bytes = 4)
            {
                if (!ok || bytes > 4 || at + bytes > m_size)
                    return ok = false, 0u;
                uint32_t v = 0;
                for (size_t i = 0; i < bytes; ++i)
                    v |= uint32_t{m_data[at + (big ? bytes - 1 - i : i)]} << (8 * i);
                at += bytes;
                return v;
            }
            int32_t ref() { return static_cast<int32_t>(u()); }
            float f()
            {
                const uint32_t v = u();
                float out;
                std::memcpy(&out, &v, sizeof(out));
                return out;
            }
            std::string text()
            {
                const uint32_t n = u();
                if (!ok || n > 4096 || at + n > m_size)
                    return ok = false, std::string();
                std::string s(reinterpret_cast<const char *>(m_data + at), n);
                at += n;
                return s;
            }
            void skip(size_t n) { at += n, ok = ok && at <= m_size; }

          private:
            const uint8_t *m_data;
            size_t m_size;
        };

        struct Transform
        {
            float r[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1}; // rows; a point p goes to r * p * s + t
            float t[3] = {0, 0, 0};
            float s = 1.0f;

            void apply(const float *p, float *out) const
            {
                for (int i = 0; i < 3; ++i)
                    out[i] = (r[i * 3] * p[0] + r[i * 3 + 1] * p[1] + r[i * 3 + 2] * p[2]) * s + t[i];
            }
            // this after `inner`: a point goes through inner first
            Transform after(const Transform &inner) const
            {
                Transform o;
                for (int i = 0; i < 3; ++i)
                    for (int j = 0; j < 3; ++j)
                        o.r[i * 3 + j] = r[i * 3] * inner.r[j] + r[i * 3 + 1] * inner.r[3 + j] + r[i * 3 + 2] * inner.r[6 + j];
                o.s = s * inner.s;
                apply(inner.t, o.t);
                return o;
            }
        };

        struct Block
        {
            std::string kind;
            size_t at = 0, size = 0;
            // read for the kinds this file needs
            std::string name;
            uint32_t flags = 0;
            Transform local;
            std::vector<int32_t> properties, children;
            int32_t data = -1, skin = -1;
            // NiSourceTexture
            std::string file;
            bool external = false;
            int32_t pixels = -1;
            // NiTexturingProperty
            int32_t base = -1;
            // NiAlphaProperty
            uint32_t alphaFlags = 0;
            uint8_t threshold = 0;
        };

        uint32_t nifColour(float r, float g, float b, float a)
        {
            const auto byte = [](float v) { return static_cast<uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
            return byte(r) | byte(g) << 8 | byte(b) << 16 | byte(a) << 24;
        }

        // NiTriShapeData / NiTriStripsData into `mesh` (positions still in the shape's space)
        bool readData(Reader &r, const Block &b, Mesh &mesh)
        {
            r.at = b.at;
            r.u();                         // group
            const uint32_t count = r.u(2); // vertices
            r.u(1), r.u(1);                // keep and compress flags
            const bool hasPositions = r.u(1) != 0;
            for (uint32_t i = 0; hasPositions && i < count * 3u && r.ok; ++i)
                mesh.positions.push_back(r.f());
            const uint32_t dataFlags = r.u(2);
            if (r.u(1)) // normals
                r.skip(size_t{count} * 12u * ((dataFlags & 4096u) ? 3u : 1u));
            r.skip(16); // centre, radius
            if (r.u(1))
                for (uint32_t i = 0; i < count && r.ok; ++i)
                {
                    const float c0 = r.f(), c1 = r.f(), c2 = r.f(), c3 = r.f();
                    mesh.colours.push_back(nifColour(c0, c1, c2, c3));
                }
            const uint32_t uvSets = dataFlags & 63u;
            for (uint32_t set = 0; set < uvSets && r.ok; ++set)
                for (uint32_t i = 0; i < count * 2u && r.ok; ++i)
                {
                    const float v = r.f();
                    if (set == 0)
                        // some files have "not a number" here, or one in the billions (23 of the 5655 models of Bully's PC version, a
                        // post beside the hair salon in town): the graphics chip draws such a corner plain white
                        mesh.uvs.push_back(std::abs(v) < 1.0e4f ? v : 0.0f);
                }
            r.u(2);  // consistency
            r.ref(); // additional data
            const uint32_t triangles = r.u(2);
            if (b.kind == "NiTriShapeData")
            {
                r.u(); // points
                if (r.u(1))
                    for (uint32_t i = 0; i < triangles * 3u && r.ok; ++i)
                        mesh.triangles.push_back(r.u(2));
            }
            else
            {
                const uint32_t strips = r.u(2);
                std::vector<uint32_t> lengths(strips);
                for (uint32_t &l : lengths)
                    l = r.u(2);
                const bool hasPoints = r.u(1) != 0;
                for (uint32_t s = 0; hasPoints && s < strips && r.ok; ++s)
                {
                    std::vector<uint32_t> p(lengths[s]);
                    for (uint32_t &v : p)
                        v = r.u(2);
                    for (size_t i = 2; i < p.size(); ++i)
                    {
                        const uint32_t a = p[i - 2], c = p[i - 1], d = p[i];
                        if (a == c || c == d || a == d)
                            continue;
                        const bool odd = (i & 1u) != 0u;
                        mesh.triangles.insert(mesh.triangles.end(), {a, odd ? d : c, odd ? c : d});
                    }
                }
            }
            if (!r.ok || !hasPositions || mesh.positions.size() != size_t{count} * 3u)
                return false;
            if (mesh.uvs.size() != size_t{count} * 2u)
                mesh.uvs.assign(size_t{count} * 2u, 0.0f);
            if (mesh.colours.size() != count)
                mesh.colours.assign(count, 0xFFFFFFFFu);
            for (const uint32_t v : mesh.triangles)
                if (v >= count)
                    return false;
            return true;
        }
    }

    bool readModel(const uint8_t *data, size_t size, Model &out, std::string &why, Read how)
    {
        out = Model{};
        const size_t startSize = sizeof(kStart) - 1;
        if (size < startSize + 13 || std::memcmp(data, kStart, startSize) != 0)
            return why = "not a Gamebryo 20.3.0.9 file", false;
        Reader r(data, size);
        r.at = startSize + 4;
        r.big = r.u(1) == 0;
        if (r.u() != 0)
            return why = "a user version this reader does not know", false;
        const uint32_t count = r.u(), kinds = r.u(2);
        if (!r.ok || count > kMostBlocks)
            return why = "too many blocks", false;
        std::vector<std::string> kindNames;
        for (uint32_t i = 0; i < kinds && r.ok; ++i)
            kindNames.push_back(r.text());
        std::vector<Block> blocks(count);
        for (Block &b : blocks)
        {
            const uint32_t k = r.u(2) & 0x7FFFu;
            b.kind = k < kindNames.size() ? kindNames[k] : std::string();
        }
        for (Block &b : blocks)
            b.size = r.u();
        const uint32_t texts = r.u();
        r.u(); // the longest
        if (!r.ok || texts > kMostTexts)
            return why = "the text table does not fit", false;
        std::vector<std::string> text;
        for (uint32_t i = 0; i < texts && r.ok; ++i)
            text.push_back(r.text());
        r.skip(size_t{r.u()} * 4u); // groups
        for (Block &b : blocks)
            b.at = r.at, r.skip(b.size);
        if (!r.ok)
            return why = "the file ends inside its blocks", false;
        const auto textAt = [&](uint32_t i) { return i < text.size() ? text[i] : std::string(); };
        out.names = text;

        for (Block &b : blocks)
        {
            const bool node = b.kind == "NiNode", shape = b.kind == "NiTriShape" || b.kind == "NiTriStrips";
            const bool source = b.kind == "NiSourceTexture", texturing = b.kind == "NiTexturingProperty", alpha = b.kind == "NiAlphaProperty";
            if (!node && !shape && !source && !texturing && !alpha)
                continue;
            r.at = b.at;
            b.name = textAt(r.u());
            r.skip(size_t{r.u()} * 4u); // extra data
            r.ref();                    // controller
            if (node || shape)
            {
                b.flags = r.u(2);
                for (float &v : b.local.t)
                    v = r.f();
                for (float &v : b.local.r)
                    v = r.f();
                b.local.s = r.f();
                const uint32_t properties = r.u();
                for (uint32_t i = 0; i < properties && r.ok && i < 64; ++i)
                    b.properties.push_back(r.ref());
                r.ref(); // collision
                if (node)
                {
                    const uint32_t children = r.u();
                    for (uint32_t i = 0; i < children && r.ok && i < 100000; ++i)
                        b.children.push_back(r.ref());
                }
                else
                    b.data = r.ref(), b.skin = r.ref();
            }
            else if (source)
            {
                b.external = r.u(1) != 0;
                b.file = textAt(r.u());
                const int32_t link = r.ref();
                if (!b.external)
                    b.pixels = link;
            }
            else if (texturing)
            {
                r.u(2); // flags
                r.u();  // texture count
                if (r.u(1))
                    b.base = r.ref();
            }
            else
            {
                b.alphaFlags = r.u(2);
                b.threshold = static_cast<uint8_t>(r.u(1));
            }
            if (!r.ok)
                return why = "a " + b.kind + " block does not fit", false;
        }

        const auto valid = [&](int32_t i, const char *kind) { return i >= 0 && size_t(i) < blocks.size() && blocks[size_t(i)].kind == kind; };
        std::vector<bool> seen(blocks.size());
        // the file's root and the node below it carry where the model stood in its maker's scene: left out
        std::function<void(int32_t, const Transform &, int)> visit = [&](int32_t i, const Transform &above, int depth) {
            if (i < 0 || size_t(i) >= blocks.size() || seen[size_t(i)] || depth > 64)
                return;
            seen[size_t(i)] = true;
            const Block &b = blocks[size_t(i)];
            const Transform here = depth >= 2 ? above.after(b.local) : above;
            if ((b.flags & 1u) != 0u && (b.kind == "NiNode" || b.data >= 0))
            {
                ++out.hidden;
                return;
            }
            if (b.kind == "NiNode")
            {
                for (const int32_t c : b.children)
                    visit(c, here, depth + 1);
                return;
            }
            if (b.kind != "NiTriShape" && b.kind != "NiTriStrips")
                return;
            if (b.skin >= 0 && !how.skinned)
            {
                ++out.skinned;
                return;
            }
            Mesh mesh;
            mesh.name = b.name;
            mesh.skinned = b.skin >= 0;
            if (!(valid(b.data, "NiTriShapeData") || valid(b.data, "NiTriStripsData")) || !readData(r, blocks[size_t(b.data)], mesh))
            {
                ++out.unread;
                return;
            }
            for (const int32_t p : b.properties)
            {
                if (valid(p, "NiTexturingProperty") && valid(blocks[size_t(p)].base, "NiSourceTexture"))
                {
                    const Block &t = blocks[size_t(blocks[size_t(p)].base)];
                    mesh.texture = t.file;
                    mesh.textureBlock = blocks[size_t(p)].base;
                    mesh.embedded = !t.external && t.pixels >= 0;
                }
                else if (valid(p, "NiAlphaProperty"))
                {
                    const Block &a = blocks[size_t(p)];
                    mesh.blend = (a.alphaFlags & 1u) != 0u;
                    mesh.alphaTest = (a.alphaFlags & 0x200u) != 0u;
                    mesh.alphaRef = a.threshold;
                }
            }
            // a skinned mesh's vertices are in its skin's space; the bind pose puts them where the skin's root stands:
            // the inverse of NiSkinData's overall transform (rotation, translation, scale), not the shape's own
            Transform place = here;
            if (mesh.skinned)
            {
                if (!valid(b.skin, "NiSkinInstance"))
                {
                    ++out.unread;
                    return;
                }
                r.at = blocks[size_t(b.skin)].at;
                const int32_t skinData = r.ref();
                if (!valid(skinData, "NiSkinData"))
                {
                    ++out.unread;
                    return;
                }
                r.at = blocks[size_t(skinData)].at;
                Transform toSkin;
                for (float &v : toSkin.r)
                    v = r.f();
                for (float &v : toSkin.t)
                    v = r.f();
                toSkin.s = r.f();
                if (!r.ok || !(std::abs(toSkin.s) > 1e-6f))
                {
                    ++out.unread;
                    return;
                }
                // inverse: rotation transposed, 1 / scale, translation -(R^T t) / s
                Transform back;
                for (int row = 0; row < 3; ++row)
                    for (int col = 0; col < 3; ++col)
                        back.r[row * 3 + col] = toSkin.r[col * 3 + row];
                back.s = 1.0f / toSkin.s;
                const float minus[3] = {-toSkin.t[0], -toSkin.t[1], -toSkin.t[2]};
                Transform turnOnly = back;
                turnOnly.t[0] = turnOnly.t[1] = turnOnly.t[2] = 0.0f;
                turnOnly.apply(minus, back.t);
                place = back;
            }
            for (size_t v = 0; v + 2 < mesh.positions.size(); v += 3)
            {
                float p[3];
                place.apply(&mesh.positions[v], p);
                std::copy_n(p, 3, &mesh.positions[v]);
                out.radius = std::max(out.radius, std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]));
            }
            if (!mesh.triangles.empty())
                out.meshes.push_back(std::move(mesh));
        };
        visit(0, Transform{}, 0);
        if (out.meshes.empty() && !out.skinned)
            return why = "no meshes", false;
        return true;
    }
}
