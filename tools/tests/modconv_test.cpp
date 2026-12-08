// Unit test for src/game/sa_modconv.cpp (animation .ifp checks / merge, collision COL3 -> COL2). Standalone, no game data:
//   clang++ -std=c++20 -O1 -I src tools/tests/modconv_test.cpp src/game/sa_modconv.cpp -o <out>/modconv_test
//   <out>/modconv_test                         built-in tests (synthetic ANP3 files: merge by name, malformed files)
//   <out>/modconv_test --convert IN.col OUT.col  COL3 / COL4 entries -> COL2 (tools/tests/col3_test.py drives this)
//   <out>/modconv_test --scan FILE ...           what the checks say about .ifp / .col files you own
//   <out>/modconv_test --merge DISC.ifp MOD.ifp [OUT.ifp]   the merge report (and the merged file)
// Exit code 1 on any failure.
#include "game/sa_modconv.h"
#include "util/bytes.h"   // putLe32
#include "util/file_io.h" // readBytes / writeFile

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace gtasa::mods::conv;

static int g_fail = 0;
#define CHECK(c, ...) do { if (!(c)) { ++g_fail; std::printf("  FAIL line %d: ", __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

using sa_util::readBytes; // the whole file as bytes (src/util/file_io.h)
using sa_util::writeFile; // the bytes as the whole file, parent folders made
using sa_util::putLe32;   // x appended little endian (src/util/bytes.h)

// ---- a tiny ANP3 writer ----
struct Seq
{
    std::string name;
    uint32_t type = 3;
    uint32_t frames = 2;
    int32_t bone = 0;
    uint8_t fill = 1;
};
struct Anim
{
    std::string name;
    std::vector<Seq> seqs;
    int32_t frameDataDelta = 0; // added to the correct frame data size (malformed files)
};
static void putName(std::vector<uint8_t> &v, const std::string &s, char junk = 'J')
{
    std::vector<uint8_t> n(24, static_cast<uint8_t>(junk)); // exporter garbage after the zero, as in real files
    std::memcpy(n.data(), s.data(), std::min<size_t>(s.size(), 23));
    n[std::min<size_t>(s.size(), 23)] = 0;
    v.insert(v.end(), n.begin(), n.end());
}
static std::vector<uint8_t> makeIfp(const std::string &pack, const std::vector<Anim> &anims)
{
    static const uint32_t size[5] = {0, 20, 32, 10, 16};
    std::vector<uint8_t> v{'A', 'N', 'P', '3', 0, 0, 0, 0};
    putName(v, pack, 0);
    putLe32(v, static_cast<uint32_t>(anims.size()));
    for (const Anim &a : anims)
    {
        putName(v, a.name);
        uint32_t fd = 0;
        auto bytes = [&](const Seq &s) { return s.frames * (s.type <= 4 ? size[s.type] : 10); };
        for (const Seq &s : a.seqs)
            fd += bytes(s);
        putLe32(v, static_cast<uint32_t>(a.seqs.size()));
        putLe32(v, static_cast<uint32_t>(static_cast<int32_t>(fd) + a.frameDataDelta));
        putLe32(v, 1);
        for (const Seq &s : a.seqs)
        {
            putName(v, s.name);
            putLe32(v, s.type);
            putLe32(v, s.frames);
            putLe32(v, static_cast<uint32_t>(s.bone));
            v.insert(v.end(), bytes(s), s.fill);
        }
    }
    const uint32_t sz = static_cast<uint32_t>(v.size() - 8);
    std::memcpy(v.data() + 4, &sz, 4);
    return v;
}
static Anim anim(const std::string &name, uint8_t fill, uint32_t type = 3)
{
    return Anim{name, {Seq{"Root", 4, 3, 0, fill}, Seq{"Spine", type, 2, 2, fill}, Seq{"Head", 3, 2, 5, fill}}};
}

