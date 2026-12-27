// [sa] Console-format stand-ins of a mod's PC models, as bytes: the tag in a donor model's packets, the frames of an animated object,
// a new weapon's dictionary (sa_newids.h). No runtime and no game memory: tools/tests/standins_test.cpp builds it alone.
#include "game/sa_newids.h"
#include "core/rw/teximage.h"
#include "util/bytes.h"
#include "util/str.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <initializer_list>
#include <set>

namespace gtasa::newids
{
    namespace
    {
        using sa_util::le32;
        using sa_util::lower;
        using sa_util::putLe32;

        constexpr uint32_t kTagMask = (1u << 24) - 1u; // what a NOP VIF code has free

        // RenderWare chunks that hold others (clump, frame list, geometry list, geometry, extension, atomic, struct-less lists)
        // dup-ok: chunk types that hold chunks; moddraw's isTag happens to be the same shape over other numbers
        bool container(uint32_t type)
        {
            switch (type)
            {
            case 0x10: case 0x0E: case 0x1A: case 0x0F: case 0x03: case 0x14: case 0x08: case 0x07:
                return true;
            default:
                return false;
            }
        }
        bool findChunk(const std::vector<uint8_t> &d, size_t a, size_t b, uint32_t want, int depth)
        {
            while (a + 12 <= b && depth < 12)
            {
                const uint32_t t = le32(&d[a]), s = le32(&d[a + 4]);
                const size_t body = a + 12, end = std::min<size_t>(b, body + s);
                if (t == want)
                    return true;
                if (container(t) && findChunk(d, body, end, want, depth + 1))
                    return true;
                if (end <= a)
                    break;
                a = end;
            }
            return false;
        }
        size_t tagPackets(std::vector<uint8_t> &d, size_t a, size_t b, uint32_t tag, int depth)
        {
            size_t n = 0;
            while (a + 12 <= b && depth < 12)
            {
                const uint32_t t = le32(&d[a]), s = le32(&d[a + 4]);
                const size_t body = a + 12, end = std::min<size_t>(b, body + s);
                if (t == 0x510u && body + 16 <= end && le32(&d[body]) == 0x01u) // native data: struct, platform, then (size, flags, packet)*
                {
                    size_t q = body + 16;
                    while (q + 8 <= end)
                    {
                        const uint32_t sz = le32(&d[q]);
                        q += 8;
                        if (sz > end - q)
                            break;
                        // walk the packet's DMA tags (REF / CNT / RET, as the drawer's signature does): the first NOP VIF code
                        size_t at = q;
                        for (int k = 0; k < 8 && at + 16 <= q + sz; ++k)
                        {
                            const uint32_t lo = le32(&d[at]);
                            const uint32_t id = (lo >> 28) & 7u, qwc = lo & 0xFFFFu;
                            if (id != 3u && id != 1u && id != 6u)
                                break;
                            uint8_t *vif = &d[at + 8];
                            const uint32_t word = tag & kTagMask; // (little-endian hosts only)
                            if (le32(vif) == 0u) // NOP: the command byte stays 0, NUM / IMMEDIATE carry the tag
                            {
                                std::memcpy(vif, &word, 4);
                                ++n;
                                break;
                            }
                            if (le32(vif + 4) == 0u)
                            {
                                std::memcpy(vif + 4, &word, 4);
                                ++n;
                                break;
                            }
                            // one RET tag with the mesh behind it (weapons): its data are VIF codes too, and begin with a NOP
                            if (id == 6u && k == 0 && qwc && at + 20 <= q + sz && le32(&d[at + 16]) == 0u)
                            {
                                std::memcpy(&d[at + 16], &word, 4);
                                ++n;
                            }
                            if (id == 6u)
                                break;
                            at += 16 + (id == 1u ? size_t(qwc) * 16u : 0u);
                        }
                        q += sz;
                    }
                }
                else if (container(t))
                    n += tagPackets(d, body, end, tag, depth + 1);
                if (end <= a)
                    break;
                a = end;
            }
            return n;
        }

