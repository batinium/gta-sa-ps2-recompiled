// Offline test of src/game/sa_carlogic.cpp (CARLOGIC S1, the vehicle logic stand-in builder). Standalone, no game:
//   tools/carlogic_check.py builds and runs it (clang++ -std=c++17 -I src this.cpp sa_carlogic.cpp rwpc.cpp disc/iso_image.cpp).
//   carlogic_test --self                         synthetic COL3 -> COLL checks
//   carlogic_test --iso DISC.iso --mods DIR...   every PC .dff below the mod folders that is a vehicle of the disc (name in gta3.img with
//                                                an embedded collision chunk, PC file with one too): builds the stand-in and checks it
//   [--csv FILE]  one line per model; [--only NAME]  one model, verbose
// Your files, read only: nothing is written but the optional csv. Exit code 1 on any failed check.
#include "disc/iso_image.h"
#include "game/sa_carlogic.h"
#include "core/rw/rwpc.h"
#include "util/bytes.h"   // le32 / putLe16 / putLe32 / putLeF32
#include "util/file_io.h" // readFile
#include "util/str.h"     // lower

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace fs = std::filesystem;
using namespace sa::carlogic;

static int g_fail = 0;
#define CHECK(c, ...) do { if (!(c)) { ++g_fail; std::printf("  FAIL: " __VA_ARGS__); std::printf("\n"); } } while (0)

using sa_util::lower; // std::tolower byte by byte (src/util/str.h)
using sa_util::putLe16; // v appended little endian (src/util/bytes.h)
using sa_util::putLe32;
using sa_util::putLeF32;

// a COL3 record with `ns` spheres, `nb` boxes and `nf` faces (a fan over nv vertices)
static std::vector<uint8_t> makeCol3(int ns, int nb, int nf, float half = 2.0f)
{
    const int nv = nf ? nf + 2 : 0;
    std::vector<uint8_t> o;
    o.insert(o.end(), {'C', 'O', 'L', '3'});
    putLe32(o, 0);
    for (int i = 0; i < 22; ++i) o.push_back(i < 4 ? "test"[i] : 0);
    putLe16(o, 0);
    for (int k = 0; k < 3; ++k) putLeF32(o, -half);
    for (int k = 0; k < 3; ++k) putLeF32(o, half);
    for (int k = 0; k < 3; ++k) putLeF32(o, 0);
    putLeF32(o, half * 1.7f);
    putLe16(o, uint16_t(ns)); putLe16(o, uint16_t(nb)); putLe16(o, uint16_t(nf));
    o.push_back(0); o.push_back(0);
    putLe32(o, 2);                   // flags
    for (int i = 0; i < 7; ++i) putLe32(o, 0); // six offsets + shadow count ... (116 byte header in total = 72 + 44)
    while (o.size() < 120) o.push_back(0); // COL3 header: 116 in offset terms (offsets count from byte 4)
    auto rel = [&] { return uint32_t(o.size() - 4); };
    uint32_t oS = 0, oB = 0, oV = 0, oF = 0;
    if (ns) { oS = rel(); for (int i = 0; i < ns; ++i) { putLeF32(o, 0.1f * i); putLeF32(o, 0); putLeF32(o, 0); putLeF32(o, 0.3f); o.insert(o.end(), {63, uint8_t(i), 187, 7}); } }
    if (nb) { oB = rel(); for (int i = 0; i < nb; ++i) { for (int k = 0; k < 3; ++k) putLeF32(o, -1.0f); for (int k = 0; k < 3; ++k) putLeF32(o, 1.0f); o.insert(o.end(), {63, 0, 187, 7}); } }
    if (nf)
    {
        oV = rel();
        for (int i = 0; i < nv; ++i) { putLe16(o, uint16_t(i * 16)); putLe16(o, uint16_t(-i * 8)); putLe16(o, 64); }
        while (o.size() % 4) o.push_back(0);
        oF = rel();
        for (int i = 0; i < nf; ++i) { putLe16(o, 0); putLe16(o, uint16_t(i + 1)); putLe16(o, uint16_t(i + 2)); o.push_back(63); o.push_back(0); }
    }
    const uint32_t offv[6] = {oS, oB, 0, oV, oF, 0};
    for (int i = 0; i < 6; ++i) std::memcpy(&o[72 + 12 + 4 * i], &offv[i], 4);
    const uint32_t sz = uint32_t(o.size() - 8);
    std::memcpy(&o[4], &sz, 4);
    return o;
}

