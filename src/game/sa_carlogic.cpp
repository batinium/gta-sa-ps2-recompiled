// [sa] CARLOGIC S1: the logic stand-in DFF builder. See sa_carlogic.h.
#include "game/sa_carlogic.h"
#include "util/strfmt.h" // sa_str::fmt
#include "util/bytes.h" // putLe32
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "core/rw/rwpc.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>

namespace sa::carlogic
{
    namespace
    {
        constexpr uint32_t kStruct = 0x01, kExtension = 0x03, kFrameList = 0x0E, kClump = 0x10, kCollision = 0x253F2FA;
        constexpr size_t kSector = 2048;
        // the bytes 2 and 3 of the console's collision surface records on the disc: the same value in all 213 chunks (spheres
        // and boxes 11, 187; faces 11, 255). The PC record's bytes there mean something else (brightness 187, light 0..80), so
        // they are not copied
        constexpr uint8_t kSphereTail[2] = {11, 187}, kFaceTail[2] = {11, 255};

        using sa_util::le16; // little endian at p (util/bytes.h; was a file-local rd16)
        using sa_util::le32; // little endian at p (util/bytes.h; was a file-local rd32)
        float rdf(const uint8_t *p) { float v; std::memcpy(&v, p, 4); return v; }
        void wr32(std::vector<uint8_t> &o, size_t at, uint32_t v) { std::memcpy(&o[at], &v, 4); }
        using sa_util::putLe32; // util/bytes.h (the game runs on little-endian hosts only: the bytes the old memcpy wrote)
        using sa_util::putLeF32; // a float appended little endian (util/bytes.h)
        bool fin(float v) { return std::isfinite(v) && std::fabs(v) < 1.0e5f; }

        struct Chunk
        {
            uint32_t type = 0, size = 0, version = 0;
            size_t head = 0, body = 0, end = 0;
        };
        bool chunksIn(const uint8_t *d, size_t o, size_t end, std::vector<Chunk> &out)
        {
            out.clear();
            while (o + 12 <= end)
            {
                Chunk c;
                c.type = le32(d + o);
                c.size = le32(d + o + 4);
                c.version = le32(d + o + 8);
                c.head = o;
                c.body = o + 12;
                if (c.size > end - c.body)
                    return false;
                c.end = c.body + c.size;
                out.push_back(c);
                o = c.end;
            }
            return true;
        }

        // where things are in a clump file
        struct Layout
        {
            size_t clumpEnd = 0;
            size_t frameStruct = 0;   // body of the frame list's struct (u32 count, then 56 byte frames)
            uint32_t frames = 0;
            size_t extHead = 0;       // the clump-level extension chunk that holds the collision
            Chunk col;                // the collision chunk (type 0x253F2FA), valid when hasCol
            bool hasCol = false;
        };
        bool layoutOf(const std::vector<uint8_t> &f, Layout &L, std::string &err)
        {
            if (f.size() < 24 || le32(f.data()) != kClump)
                return err = "not a RenderWare clump", false;
            L.clumpEnd = std::min<size_t>(f.size(), 12ull + le32(f.data() + 4));
            std::vector<Chunk> cs;
            if (!chunksIn(f.data(), 12, L.clumpEnd, cs))
                return err = "clump chunk sizes out of range", false;
            bool fl = false;
            for (const Chunk &c : cs)
            {
                if (c.type == kFrameList && !fl)
                {
                    std::vector<Chunk> fcs;
                    if (!chunksIn(f.data(), c.body, c.end, fcs) || fcs.empty() || fcs[0].type != kStruct || fcs[0].size < 4)
                        return err = "frame list without its struct", false;
                    L.frames = le32(f.data() + fcs[0].body);
                    if (L.frames > 4096 || fcs[0].size < 4 + size_t(L.frames) * 56)
                        return err = "frame count out of range", false;
                    L.frameStruct = fcs[0].body + 4;
                    fl = true;
                }
                else if (c.type == kExtension && !L.hasCol)
                {
                    std::vector<Chunk> ecs;
                    if (!chunksIn(f.data(), c.body, c.end, ecs))
                        continue;
                    for (const Chunk &e : ecs)
                        if (e.type == kCollision)
                        {
                            L.col = e;
                            L.extHead = c.head;
                            L.hasCol = true;
                            break;
                        }
                }
            }
            if (!fl)
                return err = "clump without a frame list", false;
            return true;
        }