static void testIfp()
{
    std::printf("ifp: parse\n");
    const auto disc = makeIfp("ped", {anim("walk_civi", 1), anim("run_civi", 2), anim("idle_stance", 3), anim("abseil", 4)});
    Ifp info;
    std::string err;
    CHECK(parseIfp(disc.data(), disc.size(), info, err), "disc parse: %s", err.c_str());
    CHECK(info.anims.size() == 4 && info.pack == "ped" && info.unknownBones.empty(), "disc info");

    std::printf("ifp: merge by name (missing, extra, changed, case, other order)\n");
    {
        const auto mod = makeIfp("PED", {anim("RUN_CIVI", 9), anim("walk_civi", 1), anim("new_dance", 7), anim("abseil", 8, 1)});
        IfpMerge m;
        CHECK(mergeIfp(disc, mod, m, err), "merge: %s", err.c_str());
        CHECK(m.fromMod == 3 && m.keptDisc == 1 && m.dropped == 1 && m.changed == 2 && m.uncompressed == 1 && !m.packRenamed, "counts %d %d %d %d %d",
              m.fromMod, m.keptDisc, m.dropped, m.changed, m.uncompressed);
        Ifp out;
        CHECK(parseIfp(m.data.data(), m.data.size(), out, err), "merged parse: %s", err.c_str());
        CHECK(out.anims.size() == 4 && out.pack == "ped", "merged has the disc's list (%zu, %s)", out.anims.size(), out.pack.c_str());
        const char *order[4] = {"walk_civi", "RUN_CIVI", "idle_stance", "abseil"};
        for (size_t i = 0; i < out.anims.size() && i < 4; ++i)
            CHECK(out.anims[i].name == order[i], "order %zu: %s", i, out.anims[i].name.c_str());
        // idle_stance kept from the disc byte for byte
        CHECK(out.anims[2].bytes == info.anims[2].bytes &&
                  std::memcmp(m.data.data() + out.anims[2].offset, disc.data() + info.anims[2].offset, info.anims[2].bytes) == 0, "kept disc bytes");
        std::printf("  note: %s\n", m.note().c_str());
    }
    std::printf("ifp: identical file\n");
    {
        IfpMerge m;
        CHECK(mergeIfp(disc, disc, m, err) && m.data == disc && m.changed == 0 && m.fromMod == 4, "identical merge");
    }
    std::printf("ifp: no animation in common\n");
    {
        IfpMerge m;
        CHECK(!mergeIfp(disc, makeIfp("ped", {anim("foo", 1)}), m, err), "should refuse");
        std::printf("  refused: %s\n", err.c_str());
    }
    std::printf("ifp: malformed files are refused\n");
    struct Bad
    {
        const char *what;
        std::vector<uint8_t> data;
    };
    std::vector<Bad> bad;
    bad.push_back({"ANPK", [] { auto d = makeIfp("ped", {anim("a", 1)}); std::memcpy(d.data(), "ANPK", 4); return d; }()});
    bad.push_back({"cut short", [&] { auto d = disc; d.resize(d.size() - 7); return d; }()});
    bad.push_back({"frame type 7", makeIfp("ped", {Anim{"a", {Seq{"Root", 7, 2, 0, 1}}}})});
    bad.push_back({"frame data size too small", [] { Anim a = anim("a", 1); a.frameDataDelta = -2; return makeIfp("ped", {a}); }()});
    bad.push_back({"sequence without frames", makeIfp("ped", {Anim{"a", {Seq{"Root", 3, 0, 0, 1}}}})});
    bad.push_back({"zero animations", makeIfp("ped", {})});
    bad.push_back({"count past the end", [&] { auto d = disc; uint32_t n = 5; std::memcpy(d.data() + 32, &n, 4); return d; }()});
    bad.push_back({"name without zero", [&] { auto d = disc; std::memset(d.data() + 36, 'x', 24); return d; }()});
    bad.push_back({"huge frame count", [] { auto d = makeIfp("ped", {Anim{"a", {Seq{"Root", 3, 1, 0, 1}}}}); uint32_t n = 0x40000000; std::memcpy(d.data() + 36 + 36 + 28, &n, 4); return d; }()});
    for (const Bad &b : bad)
    {
        Ifp x;
        std::string e;
        const bool ok = parseIfp(b.data.data(), b.data.size(), x, e);
        CHECK(!ok, "%s: accepted", b.what);
        IfpMerge m;
        CHECK(!mergeIfp(disc, b.data, m, e), "%s: merged", b.what);
        std::printf("  %-26s -> %s\n", b.what, e.c_str());
    }
    std::printf("ifp: unknown bone ids are listed, not refused\n");
    {
        auto d = makeIfp("ped", {Anim{"a", {Seq{"Root", 3, 2, 0, 1}, Seq{"Tail", 3, 2, 999, 1}}}});
        Ifp x;
        CHECK(parseIfp(d.data(), d.size(), x, err) && x.unknownBones.size() == 1 && x.unknownBones[0] == 999, "unknown bone");
    }
}

