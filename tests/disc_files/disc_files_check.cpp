// The files of mods over a disc (src/core/mods/disc_files.h): a small disc image and mods made here, what the game would read checked.
// With a disc image and a mods folder as arguments and the archives in DISC_FILES_ARCHIVES ("DIR=IMG,...") it prints what the mods do to it.
// Run by tools/disc_files_check.py. No game.
#include "core/mods/disc_files.h"
#include "util/bytes.h"
#include "util/file_io.h"
#include "util/str.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>
#include <string_view>

namespace fs = std::filesystem;
namespace df = core::discfiles;
using Bytes = std::vector<uint8_t>;

namespace
{
    int g_failed = 0, g_passed = 0;
    void check(bool ok, const char *what)
    {
        ok ? ++g_passed : ++g_failed;
        if (!ok)
            std::cerr << "FAIL: " << what << "\n";
    }
    constexpr size_t kSector = 2048;
    std::string filled(char c, size_t n) { return std::string(n, c); }

    struct Entry
    {
        std::string name, data;
    };
    // an archive of whole sectors: its .dir and its .img; `pad` fills the last sector of an entry
    std::pair<std::string, std::string> archive(const std::vector<Entry> &entries, char pad = '\0')
    {
        std::string dir, img;
        for (const Entry &e : entries)
        {
            sa_util::putLe32(dir, static_cast<uint32_t>(img.size() / kSector));
            sa_util::putLe32(dir, static_cast<uint32_t>((e.data.size() + kSector - 1) / kSector));
            dir += e.name + std::string(24 - e.name.size(), '\0');
            img += e.data;
            img.resize((img.size() + kSector - 1) / kSector * kSector, pad);
        }
        return {dir, img};
    }

    // ISO 9660, one level of folders: only what IsoImage reads
    std::string makeDisc(const std::vector<std::pair<std::string, std::vector<Entry>>> &folders)
    {
        std::string out(20 * kSector, '\0');
        const auto record = [](const std::string &name, uint32_t at, uint32_t size, bool folder) {
            std::string r(33, '\0');
            r[0] = static_cast<char>((33 + name.size() + 1) & ~size_t{1});
            const auto put = [&](size_t p, uint32_t v) { for (int i = 0; i < 4; ++i) r[p + static_cast<size_t>(i)] = static_cast<char>(v >> (8 * i)); };
            put(2, at), put(10, size);
            r[25] = folder ? 2 : 0;
            r[32] = static_cast<char>(name.size());
            r += name;
            r.resize(static_cast<uint8_t>(r[0]), '\0');
            return r;
        };
        const auto add = [&](std::string data) {
            const uint32_t at = static_cast<uint32_t>(out.size() / kSector);
            data.resize((data.size() + kSector - 1) / kSector * kSector, '\0');
            out += data;
            return at;
        };
        std::string root;
        for (const auto &[folder, files] : folders)
        {
            std::string list;
            for (const Entry &f : files)
                list += record(f.name + ";1", add(f.data), static_cast<uint32_t>(f.data.size()), false);
            root += record(folder, add(list), static_cast<uint32_t>(list.size()), true);
        }
        const uint32_t rootAt = add(root), sectors = static_cast<uint32_t>(out.size() / kSector);
        std::string volume = std::string("\1CD001\1", 7) + std::string(kSector - 7, '\0');
        for (int i = 0; i < 4; ++i)
            volume[80 + static_cast<size_t>(i)] = static_cast<char>(sectors >> (8 * i));
        volume.replace(156, 34, record(std::string(1, '\0'), rootAt, static_cast<uint32_t>(root.size()), true));
        out.replace(16 * kSector, kSector, volume);
        return out;
    }