        using sa_str::fmt; // util/strfmt.h; fmt<256>: this file's old buffer, longer text is cut as before
    }

    // ---------------------------------------------------------------- COLL body
    bool parseCollBody(const uint8_t *d, size_t n, ColInfo &o, std::string &err)
    {
        o = ColInfo{};
        auto need = [&](size_t at, uint64_t bytes, const char *what) {
            if (at > n || bytes > n - at)
            {
                err = std::string(what) + " run past the end of the COLL body";
                return false;
            }
            return true;
        };
        if (!need(0, 40, "bounds"))
            return false;
        o.radius = rdf(d);
        for (int k = 0; k < 3; ++k)
        {
            o.centre[k] = rdf(d + 4 + 4 * k);
            o.min[k] = rdf(d + 16 + 4 * k);
            o.max[k] = rdf(d + 28 + 4 * k);
        }
        size_t p = 40;
        auto count = [&](uint32_t &c, uint32_t stride, const char *what) {
            if (!need(p, 4, what))
                return false;
            c = le32(d + p);
            p += 4;
            if (!need(p, uint64_t(c) * stride, what))
                return false;
            p += size_t(c) * stride;
            return true;
        };
        if (!count(o.spheres, 20, "spheres") || !count(o.lines, 24, "lines") || !count(o.boxes, 28, "boxes") ||
            !count(o.vertices, 12, "vertices") || !count(o.faces, 16, "faces"))
            return false;
        if (p != n)
            return err = fmt<256>("COLL body is %zu bytes but its records end at %zu", n, p), false;
        // indices in range
        const size_t faceAt = n - size_t(o.faces) * 16;
        for (uint32_t i = 0; i < o.faces; ++i)
            for (int k = 0; k < 3; ++k)
                if (le32(d + faceAt + size_t(i) * 16 + 4 * k) >= o.vertices)
                    return err = "a face index is past the vertex block", false;
        o.bytes = n;
        return true;
    }