static void testColBad()
{
    std::printf("col: malformed files are refused\n");
    std::vector<uint8_t> d(120, 0);
    std::memcpy(d.data(), "COL3", 4);
    uint32_t sz = 112;
    std::memcpy(d.data() + 4, &sz, 4);
    std::memcpy(d.data() + 8, "bad", 3);
    uint16_t spheres = 3;
    std::memcpy(d.data() + 72, &spheres, 2);
    uint32_t off = 116;
    std::memcpy(d.data() + 84, &off, 4); // 3 spheres at 116: past the end
    ColScan s;
    std::string err;
    std::vector<uint8_t> out;
    CHECK(!convertCol(d, out, s, err), "spheres past the end accepted");
    std::printf("  spheres past the end -> %s\n", err.c_str());
    d.resize(60);
    CHECK(!scanCol(d.data(), d.size(), s, err), "cut entry accepted");
    std::printf("  cut entry -> %s\n", err.c_str());
    const char junk[] = "this is no collision file";
    CHECK(!scanCol(reinterpret_cast<const uint8_t *>(junk), sizeof junk, s, err), "junk accepted");
}

// [sa] new objects: entries over the COLFILE buffer are taken out, names are listed
static void testColLimit()
{
    auto entry = [](const char *name, size_t total) {
        std::vector<uint8_t> e(total, 0);
        std::memcpy(e.data(), "COL2", 4);
        const uint32_t sz = static_cast<uint32_t>(total - 8);
        std::memcpy(e.data() + 4, &sz, 4);
        std::memcpy(e.data() + 8, name, std::strlen(name));
        return e;
    };
    std::vector<uint8_t> f;
    for (auto &e : {entry("small_a", 200), entry("big_one", 40000), entry("small_b", 300)})
        f.insert(f.end(), e.begin(), e.end());
    CHECK(colEntryNames(f).size() == 3, "3 names");
    const std::vector<uint8_t> before = f;
    CHECK(limitColEntries(f, 100000).empty() && f == before, "nothing over the limit: unchanged");
    const auto dropped = limitColEntries(f, 32000);
    CHECK(dropped.size() == 1 && dropped[0] == "big_one", "the big entry is named");
    CHECK(f.size() == 500, "the file is 200 + 300 bytes (%zu)", f.size());
    const auto names = colEntryNames(f);
    CHECK(names.size() == 2 && names[0] == "small_a" && names[1] == "small_b", "the small ones stay in order");
}

int main(int argc, char **argv)
{
    if (argc >= 4 && std::strcmp(argv[1], "--convert") == 0)
    {
        ColScan s;
        std::string err;
        std::vector<uint8_t> out;
        if (!convertCol(readBytes(argv[2]), out, s, err))
        {
            std::printf("refused: %s\n", err.c_str());
            return 1;
        }
        std::printf("COLL %d COL2 %d COL3 %d COL4 %d shadow faces %d lines dropped %d\n", s.coll, s.col2, s.col3, s.col4, s.shadowFaces, s.linesDropped);
        return writeFile(argv[3], out) ? 0 : 1;
    }
    if (argc >= 4 && std::strcmp(argv[1], "--merge") == 0)
    {
        IfpMerge m;
        std::string err;
        if (!mergeIfp(readBytes(argv[2]), readBytes(argv[3]), m, err))
        {
            std::printf("refused: %s\n", err.c_str());
            return 1;
        }
        std::printf("%s; %zu bytes\n", m.note().c_str(), m.data.size());
        return argc >= 5 && !writeFile(argv[4], m.data) ? 1 : 0;
    }
    if (argc >= 2 && std::strcmp(argv[1], "--scan") == 0)
    {
        int bad = 0;
        for (int i = 2; i < argc; ++i)
        {
            const auto d = readBytes(argv[i]);
            const std::string p = argv[i];
            std::string err;
            if (p.size() > 4 && (p.compare(p.size() - 4, 4, ".ifp") == 0 || p.compare(p.size() - 4, 4, ".IFP") == 0))
            {
                Ifp x;
                if (!parseIfp(d.data(), d.size(), x, err))
                    std::printf("%s: refused: %s\n", argv[i], err.c_str()), ++bad;
                else
                {
                    int unc = 0;
                    for (const auto &a : x.anims)
                        unc += !a.compressed;
                    std::printf("%s: ANP3 '%s' %zu animations (%d uncompressed), %zu unknown bone ids\n", argv[i], x.pack.c_str(), x.anims.size(), unc,
                                x.unknownBones.size());
                }
            }
            else
            {
                ColScan s;
                if (!scanCol(d.data(), d.size(), s, err))
                    std::printf("%s: refused: %s\n", argv[i], err.c_str()), ++bad;
                else
                    std::printf("%s: COLL %d COL2 %d COL3 %d COL4 %d (first '%s', shadow faces %d)\n", argv[i], s.coll, s.col2, s.col3, s.col4,
                                s.firstName.c_str(), s.shadowFaces);
            }
        }
        return bad ? 1 : 0;
    }
    testIfp();
    testColBad();
    testColLimit();
    std::printf(g_fail ? "%d FAILED\n" : "all passed\n", g_fail);
    return g_fail ? 1 : 0;
}