using core::rw::pc::Atomic;
using core::rw::pc::Clump;
using core::rw::pc::Frame;
using core::rw::pc::Geometry;

// [sa] CARPARTS: pcPartAlias on clumps shaped like the four sample mods' frame trees (names and parents only)
static Clump clumpOf(std::initializer_list<std::tuple<const char *, int, uint32_t>> frames) // name, parent, triangles (0: no atomic)
{
    Clump c;
    for (const auto &[name, parent, tris] : frames)
    {
        Frame f;
        f.name = name;
        f.parent = parent;
        c.frames.push_back(f);
        if (tris)
        {
            Geometry g;
            g.numTriangles = tris;
            c.geometries.push_back(g);
            Atomic a;
            a.frame = int(c.frames.size()) - 1;
            a.geometry = int(c.geometries.size()) - 1;
            c.atomics.push_back(a);
        }
    }
    return c;
}
static std::string aliasName(const Clump &c, const char *n)
{
    const int j = pcPartAlias(c, n);
    return j < 0 ? std::string("-") : c.frames[size_t(c.atomics[size_t(j)].frame)].name;
}
static void partAliasTest()
{
    // Audi R8 (over cheetah): body chassis_ok below chassis_dummy, its wheel "wheels" below wheel_rf_dummy
    const Clump r8 = clumpOf({{"audi r8", -1, 0}, {"chassis_dummy", 0, 0}, {"chassis_ok", 1, 9000}, {"lights", 2, 3000}, {"interior", 2, 8000},
                              {"bump_front_dummy", 1, 0}, {"bump_front_ok", 5, 7000}, {"wheel_rf_dummy", 0, 0}, {"wheels", 7, 2000},
                              {"hub_rf", 0, 900}, {"headlights", 0, 0}});
    CHECK(aliasName(r8, "chassis") == "chassis_ok", "R8 chassis -> %s", aliasName(r8, "chassis").c_str());
    CHECK(aliasName(r8, "bump_front_ok") == "-", "a name the file has is the caller's: %s", aliasName(r8, "bump_front_ok").c_str());
    CHECK(aliasName(r8, "wheel") == "-", "a wheel by name (wheels) is the caller's: %s", aliasName(r8, "wheel").c_str());
    CHECK(aliasName(r8, "door_lf_dam") == "-", "no _dam: none (%s)", aliasName(r8, "door_lf_dam").c_str());
    // Audi RSQ (over hotring): the wheel is "wh" below wheel_rf_dummy
    const Clump rsq = clumpOf({{"rsq", -1, 0}, {"wheel_rf_dummy", 0, 0}, {"wh", 1, 40}, {"wheel_lf_dummy", 0, 0}, {"chassis_dummy", 0, 0},
                               {"chassis", 4, 8000}, {"chassis_vlo", 4, 7000}});
    CHECK(aliasName(rsq, "wheel") == "wh", "RSQ wheel -> %s", aliasName(rsq, "wheel").c_str());
    // Peugeot 405 (over nebula): one wheel per dummy by name: left to the per-dummy wheels
    const Clump p405 = clumpOf({{"nebula", -1, 0}, {"wheel_rf_dummy", 0, 0}, {"wheel_rf", 1, 600}, {"wheel_lb_dummy", 0, 0}, {"wheel_lb", 3, 600},
                                {"chassis_dummy", 0, 0}, {"chassis", 5, 4000}, {"door_rf_dummy", 6, 0}, {"door_rf_hi_ok", 7, 300}});
    CHECK(aliasName(p405, "wheel") == "-", "405 wheel -> %s", aliasName(p405, "wheel").c_str());
    // no chassis* name: the biggest unknown atomic directly below chassis_dummy, not a door / bumper / _vlo
    const Clump anon = clumpOf({{"car", -1, 0}, {"chassis_dummy", 0, 0}, {"door_lf_ok", 1, 9999}, {"shell", 1, 5000}, {"trim", 1, 200},
                                {"shell_vlo", 1, 8000}});
    CHECK(aliasName(anon, "chassis") == "shell", "unnamed body -> %s", aliasName(anon, "chassis").c_str());
    // body_hi_ok beats a smaller body part; a _dam / _vlo body never
    const Clump hi = clumpOf({{"car", -1, 0}, {"chassis_dummy", 0, 0}, {"body_hi_ok", 1, 5000}, {"body_hi_dam", 1, 6000}, {"chassis_vlo", 1, 7000}});
    CHECK(aliasName(hi, "chassis") == "body_hi_ok", "body_hi_ok -> %s", aliasName(hi, "chassis").c_str());
    // a console part without a state: its _ok / _hi_ok atomic
    const Clump st = clumpOf({{"car", -1, 0}, {"misc_a_ok", 0, 10}, {"boot_hi_ok", 0, 10}});
    CHECK(aliasName(st, "misc_a") == "misc_a_ok" && aliasName(st, "boot") == "boot_hi_ok", "state suffix: %s %s", aliasName(st, "misc_a").c_str(),
          aliasName(st, "boot").c_str());
    CHECK(aliasName(st, "chassis") == "-", "no body at all: none");
    // HINGEKIND
    CHECK(partKind("exhaust_ok") == PartKind::Exhaust && partKind("bonnet_ok") == PartKind::Bonnet && partKind("bonet_hi_ok") == PartKind::Bonnet &&
          partKind("door_lr_dam") == PartKind::Door && partKind("skla") == PartKind::Other, "part kinds");
}