    // ---------------------------------------------------------------- COL3 -> COLL
    bool convertCol3ToColl(const uint8_t *e, size_t size, std::vector<uint8_t> &body, ColInfo &pc, std::string &err)
    {
        body.clear();
        pc = ColInfo{};
        if (size < 8 || std::memcmp(e, "COL", 3) != 0 || e[3] < '2' || e[3] > '4')
            return err = "collision chunk is not a COL2 / COL3 / COL4 record", false;
        const int version = e[3] - '0';
        const uint32_t headerEnd = version == 2 ? 104 : version == 3 ? 116 : 120;
        const uint64_t limit = uint64_t(le32(e + 4)) + 4; // the record's end in offset terms (offsets count from byte 4)
        if (limit > size || limit < headerEnd)
            return err = "COL record shorter than its header / size field wrong", false;
        // bounds: min, max, centre, radius
        for (int k = 0; k < 3; ++k)
        {
            pc.min[k] = rdf(e + 32 + 4 * k);
            pc.max[k] = rdf(e + 44 + 4 * k);
            pc.centre[k] = rdf(e + 56 + 4 * k);
        }
        pc.radius = rdf(e + 68);
        const uint8_t *h = e + 72;
        pc.spheres = le16(h);
        pc.boxes = le16(h + 2);
        pc.faces = le16(h + 4);
        pc.lines = h[6];
        const uint32_t offS = le32(h + 12), offB = le32(h + 16), offV = le32(h + 24), offF = le32(h + 28);
        if (!fin(pc.radius) || pc.radius <= 0.05f || pc.radius > 500)
            return err = fmt<256>("collision radius %g not plausible", pc.radius), false;
        for (int k = 0; k < 3; ++k)
        {
            if (!fin(pc.min[k]) || !fin(pc.max[k]) || !fin(pc.centre[k]))
                return err = "collision bounds not finite", false;
            if (!(pc.max[k] > pc.min[k]) || pc.max[k] - pc.min[k] > 300)
                return err = fmt<256>("collision box axis %d not plausible (%g .. %g)", k, pc.min[k], pc.max[k]), false;
        }
        if (pc.spheres + pc.boxes + pc.faces == 0)
            return err = "collision has no sphere, box or face", false;
        auto inside = [&](uint32_t off, uint64_t bytes, const char *what) {
            if (bytes == 0)
                return true;
            if (off < headerEnd || off + bytes > limit)
            {
                err = std::string(what) + " outside the COL record";
                return false;
            }
            return true;
        };
        if (!inside(offS, uint64_t(pc.spheres) * 20, "spheres") || !inside(offB, uint64_t(pc.boxes) * 28, "boxes"))
            return false;
        uint32_t maxIndex = 0;
        if (pc.faces)
        {
            if (!inside(offF, uint64_t(pc.faces) * 8, "faces"))
                return false;
            for (uint32_t i = 0; i < pc.faces; ++i)
                for (int k = 0; k < 3; ++k)
                    maxIndex = std::max<uint32_t>(maxIndex, le16(e + 4 + offF + i * 8 + 2 * k));
            pc.vertices = maxIndex + 1;
            if (!inside(offV, uint64_t(pc.vertices) * 6, "vertices"))
                return false;
        }
        // the shapes must be where the bounds say (a mis-exported collision would cull and test wrongly)
        const float slack = 5.0f;
        auto inBounds = [&](const float *c, float r, const char *what, uint32_t i) {
            for (int k = 0; k < 3; ++k)
                if (!fin(c[k]) || c[k] + r < pc.min[k] - slack || c[k] - r > pc.max[k] + slack)
                {
                    err = fmt<256>("%s %u is far outside the collision bounds", what, i);
                    return false;
                }
            return true;
        };
        body.reserve(512 + size_t(pc.spheres) * 20 + size_t(pc.boxes) * 28 + size_t(pc.vertices) * 12 + size_t(pc.faces) * 16);
        putLeF32(body, pc.radius);
        for (int k = 0; k < 3; ++k) putLeF32(body, pc.centre[k]);
        for (int k = 0; k < 3; ++k) putLeF32(body, pc.min[k]);
        for (int k = 0; k < 3; ++k) putLeF32(body, pc.max[k]);
        putLe32(body, pc.spheres);
        for (uint32_t i = 0; i < pc.spheres; ++i)
        {
            const uint8_t *s = e + 4 + offS + i * 20; // PC: centre, radius, surface
            const float c[3] = {rdf(s), rdf(s + 4), rdf(s + 8)}, r = rdf(s + 12);
            if (!fin(r) || r <= 0 || r > 50)
                return err = fmt<256>("sphere %u has radius %g", i, r), false;
            if (!inBounds(c, r, "sphere", i))
                return false;
            putLeF32(body, r); // console: radius, centre, surface
            for (int k = 0; k < 3; ++k) putLeF32(body, c[k]);
            body.push_back(s[16]); // material
            body.push_back(s[17]); // piece
            body.push_back(kSphereTail[0]);
            body.push_back(kSphereTail[1]);
        }
        putLe32(body, 0); // lines (the PC cones are dropped)
        putLe32(body, pc.boxes);
        for (uint32_t i = 0; i < pc.boxes; ++i)
        {
            const uint8_t *b = e + 4 + offB + i * 28;
            float mn[3], mx[3], c[3];
            for (int k = 0; k < 3; ++k)
            {
                mn[k] = rdf(b + 4 * k);
                mx[k] = rdf(b + 12 + 4 * k);
                c[k] = 0.5f * (mn[k] + mx[k]);
            }
            for (int k = 0; k < 3; ++k)
                if (!fin(mn[k]) || !fin(mx[k]) || mx[k] < mn[k])
                    return err = fmt<256>("box %u is inverted or not finite", i), false;
            if (!inBounds(c, 0.5f * std::max({mx[0] - mn[0], mx[1] - mn[1], mx[2] - mn[2]}), "box", i))
                return false;
            for (int k = 0; k < 3; ++k) putLeF32(body, mn[k]);
            for (int k = 0; k < 3; ++k) putLeF32(body, mx[k]);
            body.push_back(b[24]);
            body.push_back(b[25]);
            body.push_back(kSphereTail[0]);
            body.push_back(kSphereTail[1]);
        }
        putLe32(body, pc.vertices);
        for (uint32_t i = 0; i < pc.vertices; ++i)
            for (int k = 0; k < 3; ++k)
                putLeF32(body, float(int16_t(le16(e + 4 + offV + i * 6 + 2 * k))) / 128.0f);
        putLe32(body, pc.faces);
        for (uint32_t i = 0; i < pc.faces; ++i)
        {
            const uint8_t *f = e + 4 + offF + i * 8; // PC: a, b, c (u16), material, light
            for (int k = 0; k < 3; ++k) putLe32(body, le16(f + 2 * k));
            body.push_back(f[6]);
            body.push_back(0); // piece
            body.push_back(kFaceTail[0]);
            body.push_back(kFaceTail[1]);
        }
        if (body.size() > kMaxColBytes)
            return err = fmt<256>("converted collision is %zu bytes, over the %zu byte scratchpad", body.size(), kMaxColBytes), false;
        return true;
    }

