// [sa] See sa_modconv.h.
#include "game/sa_modconv.h"
#include "util/bytes.h" // le16 / le32
#include "util/str.h" // lower: the shared string helpers

#include <algorithm>
#include <cctype>
#include <cstring>
#include <set>
#include <unordered_map>

namespace gtasa::mods::conv
{
    namespace
    {
        using sa_util::le32; // little endian at p (util/bytes.h; was a file-local rd32)
        using sa_util::le16; // little endian at p (util/bytes.h; was a file-local rd16)
        void wr32(std::vector<uint8_t> &v, size_t at, uint32_t x) { std::memcpy(v.data() + at, &x, 4); }
        void wr16(std::vector<uint8_t> &v, size_t at, uint16_t x) { std::memcpy(v.data() + at, &x, 2); }
        using sa_util::lower;
        // a fixed 24-byte name field: false when it has no terminating zero
        bool name24(const uint8_t *p, std::string &out)
        {
            const void *z = std::memchr(p, 0, 24);
            if (!z)
                return false;
            out.assign(reinterpret_cast<const char *>(p), static_cast<const uint8_t *>(z) - p);
            return true;
        }
        // the San Andreas ped skeleton's bone ids (every disc .ifp uses only these)
        bool knownBone(int32_t id)
        {
            return (id >= -1 && id <= 8) || (id >= 21 && id <= 26) || (id >= 31 && id <= 36) || (id >= 41 && id <= 44) ||
                   (id >= 51 && id <= 54) || id == 201 || id == 301 || id == 302;
        }
        constexpr uint32_t kMaxAnims = 1850;     // the game's animation table (0x66D040, 24-byte entries up to 0x677DB0)
        constexpr uint32_t kMaxSequences = 256;  // a skeleton has 32 bones; disc files have up to 33 sequences
        constexpr uint32_t kMaxFrames = 65535;
        constexpr uint32_t kMaxFrameData = 16u << 20;
    }

    bool parseIfp(const uint8_t *d, size_t size, Ifp &out, std::string &err)
    {
        out = Ifp{};
        if (size < 36)
            return err = "too short for an animation file", false;
        if (std::memcmp(d, "ANP3", 4) != 0)
        {
            if (std::memcmp(d, "ANPK", 4) == 0)
                return err = "GTA III / Vice City animation file (ANPK), not San Andreas (ANP3)", false;
            return err = "not an animation file (no ANP3 header)", false;
        }
        const uint64_t end = 8ull + le32(d + 4);
        if (end > size)
            return err = "the header gives " + std::to_string(end) + " bytes, the file has " + std::to_string(size) + " (cut short?)", false;
        if (!name24(d + 8, out.pack) || out.pack.empty())
            return err = "the pack name has no terminating zero or is empty", false;
        const uint32_t n = le32(d + 32);
        if (n == 0 || n > kMaxAnims)
            return err = std::to_string(n) + " animations (the game holds 1 to " + std::to_string(kMaxAnims) + ")", false;
        out.end = static_cast<size_t>(end);
        std::set<int32_t> unknown;
        size_t p = 36;
        static const uint32_t kFrameSize[5] = {0, 20, 32, 10, 16}; // KR00, KRT0, compressed KR00, compressed KRT0
        for (uint32_t a = 0; a < n; ++a)
        {
            IfpAnim an;
            an.offset = p;
            if (p + 36 > end)
                return err = "animation " + std::to_string(a + 1) + " of " + std::to_string(n) + " runs past the end of the file", false;
            if (!name24(d + p, an.name))
                return err = "animation " + std::to_string(a + 1) + ": the name has no terminating zero", false;
            an.sequences = le32(d + p + 24);
            const uint32_t frameData = le32(d + p + 28);
            if (an.sequences > kMaxSequences)
                return err = "animation " + an.name + ": " + std::to_string(an.sequences) + " sequences (bones)", false;
            if (frameData > kMaxFrameData)
                return err = "animation " + an.name + ": frame data size " + std::to_string(frameData), false;
            p += 36;
            uint64_t frames = 0;
            for (uint32_t s = 0; s < an.sequences; ++s)
            {
                if (p + 36 > end)
                    return err = "animation " + an.name + ": sequence " + std::to_string(s + 1) + " runs past the end of the file", false;
                std::string seq;
                if (!name24(d + p, seq))
                    return err = "animation " + an.name + ": sequence " + std::to_string(s + 1) + " name has no terminating zero", false;
                const uint32_t type = le32(d + p + 24), count = le32(d + p + 28);
                const int32_t bone = static_cast<int32_t>(le32(d + p + 32));
                if (type < 1 || type > 4)
                    return err = "animation " + an.name + ", bone " + seq + ": frame type " + std::to_string(type) + " (1-4 exist)", false;
                if (count == 0)
                    return err = "animation " + an.name + ", bone " + seq + ": a sequence without frames", false;
                if (count > kMaxFrames)
                    return err = "animation " + an.name + ", bone " + seq + ": " + std::to_string(count) + " frames", false;
                if (type < 3)
                    an.compressed = false;
                if (!knownBone(bone))
                    unknown.insert(bone);
                p += 36;
                const uint64_t bytes = uint64_t(count) * kFrameSize[type];
                if (p + bytes > end)
                    return err = "animation " + an.name + ", bone " + seq + ": frames run past the end of the file", false;
                p += static_cast<size_t>(bytes);
                frames += bytes;
            }
            if (frames > frameData)
                return err = "animation " + an.name + ": " + std::to_string(frames) + " bytes of frames, the header gives " + std::to_string(frameData) +
                             " (the game would write past its buffer)", false;
            an.frameBytes = static_cast<uint32_t>(frames);
            an.bytes = p - an.offset;
            out.anims.push_back(std::move(an));
        }
        out.unknownBones.assign(unknown.begin(), unknown.end());
        return true;
    }