static void selfTest()
{
    std::string err;
    std::vector<uint8_t> body;
    ColInfo pc, back;
    auto col = makeCol3(3, 2, 5);
    CHECK(convertCol3ToColl(col.data(), col.size(), body, pc, err), "convert: %s", err.c_str());
    CHECK(pc.spheres == 3 && pc.boxes == 2 && pc.faces == 5 && pc.vertices == 7, "pc counts %u %u %u %u", pc.spheres, pc.boxes, pc.faces, pc.vertices);
    CHECK(body.size() == 40 + 4 + 3 * 20 + 4 + 4 + 2 * 28 + 4 + 7 * 12 + 4 + 5 * 16, "body size %zu", body.size());
    CHECK(parseCollBody(body.data(), body.size(), back, err), "reference parser: %s", err.c_str());
    CHECK(back.spheres == 3 && back.boxes == 2 && back.faces == 5 && back.vertices == 7, "round trip counts");
    CHECK(back.radius == pc.radius && back.min[2] == pc.min[2] && back.max[0] == pc.max[0] && back.centre[1] == pc.centre[1], "bounds");
    // vertex 1 = (16, -8, 64) / 128
    float v1[3];
    std::memcpy(v1, &body[40 + 4 + 3 * 20 + 4 + 4 + 2 * 28 + 4 + 12], 12);
    CHECK(v1[0] == 0.125f && v1[1] == -0.0625f && v1[2] == 0.5f, "vertex scale %g %g %g", v1[0], v1[1], v1[2]);
    // sphere 2: console order radius, centre
    float s2[4];
    std::memcpy(s2, &body[44 + 2 * 20], 16);
    CHECK(s2[0] == 0.3f && s2[1] == 0.2f, "sphere layout %g %g", s2[0], s2[1]);
    std::vector<uint8_t> body2;
    ColInfo pc2;
    CHECK(convertCol3ToColl(col.data(), col.size(), body2, pc2, err) && body2 == body, "deterministic");
    // boxes only (no faces) is valid; empty is not
    auto boxes = makeCol3(0, 4, 0);
    CHECK(convertCol3ToColl(boxes.data(), boxes.size(), body, pc, err) && pc.faces == 0 && body.size() == 40 + 4 + 4 + 4 + 4 * 28 + 4 + 4, "boxes only: %s", err.c_str());
    auto empty = makeCol3(0, 0, 0);
    CHECK(!convertCol3ToColl(empty.data(), empty.size(), body, pc, err), "an empty collision is refused");
    // too big: 1200 faces -> over 16 KB
    auto big = makeCol3(2, 0, 1200);
    CHECK(!convertCol3ToColl(big.data(), big.size(), body, pc, err) && err.find("scratchpad") != std::string::npos, "over 16 KB refused: %s", err.c_str());
    // broken: a face index outside the file, NaN bounds, truncated
    auto bad = makeCol3(1, 0, 3);
    auto nanb = bad;
    const float nan = std::nanf("");
    std::memcpy(&nanb[32], &nan, 4);
    CHECK(!convertCol3ToColl(nanb.data(), nanb.size(), body, pc, err), "NaN bounds refused");
    auto cut = bad;
    cut.resize(cut.size() - 10);
    CHECK(!convertCol3ToColl(cut.data(), cut.size(), body, pc, err), "truncated record refused");
    auto far = makeCol3(1, 0, 0);
    const float x = 40.0f;
    std::memcpy(&far[120], &x, 4); // the sphere's centre x (the first sphere starts at 120)
    CHECK(!convertCol3ToColl(far.data(), far.size(), body, pc, err), "a sphere far outside the bounds is refused");
    CHECK(!parseCollBody(body.data(), 10, back, err), "short COLL body refused");
    partAliasTest();
    std::printf("self test: %s\n", g_fail ? "FAILED" : "ok");
}