    // ---------------------------------------------------------------- damaged variants at the intact part's place
    bool damOkEnabled()
    {
        return sa_env::defaultOn("SA_CARLOGIC_DAMOK");
    }

    int okSibling(const core::rw::pc::Clump &c, int frame)
    {
        const std::string &n = c.frames[size_t(frame)].name;
        if (n.size() < 5 || n.compare(n.size() - 4, 4, "_dam") != 0)
            return -1;
        const std::string ok = n.substr(0, n.size() - 4) + "_ok";
        for (size_t i = 0; i < c.frames.size(); ++i)
            if (c.frames[i].parent == c.frames[size_t(frame)].parent && c.frames[i].name == ok)
                return int(i);
        return -1;
    }

    PartKind partKind(const std::string &n)
    {
        static const std::pair<const char *, PartKind> kinds[] = {
            {"door", PartKind::Door},       {"bonnet", PartKind::Bonnet},     {"bonet", PartKind::Bonnet}, {"hood", PartKind::Bonnet},
            {"boot", PartKind::Boot},       {"trunk", PartKind::Boot},        {"bump", PartKind::Bumper},  {"windscreen", PartKind::Windscreen},
            {"exhaust", PartKind::Exhaust}, {"wing", PartKind::Wing},         {"wheel", PartKind::Wheel},  {"misc", PartKind::Misc}};
        for (const auto &k : kinds)
            if (n.rfind(k.first, 0) == 0)
                return k.second;
        return PartKind::Other;
    }

    int pcPartAlias(const core::rw::pc::Clump &pc, const std::string &n)
    {
        auto ends = [](const std::string &s, const char *e) {
            const size_t k = std::strlen(e);
            return s.size() >= k && s.compare(s.size() - k, k, e) == 0;
        };
        auto starts = [](const std::string &s, const char *p) { return s.rfind(p, 0) == 0; };
        auto nameOf = [&](size_t j) -> const std::string & { return pc.frames[size_t(pc.atomics[j].frame)].name; };
        auto tris = [&](size_t j) { return pc.geometries[size_t(pc.atomics[j].geometry)].numTriangles; };
        auto byName = [&](const std::string &want) {
            for (size_t j = 0; j < pc.atomics.size(); ++j)
                if (nameOf(j) == want)
                    return int(j);
            return -1;
        };
        const bool state = ends(n, "_ok") || ends(n, "_dam");
        if (!state && !n.empty())
        {
            int j = byName(n + "_ok");
            if (j < 0)
                j = byName(n + "_hi_ok");
            if (j >= 0)
                return j;
        }
        if (n == "chassis")
        {
            int best = -1;
            for (size_t j = 0; j < pc.atomics.size(); ++j)
            {
                const std::string &f = nameOf(j);
                if ((starts(f, "chassis") || starts(f, "body")) && !ends(f, "_dam") && !ends(f, "_vlo") && f.find("dummy") == std::string::npos &&
                    (best < 0 || tris(j) > tris(size_t(best))))
                    best = int(j);
            }
            if (best >= 0)
                return best;
            const int cd = pc.findFrame("chassis_dummy");
            static const char *parts[] = {"door", "bonnet", "bonet", "boot", "bump", "windscreen", "wheel", "extra", "exhaust", "misc", "wing", "ug_"};
            for (size_t j = 0; j < pc.atomics.size() && cd >= 0; ++j)
            {
                const auto &fr = pc.frames[size_t(pc.atomics[j].frame)];
                if (fr.parent != cd || ends(fr.name, "_dam") || ends(fr.name, "_vlo"))
                    continue;
                bool known = false;
                for (const char *p : parts)
                    known |= starts(fr.name, p);
                if (!known && (best < 0 || tris(j) > tris(size_t(best))))
                    best = int(j);
            }
            return best;
        }
        if (n == "wheel")
        {
            for (size_t j = 0; j < pc.atomics.size(); ++j)
                if (starts(nameOf(j), "wheel") && nameOf(j).find("_dummy") == std::string::npos)
                    return -1; // a wheel by name: the caller's own rules
            for (const char *d : {"wheel_rf_dummy", "wheel_lf_dummy", "wheel_rb_dummy", "wheel_lb_dummy"})
            {
                const int df = pc.findFrame(d);
                for (size_t j = 0; j < pc.atomics.size() && df >= 0; ++j)
                    if (pc.frames[size_t(pc.atomics[j].frame)].parent == df && !ends(nameOf(j), "_dam") && !ends(nameOf(j), "_vlo"))
                        return int(j);
            }
        }
        return -1;
    }