    std::string IfpMerge::note() const
    {
        auto list = [](const std::vector<std::string> &v, int total) {
            std::string s;
            for (const std::string &x : v)
                s += (s.empty() ? "" : ", ") + x;
            if (total > static_cast<int>(v.size()))
                s += ", ...";
            return s;
        };
        std::string s = std::to_string(fromMod) + " animations from the mod (" + std::to_string(changed) + " differ from the disc)";
        if (keptDisc)
            s += ", " + std::to_string(keptDisc) + " missing in the mod kept from the disc (" + list(keptNames, keptDisc) + ")";
        if (dropped)
            s += ", " + std::to_string(dropped) + " not in the disc file dropped (" + list(droppedNames, dropped) + ")";
        if (uncompressed)
            s += ", " + std::to_string(uncompressed) + " uncompressed";
        if (packRenamed)
            s += ", the pack name is the disc's";
        return s;
    }

    bool mergeIfp(const std::vector<uint8_t> &disc, const std::vector<uint8_t> &mod, IfpMerge &out, std::string &err)
    {
        out = IfpMerge{};
        Ifp di, mi;
        std::string e;
        if (!parseIfp(mod.data(), mod.size(), mi, e))
            return err = e, false;
        if (!parseIfp(disc.data(), disc.size(), di, e))
            return err = "the disc's file does not parse (" + e + ")", false;
        std::unordered_map<std::string, size_t> byName; // the first animation of a name wins
        for (size_t i = 0; i < mi.anims.size(); ++i)
            byName.emplace(lower(mi.anims[i].name), i);
        std::set<std::string> discNames;
        for (const IfpAnim &a : di.anims)
            discNames.insert(lower(a.name));
        for (const IfpAnim &a : mi.anims)
            if (!discNames.count(lower(a.name)))
            {
                ++out.dropped;
                if (out.droppedNames.size() < 4)
                    out.droppedNames.push_back(a.name);
            }
        out.packRenamed = lower(mi.pack) != lower(di.pack);
        std::vector<uint8_t> &o = out.data;
        o.assign(disc.begin(), disc.begin() + 36); // magic, size (set below), the disc's pack name, the disc's count
        for (const IfpAnim &a : di.anims)
        {
            auto it = byName.find(lower(a.name));
            if (it == byName.end())
            {
                ++out.keptDisc;
                if (out.keptNames.size() < 4)
                    out.keptNames.push_back(a.name);
                o.insert(o.end(), disc.begin() + a.offset, disc.begin() + a.offset + a.bytes);
                continue;
            }
            const IfpAnim &m = mi.anims[it->second];
            ++out.fromMod;
            if (!m.compressed)
                ++out.uncompressed;
            // the bytes after the name (names carry exporter garbage behind their zero)
            if (m.bytes != a.bytes || std::memcmp(mod.data() + m.offset + 24, disc.data() + a.offset + 24, a.bytes - 24) != 0)
                ++out.changed;
            o.insert(o.end(), mod.begin() + m.offset, mod.begin() + m.offset + m.bytes);
        }
        if (out.fromMod == 0)
            return err = "none of its " + std::to_string(mi.anims.size()) + " animations is one of the disc file's (" + di.pack + ")", false;
        wr32(o, 4, static_cast<uint32_t>(o.size() - 8));
        Ifp check;
        if (!parseIfp(o.data(), o.size(), check, e) || check.anims.size() != di.anims.size())
            return err = "merge failed its own check (" + e + ")", false;
        return true;
    }