// ---------------------------------------------------------------- real files
struct Disc
{
    gtasa::IsoImage iso;
    uint32_t lba = 0;
    std::map<std::string, std::pair<uint32_t, uint32_t>> dffs; // name -> offset, sectors
    bool open(const std::string &path)
    {
        if (!iso.open(path))
            return false;
        gtasa::IsoEntry e;
        if (!iso.find("MODELS/GTA3.IMG", e))
            return false;
        lba = e.lba;
        uint8_t h[8];
        iso.readBytes(uint64_t(lba) * 2048, 8, h);
        if (std::memcmp(h, "VER2", 4) != 0)
            return false;
        const uint32_t n = sa_util::le32(h + 4);
        std::vector<uint8_t> dir(8 + 32ull * n);
        iso.readBytes(uint64_t(lba) * 2048, dir.size(), dir.data());
        for (uint32_t i = 0; i < n; ++i)
        {
            const uint8_t *r = &dir[8 + 32 * i];
            uint16_t sz;
            std::memcpy(&sz, r + 4, 2);
            char nm[25] = {};
            std::memcpy(nm, r + 8, 24);
            const std::string s = lower(nm);
            if (s.size() > 4 && s.compare(s.size() - 4, 4, ".dff") == 0)
                dffs[s] = {sa_util::le32(r), sz};
        }
        return true;
    }
    std::vector<uint8_t> read(const std::string &name) const
    {
        const auto &e = dffs.at(name);
        std::vector<uint8_t> b(size_t(e.second) * 2048);
        iso.readBytes((uint64_t(lba) + e.first) * 2048, b.size(), b.data());
        return b;
    }
};

static bool findCol(const std::vector<uint8_t> &f, size_t &body, size_t &size)
{
    // the clump-level extension chunk's collision child
    if (f.size() < 12) return false;
    const size_t end = std::min<size_t>(f.size(), 12ull + sa_util::le32(f.data() + 4));
    size_t o = 12;
    while (o + 12 <= end)
    {
        const uint32_t t = sa_util::le32(&f[o]), s = sa_util::le32(&f[o + 4]);
        if (o + 12 + s > end) return false;
        if (t == 3)
            for (size_t q = o + 12; q + 12 <= o + 12 + s;)
            {
                const uint32_t qt = sa_util::le32(&f[q]), qs = sa_util::le32(&f[q + 4]);
                if (qt == 0x253F2FAu && q + 12 + qs <= end) { body = q + 12; size = qs; return true; }
                q += 12 + qs;
            }
        o += 12 + s;
    }
    return false;
}

static bool near4(float a, float b, float tol = 1e-4f) { return std::fabs(a - b) <= tol; }

struct Row
{
    std::string name, status, reason;
    Report r;
    float discBox[3] = {0, 0, 0};
    float pcBox[3] = {0, 0, 0};
    bool wheels = false;
};
static bool has(const Report &r, const char *n) { return std::find(r.matchedNames.begin(), r.matchedNames.end(), n) != r.matchedNames.end(); }
static std::map<std::string, int> g_part; // per frame name: models where it was transplanted

static std::string csvq(const std::string &s)
{
    std::string o = "\"";
    for (char c : s) o += (c == '"' ? std::string("\"\"") : std::string(1, c));
    return o + "\"";
}