        void putChunk(std::vector<uint8_t> &out, uint32_t type, uint32_t version, const uint8_t *body, size_t size)
        {
            putLe32(out, type), putLe32(out, static_cast<uint32_t>(size)), putLe32(out, version);
            out.insert(out.end(), body, body + size);
        }
        void putChunk(std::vector<uint8_t> &out, uint32_t type, uint32_t version, const std::vector<uint8_t> &body) { putChunk(out, type, version, body.data(), body.size()); }
        struct ChunkAt
        {
            uint32_t type = 0, version = 0;
            size_t body = 0, size = 0;
        };
        // the chunks of [a, b) one after the other; stops at padding or a size that does not fit
        std::vector<ChunkAt> chunksOf(const std::vector<uint8_t> &d, size_t a, size_t b)
        {
            std::vector<ChunkAt> out;
            while (a + 12 <= b)
            {
                const ChunkAt c{le32(&d[a]), le32(&d[a + 8]), a + 12, le32(&d[a + 4])};
                if (!c.type || c.size > b - c.body)
                    break;
                out.push_back(c);
                a = c.body + c.size;
            }
            return out;
        }
        const ChunkAt *firstChunk(const std::vector<ChunkAt> &l, uint32_t type)
        {
            const auto it = std::find_if(l.begin(), l.end(), [&](const ChunkAt &c) { return c.type == type; });
            return it == l.end() ? nullptr : &*it;
        }
        constexpr uint32_t kChStruct = 0x01, kChString = 0x02, kChExt = 0x03, kChFrames = 0x0E, kChGeometry = 0x0F, kChClump = 0x10, kChAtomic = 0x14, kChNative = 0x15,
                           kChTxd = 0x16, kChGeoms = 0x1A, kChFrameName = 0x253F2FE;
        constexpr size_t kMaxAnimParts = 32; // meshes of a stand-in; a PC part beyond them hangs on the frame above it
        std::vector<uint8_t> structOf(std::initializer_list<uint32_t> v)
        {
            std::vector<uint8_t> out;
            for (uint32_t x : v)
                putLe32(out, x);
            return out;
        }
    }

    bool isSkinnedDff(const std::vector<uint8_t> &dff) { return findChunk(dff, 0, dff.size(), 0x116u, 0); }

    uint32_t nameTag(const std::string &lowerName)
    {
        uint32_t h = 2166136261u;
        for (char c : lowerName)
            h = (h ^ static_cast<uint8_t>(c)) * 16777619u;
        h = (h ^ (h >> 24)) & kTagMask;
        return h ? h : 1u;
    }

    size_t tagStandIn(std::vector<uint8_t> &ps2Dff, uint32_t tag) { return tagPackets(ps2Dff, 0, ps2Dff.size(), tag, 0); }

    std::vector<uint8_t> animStandIn(const std::vector<uint8_t> &pc, const std::vector<uint8_t> &donor, const std::string &lowerName)
    {
        // the donor: its one geometry and its atomic's extension (the render pipeline), console format
        const auto dTop = chunksOf(donor, 0, donor.size());
        const ChunkAt *dClump = firstChunk(dTop, kChClump);
        if (!dClump)
            return {};
        const auto dIn = chunksOf(donor, dClump->body, dClump->body + dClump->size);
        const ChunkAt *dGeoms = firstChunk(dIn, kChGeoms), *dAtomic = firstChunk(dIn, kChAtomic);
        if (!dGeoms || !dAtomic)
            return {};
        const auto dGl = chunksOf(donor, dGeoms->body, dGeoms->body + dGeoms->size);
        const auto dAt = chunksOf(donor, dAtomic->body, dAtomic->body + dAtomic->size);
        const ChunkAt *dGeom = firstChunk(dGl, kChGeometry), *dAtExt = firstChunk(dAt, kChExt);
        if (!dGeom || std::count_if(dGl.begin(), dGl.end(), [](const ChunkAt &c) { return c.type == kChGeometry; }) != 1)
            return {};
        // the PC file: its frames (transform, parent, name) and the frames its atomics hang on
        const auto pTop = chunksOf(pc, 0, pc.size());
        const ChunkAt *pClump = firstChunk(pTop, kChClump);
        if (!pClump)
            return {};
        const auto pIn = chunksOf(pc, pClump->body, pClump->body + pClump->size);
        const ChunkAt *pFrames = firstChunk(pIn, kChFrames);
        if (!pFrames)
            return {};
        const auto pFl = chunksOf(pc, pFrames->body, pFrames->body + pFrames->size);
        const ChunkAt *pStruct = firstChunk(pFl, kChStruct);
        const uint32_t count = pStruct && pStruct->size >= 4 ? le32(&pc[pStruct->body]) : 0;
        if (!count || count > 512u || pStruct->size < 4u + 56u * size_t(count))
            return {};
        const uint32_t ver = dClump->version;
        std::vector<std::string> names(count);
        std::vector<uint8_t> frames, exts;
        putChunk(frames, kChStruct, ver, &pc[pStruct->body], 4u + 56u * size_t(count));
        size_t fi = 0;
        for (const ChunkAt &c : pFl)
        {
            if (c.type != kChExt || fi >= count)
                continue;
            std::string &name = names[fi++];
            for (const ChunkAt &n : chunksOf(pc, c.body, c.body + c.size))
                if (n.type == kChFrameName)
                    name.assign(reinterpret_cast<const char *>(&pc[n.body]), std::min<size_t>(n.size, 23));
            name = name.c_str(); // (a closing zero inside)
        }
        for (const std::string &n : names)
        {
            std::vector<uint8_t> plug;
            if (!n.empty())
                putChunk(plug, kChFrameName, ver, reinterpret_cast<const uint8_t *>(n.data()), n.size());
            putChunk(exts, kChExt, ver, plug);
        }
        frames.insert(frames.end(), exts.begin(), exts.end());
        std::vector<uint32_t> at;
        std::set<std::string> used;
        for (const ChunkAt &c : pIn)
            if (c.type == kChAtomic && c.size >= 28)
            {
                const uint32_t f = le32(&pc[c.body + 12]);
                const std::string n = lower(f < count ? names[f] : std::string());
                if (!n.empty() && at.size() < kMaxAnimParts && used.insert(n).second)
                    at.push_back(f);
            }
        if (at.empty())
            return {};
        std::vector<uint8_t> geoms, atomics;
        putChunk(geoms, kChStruct, ver, structOf({static_cast<uint32_t>(at.size())}));
        for (size_t i = 0; i < at.size(); ++i)
        {
            std::vector<uint8_t> g;
            putChunk(g, kChGeometry, dGeom->version, &donor[dGeom->body], dGeom->size);
            if (!tagStandIn(g, nameTag(lowerName + "#" + std::to_string(i))))
                return {};
            geoms.insert(geoms.end(), g.begin(), g.end());
            std::vector<uint8_t> a;
            putChunk(a, kChStruct, ver, structOf({at[i], static_cast<uint32_t>(i), 5u, 0u}));
            if (dAtExt)
                putChunk(a, kChExt, dAtExt->version, &donor[dAtExt->body], dAtExt->size);
            else
                putChunk(a, kChExt, ver, nullptr, 0);
            putChunk(atomics, kChAtomic, ver, a);
        }
        std::vector<uint8_t> body, out;
        putChunk(body, kChStruct, ver, structOf({static_cast<uint32_t>(at.size()), 0u, 0u}));
        putChunk(body, kChFrames, ver, frames);
        putChunk(body, kChGeoms, ver, geoms);
        body.insert(body.end(), atomics.begin(), atomics.end());
        putChunk(body, kChExt, ver, nullptr, 0);
        putChunk(out, kChClump, ver, body);
        return out;
    }