    std::string fileOf(const df::Overlay &disc, const char *path)
    {
        uint32_t at = 0, size = 0;
        bool folder = false;
        if (!disc.findFile(path, at, size, folder))
            return "none";
        std::string out(size, '?');
        return disc.readBytes(uint64_t{at} * kSector, out.size(), out.data()) ? out : "unreadable";
    }
    // an entry as a game finds it: the .dir, then so many sectors into the .img
    std::string entryIn(const df::Overlay &disc, const char *dirPath, const char *imgPath, const std::string &name)
    {
        const std::string dir = fileOf(disc, dirPath), img = fileOf(disc, imgPath);
        for (size_t p = 0; p + 32 <= dir.size(); p += 32)
            if (std::string(dir.data() + p + 8, strnlen(dir.data() + p + 8, 24)) == name) // 24 letters: no zero behind it
            {
                const uint8_t *r = reinterpret_cast<const uint8_t *>(dir.data() + p);
                return img.substr(sa_util::le32(r) * kSector, sa_util::le32(r + 4) * kSector);
            }
        return "none";
    }

    // [core] a file with its own index (IndexedFile): "Hash", count, {key, offset, bytes}; here the key of a name is its first letter
    uint32_t firstLetter(std::string_view name) { return name.empty() ? 0u : static_cast<uint8_t>(name[0]); }
    std::string indexedFile()
    {
        std::string out = "Hash";
        for (const uint32_t v : {2u, uint32_t{'a'}, 0x800u, 5u, uint32_t{'c'}, 0x1000u, 3u})
            out.append(reinterpret_cast<const char *>(&v), 4); // the test runs on little-endian machines
        out.resize(0x800, '\0');
        out += "aaaaa";
        out.resize(0x1000, '\0');
        return out + "ccc";
    }
    std::map<uint32_t, std::string> indexedEntries(const std::string &file)
    {
        std::map<uint32_t, std::string> out;
        if (file.size() < 8 || file.compare(0, 4, "Hash") != 0)
            return out;
        const uint8_t *p = reinterpret_cast<const uint8_t *>(file.data());
        for (uint32_t i = 0; i < sa_util::le32(p + 4); ++i)
        {
            const uint8_t *r = p + 8 + size_t{i} * 12;
            out[sa_util::le32(r)] = file.substr(sa_util::le32(r + 4), sa_util::le32(r + 8));
        }
        return out;
    }

    int printOverlay(const char *iso, const char *mods)
    {
        gtasa::IsoImage disc;
        if (!disc.open(iso))
            return std::cerr << disc.error() << "\n", 1;
        std::vector<std::string> names;
        for (const std::string &pair : sa_util::splitParts(std::getenv("DISC_FILES_ARCHIVES") ? std::getenv("DISC_FILES_ARCHIVES") : "", ','))
            for (const std::string &n : sa_util::splitParts(pair, '='))
                names.push_back(n);
        df::Rules rules;
        for (size_t i = 0; i + 1 < names.size(); i += 2)
            rules.archives.push_back({names[i].c_str(), names[i + 1].c_str()});
        const df::Overlay o(disc, rules, mods);
        std::cout << o.report() << "\n";
        for (const df::Archive &a : rules.archives)
        {
            const auto s = o.archiveSize(a.dir);
            std::cout << a.dir << ": " << s.entries << " entries, " << s.added << " new, largest " << s.largest << ", image " << s.bytes << "\n";
        }
        return 0;
    }
}

