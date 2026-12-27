// Console stand-ins of new animated objects and weapons (src/game/sa_standins.cpp), on files of your own disc and of make_synth_mods.py:
//   standins_test DONOR.dff PC.dff NAME                 the animated object: frames of the PC file, one tagged donor mesh each
//   standins_test --txd DONOR.txd DONORNAME NAME        the weapon dictionary: <NAME>icon in place of <DONORNAME>icon
// Build: clang++ -std=c++20 -Isrc -o standins_test tools/tests/standins_test.cpp src/game/sa_standins.cpp src/core/rw/rwpc.cpp src/core/rw/teximage.cpp 
#include "core/rw/rwpc.h"
#include "core/rw/teximage.h"
#include "game/sa_newids.h"
#include "util/file_io.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <set>

#include "platform/platform.h"
namespace platform // PNG files are not read here
{
    // dup-ok: each test that links teximage.cpp without the platform layer brings its own stub
    bool inflate(const uint8_t *, size_t, bool, size_t, std::vector<uint8_t> &) { return false; }
}

static std::vector<uint8_t> bytesOfFile(const char *path)
{
    const std::string s = sa_util::readFile(path);
    return {s.begin(), s.end()};
}
static int g_failed = 0;
static void check(bool ok, const std::string &what)
{
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    g_failed += !ok;
}

static int weaponTxd(const std::vector<uint8_t> &in, const std::string &donor, const std::string &name)
{
    using namespace gtasa::newids;
    using core::rw::teximage::listPs2Txd;
    const auto out = weaponTxdStandIn(in, donor, name), other = weaponTxdStandIn(in, donor, name + "b");
    std::vector<core::rw::teximage::Ps2Texture> a, b, c;
    const bool same = listPs2Txd(in.data(), in.size(), a) && listPs2Txd(out.data(), out.size(), b) && listPs2Txd(other.data(), other.size(), c) &&
                      a.size() == b.size() && a.size() == c.size();
    check(same, "same number of textures");
    bool found = false;
    for (size_t i = 0; same && i < a.size(); ++i)
    {
        const auto pixels = [&](const std::vector<uint8_t> &d, const core::rw::teximage::Ps2Texture &t) {
            return std::vector<uint8_t>(d.begin() + static_cast<std::ptrdiff_t>(t.pixelOffset), d.begin() + static_cast<std::ptrdiff_t>(t.pixelOffset + t.pixelBytes));
        };
        const auto pa = pixels(in, a[i]), pb = pixels(out, b[i]), pc = pixels(other, c[i]);
        if (a[i].name != donor + "icon")
        {
            check(pa == pb && a[i].name == b[i].name, "unchanged: " + a[i].name);
            continue;
        }
        found = true;
        check(b[i].name == name + "icon", "renamed: " + b[i].name);
        check(pa.size() == pb.size() && pa != pb && pb != pc, "the picture differs from the donor's and from another weapon's");
    }
    check(found, "the donor has a HUD picture");
    return g_failed != 0;
}

int main(int argc, char **argv)
{
    using namespace gtasa::newids;
    if (argc == 5 && !std::strcmp(argv[1], "--txd"))
        return weaponTxd(bytesOfFile(argv[2]), argv[3], argv[4]);
    if (argc != 4)
        return std::fprintf(stderr, "usage: standins_test DONOR.dff PC.dff NAME | --txd DONOR.txd DONORNAME NAME\n"), 2;
    const auto donor = bytesOfFile(argv[1]), pc = bytesOfFile(argv[2]);
    const auto made = animStandIn(pc, donor, argv[3]);
    check(!made.empty(), "a stand-in is made");
    core::rw::pc::Clump p, s;
    std::string err;
    check(core::rw::pc::parseDff(pc.data(), pc.size(), p, err) && core::rw::pc::parseDff(made.data(), made.size(), s, err), "both files parse " + err);
    bool frames = p.frames.size() == s.frames.size();
    for (size_t i = 0; frames && i < p.frames.size(); ++i)
        frames = p.frames[i].name == s.frames[i].name && p.frames[i].parent == s.frames[i].parent && !std::memcmp(&p.frames[i].local, &s.frames[i].local, sizeof p.frames[i].local);
    check(frames, "the PC file's frames, names and places");
    check(s.atomics.size() == p.atomics.size() && s.geometries.size() == s.atomics.size(), "a mesh for each PC part");
    std::set<std::vector<uint8_t>> packets;
    size_t n = 0;
    for (const auto &g : s.geometries)
        for (const auto &k : g.nativePackets)
            packets.insert(std::vector<uint8_t>(k.begin(), k.end())), ++n;
    check(n && packets.size() == n, "every mesh packet is its own (" + std::to_string(n) + ")");
    const std::vector<uint8_t> none(8, 0), cut(pc.begin(), pc.begin() + static_cast<std::ptrdiff_t>(pc.size() / 3));
    check(animStandIn(none, donor, "x").empty() && animStandIn(pc, none, "x").empty() && animStandIn(cut, donor, "x").empty(), "broken files give nothing");
    return g_failed != 0;
}
