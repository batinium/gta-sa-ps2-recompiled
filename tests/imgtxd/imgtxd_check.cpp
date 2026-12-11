// [sa] Headless check of src/game/sa_imgtxd.h (dictionaries read inside a mod's .img) and src/game/sa_mod_limits.h (the
// installers' size rules). Made-up data only. tools/imgtxd_check.py builds and runs it.
#include "game/sa_imgtxd.h"
#include "game/sa_mod_install.h"

#include <cstdio>

namespace fs = std::filesystem;
static int g_fail = 0;
#define CHECK(c, what) do { const bool ok = (c); std::printf("%s %s\n", ok ? "ok  " : "FAIL", what); g_fail += !ok; } while (0)

static void putWord(std::vector<uint8_t> &o, uint32_t v) { sa_util::putLe32(o, v); }
static std::vector<uint8_t> dictionary(const std::vector<std::string> &names)
{
    std::vector<uint8_t> body;
    putWord(body, 1), putWord(body, 4), putWord(body, 0x1803FFFF), putWord(body, 1);
    for (const std::string &n : names)
    {
        std::vector<uint8_t> st(88, 0);
        st[0] = 9; // Direct3D 9
        std::copy(n.begin(), n.end(), st.begin() + 8);
        putWord(body, 0x15), putWord(body, uint32_t(12 + st.size())), putWord(body, 0x1803FFFF);
        putWord(body, 1), putWord(body, uint32_t(st.size())), putWord(body, 0x1803FFFF);
        body.insert(body.end(), st.begin(), st.end());
    }
    std::vector<uint8_t> out;
    putWord(out, 0x16), putWord(out, uint32_t(body.size())), putWord(out, 0x1803FFFF);
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

int main(int argc, char **argv)
{
    const fs::path dir = argc > 1 ? argv[1] : "imgtxd_check_tmp";
    fs::remove_all(dir);
    fs::create_directories(dir);
    const auto a = dictionary({"Road1", "wall2"}), b = dictionary({"shared"});
    std::vector<uint8_t> img(2048 * 3, 0);
    std::memcpy(img.data(), "VER2", 4);
    img[4] = 3;
    auto entry = [&](int i, uint32_t off, uint16_t s1, uint16_t s2, const char *name) {
        uint8_t *r = &img[8 + 32 * size_t(i)];
        r[0] = uint8_t(off), r[1] = uint8_t(off >> 8), r[4] = uint8_t(s1), r[6] = uint8_t(s2);
        std::memcpy(r + 8, name, std::strlen(name));
    };
    entry(0, 1, 1, 0, "LAE2roads.txd");
    entry(1, 2, 0, 1, "town_gene.txd"); // the size in the second field
    entry(2, 900, 1, 0, "outside.txd");
    std::copy(a.begin(), a.end(), img.begin() + 2048);
    std::copy(b.begin(), b.end(), img.begin() + 4096);
    img.resize(4096 + b.size()); // the last sector is cut short
    const fs::path file = dir / "pack.img";
    std::ofstream(file, std::ios::binary).write(reinterpret_cast<const char *>(img.data()), std::streamsize(img.size()));

    std::vector<sa::imgtxd::Entry> e;
    CHECK(sa::imgtxd::readArchiveDirectory(file, e) && e.size() == 2, "directory: two entries, the one outside the file is left out");
    CHECK(e.size() == 2 && e[0].name == "lae2roads.txd" && e[1].offset == 4096 && e[1].bytes == b.size(), "names lowercase, second size field, short last entry");
    std::vector<std::string> names;
    CHECK(sa::imgtxd::textureNames(file, 2048, a.size(), names) && names == std::vector<std::string>({"road1", "wall2"}), "names of a dictionary inside the archive");
    CHECK(sa::imgtxd::textureNames(file, 4096, b.size(), names) && names == std::vector<std::string>({"shared"}), "names of the next one");
    CHECK(!sa::imgtxd::textureNames(file, 0, 0, names), "an archive is not a dictionary");
    std::vector<uint8_t> got;
    CHECK(sa::imgtxd::readFileOrRange(file, 2048, a.size(), 1 << 20, got) && got == a, "the bytes of an entry");
    CHECK(!sa::imgtxd::readFileOrRange(file, 4096, b.size() + 1, 1 << 20, got) && !sa::imgtxd::readFileOrRange(file, 0, 0, 100, got), "past the end / over the limit: refused");
    got.assign(a.begin(), a.begin() + 12);
    CHECK(sa::imgtxd::dictionaryBytes(got, 2048) == a.size() && sa::imgtxd::dictionaryBytes(got, 20) == 20, "padding left out");

    const std::string ide = "txdp\r\n# note\r\nlae2roads, town_gene\r\nbar, discparent\r\nend\r\nobjs\r\n1, town, town_gene, 100, 0\r\nend\r\n";
    std::vector<std::pair<std::string, std::string>> parents;
    const auto out = sa::imgtxd::takeTxdParents(std::vector<uint8_t>(ide.begin(), ide.end()), [](const std::string &p) { return p == "town_gene"; }, parents);
    const std::string text(out.begin(), out.end());
    CHECK(parents.size() == 1 && parents[0].first == "lae2roads" && parents[0].second == "town_gene", "txdp: the host's parent is taken");
    CHECK(text.find("lae2roads") == std::string::npos && text.find("bar, discparent") != std::string::npos && text.find("1, town, town_gene") != std::string::npos, "txdp: the other lines stay");

    // ---- the installers' size rules, with small limits ----
    namespace mi = gtasa::modinstall;
    const fs::path mod = dir / "Big Pack", mods = dir / "mods";
    fs::create_directories(mod / "models");
    auto put = [&](const fs::path &p, size_t n) { std::ofstream(p, std::ios::binary) << std::string(n, 'x'); };
    put(mod / "models" / "pack.img", 5000);
    put(mod / "models" / "a.txd", 500);
    mi::Options o;
    o.limits.maxFileBytes = 1000, o.limits.maxImgFolder = 6000, o.limits.maxTotalBytes = 4000;
    mi::Result r = mi::install(mod, mods, o);
    CHECK(!r.ok && r.askBig && r.message.find("Install it anyway?") != std::string::npos, "a folder over the total: asked");
    CHECK(!fs::exists(mods / "Big Pack") && !fs::exists(mods / ".staging"), "nothing copied before the yes");
    o.allowBig = true;
    r = mi::install(mod, mods, o);
    CHECK(r.ok && fs::file_size(mods / "Big Pack" / "models" / "pack.img") == 5000, "installed after the yes, the .img over the file limit");
    put(mod / "models" / "b.txd", 1001);
    r = mi::install(mod, mods, o);
    CHECK(!r.ok && !r.askBig && r.message.find("b.txd is larger than") != std::string::npos, "a loose file keeps its limit");
    fs::remove(mod / "models" / "b.txd");
    fs::create_directories(mods / "_install");
    fs::rename(mod, mods / "_install" / "Big Pack");
    CHECK(!mi::install(mods / "_install" / "Big Pack", mods, o).ok, "a folder inside the mods folder is refused");
    o.fromInbox = true;
    CHECK(mi::install(mods / "_install" / "Big Pack", mods, o).ok && fs::exists(mods / "Big Pack-2"), "an inbox folder is read in place");
    CHECK(mi::FolderCopy(~0ull >> 1).copy(file, dir / "copy.img", 10).find("not enough disk space") == 0, "a full disk is said before the copy");
    fs::remove_all(dir);
    std::printf(g_fail ? "%d FAILED\n" : "all passed\n", g_fail);
    return g_fail != 0;
}