int main(int argc, char **argv)
{
    if (argc > 3)
        return printOverlay(argv[2], argv[3]);
    const fs::path work = argv[1];
    fs::remove_all(work);
    const fs::path mods = work / "mods";
    const auto put = [&](const char *path, const std::string &data) { sa_util::writeFile(mods / path, data); };

    const auto pack = archive({{"one.lur", filled('1', 3000)}, {"two.lur", filled('2', 100)}, {"three.lur", filled('3', 2048)}});
    const auto whole = archive({{"a.cat", filled('a', 10)}, {"b.cat", filled('b', 5000)}});
    sa_util::writeFile(work / "disc.iso", makeDisc({{"SCRIPTS", {{"SCRIPTS.DIR", pack.first}, {"SCRIPTS.IMG", pack.second}, {"COPY.IMG", pack.second}}},
                                                    {"ACT", {{"ACT.DIR", whole.first}, {"ACT.IMG", whole.second}}},
                                                    {"DATA", {{"OBJECT.DAT", "disc's"}, {"SAME.DAT", "x"}, {"M.BIN", "m"}, {"M1.BIN", "m"}}},
                                                    {"OTHER", {{"SAME.DAT", "y"}}},
                                                    {"CODE", {{"MAIN.OLF", "code"}}},
                                                    {"SND", {{"S.BIN", indexedFile()}}}}));
    gtasa::IsoImage iso;
    check(iso.open(work / "disc.iso"), "the disc made here opens");
    const df::Rules rules = {{{"SCRIPTS/SCRIPTS.DIR", "SCRIPTS/SCRIPTS.IMG", " .lur ", "SCRIPTS/COPY.IMG"}, {"ACT/ACT.DIR", "ACT/ACT.IMG", " .cat ", "", true}},
                             {{"DATA/M.BIN", "DATA/M1.BIN"}},
                             {"CODE/"}};
    {
        const df::Overlay none(iso, rules, mods);
        check(!none.changesAnything() && fileOf(none, "DATA/OBJECT.DAT") == "disc's" && none.totalSectors() == iso.totalSectors(), "no mods folder: the disc as it is");
        check(none.archiveSize("scripts/scripts.dir").entries == 3 && none.archiveSize("SCRIPTS/SCRIPTS.DIR").largest == 4096, "the sizes of the disc's own archive");
    }
    // Big: the whole archive in another order, padded with spaces, "one" longer, "two" as on the disc, one more
    const auto theirs = archive({{"three.lur", filled('3', 2048)}, {"two.lur", filled('2', 100) + filled('\0', 1948)}, {"ONE.lur", filled('B', 9000)}, {"new.lur", filled('N', 50)}}, ' ');
    put("Big/Copy it over/scripts/Scripts.dir", theirs.first);
    put("Big/Copy it over/scripts/Scripts.IMG", theirs.second);
    put("Big/Data/object.dat", "longer than the disc's");
    put("Big/readme.txt", "words");
    put("Big/CODE/MAIN.OLF", "other code");
    put("Big/thing.xyz", "?");
    put("Big/same.dat", "which of the two?");
    put("Big/data/m.bin", "music");
    put("Small/one.lur", filled('S', 10)); // loose: only this entry
    put("Small/Act/c.cat", filled('c', 10));
    put("Small/a.cat", filled('A', 7000));
    put("Off/one.lur", "off");
    put("modmanager.ini", "[enabled]\nOff=0\n[priority]\nBig=60\n");
    const char *dir = "SCRIPTS\\SCRIPTS.DIR;1", *img = "cdrom0:\\SCRIPTS\\SCRIPTS.IMG;1";
    const auto cut = [](std::string s) { return s.substr(0, s.find_last_not_of(std::string("\0 ", 2)) + 1); };
    {
        const df::Overlay o(iso, rules, mods);
        check(df::modsInOrder(mods) == std::vector<std::string>{"Small", "Big"}, "the order: priority, then the name; a mod that is off is left out");
        check(cut(entryIn(o, dir, img, "one.lur")) == filled('B', 9000), "the later mod's entry, longer than the disc's");
        check(entryIn(o, dir, img, "two.lur") == entryIn(df::Overlay(iso, rules, ""), dir, img, "two.lur"), "an entry nobody changed");
        check(cut(entryIn(o, dir, img, "new.lur")) == filled('N', 50), "a new entry");
        check(fileOf(o, "SCRIPTS/COPY.IMG") == fileOf(o, img), "the disc's second copy of the archive is the same");
        check(cut(entryIn(o, "ACT/ACT.DIR", "ACT/ACT.IMG", "a.cat")) == filled('A', 7000) && cut(entryIn(o, "ACT/ACT.DIR", "ACT/ACT.IMG", "c.cat")) == filled('c', 10) &&
                  cut(entryIn(o, "ACT/ACT.DIR", "ACT/ACT.IMG", "b.cat")) == filled('b', 5000),
              "an archive written without holes: replaced, new and the disc's own");
        check(o.archiveSize("ACT/ACT.DIR").bytes == (4 + 3 + 1) * kSector, "... and no longer than its entries");
        check(o.archiveSize(dir).added == 1 && o.archiveSize(dir).largest == 5 * kSector, "what the game must have room for");
        check(fileOf(o, "DATA/OBJECT.DAT") == "longer than the disc's", "a plain file");
        check(fileOf(o, "DATA/M1.BIN") == "music", "a file the disc has twice");
        {
            const auto lsnOf = [&](const char *path) {
                uint32_t lsn = 0, bytes = 0;
                bool isFolder = false;
                return o.findFile(path, lsn, bytes, isFolder) ? lsn : 0u;
            };
            check(lsnOf("SCRIPTS/COPY.IMG") && lsnOf("SCRIPTS/COPY.IMG") != lsnOf(img) && lsnOf("DATA/M1.BIN") != lsnOf("DATA/M.BIN"),
                  "copies keep first sectors of their own, as on the disc (DISTINCTCOPIES)");
        }
        check(fileOf(o, "CODE/MAIN.OLF") == "code" && fileOf(o, "OTHER/SAME.DAT") == "y", "the program and a name that is on the disc twice stay");
        const df::ModUse &small = o.mods()[0], &big = o.mods()[1];
        check(big.files == 4 && big.same == 2 && big.fixed.size() == 1 && big.unused.size() == 2, "what the report says of a mod");
        check(small.files == 2 && small.lost == std::vector<std::string>{"ONE.lur"} && small.lostTo[0] == "Big", "... and of one that lost an entry");
        // one read across the end of the disc's part of the archive and a piece out of the middle of an entry
        uint32_t at = 0, size = 0;
        bool folder = false;
        check(o.findFile(img, at, size, folder) && at >= iso.totalSectors() && at + size / kSector <= o.totalSectors(), "behind the end of the disc");
        std::string all = fileOf(o, img), part(3000, '?');
        check(o.readBytes(uint64_t{at} * kSector + 7001, part.size(), part.data()) && part == all.substr(7001, 3000), "a read that starts and ends anywhere");
        uint32_t last = 0;
        for (const char *name : {img, dir, "ACT/ACT.DIR", "ACT/ACT.IMG", "DATA/OBJECT.DAT", "DATA/M.BIN"})
            if (o.findFile(name, at, size, folder))
                last = std::max(last, at + (size + static_cast<uint32_t>(kSector) - 1) / static_cast<uint32_t>(kSector));
        std::string buffer(32 * kSector, '?');
        check(last + 32 <= o.totalSectors() && o.readBytes(uint64_t{last} * kSector, buffer.size(), buffer.data()) && buffer == std::string(buffer.size(), '\0'),
              "a whole buffer can be read behind the last file");
        std::vector<IPS2DiscImage::DirEntry> list;
        check(o.listDirectory("DATA", list) && list.size() == 4 && list[0].sizeBytes == 22, "a folder's list has the new sizes");
        df::writeResults(mods, o);
        const std::string results = sa_util::readFile(mods / "modresults.ini");
        check(sa_util::contains(results, "files_left") && sa_util::contains(results, "some_replaced"), "the launcher gets its answers");
    }
    {
        const fs::path sounds = work / "sounds";
        sa_util::writeFile(sounds / "Pack" / "Audio" / "S" / "b.x", "bbbb");
        sa_util::writeFile(sounds / "Pack" / "Audio" / "S" / "c.x", "CCCCCC");
        sa_util::writeFile(sounds / "Pack" / "Audio" / "T" / "d.x", "not this file's folder");
        df::Rules withIndex = rules;
        withIndex.indexed = {{"SND/S.BIN", "s", " .x ", "", &firstLetter}};
        const df::Overlay o(iso, withIndex, sounds);
        const auto e = indexedEntries(fileOf(o, "SND/S.BIN"));
        check(e.size() == 3 && e.count('a') && e.at('a') == "aaaaa" && e.count('b') && e.at('b') == "bbbb" && e.count('c') && e.at('c') == "CCCCCC",
              "a file with its own index: the disc's entry, a new one and a replaced one");
        check(o.mods()[0].files == 2 && o.mods()[0].unused.size() == 1, "... and only the entries in the folder of its name");
        check(indexedEntries(fileOf(df::Overlay(iso, withIndex, ""), "SND/S.BIN")).at('c') == "ccc", "... the disc's own without mods");
    }
    {
        // names of 22, 23 and 24 letters (the field: 24, the zero only when there is room), and what lies behind a short name
        const std::string n22 = "Barricade_Triggers.dat", n23 = "SP_School_HallwaysA.dat", n24 = "PrefectsSchoolGround.dat";
        const auto full = archive({{n22, filled('1', 10)}, {n24, filled('2', 3000)}, {n23, filled('3', 10)}, {"x.dat", filled('4', 10)}});
        const fs::path names = work / "names";
        sa_util::writeFile(work / "names.iso", makeDisc({{"DAT", {{"T.DIR", full.first}, {"T.IMG", full.second}}}}));
        gtasa::IsoImage other;
        check(n22.size() == 22 && n23.size() == 23 && n24.size() == 24 && other.open(work / "names.iso"), "a disc with long names");
        const std::string tooLong = "PrefectsSchoolGrounds.dat"; // 25 letters
        sa_util::writeFile(names / "One" / "T" / "x.dat", filled('X', 10));
        sa_util::writeFile(names / "One" / "T" / "added.dat", filled('N', 10));
        sa_util::writeFile(names / "One" / "T" / tooLong, filled('L', 10));
        for (const bool tight : {false, true})
        {
            const df::Rules r = {{{"DAT/T.DIR", "DAT/T.IMG", " .dat ", "", tight}}};
            const df::Overlay o(other, r, names);
            const std::string now = fileOf(o, "DAT/T.DIR");
            check(now.size() == 5 * 32 && (tight || now.substr(0, 3 * 32) == full.first.substr(0, 3 * 32)), "... every entry nobody changed, byte for byte");
            for (size_t i = 0; i < 3; ++i)
                check(now.size() >= (i + 1) * 32 && now.substr(i * 32 + 8, 24) == full.first.substr(i * 32 + 8, 24), "... a name as the disc has it, all 24 bytes");
            check(cut(entryIn(o, "DAT/T.DIR", "DAT/T.IMG", n24)) == filled('2', 3000) && cut(entryIn(o, "DAT/T.DIR", "DAT/T.IMG", n23)) == filled('3', 10), "... and found by it");
            check(cut(entryIn(o, "DAT/T.DIR", "DAT/T.IMG", "x.dat")) == filled('X', 10) && cut(entryIn(o, "DAT/T.DIR", "DAT/T.IMG", "added.dat")) == filled('N', 10) &&
                      o.archiveSize("DAT/T.DIR").added == 1 && !o.mods()[0].unused.empty(),
                  "... beside a changed and a new one; a new name with no room is left out and reported");
        }
        sa_util::writeFile(names / "One" / "T" / n24, filled('R', 10));
        const df::Overlay o(other, {{{"DAT/T.DIR", "DAT/T.IMG", " .dat "}}}, names);
        check(cut(entryIn(o, "DAT/T.DIR", "DAT/T.IMG", n24)) == filled('R', 10) && o.archiveSize("DAT/T.DIR").added == 1, "... and a mod can replace an entry with such a name");
    }
    {
        const df::Overlay o(iso, rules, mods);
        put("Big/Data/object.dat", "cut");
        check(fileOf(o, "DATA/OBJECT.DAT") == "unreadable", "a mod's file that got shorter while the game runs: the read fails (and the log says why)");
        put("Big/Data/object.dat", "longer than the disc's");
        check(fileOf(o, "DATA/OBJECT.DAT") == "longer than the disc's", "... and the same read, asked for again once the file is whole, is answered");
    }
    put("modmanager.ini", "[enabled]\nOff=0\nBig=0\nSmall=0\n");
    check(!df::Overlay(iso, rules, mods).changesAnything(), "all off: the disc as it is again");
    std::cout << "[disc-files] " << g_passed << " passed, " << g_failed << " failed\n";
    return g_failed ? 1 : 0;
}