    namespace
    {
        // One COL2 / COL3 / COL4 entry, offsets relative to the entry start + 4 (as in the file).
        struct ColBody
        {
            int version = 2;
            uint16_t spheres = 0, boxes = 0, faces = 0;
            uint8_t lines = 0;
            uint32_t flags = 0;
            uint32_t offSpheres = 0, offBoxes = 0, offLines = 0, offVerts = 0, offFaces = 0;
            uint32_t vertices = 0;   // highest face index + 1
            uint32_t groups = 0;     // face groups (flag 8), stored before the faces with their count
            uint32_t shadowFaces = 0;
            uint32_t headerEnd = 0;  // 104 / 116 / 120
        };
        constexpr uint32_t kSphere = 20, kBox = 28, kVertex = 6, kFace = 8, kGroup = 28, kLine = 32;
        constexpr uint32_t kFlagGroups = 8, kFlagShadow = 16;

        // `e`: the entry's bytes from its fourcc; `limit` = size field + 4 (the end, in offset terms)
        bool parseBody(const uint8_t *e, uint32_t limit, int version, const std::string &name, ColBody &b, std::string &err)
        {
            b.version = version;
            b.headerEnd = version == 2 ? 104 : version == 3 ? 116 : 120;
            if (limit < b.headerEnd)
                return err = name + ": entry too short for a COL" + std::to_string(version) + " header", false;
            const uint8_t *h = e + 72;
            b.spheres = le16(h);
            b.boxes = le16(h + 2);
            b.faces = le16(h + 4);
            b.lines = h[6];
            b.flags = le32(h + 8);
            b.offSpheres = le32(h + 12);
            b.offBoxes = le32(h + 16);
            b.offLines = le32(h + 20);
            b.offVerts = le32(h + 24);
            b.offFaces = le32(h + 28);
            if (version >= 3)
                b.shadowFaces = le32(h + 36);
            auto inside = [&](uint32_t off, uint64_t bytes, const char *what) {
                if (bytes == 0)
                    return true;
                if (off < b.headerEnd || off + bytes > limit)
                {
                    err = name + ": " + what + " outside the entry (offset " + std::to_string(off) + ", " + std::to_string(bytes) + " bytes, entry " +
                          std::to_string(limit) + ")";
                    return false;
                }
                return true;
            };
            if (!inside(b.offSpheres, uint64_t(b.spheres) * kSphere, "spheres") || !inside(b.offBoxes, uint64_t(b.boxes) * kBox, "boxes"))
                return false;
            if (b.faces)
            {
                if (!inside(b.offFaces, uint64_t(b.faces) * kFace, "faces"))
                    return false;
                uint32_t maxIndex = 0;
                for (uint32_t i = 0; i < b.faces; ++i)
                {
                    const uint8_t *f = e + 4 + b.offFaces + i * kFace;
                    maxIndex = std::max({maxIndex, uint32_t(le16(f)), uint32_t(le16(f + 2)), uint32_t(le16(f + 4))});
                }
                b.vertices = maxIndex + 1;
                if (!inside(b.offVerts, uint64_t(b.vertices) * kVertex, "vertices"))
                    return false;
                if (b.flags & kFlagGroups)
                {
                    if (b.offFaces < b.headerEnd + 4)
                        return err = name + ": face groups flagged but no room for them", false;
                    b.groups = le32(e + 4 + b.offFaces - 4);
                    if (b.groups > b.faces || uint64_t(b.groups) * kGroup + 4 > b.offFaces - b.headerEnd)
                        return err = name + ": " + std::to_string(b.groups) + " face groups do not fit before the faces", false;
                    for (uint32_t g = 0; g < b.groups; ++g)
                    {
                        const uint8_t *gp = e + 4 + b.offFaces - 4 - (b.groups - g) * kGroup;
                        if (le16(gp + 24) > le16(gp + 26) || le16(gp + 26) >= b.faces)
                            return err = name + ": face group " + std::to_string(g) + " names faces that do not exist", false;
                    }
                }
            }
            if (b.lines && b.offLines && !inside(b.offLines, uint64_t(b.lines) * kLine, "lines"))
                return false;
            return true;
        }
    }