    int damagedAtOk(core::rw::pc::Clump &c)
    {
        int changed = 0;
        std::vector<core::rw::pc::Mat> local(c.frames.size());
        for (size_t i = 0; i < c.frames.size(); ++i)
        {
            const int ok = okSibling(c, int(i));
            local[i] = ok >= 0 ? c.frames[size_t(ok)].local : c.frames[i].local;
            if (ok >= 0)
            {
                const float *a = &c.frames[size_t(ok)].local.right[0], *b = &c.frames[i].local.right[0];
                bool same = true;
                for (int k = 0; k < 12; ++k)
                    same = same && std::fabs(a[k] - b[k]) <= 1e-5f;
                changed += same ? 0 : 1;
            }
        }
        if (!changed)
            return 0;
        for (size_t i = 0; i < c.frames.size(); ++i) // (a parent comes before its children, as parseDff)
        {
            c.frames[i].local = local[i];
            const int p = c.frames[i].parent;
            c.frames[i].ltm = p < 0 ? core::rw::pc::Mat{} : core::rw::pc::mul(c.frames[size_t(p)].ltm, local[i]);
        }
        return changed;
    }

    // ---------------------------------------------------------------- stand-in
    std::string Report::summary() const
    {
        std::string s = fmt<256>("logic from PC file: %d frames", moved);
        if (matched != moved)
            s += fmt<256>(" (%d matched)", matched);
        if (damAtOk)
            s += fmt<256>(", %d damaged parts at the intact place", damAtOk);
        if (colReplaced)
            s += fmt<256>(", COL3 -> COLL (%u spheres, %u boxes, %u faces, %zu bytes)", outCol.spheres, outCol.boxes, outCol.faces, outCol.bytes);
        else
            s += ", disc collision kept (" + colNote + ")";
        return s;
    }