    std::vector<uint8_t> weaponTxdStandIn(const std::vector<uint8_t> &donorTxd, const std::string &donor, const std::string &lowerName)
    {
        const auto top = chunksOf(donorTxd, 0, donorTxd.size());
        const ChunkAt *txd = firstChunk(top, kChTxd);
        if (!txd)
            return donorTxd;
        bool found = false;
        std::vector<uint8_t> body;
        for (const ChunkAt &c : chunksOf(donorTxd, txd->body, txd->body + txd->size))
        {
            const auto in = c.type == kChNative ? chunksOf(donorTxd, c.body, c.body + c.size) : std::vector<ChunkAt>();
            const ChunkAt *n = firstChunk(in, kChString);
            if (!n || lower(std::string(reinterpret_cast<const char *>(&donorTxd[n->body]), n->size).c_str()) != donor + "icon")
            {
                putChunk(body, c.type, c.version, &donorTxd[c.body], c.size);
                continue;
            }
            found = true;
            std::vector<uint8_t> tex;
            for (const ChunkAt &p : in)
                if (&p == n)
                {
                    std::string s = (lowerName + "icon").substr(0, 31);
                    s.resize((s.size() / 4 + 1) * 4, 0);
                    putChunk(tex, kChString, p.version, reinterpret_cast<const uint8_t *>(s.data()), s.size());
                }
                else
                    putChunk(tex, p.type, p.version, &donorTxd[p.body], p.size);
            putChunk(body, c.type, c.version, tex);
        }
        if (!found)
            return donorTxd;
        std::vector<uint8_t> out;
        putChunk(out, kChTxd, txd->version, body);
        // one texel of its own: the last bytes of the picture's level 0
        std::vector<core::rw::teximage::Ps2Texture> list;
        if (core::rw::teximage::listPs2Txd(out.data(), out.size(), list))
            for (const auto &t : list)
                if (t.name == (lowerName + "icon").substr(0, 31) && t.pixelBytes >= 16 && t.pixelOffset + t.pixelBytes <= out.size())
                    for (int i = 0; i < 3; ++i)
                        out[t.pixelOffset + t.pixelBytes - 1 - (t.clutBytes ? i : i * 4 + 1)] ^= static_cast<uint8_t>(nameTag(lowerName) >> (8 * i)) & (t.clutBytes ? 0xFFu : 0x7Fu);
        return out;
    }
}