    bool scanCol(const uint8_t *d, size_t size, ColScan &out, std::string &err)
    {
        out = ColScan{};
        size_t p = 0;
        int n = 0;
        while (p + 8 <= size)
        {
            int version = 0;
            if (std::memcmp(d + p, "COLL", 4) == 0)
                version = 1;
            else if (std::memcmp(d + p, "COL2", 4) == 0)
                version = 2;
            else if (std::memcmp(d + p, "COL3", 4) == 0)
                version = 3;
            else if (std::memcmp(d + p, "COL4", 4) == 0)
                version = 4;
            else
                break; // padding (archive entries are whole sectors)
            const uint32_t sz = le32(d + p + 4);
            if (p + 8ull + sz > size || sz < 24)
                return err = "entry " + std::to_string(n + 1) + " runs past the end of the file", false;
            // 22 name bytes (a 22-character name has no zero), then the model id
            const std::string name(reinterpret_cast<const char *>(d + p + 8), strnlen(reinterpret_cast<const char *>(d + p + 8), 22));
            if (n == 0)
                out.firstName = name;
            if (version == 1)
                ++out.coll;
            else
            {
                ColBody b;
                if (!parseBody(d + p, sz + 4, version, name.empty() ? "entry " + std::to_string(n + 1) : name, b, err))
                    return false;
                (version == 2 ? out.col2 : version == 3 ? out.col3 : out.col4)++;
                out.shadowFaces += static_cast<int>(b.shadowFaces);
            }
            p += 8ull + sz;
            ++n;
        }
        if (n == 0)
            return err = "not a collision file (no COLL / COL2-4 header)", false;
        out.end = p;
        return true;
    }