    bool buildStandIn(const std::vector<uint8_t> &pcDff, const std::vector<uint8_t> &discEntry, const std::string &name,
                      std::vector<uint8_t> &out, Report *report, std::string &why)
    {
        out.clear();
        Report local;
        Report &R = report ? *report : local;
        R = Report{};
        auto fail = [&](const std::string &m) {
            why = name + ": " + m;
            return false;
        };
        // a UV animation dictionary in front of the clump: the collision and the frames are in the clump
        if (const size_t at = core::rw::pc::clumpStart(pcDff.data(), pcDff.size()); at > 0 && at < pcDff.size())
            return buildStandIn(std::vector<uint8_t>(pcDff.begin() + static_cast<std::ptrdiff_t>(at), pcDff.end()), discEntry, name, out, report, why);
        std::string err;
        Layout dl, pl;
        if (!layoutOf(discEntry, dl, err))
            return fail("disc DFF: " + err);
        if (!layoutOf(pcDff, pl, err))
            return fail("PC DFF: " + err);
        if (core::rw::pc::dffPlatform(discEntry.data(), discEntry.size()) != "PS2")
            return fail("the disc entry is not a console DFF");
        if (core::rw::pc::dffPlatform(pcDff.data(), pcDff.size()) != "PC")
            return fail("the mod file is not a PC DFF");
        if (!dl.hasCol)
            return fail("the disc DFF has no embedded collision chunk");
        if (!parseCollBody(discEntry.data() + dl.col.body, dl.col.size, R.discCol, err))
            return fail("disc collision body does not parse: " + err);

        core::rw::pc::Clump disc, pc;
        if (!core::rw::pc::parseDff(discEntry.data(), discEntry.size(), disc, err))
            return fail("disc DFF: " + err);
        if (!core::rw::pc::parseDff(pcDff.data(), pcDff.size(), pc, err))
            return fail("PC DFF: " + err);
        if (disc.frames.size() != dl.frames || pc.frames.size() != pl.frames)
            return fail("frame lists disagree with their structs");
        R.pcFrames = int(pc.frames.size());
        R.discFrames = int(disc.frames.size());
        if (damOkEnabled())
            R.damAtOk = damagedAtOk(pc); // [sa] HDPARTS: a `_dam` frame where the game shows it (its `_ok` sibling's place)

        // ---- frames: by name, the n-th frame of a name against the n-th of the other file; roots are the clump's placement
        std::map<std::string, std::vector<int>> pcByName;
        for (size_t i = 0; i < pc.frames.size(); ++i)
            if (pc.frames[i].parent >= 0 && !pc.frames[i].name.empty())
                pcByName[pc.frames[i].name].push_back(int(i));
        std::map<std::string, size_t> used;
        std::vector<int> pcOf(disc.frames.size(), -1);
        std::vector<char> pcTaken(pc.frames.size(), 0);
        for (size_t i = 0; i < disc.frames.size(); ++i)
        {
            const auto &f = disc.frames[i];
            if (f.parent < 0 || f.name.empty())
                continue;
            auto it = pcByName.find(f.name);
            size_t &k = used[f.name];
            if (it != pcByName.end() && k < it->second.size())
            {
                pcOf[i] = it->second[k++];
                pcTaken[size_t(pcOf[i])] = 1;
            }
        }
        std::vector<uint8_t> dff(discEntry.begin(), discEntry.begin() + std::min(discEntry.size(), dl.clumpEnd));
        std::vector<core::rw::pc::Mat> abs(disc.frames.size());
        for (size_t i = 0; i < disc.frames.size(); ++i)
        {
            const auto &f = disc.frames[i];
            core::rw::pc::Mat local = f.local;
            if (f.parent >= 0 && pcOf[i] >= 0)
            {
                const core::rw::pc::Mat want = pc.frames[size_t(pcOf[i])].ltm;
                const core::rw::pc::Mat par = abs[size_t(f.parent)];
                local = core::rw::pc::mul(core::rw::pc::inverse(par), want);
                bool ok = true;
                float diff = 0;
                const float *a = &local.right[0], *b = &f.local.right[0];
                for (int k = 0; k < 12; ++k)
                {
                    ok = ok && std::isfinite(a[k]);
                    diff = std::max(diff, std::fabs(a[k] - b[k]));
                }
                if (!ok)
                    return fail("frame " + f.name + " would get a non-finite matrix");
                ++R.matched;
                R.matchedNames.push_back(f.name);
                if (diff > 1e-5f)
                {
                    ++R.moved;
                    uint8_t *p = &dff[dl.frameStruct + i * 56];
                    // right, up, at, pos: 12 floats, then the parent and flags words stay
                    std::memcpy(p, a, 48);
                }
                else
                    local = f.local;
            }
            else
            {
                R.discOnlyNames.push_back(f.name.empty() ? std::string("(unnamed ") + std::to_string(i) + ")" : f.name);
            }
            abs[i] = f.parent < 0 ? core::rw::pc::Mat{} : core::rw::pc::mul(abs[size_t(f.parent)], local);
        }
        for (size_t i = 0; i < pc.frames.size(); ++i)
            if (pc.frames[i].parent >= 0 && !pcTaken[i])
                R.pcOnlyNames.push_back(pc.frames[i].name.empty() ? std::string("(unnamed ") + std::to_string(i) + ")" : pc.frames[i].name);
        if (R.matched == 0)
            return fail("no frame name in common with the disc DFF");

        // ---- the PC body box (as `moddraw bounds`: non-wheel, non-dummy atomics, in the vehicle's space)
        {
            bool any = false;
            for (const auto &a : pc.atomics)
            {
                const auto &f = pc.frames[size_t(a.frame)];
                const std::string &n = f.name;
                auto has = [&](const char *s) { return n.find(s) != std::string::npos; };
                if (n.rfind("wheel", 0) == 0 || has("_dummy") || has("_dam") || has("_vlo") || has("lod") || n.rfind("extra", 0) == 0)
                    continue;
                const auto &g = pc.geometries[size_t(a.geometry)];
                if (g.numVertices == 0 || g.meshes.empty())
                    continue;
                for (int c = 0; c < 8; ++c)
                {
                    const float p[3] = {(c & 1 ? g.boundsMax : g.boundsMin)[0], (c & 2 ? g.boundsMax : g.boundsMin)[1], (c & 4 ? g.boundsMax : g.boundsMin)[2]};
                    float o[3];
                    core::rw::pc::apply(f.ltm, p, o);
                    for (int i = 0; i < 3; ++i)
                    {
                        R.bodyMin[i] = any ? std::min(R.bodyMin[i], o[i]) : o[i];
                        R.bodyMax[i] = any ? std::max(R.bodyMax[i], o[i]) : o[i];
                    }
                    any = true;
                }
            }
            R.body = any;
        }

        // ---- collision
        std::vector<uint8_t> newBody;
        bool replace = false;
        if (!pl.hasCol)
            R.colNote = "PC file has no collision chunk";
        else if (!convertCol3ToColl(pcDff.data() + pl.col.body, pl.col.size, newBody, R.pcCol, err))
        {
            R.colNote = err;
            if (err.find("scratchpad") != std::string::npos)
                return fail(err); // the design's rule: over the limit, the whole stand-in is refused
        }
        else
        {
            // Sanity gate: the PC collision box must agree on its length and width with the model's own body box or with the
            // disc car's collision box (1 m). The body box alone is not reliable (it leaves out the wheels, trailers, turrets,
            // and the tram's body is not found), the disc box alone is not either (the HD cars are 0.3 .. 1 m off the disc's).
            // Only a collision that matches neither, a mis-exported or foreign one, keeps the disc's collision.
            for (int k = 0; k < 2; ++k)
            {
                const float ext = R.pcCol.max[k] - R.pcCol.min[k], disc = R.discCol.max[k] - R.discCol.min[k];
                float d = std::fabs(ext - disc);
                if (R.body)
                    d = std::min(d, std::fabs(ext - (R.bodyMax[k] - R.bodyMin[k])));
                R.bodyGap = std::max(R.bodyGap, d);
            }
            if (R.bodyGap > 1.5f)
                R.colNote = fmt<256>("PC collision box is %.2f m off both the model's body box and the disc car's collision", R.bodyGap);
            else
                replace = true;
        }
        R.outCol = R.discCol;
        R.colReplaced = replace;
        if (replace)
        {
            R.outCol = R.pcCol;
            R.outCol.bytes = newBody.size();
            // the console record has only the vertices the faces use
            R.outCol.lines = 0;
            ColInfo chk;
            if (!parseCollBody(newBody.data(), newBody.size(), chk, err))
                return fail("converted collision fails the reference parser: " + err);
            R.outCol = chk;
        }

        // ---- assemble: [clump up to the collision chunk][new chunk][rest of the clump], sizes fixed, padded to a sector
        std::vector<uint8_t> res;
        const size_t oldEnd = dl.col.end;
        if (replace)
        {
            res.assign(dff.begin(), dff.begin() + dl.col.head);
            putLe32(res, kCollision);
            putLe32(res, uint32_t(newBody.size()));
            putLe32(res, dl.col.version);
            res.insert(res.end(), newBody.begin(), newBody.end());
            res.insert(res.end(), dff.begin() + oldEnd, dff.end());
            const int64_t delta = int64_t(newBody.size()) - int64_t(dl.col.size);
            wr32(res, 4, uint32_t(int64_t(le32(res.data() + 4)) + delta));
            wr32(res, dl.extHead + 4, uint32_t(int64_t(le32(dff.data() + dl.extHead + 4)) + delta));
        }
        else
            res = dff;
        R.outBytes = res.size();
        res.resize((res.size() + kSector - 1) / kSector * kSector, 0);
        out = std::move(res);

        // ---- self check: the output parses, has the PC's absolute frame positions and the intended collision
        {
            core::rw::pc::Clump chk;
            if (!core::rw::pc::parseDff(out.data(), out.size(), chk, err) || chk.frames.size() != disc.frames.size())
            {
                out.clear();
                return fail("stand-in does not parse back: " + err);
            }
            Layout ol;
            if (!layoutOf(out, ol, err) || !ol.hasCol || ol.clumpEnd != R.outBytes)
            {
                out.clear();
                return fail("stand-in layout check failed: " + err);
            }
            ColInfo oc;
            if (!parseCollBody(out.data() + ol.col.body, ol.col.size, oc, err) || oc.spheres != R.outCol.spheres || oc.boxes != R.outCol.boxes ||
                oc.faces != R.outCol.faces)
            {
                out.clear();
                return fail("stand-in collision check failed: " + err);
            }
        }
        return true;
    }
}
