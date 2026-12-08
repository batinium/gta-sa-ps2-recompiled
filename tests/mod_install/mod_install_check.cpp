// The phone / tablet mod installer (src/game/sa_mod_install.h) on a computer: zips and folders made here, installed into a
// temporary mods folder, the result checked. Run by tools/mod_install_check.py. No game, no SDL, no phone.
#include "game/sa_mod_external.h"
#include "game/sa_mod_install.h"
#include "game/sa_mod_install_zlib.h"
#include "../test_files.h"
#include "util/bytes.h" // putLe16 / putLe32
#include "util/file_io.h"

#include <zlib.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace mi = gtasa::modinstall;

static int g_fail = 0, g_pass = 0;
#define CHECK(cond, what)                                                                         \
    do                                                                                            \
    {                                                                                             \
        if (cond)                                                                                 \
            ++g_pass;                                                                             \
        else                                                                                      \
        {                                                                                         \
            ++g_fail;                                                                             \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, what);                   \
        }                                                                                         \
    } while (0)

// ---- a small zip writer (stored or deflated entries, optional unix link mode) ----
struct Entry
{
    std::string name, data;
    bool deflate = false, link = false;
    bool badCrc = false;
};
using sa_util::putLe16; // v appended little endian (src/util/bytes.h)
using sa_util::putLe32;
static std::string deflateRaw(const std::string &in)
{
    z_stream z{};
    deflateInit2(&z, 9, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY);
    std::string out(compressBound(static_cast<uLong>(in.size())) + 64, '\0');
    z.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(in.data()));
    z.avail_in = static_cast<uInt>(in.size());
    z.next_out = reinterpret_cast<Bytef *>(out.data());
    z.avail_out = static_cast<uInt>(out.size());
    deflate(&z, Z_FINISH);
    out.resize(z.total_out);
    deflateEnd(&z);
    return out;
}
static void writeZip(const fs::path &path, const std::vector<Entry> &entries)
{
    std::string body, cd;
    for (const Entry &e : entries)
    {
        const std::string packed = e.deflate ? deflateRaw(e.data) : e.data;
        uint32_t crc = static_cast<uint32_t>(crc32(0, reinterpret_cast<const Bytef *>(e.data.data()), static_cast<uInt>(e.data.size())));
        if (e.badCrc)
            crc ^= 1;
        const uint32_t local = static_cast<uint32_t>(body.size());
        putLe32(body, 0x04034b50), putLe16(body, 20), putLe16(body, 0), putLe16(body, e.deflate ? 8 : 0), putLe16(body, 0), putLe16(body, 0);
        putLe32(body, crc), putLe32(body, static_cast<uint32_t>(packed.size())), putLe32(body, static_cast<uint32_t>(e.data.size()));
        putLe16(body, static_cast<uint32_t>(e.name.size())), putLe16(body, 0);
        body += e.name + packed;
        putLe32(cd, 0x02014b50), putLe16(cd, 0x031E), putLe16(cd, 20), putLe16(cd, 0), putLe16(cd, e.deflate ? 8 : 0), putLe16(cd, 0), putLe16(cd, 0);
        putLe32(cd, crc), putLe32(cd, static_cast<uint32_t>(packed.size())), putLe32(cd, static_cast<uint32_t>(e.data.size()));
        putLe16(cd, static_cast<uint32_t>(e.name.size())), putLe16(cd, 0), putLe16(cd, 0), putLe16(cd, 0), putLe16(cd, 0);
        putLe32(cd, (e.link ? 0120777u : 0100644u) << 16), putLe32(cd, local);
        cd += e.name;
    }
    std::string eocd;
    putLe32(eocd, 0x06054b50), putLe16(eocd, 0), putLe16(eocd, 0), putLe16(eocd, static_cast<uint32_t>(entries.size())),
        putLe16(eocd, static_cast<uint32_t>(entries.size())), putLe32(eocd, static_cast<uint32_t>(cd.size())),
        putLe32(eocd, static_cast<uint32_t>(body.size())), putLe16(eocd, 0);
    std::ofstream(path, std::ios::binary) << body << cd << eocd;
}
using sa_test::writeFile;
using sa_util::readFile;
// a fake PS2 / PC clump header is enough: the installer does not parse models
static const std::string kDff = std::string("\x10\0\0\0\x20\0\0\0\xFF\xFF\x03\x18", 12) + std::string(32, 'm');
static const std::string kElf = std::string("\x7F" "ELF\x02\x01\x01", 7) + std::string(64, '\0');