    bool convertCol(const std::vector<uint8_t> &in, std::vector<uint8_t> &out, ColScan &scan, std::string &err)
    {
        if (!scanCol(in.data(), in.size(), scan, err))
            return false;
        out.clear();
        out.reserve(in.size());
        size_t p = 0;
        while (p < scan.end)
        {
            const uint8_t *e = in.data() + p;
            const uint32_t sz = le32(e + 4);
            const int version = e[3] == 'L' ? 1 : e[3] - '0';
            if (version < 3)
            {
                out.insert(out.end(), e, e + 8 + sz);
                p += 8ull + sz;
                continue;
            }
            ColBody b;
            parseBody(e, sz + 4, version, "", b, err); // checked by scanCol
            const size_t base = out.size();
            out.insert(out.end(), e, e + 72);         // fourcc, size, name, model id, bounds
            out.resize(base + 108, 0);                // COL2 counts, flags, six offsets
            std::memcpy(out.data() + base, "COL2", 4);
            auto rel = [&]() { return static_cast<uint32_t>(out.size() - base - 4); };
            auto copy = [&](uint32_t off, size_t bytes) { out.insert(out.end(), e + 4 + off, e + 4 + off + bytes); };
            uint32_t oS = 0, oB = 0, oV = 0, oF = 0;
            if (b.spheres)
                oS = rel(), copy(b.offSpheres, size_t(b.spheres) * kSphere);
            if (b.boxes)
                oB = rel(), copy(b.offBoxes, size_t(b.boxes) * kBox);
            if (b.faces)
            {
                oV = rel();
                copy(b.offVerts, size_t(b.vertices) * kVertex);
                while ((out.size() - base) % 4)
                    out.push_back(0);
                if (b.flags & kFlagGroups)
                    copy(b.offFaces - 4 - b.groups * kGroup, size_t(b.groups) * kGroup + 4); // the groups, then their count
                oF = rel();
                copy(b.offFaces, size_t(b.faces) * kFace);
            }
            while ((out.size() - base) % 4)
                out.push_back(0);
            if (b.lines)
                ++scan.linesDropped;
            const size_t h = base + 72;
            wr16(out, h, b.spheres);
            wr16(out, h + 2, b.boxes);
            wr16(out, h + 4, b.faces);
            out[h + 6] = 0; // lines (cones) dropped: map collision has none, vehicle collision lives in the model
            out[h + 7] = 0;
            wr32(out, h + 8, b.flags & ~kFlagShadow);
            wr32(out, h + 12, oS);
            wr32(out, h + 16, oB);
            wr32(out, h + 20, 0);
            wr32(out, h + 24, oV);
            wr32(out, h + 28, oF);
            wr32(out, h + 32, 0);
            wr32(out, base + 4, static_cast<uint32_t>(out.size() - base - 8));
            p += 8ull + sz;
        }
        ColScan check;
        std::string e;
        if (!scanCol(out.data(), out.size(), check, e) || check.col3 || check.col4 ||
            check.col2 != scan.col2 + scan.col3 + scan.col4 || check.coll != scan.coll)
            return err = "conversion failed its own check (" + e + ")", false;
        return true;
    }
    namespace
    {
        // the COLL / COL2 / COL3 / COL4 entries of a collision file in order: fn(offset, bytes with the 8-byte header). Stops
        // at the first one that is none of those or does not fit (under 32 bytes, or past the end); `need` bytes must be left
        // at an offset to look at it (cleanup F6: the scan limitColEntries and colEntryNames both had)
        template <class Fn>
        void forEachColEntry(const std::vector<uint8_t> &data, size_t need, Fn fn)
        {
            size_t p = 0;
            while (p + need <= data.size())
            {
                if (std::memcmp(data.data() + p, "COLL", 4) && std::memcmp(data.data() + p, "COL2", 4) && std::memcmp(data.data() + p, "COL3", 4) &&
                    std::memcmp(data.data() + p, "COL4", 4))
                    break;
                const uint64_t total = 8ull + le32(data.data() + p + 4);
                if (p + total > data.size() || total < 32)
                    break;
                fn(p, total);
                p += total;
            }
        }
        // the name of the entry at `p` (as written, up to 22 characters)
        std::string colEntryName(const std::vector<uint8_t> &data, size_t p)
        {
            const char *nm = reinterpret_cast<const char *>(data.data() + p + 8);
            return std::string(nm, strnlen(nm, 22));
        }
    }
    std::vector<std::string> limitColEntries(std::vector<uint8_t> &data, size_t maxEntryBytes)
    {
        std::vector<std::string> dropped;
        std::vector<uint8_t> out;
        bool any = false;
        forEachColEntry(data, 8, [&](size_t p, uint64_t total) {
            if (total > maxEntryBytes)
            {
                dropped.push_back(colEntryName(data, p));
                any = true;
            }
            else
                out.insert(out.end(), data.begin() + static_cast<std::ptrdiff_t>(p), data.begin() + static_cast<std::ptrdiff_t>(p + total));
        });
        if (any)
            data = std::move(out);
        return dropped;
    }
    std::vector<std::string> colEntryNames(const std::vector<uint8_t> &data)
    {
        std::vector<std::string> names;
        forEachColEntry(data, 32, [&](size_t p, uint64_t) { names.push_back(colEntryName(data, p)); });
        return names;
    }
}