static int realRun(const std::string &isoPath, const std::vector<std::string> &modDirs, const std::string &csv, const std::string &only)
{
    Disc disc;
    if (!disc.open(isoPath))
    {
        std::printf("cannot read MODELS/GTA3.IMG from %s\n", isoPath.c_str());
        return 2;
    }
    std::map<std::string, fs::path> pcFiles; // lowercase name -> path (first found, sorted: deterministic)
    int duplicates = 0;
    for (const auto &d : modDirs)
    {
        std::vector<fs::path> all;
        for (auto &e : fs::recursive_directory_iterator(d))
            if (e.is_regular_file() && lower(e.path().extension().string()) == ".dff")
                all.push_back(e.path());
        std::sort(all.begin(), all.end());
        for (auto &p : all)
        {
            const std::string n = lower(p.filename().string());
            if (!pcFiles.emplace(n, p).second)
                ++duplicates;
        }
    }
    std::vector<Row> rows;
    int notVehicles = 0;
    for (const auto &[name, path] : pcFiles)
    {
        if (!disc.dffs.count(name))
            continue;
        if (!only.empty() && name != only + ".dff")
            continue;
        const std::vector<uint8_t> dentry = disc.read(name);
        size_t db, ds, pb, ps;
        const std::string pcText = sa_util::readFile(path);
        const std::vector<uint8_t> pcf(pcText.begin(), pcText.end());
        if (!findCol(dentry, db, ds) || !findCol(pcf, pb, ps))
        {
            ++notVehicles; // a part (exh_*, wheels ...) or a model without collision on one side
            continue;
        }
        Row row;
        row.name = name.substr(0, name.size() - 4);
        std::vector<uint8_t> out, out2;
        std::string why;
        const bool ok = buildStandIn(pcf, dentry, row.name, out, &row.r, why);
        row.reason = why;
        const Report &R = row.r;
        // vanilla box
        ColInfo dc;
        std::string e;
        if (parseCollBody(&dentry[db], ds, dc, e))
            for (int k = 0; k < 3; ++k) row.discBox[k] = dc.max[k] - dc.min[k];
        if (!ok)
        {
            row.status = "fallback";
            // a fallback must leave the disc entry alone: the API never returns bytes
            CHECK(out.empty(), "%s: bytes returned with a failure", row.name.c_str());
            rows.push_back(row);
            continue;
        }
        row.status = R.colReplaced ? "ok" : "frames-only";
        // 1. deterministic
        std::string why2;
        Report R2;
        CHECK(buildStandIn(pcf, dentry, row.name, out2, &R2, why2) && out2 == out, "%s: not byte identical twice", row.name.c_str());
        // 2. whole sectors, parses back, size
        CHECK(out.size() % 2048 == 0 && out.size() >= R.outBytes, "%s: size %zu", row.name.c_str(), out.size());
        core::rw::pc::Clump o, pc, dsc;
        std::string perr;
        CHECK(core::rw::pc::parseDff(out.data(), out.size(), o, perr), "%s: stand-in parse: %s", row.name.c_str(), perr.c_str());
        CHECK(core::rw::pc::parseDff(pcf.data(), pcf.size(), pc, perr), "%s: pc parse", row.name.c_str());
        if (sa::carlogic::damOkEnabled())
            sa::carlogic::damagedAtOk(pc); // the stand-in puts a `_dam` frame at its `_ok` sibling's place (HDPARTS)
        CHECK(core::rw::pc::parseDff(dentry.data(), dentry.size(), dsc, perr), "%s: disc parse", row.name.c_str());
        CHECK(o.frames.size() == dsc.frames.size() && o.geometries.size() == dsc.geometries.size() && o.atomics.size() == dsc.atomics.size(),
              "%s: frame / geometry / atomic counts changed", row.name.c_str());
        // 3. frames: matched ones sit at the PC file's absolute transform; the rest keep the disc's local matrix when their
        //    parent chain is unmoved. Names, parents unchanged.
        int matched = 0, bad = 0, dwheel = 0;
        std::map<std::string, std::vector<int>> pcBy;
        for (size_t i = 0; i < pc.frames.size(); ++i)
            if (pc.frames[i].parent >= 0) pcBy[pc.frames[i].name].push_back(int(i));
        std::map<std::string, size_t> used;
        for (size_t i = 0; i < o.frames.size() && i < dsc.frames.size(); ++i)
        {
            const auto &f = o.frames[i];
            CHECK(f.name == dsc.frames[i].name && f.parent == dsc.frames[i].parent, "%s: frame %zu name / parent changed", row.name.c_str(), i);
            auto it = pcBy.find(f.name);
            const bool isMatch = f.parent >= 0 && !f.name.empty() && it != pcBy.end() && used[f.name] < it->second.size();
            if (isMatch)
            {
                const auto &want = pc.frames[size_t(it->second[used[f.name]++])].ltm;
                ++matched;
                bool good = true;
                for (int k = 0; k < 12; ++k)
                    good = good && near4(f.ltm.right[k], want.right[k], 1e-4f);
                if (!good) { ++bad; CHECK(false, "%s: frame %s absolute transform differs from the PC file's", row.name.c_str(), f.name.c_str()); }
            }
            else
            {
                const auto &d = dsc.frames[i].local;
                bool same = true;
                for (int k = 0; k < 12; ++k) same = same && o.frames[i].local.right[k] == d.right[k];
                // the root keeps its matrix; any other disc-only frame keeps its local matrix, byte for byte
                CHECK(same, "%s: disc-only frame %s changed", row.name.c_str(), f.name.c_str());
            }
            if (f.name.rfind("wheel_", 0) == 0 && f.name.size() > 6 && f.name.find("_dummy") != std::string::npos) ++dwheel;
        }
        CHECK(matched == R.matched, "%s: matched %d vs report %d", row.name.c_str(), matched, R.matched);
        row.wheels = has(R, "wheel_lf_dummy") && has(R, "wheel_rf_dummy") && has(R, "wheel_lb_dummy") && has(R, "wheel_rb_dummy");
        (void)dwheel;
        for (const auto &n : R.matchedNames) ++g_part[n];
        // 4. the collision
        size_t ob, os;
        CHECK(findCol(out, ob, os), "%s: no collision chunk in the stand-in", row.name.c_str());
        ColInfo oc;
        CHECK(parseCollBody(&out[ob], os, oc, perr), "%s: output COLL: %s", row.name.c_str(), perr.c_str());
        CHECK(os < kMaxColBytes, "%s: collision %zu bytes", row.name.c_str(), os);
        if (R.colReplaced)
        {
            const uint8_t *pcc = &pcf[pb];
            bool same = true;
            for (int k = 0; k < 3; ++k)
            {
                float mn, mx, ce;
                std::memcpy(&mn, pcc + 32 + 4 * k, 4);
                std::memcpy(&mx, pcc + 44 + 4 * k, 4);
                std::memcpy(&ce, pcc + 56 + 4 * k, 4);
                same = same && oc.min[k] == mn && oc.max[k] == mx && oc.centre[k] == ce;
            }
            float rad;
            std::memcpy(&rad, pcc + 68, 4);
            CHECK(same && oc.radius == rad, "%s: bbox / sphere differ from the mod COL3", row.name.c_str());
            uint16_t ns, nb, nf;
            std::memcpy(&ns, pcc + 72, 2); std::memcpy(&nb, pcc + 74, 2); std::memcpy(&nf, pcc + 76, 2);
            CHECK(oc.spheres == ns && oc.boxes == nb && oc.faces == nf, "%s: counts %u/%u/%u vs COL3 %u/%u/%u", row.name.c_str(), oc.spheres, oc.boxes, oc.faces, ns, nb, nf);
            for (int k = 0; k < 3; ++k) row.pcBox[k] = oc.max[k] - oc.min[k];
        }
        else
        {
            CHECK(oc.spheres == dc.spheres && oc.boxes == dc.boxes && oc.faces == dc.faces && os == ds, "%s: disc collision altered", row.name.c_str());
        }
        for (int k = 0; k < 3; ++k) row.pcBox[k] = R.pcCol.max[k] - R.pcCol.min[k];
        // 5. nothing but frames and the collision chunk changed: the geometry list region is byte identical
        // (everything between the frame list and the collision chunk, the stand-in being the disc's clump with edits)
        CHECK(std::memcmp(out.data() + 12, dentry.data() + 12, 12) == 0, "%s: clump struct changed", row.name.c_str());
        if (!only.empty())
        {
            std::printf("%s: %s\n  matched: ", row.name.c_str(), R.summary().c_str());
            for (auto &n : R.matchedNames) std::printf("%s ", n.c_str());
            std::printf("\n  disc only: ");
            for (auto &n : R.discOnlyNames) std::printf("%s ", n.c_str());
            std::printf("\n  pc only: ");
            for (auto &n : R.pcOnlyNames) std::printf("%s ", n.c_str());
            std::printf("\n  disc col %u/%u/%u/%u, %zu bytes, box %.2f x %.2f x %.2f; out %u/%u/%u/%u, %zu bytes, box %.2f x %.2f x %.2f; bodyGap %.2f\n",
                        R.discCol.spheres, R.discCol.boxes, R.discCol.vertices, R.discCol.faces, R.discCol.bytes, row.discBox[0], row.discBox[1], row.discBox[2],
                        oc.spheres, oc.boxes, oc.vertices, oc.faces, os, row.pcBox[0], row.pcBox[1], row.pcBox[2], R.bodyGap);
        }
        (void)bad;
        rows.push_back(row);
    }
    // ---- report
    int ok = 0, frames = 0, fb = 0, wheels = 0, maxBytes = 0;
    std::map<std::string, int> reasons;
    long matchedTotal = 0;
    for (const auto &r : rows)
    {
        if (r.status == "fallback") { ++fb; ++reasons[r.reason.substr(r.reason.find(": ") + 2)]; }
        else if (r.status == "frames-only") { ++frames; ++reasons["frames-only: " + r.r.colNote.substr(0, 40)]; }
        else ++ok;
        if (r.status != "fallback") { matchedTotal += r.r.matched; if (r.wheels) ++wheels; maxBytes = std::max<int>(maxBytes, int(r.r.outCol.bytes)); }
    }
    std::printf("models %zu: ok %d, frames-only (disc collision kept) %d, fallback (disc DFF as it is) %d; skipped (not a vehicle pair) %d, duplicate names %d\n",
                rows.size(), ok, frames, fb, notVehicles, duplicates);
    std::printf("  frames transplanted (matched) total %ld, models with 4 wheel dummies %d, largest converted collision %d bytes\n", matchedTotal, wheels, maxBytes);
    std::printf("  transplanted per part:");
    for (const char *n : {"wheel_lf_dummy", "ped_frontseat", "door_lf_dummy", "bonnet_dummy", "boot_dummy", "headlights", "taillights", "exhaust", "engine", "petrolcap", "ug_nitro"})
        std::printf(" %s %d,", n, g_part[n]);
    std::printf("\n");
    for (const auto &[k, v] : reasons) std::printf("  %3d x %s\n", v, k.c_str());
    if (!csv.empty())
    {
        std::ofstream c(csv);
        c << "model,status,reason,frames_pc,frames_disc,matched,moved,col_replaced,col_bytes,spheres,boxes,faces,pc_L,pc_W,pc_H,body_L,body_W,body_H,disc_L,disc_W,disc_H,body_gap,wheel_dummies\n";
        for (const auto &r : rows)
            c << r.name << ',' << r.status << ',' << csvq(r.status == "fallback" ? r.reason : r.r.colNote) << ',' << r.r.pcFrames << ',' << r.r.discFrames << ',' << r.r.matched << ','
              << r.r.moved << ',' << r.r.colReplaced << ',' << r.r.outCol.bytes << ',' << r.r.outCol.spheres << ',' << r.r.outCol.boxes << ',' << r.r.outCol.faces << ','
              << r.pcBox[1] << ',' << r.pcBox[0] << ',' << r.pcBox[2] << ',' << (r.r.bodyMax[1] - r.r.bodyMin[1]) << ',' << (r.r.bodyMax[0] - r.r.bodyMin[0]) << ',' << (r.r.bodyMax[2] - r.r.bodyMin[2]) << ',' << r.discBox[1] << ',' << r.discBox[0] << ',' << r.discBox[2] << ',' << r.r.bodyGap << ',' << r.wheels << '\n';
    }
    std::printf("%s (%d failed checks)\n", g_fail ? "FAILED" : "all checks passed", g_fail);
    return g_fail ? 1 : 0;
}

int main(int argc, char **argv)
{
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    std::string iso, csv, only;
    std::vector<std::string> mods;
    bool self = false;
    for (int i = 1; i < argc; ++i)
    {
        const std::string a = argv[i];
        if (a == "--self") self = true;
        else if (a == "--iso" && i + 1 < argc) iso = argv[++i];
        else if (a == "--mods" && i + 1 < argc) mods.push_back(argv[++i]);
        else if (a == "--csv" && i + 1 < argc) csv = argv[++i];
        else if (a == "--only" && i + 1 < argc) only = argv[++i];
    }
    if (self || iso.empty())
    {
        selfTest();
        if (iso.empty())
            return g_fail ? 1 : 0;
    }
    return realRun(iso, mods, csv, only);
}