static mi::Options opts()
{
    mi::Options o;
    o.inflate = mi::inflateZlib;
    return o;
}
static size_t modCount(const fs::path &root)
{
    size_t n = 0;
    std::error_code ec;
    for (const auto &d : fs::directory_iterator(root, ec))
        if (d.is_directory() && d.path().filename().string()[0] != '.')
            ++n;
    return n;
}
static bool noStaging(const fs::path &root) { return !fs::exists(root / ".staging"); }

int main()
{
    const fs::path base = fs::temp_directory_path() / ("sa_mod_install_check_" + std::to_string(::getpid()));
    fs::remove_all(base);
    const fs::path in = base / "in", root = base / "data" / "mods";
    fs::create_directories(in);
    fs::create_directories(root);
    // the mods folder's own files and a "saves" sibling must never change
    writeFile(root / "modmanager.ini", "; x\n[enabled]\nOther=1\n\n[priority]\nOther=70\n");
    writeFile(base / "data" / "mc0" / "save.bin", "SAVE");
    fs::create_directories(root / "Other");
    writeFile(root / "Other" / "bobcat.dff", kDff);

    // 1. a good zip: wrapper folder, __MACOSX junk, a readme, deflated and stored entries
    {
        writeZip(in / "1294601349_cool_car.zip", {{"GTA San Andreas/Cool Car/infernus.dff", kDff, true},
                                                   {"GTA San Andreas/Cool Car/infernus.txd", std::string(200, 't'), false},
                                                   {"GTA San Andreas/Cool Car/readme.txt", "hello", true},
                                                   {"__MACOSX/GTA San Andreas/._infernus.dff", "junk"},
                                                   {"GTA San Andreas/Cool Car/manual.pdf", "%PDF"}});
        const mi::Result r = mi::install(in / "1294601349_cool_car.zip", root, opts());
        CHECK(r.ok, ("good zip installs: " + r.message).c_str());
        CHECK(r.mods.size() == 1 && r.mods[0] == "Cool Car", "the wrapper folders are stripped, the mod is named after its folder");
        CHECK(readFile(root / "Cool Car" / "infernus.dff") == kDff, "deflated entry unpacked byte for byte");
        CHECK(fs::file_size(root / "Cool Car" / "infernus.txd") == 200, "stored entry unpacked");
        CHECK(!fs::exists(root / "Cool Car" / "manual.pdf"), "an unknown file type is not written");
        CHECK(!fs::exists(root / "__MACOSX") && !fs::exists(root / "Cool Car" / "._infernus.dff"), "__MACOSX ignored");
        CHECK(readFile(root / "Cool Car" / "mod.ini").find("installed_from=1294601349_cool_car.zip") != std::string::npos, "mod.ini installed_from");
        CHECK(r.message.find("1 other file not installed") != std::string::npos, ("skip note: " + r.message).c_str());
        CHECK(noStaging(root), "staging removed after an install");
    }
    // 2. the same zip again: a second folder, the first never overwritten
    {
        writeFile(root / "Cool Car" / "marker.txt", "mine");
        const mi::Result r = mi::install(in / "1294601349_cool_car.zip", root, opts());
        CHECK(r.ok && r.mods.size() == 1 && r.mods[0] == "Cool Car-2", "an existing name gets -2");
        CHECK(readFile(root / "Cool Car" / "marker.txt") == "mine", "the existing mod is untouched");
    }
    // 3. zip slip, absolute paths, drive letters, links: refused, nothing written anywhere
    const size_t before = modCount(root);
    for (const std::string &bad : {std::string("../evil.dff"), std::string("a/../../evil.dff"), std::string("/tmp/evil.dff"),
                                   std::string("C:/evil.dff"), std::string("ok\\..\\..\\evil.dff")})
    {
        writeZip(in / "slip.zip", {{"good/infernus.dff", kDff}, {bad, kDff}});
        const mi::Result r = mi::install(in / "slip.zip", root, opts());
        CHECK(!r.ok, ("unsafe path refused: " + bad).c_str());
        CHECK(r.message.find("unsafe path") != std::string::npos, r.message.c_str());
    }
    CHECK(!fs::exists(base / "data" / "evil.dff") && !fs::exists(root / "evil.dff") && !fs::exists(base / "evil.dff"), "nothing escaped");
    {
        writeZip(in / "link.zip", {{"car/infernus.dff", kDff}, {"car/passwd", "/etc/passwd", false, true}});
        const mi::Result r = mi::install(in / "link.zip", root, opts());
        CHECK(!r.ok && r.message.find("link") != std::string::npos, ("a link in a zip is refused: " + r.message).c_str());
    }
    CHECK(modCount(root) == before && noStaging(root), "refused installs leave no folder behind");
    // 4. sizes
    {
        mi::Options o = opts();
        o.limits.maxFileBytes = 1000;
        writeZip(in / "big.zip", {{"car/infernus.dff", kDff + std::string(2000, 'x'), true}});
        mi::Result r = mi::install(in / "big.zip", root, o);
        CHECK(!r.ok && r.message.find("larger than") != std::string::npos, ("one file too big: " + r.message).c_str());
        o = opts();
        o.limits.maxTotalBytes = 3000;
        writeZip(in / "big2.zip", {{"car/a.dff", std::string(2000, 'a')}, {"car/b.dff", std::string(2000, 'b')}});
        r = mi::install(in / "big2.zip", root, o);
        CHECK(!r.ok && r.message.find("unpacks to more than") != std::string::npos, ("total too big: " + r.message).c_str());
        o = opts();
        o.limits.maxEntries = 2;
        writeZip(in / "many.zip", {{"car/a.dff", "a"}, {"car/b.dff", "b"}, {"car/c.dff", "c"}});
        r = mi::install(in / "many.zip", root, o);
        CHECK(!r.ok && r.message.find("entries") != std::string::npos, ("too many entries: " + r.message).c_str());
        // a zip bomb: a huge ratio
        writeZip(in / "bomb.zip", {{"car/a.dff", std::string(40u << 20, '\0'), true}});
        r = mi::install(in / "bomb.zip", root, opts());
        CHECK(!r.ok && r.message.find("ratio") != std::string::npos, ("zip bomb: " + r.message).c_str());
        // a folder over the limit
        writeFile(in / "bigdir" / "a.dff", std::string(2000, 'a'));
        o = opts();
        o.limits.maxFileBytes = 1000;
        r = mi::install(in / "bigdir", root, o);
        CHECK(!r.ok && r.message.find("larger than") != std::string::npos, ("folder file too big: " + r.message).c_str());
    }
    CHECK(modCount(root) == before && noStaging(root), "refused (size) installs leave nothing");
    // 5. file types: native code refuses the install, PC plugins are skipped, a damaged entry refuses
    {
        writeZip(in / "so.zip", {{"car/infernus.dff", kDff}, {"car/libhook.so", kElf}});
        mi::Result r = mi::install(in / "so.zip", root, opts());
        CHECK(!r.ok && r.message.find("native code") != std::string::npos, (".so refused: " + r.message).c_str());
        writeZip(in / "dex.zip", {{"car/infernus.dff", kDff}, {"car/classes.dex", "dex\n035"}});
        r = mi::install(in / "dex.zip", root, opts());
        CHECK(!r.ok, ".dex refused");
        writeZip(in / "elf.zip", {{"car/infernus.dff", kElf}});
        r = mi::install(in / "elf.zip", root, opts());
        CHECK(!r.ok && r.message.find("native code") != std::string::npos, "an ELF named .dff is refused");
        writeZip(in / "crc.zip", {{"car/infernus.dff", kDff, true, false, true}});
        r = mi::install(in / "crc.zip", root, opts());
        CHECK(!r.ok && r.message.find("checksum") != std::string::npos, ("bad checksum refused: " + r.message).c_str());
        writeFile(in / "notazip.zip", "this is not a zip at all, just text padding padding");
        r = mi::install(in / "notazip.zip", root, opts());
        CHECK(!r.ok, "not a zip");
        CHECK(modCount(root) == before && noStaging(root), "refused (type) installs leave nothing");
        writeZip(in / "asi.zip", {{"Fast Car/fastcar.dff", kDff}, {"Fast Car/fastcar.asi", "MZ"}, {"Fast Car/CLEO/helper.cleo", "MZ"},
                                  {"Fast Car/install.bat", "@echo"}});
        r = mi::install(in / "asi.zip", root, opts());
        CHECK(r.ok && r.mods.size() == 1, ("PC plugins skipped, the rest installed: " + r.message).c_str());
        CHECK(!fs::exists(root / "Fast Car" / "fastcar.asi") && !fs::exists(root / "Fast Car" / "install.bat"), "plugins not written");
        CHECK(r.message.find("3 PC plugin / program files not installed") != std::string::npos, r.message.c_str());
        writeZip(in / "docs.zip", {{"readme.txt", "x"}, {"pic.jpg", "y"}});
        r = mi::install(in / "docs.zip", root, opts());
        CHECK(!r.ok && r.message.find("no mod files") != std::string::npos, "a zip with no mod files");
        r = mi::install(in / "missing.zip", root, opts());
        CHECK(!r.ok, "a missing file");
        writeFile(in / "pack.7z", "7z\xBC\xAF\x27\x1C");
        r = mi::install(in / "pack.7z", root, opts());
        CHECK(!r.ok && r.message.find("unpacker") != std::string::npos && noStaging(root), ("a .7z that is not an archive: refused, with a reason: " + r.message).c_str());
        writeFile(in / "tool.exe", "MZ");
        r = mi::install(in / "tool.exe", root, opts());
        CHECK(!r.ok, "a single .exe is not a mod");
        writeFile(in / "libx.so", kElf);
        r = mi::install(in / "libx.so", root, opts());
        CHECK(!r.ok && r.message.find("native code") != std::string::npos, "a single .so is refused");
    }
    // 6. single files: CLEO into cleo/, Lua into scripts/main.lua, a model as its own mod; and a picked name without extension
    {
        writeFile(in / "spawner.cs", "\x03\x00\x05\x00");
        mi::Options o = opts();
        mi::Result r = mi::install(in / "spawner.cs", root, o);
        CHECK(r.ok && fs::exists(root / "spawner" / "cleo" / "spawner.cs"), ("a single CLEO script goes into cleo/: " + r.message).c_str());
        writeFile(in / "hello.lua", "print('hi')");
        r = mi::install(in / "hello.lua", root, o);
        CHECK(r.ok && fs::exists(root / "hello" / "scripts" / "main.lua"), "a single Lua script");
        writeFile(in / "document-1234", readFile(in / "1294601349_cool_car.zip")); // Android may hand a name without extension
        o.sourceName = "Other Car.zip";
        r = mi::install(in / "document-1234", root, o);
        CHECK(r.ok && r.mods.size() == 1 && r.mods[0] == "Cool Car-3", ("a zip found by its first bytes: " + r.message).c_str());
        CHECK(readFile(root / "Cool Car-3" / "mod.ini").find("installed_from=Other Car.zip") != std::string::npos, "the picked name is kept");
    }
    // 7. a pack splits into parts; modloader/ layout
    {
        writeZip(in / "pack.zip", {{"Car Pack/Sedan/admiral.dff", kDff}, {"Car Pack/Truck/linerun.dff", kDff}});
        mi::Result r = mi::install(in / "pack.zip", root, opts());
        CHECK(r.ok && r.mods.size() == 2, ("a pack splits: " + r.message).c_str());
        CHECK(fs::exists(root / "Car Pack - Sedan" / "admiral.dff") && fs::exists(root / "Car Pack - Truck" / "linerun.dff"), "pack parts");
        mi::Options o = opts();
        o.onePack = true;
        r = mi::install(in / "pack.zip", root, o);
        CHECK(r.ok && r.mods.size() == 1 && r.mods[0] == "Car Pack", "onePack keeps it together");
        writeZip(in / "ml.zip", {{"modloader/Bike/bf400.dff", kDff}, {"modloader/Data Fix/data/handling.cfg", "x"}});
        r = mi::install(in / "ml.zip", root, opts());
        CHECK(r.ok && r.mods.size() == 2 && fs::exists(root / "Data Fix" / "data" / "handling.cfg"), ("modloader/ layout: " + r.message).c_str());
    }
    // 8. a folder: links not followed
    {
        writeFile(in / "Folder Mod" / "models" / "infernus.dff", kDff);
        writeFile(base / "secret.txt", "secret");
        std::error_code ec;
        fs::create_symlink(base / "secret.txt", in / "Folder Mod" / "models" / "secret.txt", ec);
        fs::create_directory_symlink(base, in / "Folder Mod" / "up", ec);
        const mi::Result r = mi::install(in / "Folder Mod", root, opts());
        CHECK(r.ok && r.mods.size() == 1 && r.mods[0] == "Folder Mod", ("a folder installs: " + r.message).c_str());
        CHECK(fs::exists(root / "Folder Mod" / "models" / "infernus.dff"), "game-tree layout kept");
        CHECK(!fs::exists(root / "Folder Mod" / "models" / "secret.txt") && !fs::exists(root / "Folder Mod" / "up"), "links not followed");
        const mi::Result again = mi::install(root / "Folder Mod", root, opts());
        CHECK(!again.ok, "a folder inside the mods folder is not installed into itself");
        const mi::Result parent = mi::install(base / "data", root, opts());
        CHECK(!parent.ok, "a folder holding the mods folder is refused");
    }
    // 9. list, disable / enable (modmanager.ini as the game writes it), remove
    {
        std::vector<mi::ModEntry> l = mi::list(root);
        bool found = false;
        for (const auto &m : l)
            if (m.name == "Cool Car")
                found = m.enabled && m.files >= 3 && m.summary.find("models") != std::string::npos;
        CHECK(found, "list shows an installed mod, on, with a summary");
        std::string err;
        CHECK(mi::setEnabled(root, "Cool Car", false, err), "disable");
        std::string ini = readFile(root / "modmanager.ini");
        CHECK(ini.find("[enabled]\nOther=1\nCool Car=0\n") != std::string::npos, ("modmanager.ini [enabled]: " + ini).c_str());
        CHECK(ini.find("[priority]\nOther=70") != std::string::npos, "the [priority] section is kept");
        for (const auto &m : mi::list(root))
            if (m.name == "Cool Car")
                CHECK(!m.enabled, "list shows it off");
        CHECK(mi::listText(root).find("Cool Car\t0\t") != std::string::npos, "listText");
        CHECK(mi::setEnabled(root, "Cool Car", true, err), "enable");
        CHECK(readFile(root / "modmanager.ini").find("Cool Car=1") != std::string::npos, "enabled again");
        CHECK(!mi::setEnabled(root, "../data", false, err), "an unsafe name is refused");
        CHECK(!mi::setEnabled(root, "Nope", false, err), "an unknown mod is refused");
        writeFile(root / "own" / "mod.ini", "enabled=0\n");
        writeFile(root / "own" / "x.dff", kDff);
        for (const auto &m : mi::list(root))
            if (m.name == "own")
                CHECK(!m.enabled, "mod.ini enabled=0 is read");
        CHECK(mi::remove(root, "Cool Car", err), ("remove: " + err).c_str());
        CHECK(!fs::exists(root / "Cool Car"), "removed");
        CHECK(readFile(root / "modmanager.ini").find("Cool Car=") == std::string::npos, "its modmanager.ini line went with it");
        CHECK(fs::exists(root / "Cool Car-2"), "the other copy stays");
        CHECK(!mi::remove(root, "..", err) && !mi::remove(root, "a/b", err) && !mi::remove(root, ".staging", err), "unsafe remove refused");
        CHECK(!mi::remove(root, "modloader", err), "the modloader folder itself is not a mod");
        CHECK(mi::remove(root, "Bike", err) && !fs::exists(root / "Bike"), "remove a mod installed from a modloader/ layout");
    }
    // ---- RAR archives: the external unpacker path (sa_mod_external.h) ----
    {
        namespace me = gtasa::modext;
        CHECK(me::isLibarchiveFilterText("Parsing filters is unsupported."), "libarchive's RAR filter error is recognised");
        CHECK(!me::isLibarchiveFilterText("Block checksum error"), "other libarchive errors are not mistaken for it");
        CHECK(me::isFilterError(me::filterError("Car/x.dff")), "the game's filter error maps back");
        CHECK(!me::isFilterError("damaged archive (a): Truncated"), "a damaged archive is not a filter error");
        const std::string nt = me::noToolMessage("this RAR uses a compression filter the built-in unpacker cannot read");
        CHECK(nt.find("brew install unar") != std::string::npos && nt.find("winget install 7zip.7zip") != std::string::npos &&
                  nt.find("sudo apt install unar") != std::string::npos && nt.find("zip") != std::string::npos,
              ("no-tool message has the fix for every OS: " + nt).c_str());
        const auto v = me::argvFor({"7zz", "/usr/bin/7zz"}, "/in/a b;rm -rf.rar", "/out dir");
        CHECK(v.size() >= 9 && v[0] == "/usr/bin/7zz" && v[v.size() - 2] == "--" && v.back() == "/in/a b;rm -rf.rar" &&
                  std::find(v.begin(), v.end(), "-o/out dir") != v.end(),
              "7-Zip arguments: one argument per item, names stay whole (no shell)");
        CHECK(me::argvFor({"unar", "/x/unar"}, "a.rar", "o").back() == "a.rar" && me::argvFor({"unrar", "/x/unrar"}, "a.rar", "o").back() == "o/",
              "unar / unrar arguments");

        const char *fixture = std::getenv("MOD_INSTALL_RAR");
        const char *slip = std::getenv("MOD_INSTALL_RAR_SLIP");
        const fs::path rbase = fs::temp_directory_path() / "sa_mod_install_rar";
        fs::remove_all(rbase);
        fs::create_directories(rbase);
        if (fixture)
        {
            const fs::path rroot = rbase / "data" / "mods";
            const bool tools = !me::findTools().empty();
            const mi::Result r = mi::install(fixture, rroot, opts());
            if (tools)
            {
                CHECK(r.ok, ("a RAR installs with an installed unpacker: " + r.message).c_str());
                CHECK(r.ok && readFile(rroot / "Tiny Car" / "readme.txt") == "hello\n", "the RAR's files are in the mod folder");
                CHECK(r.ok && fs::exists(rroot / "Tiny Car" / "car.dff"), "the RAR's model is in the mod folder");
                CHECK(noStaging(rroot), "staging removed after a RAR install");
            }
            else
            {
                CHECK(!r.ok && r.message.find("unar") != std::string::npos, ("no unpacker: the message says what to install: " + r.message).c_str());
                std::printf("mod_install_check: no unar / 7z / unrar / bsdtar here: the RAR fixture is checked for its message only\n");
            }
            // SA_MODS_EXTERNAL=0: no tool is run, the message with the fix
#if defined(_WIN32)
            _putenv_s("SA_MODS_EXTERNAL", "0");
#else
            setenv("SA_MODS_EXTERNAL", "0", 1);
#endif
            const fs::path rroot2 = rbase / "off" / "mods";
            const mi::Result off = mi::install(fixture, rroot2, opts());
            CHECK(!off.ok && off.message.find("no other unpacker was found") != std::string::npos && modCount(rroot2) == 0 && noStaging(rroot2),
                  ("SA_MODS_EXTERNAL=0 gives the message and installs nothing: " + off.message).c_str());
#if defined(_WIN32)
            _putenv_s("SA_MODS_EXTERNAL", "1");
#else
            unsetenv("SA_MODS_EXTERNAL");
#endif
        }
        if (slip && !me::findTools().empty())
        {
            // a RAR with "../evil.dff": the unpacker refuses it or keeps it inside the unpacking folder; nothing lands outside
            const fs::path sroot = rbase / "slip" / "mods";
            const mi::Result r = mi::install(slip, sroot, opts());
            CHECK(!fs::exists(rbase / "slip" / "evil.dff") && !fs::exists(rbase / "evil.dff") && !fs::exists(sroot / "evil.dff") &&
                      !fs::exists(sroot / ".staging" / "evil.dff"),
                  ("a RAR with a ../ name writes nothing outside: " + r.message).c_str());
            CHECK(noStaging(sroot), "staging removed after a refused RAR");
        }
        fs::remove_all(rbase);
    }
    // N. several archives at once: the drop plan and the pack name offered
    {
        const fs::path d = base / "drops";
        fs::create_directories(d / "Retro Cars Pack");
        writeFile(d / "Retro Cars Pack" / "a.zip", "PK");
        writeFile(d / "Retro Cars Pack" / "b.7z", "7z");
        writeFile(d / "Retro Cars Pack" / "readme.txt", "hi");
        fs::create_directories(d / "OneMod");
        writeFile(d / "OneMod" / "x.zip", "PK");
        writeFile(d / "OneMod" / "x.dff", kDff);
        fs::create_directories(d / "Mixed");
        writeFile(d / "Mixed" / "a.zip", "PK");
        writeFile(d / "Mixed" / "b.zip", "PK");
        writeFile(d / "Mixed" / "car.dff", kDff);
        writeFile(d / "1294601349_retro_car_blue.zip", "PK");
        writeFile(d / "1294601350_retro_car_red.zip", "PK");
        writeFile(d / "zz.zip", "PK");
        const mi::DropPlan folder = mi::planDrops({(d / "Retro Cars Pack").string()});
        CHECK(folder.items.size() == 2 && folder.askPack() && folder.hint == "Retro Cars Pack", "a folder of archives is its archives, named after the folder");
        const mi::DropPlan one = mi::planDrops({(d / "zz.zip").string()});
        CHECK(one.items.size() == 1 && !one.askPack() && one.hint.empty(), "one archive: no pack question");
        const mi::DropPlan modFolder = mi::planDrops({(d / "OneMod").string()});
        CHECK(modFolder.items.size() == 1 && !modFolder.askPack(), "a mod folder that holds an archive and its own files stays one item");
        const mi::DropPlan mixed = mi::planDrops({(d / "Mixed").string()});
        CHECK(mixed.items.size() == 1 && !mixed.askPack(), "a folder with mod files of its own is a mod, not a folder of archives");
        const mi::DropPlan two = mi::planDrops({(d / "1294601349_retro_car_blue.zip").string(), (d / "1294601350_retro_car_red.zip").string()});
        CHECK(two.items.size() == 2 && two.askPack() && two.hint.empty(), "two archives dropped together ask for a pack");
        CHECK(mi::suggestPackName(two.items, two.hint) == "Retro car", ("the name the archives share, site ids off: " + mi::suggestPackName(two.items, two.hint)).c_str());
        CHECK(mi::suggestPackName(folder.items, folder.hint) == "Retro Cars Pack", "the folder's name wins");
        CHECK(mi::suggestPackName({d / "aa.zip", d / "bb.zip"}, "") == "Mod pack", "nothing in common: a plain name");
        const mi::DropPlan mix2 = mi::planDrops({(d / "zz.zip").string(), (d / "Retro Cars Pack").string()});
        CHECK(mix2.items.size() == 3 && mix2.hint == "Retro Cars Pack", "an archive and a folder of archives: three items");
    }
    // the inbox's memory of a file that could not be installed (phones and tablets)
    {
        const fs::path r = base / "failed" / "mods", a = r / "_install" / "car.rar";
        writeFile(a, "Rar!first");
        const std::string why = "this RAR uses a compression filter the built-in unpacker cannot read (x.dff). Unpack it";
        CHECK(mi::inboxFailure(r, a).empty(), "nothing recorded at first");
        mi::inboxMarkFailed(r, a, why + "\nsecond line");
        CHECK(mi::inboxFailure(r, a) == why + " second line", "the reason is kept, on one line");
        CHECK(mi::inboxScan(r, 0).size() == 1, "the file stays waiting, the record is not an item");
        writeFile(a, "Rar!another file");
        CHECK(mi::inboxFailure(r, a).empty(), "another file under the same name has no record");
        mi::inboxMarkFailed(r, a, why);
        mi::inboxForget(r, "car.rar");
        CHECK(mi::inboxFailure(r, a).empty(), "forgotten");
        mi::inboxMarkFailed(r, a, why);
        std::string err;
        const std::vector<mi::InboxItem> items = mi::inboxScan(r, 0);
        CHECK(items.size() == 1 && mi::inboxFinish(r, items[0], false, err), "the item moves away");
        writeFile(a, "Rar!another file");
        CHECK(mi::inboxFailure(r, a).empty(), "a finished item leaves no record");
        CHECK(mi::cannotUnpackHere(why) && mi::cannotUnpackHere("rar archives need libarchive (not found)") && !mi::cannotUnpackHere("no mod files found"),
              "which messages mean: nothing here unpacks it");
        const std::string toast = mi::failureToast(std::string(90, 'n') + ".rar", why);
        CHECK(toast.size() <= 120 && toast.find("as a .zip on a computer.") != std::string::npos, ("a long name keeps the advice: " + toast).c_str());
        CHECK(mi::failureToast("a.zip", std::string(300, 'e')).size() <= 120, "any other reason is cut to fit the toast");
    }
    CHECK(readFile(base / "data" / "mc0" / "save.bin") == "SAVE", "saves untouched");
    CHECK(readFile(root / "Other" / "bobcat.dff") == kDff, "other mods untouched");

    fs::remove_all(base);
    std::printf("mod_install_check: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
