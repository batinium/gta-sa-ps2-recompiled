// [sa] See sa_mods.h and docs/MODS.md.
#include "game/sa_mods.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "game/sa_wideids.h" // [sa] wide ids: the model id count (15080 + W)
#include "game/sa_cleo.h"
#include "game/sa_carlogic_ctl.h"
#include "game/sa_imgmove.h" // [sa] CARS10: entries that outgrow their place after boot

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>

#include "game/sa_mod_formats.h"
#include "game/sa_modconv.h"
#include "game/sa_modmgr.h"
#include "game/sa_mods_merge.h"
#include "game/sa_hotreload_kinds.h" // [sa] which data files are read again while playing
#include "game/sa_mod_install.h" // modmanager.ini: the one text form (managerIniText)
#include "util/kv.h"             // falsy / iniSections / splitLine: the shared key=value helpers
#include "util/str.h"            // lower / trim: the shared string helpers
#include "game/sa_mapmods.h"
#include "game/sa_imgtxd.h" // [sa] dictionaries read inside a mod's .img
#include "game/sa_paintjobs.h"
#include "runtime/ps2_control.h"

namespace fs = std::filesystem;

namespace gtasa::mods
{
    namespace
    {
        constexpr uint32_t kSector = 2048;
        // CStreamingInfo packs the position as size << 20 | offset: 20 bits of sectors from the archive start, 12 of size.
        constexpr uint32_t kMaxOffsetSectors = 0xFFFFF, kMaxSizeSectors = 4095;
        constexpr uint32_t kWindow = kMaxOffsetSectors + 1; // an archive's address space when it is moved
        constexpr uint32_t kExtBudget = 65536, kFileBudget = 65536; // sectors (128 MB) for moved entries / for loose files
        constexpr uint64_t kMaxFileBytes = 64ull * 1024 * 1024;
        constexpr const char *kArchives[2] = {"MODELS/GTA3.IMG", "MODELS/GTA3_1.IMG"}; // the second is the second-layer copy

        using sa_util::lower;
        using sa_util::trim;
        uint32_t sectorsOf(uint64_t bytes) { return static_cast<uint32_t>((bytes + kSector - 1) / kSector); }

        // [sa] new vehicles: the records of an IDE / data file, section by section (fields split at commas and blanks, '#' comments
        // dropped). Section words: a line with one word and no comma; "end" closes the section.
        template <class Fn>
        void eachRecord(const std::vector<uint8_t> &bytes, Fn fn)
        {
            std::string section, line;
            auto flush = [&] {
                std::vector<std::string> f;
                std::string cur;
                bool comma = false;
                for (char c : line)
                {
                    if (c == '#')
                        break;
                    comma |= c == ',';
                    if (c == ' ' || c == '\t' || c == ',' || c == '\r')
                    {
                        if (!cur.empty())
                            f.push_back(std::move(cur)), cur.clear();
                    }
                    else
                        cur.push_back(c);
                }
                if (!cur.empty())
                    f.push_back(std::move(cur));
                line.clear();
                if (f.empty())
                    return;
                if (f.size() == 1 && !comma && !std::isdigit(static_cast<unsigned char>(f[0][0])))
                {
                    section = lower(f[0]) == "end" ? std::string() : lower(f[0]);
                    return;
                }
                fn(section, f);
            };
            for (uint8_t b : bytes)
            {
                if (b == '\n')
                    flush();
                else
                    line.push_back(static_cast<char>(b));
            }
            flush();
        }
        bool isIdSection(const std::string &s)
        {
            return s == "objs" || s == "tobj" || s == "anim" || s == "cars" || s == "peds" || s == "weap" || s == "hier";
        }
        // [sa] text IPLs of PC mods: an `inst` line whose model id has no model info on this game (PC-only ids, above 15079 or in a
        // slot no IDE line fills) makes the game call through a null model info and stop while loading ("guest fault ... JALR
        // target 0x0" at the loading screen). Those lines are dropped (SA_MODS_IPL_GUARD=0: as shipped). Binary IPLs are left alone.
        std::vector<uint8_t> guardTextIpl(const std::vector<uint8_t> &in, const std::vector<bool> &known, int &dropped)
        {
            dropped = 0;
            if (in.size() >= 4 && std::memcmp(in.data(), "bnry", 4) == 0)
                return {};
            std::vector<uint8_t> out;
            out.reserve(in.size());
            bool inst = false;
            size_t p = 0;
            while (p < in.size())
            {
                size_t q = p;
                while (q < in.size() && in[q] != '\n')
                    ++q;
                const size_t end = q < in.size() ? q + 1 : q;
                std::string line(reinterpret_cast<const char *>(in.data()) + p, q - p);
                size_t a = line.find_first_not_of(" \t\r");
                std::string word = a == std::string::npos ? std::string() : line.substr(a);
                while (!word.empty() && (word.back() == '\r' || word.back() == ' ' || word.back() == '\t'))
                    word.pop_back();
                bool keep = true;
                if (!inst && lower(word) == "inst")
                    inst = true;
                else if (inst && lower(word) == "end")
                    inst = false;
                else if (inst && !word.empty() && std::isdigit(static_cast<unsigned char>(word[0])))
                {
                    const long id = std::strtol(word.c_str(), nullptr, 10);
                    if (id < 0 || id >= static_cast<long>(known.size()) || !known[static_cast<size_t>(id)])
                    {
                        keep = false;
                        ++dropped;
                    }
                }
                if (keep)
                    out.insert(out.end(), in.begin() + static_cast<std::ptrdiff_t>(p), in.begin() + static_cast<std::ptrdiff_t>(end));
                p = end;
            }
            return out;
        }
        int intOf(const std::string &t)
        {
            char *end = nullptr;
            const long v = std::strtol(t.c_str(), &end, 10);
            return end && *end == 0 && end != t.c_str() ? static_cast<int>(v) : -1;
        }
        // What the disc's data files say about vehicles: model ids in use (every IDE file), the vehicles of vehicles.ide, the
        // handling identifiers of handling.cfg. Read once per disc.
        struct DiscVehicle
        {
            int id = -1;
            std::string model, type, handling; // lower case, handling upper case
        };
        struct DiscFacts
        {
            std::vector<bool> used;             // model ids 0..15079
            std::vector<DiscVehicle> vehicles;  // vehicles.ide order
            std::vector<std::string> handlings; // upper case
            int weapons = 0;                    // [sa] WEAPIDE: `weap` lines of the disc's IDE files (each takes a weapon model store entry)
        };
        const DiscFacts &discFacts(const IsoImage &iso)
        {
            static std::mutex m;
            static std::unique_ptr<DiscFacts> facts;
            static const IsoImage *of = nullptr;
            std::lock_guard<std::mutex> lock(m);
            if (facts && of == &iso)
                return *facts;
            facts = std::make_unique<DiscFacts>();
            of = &iso;
            DiscFacts &d = *facts;
            d.used.assign(::gtasa::wideids::kModelSlots, false);
            auto read = [&](const std::string &path, const IsoEntry &e, std::vector<uint8_t> &out) {
                (void)path;
                if (e.isDirectory || e.size > kMaxFileBytes)
                    return false;
                out.resize(e.size);
                return iso.readBytes(static_cast<uint64_t>(e.lba) * kSector, e.size, out.data());
            };
            std::vector<uint8_t> bytes;
            for (const auto &[path, e] : iso.entries())
            {
                if (path.size() < 4 || path.compare(path.size() - 4, 4, ".IDE") != 0 || !read(path, e, bytes))
                    continue;
                const bool veh = path == "DATA/VEHICLES.IDE";
                eachRecord(bytes, [&](const std::string &sec, const std::vector<std::string> &f) {
                    if (!isIdSection(sec))
                        return;
                    const int id = intOf(f[0]);
                    if (id >= 0 && id < static_cast<int>(d.used.size()))
                        d.used[static_cast<size_t>(id)] = true;
                    if (sec == "weap" && id >= 0)
                        ++d.weapons;
                    if (veh && sec == "cars" && f.size() >= 5 && id >= 0)
                    {
                        std::string h = f[4];
                        for (char &c : h)
                            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                        d.vehicles.push_back(DiscVehicle{id, lower(f[1]), lower(f[3]), h});
                    }
                });
            }
            IsoEntry he;
            if (iso.find("DATA/HANDLING.CFG", he) && read("", he, bytes))
            {
                std::string line;
                for (size_t i = 0; i <= bytes.size(); ++i)
                {
                    if (i < bytes.size() && bytes[i] != '\n')
                    {
                        line.push_back(static_cast<char>(bytes[i]));
                        continue;
                    }
                    const size_t a = line.find_first_not_of(" \t\r");
                    if (a != std::string::npos && std::isalnum(static_cast<unsigned char>(line[a])))
                    {
                        size_t b = a;
                        while (b < line.size() && !std::isspace(static_cast<unsigned char>(line[b])))
                            ++b;
                        std::string h = line.substr(a, b - a);
                        for (char &c : h)
                            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                        d.handlings.push_back(h);
                    }
                    line.clear();
                }
            }
            return d;
        }

        // "key=value" lines of an ini (comments ; or #, sections ignored). Several lines with the same key are all returned.
        // [sa] mod.json, the small flat file other mod loaders use: string values "id" "name" "version" "author" "description" "category"
        // "update_url" "homepage" and the string array "requires". Fills only what mod.ini left empty. Not a general JSON parser.
        void jsonMeta(const fs::path &path, ModDisc::ModReport &mi)
        {
            static const bool off = sa_env::off("SA_MODS_META");
            std::error_code ec;
            if (off || !fs::is_regular_file(path, ec) || fs::file_size(path, ec) > 65536)
                return;
            std::ifstream in(path, std::ios::binary);
            const std::string t((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            auto str = [&](size_t p, size_t &end) {
                std::string v;
                for (++p; p < t.size() && t[p] != '"'; ++p)
                {
                    if (t[p] == '\\' && p + 1 < t.size())
                        ++p;
                    v += t[p];
                }
                end = p + 1;
                return v;
            };
            auto value = [&](const char *key) {
                const std::string k = std::string("\"") + key + "\"";
                const size_t at = t.find(k);
                if (at == std::string::npos)
                    return std::string();
                size_t p = t.find(':', at + k.size());
                if (p == std::string::npos)
                    return std::string();
                p = t.find_first_not_of(" \t\r\n", p + 1);
                if (p == std::string::npos || t[p] != '"')
                    return std::string();
                size_t e = 0;
                return str(p, e);
            };
            auto fill = [&](std::string &dst, const char *key) { if (dst.empty()) dst = value(key); };
            fill(mi.id, "id");
            fill(mi.title, "name");
            fill(mi.version, "version");
            fill(mi.author, "author");
            fill(mi.description, "description");
            fill(mi.updateUrl, "update_url");
            fill(mi.homepage, "homepage");
            if (mi.needs.empty())
            {
                const size_t at = t.find("\"requires\"");
                const size_t open = at == std::string::npos ? at : t.find('[', at);
                const size_t close = open == std::string::npos ? open : t.find(']', open);
                for (size_t p = open; close != std::string::npos && p < close;)
                {
                    p = t.find('"', p + 1);
                    if (p == std::string::npos || p > close)
                        break;
                    size_t e = 0;
                    mi.needs.push_back(str(p, e));
                    p = e;
                }
            }
        }
        std::vector<std::string> iniValues(const fs::path &path, const char *key)
        {
            std::vector<std::string> out;
            std::ifstream in(path);
            std::string line;
            while (std::getline(in, line))
            {
                line = trim(line);
                if (line.empty() || line[0] == ';' || line[0] == '#' || line[0] == '[')
                    continue;
                const size_t eq = line.find('=');
                if (eq == std::string::npos || lower(trim(line.substr(0, eq))) != key)
                    continue;
                std::string v = trim(line.substr(eq + 1));
                if (v.size() >= 2 && v.front() == '"' && v.back() == '"')
                    v = v.substr(1, v.size() - 2);
                out.push_back(v);
            }
            return out;
        }
        std::vector<std::string> splitList(const std::vector<std::string> &values)
        {
            std::vector<std::string> out;
            for (const std::string &v : values)
            {
                size_t p = 0;
                while (p <= v.size())
                {
                    size_t q = v.find(',', p);
                    if (q == std::string::npos)
                        q = v.size();
                    const std::string item = trim(v.substr(p, q - p));
                    if (!item.empty())
                        out.push_back(item);
                    p = q + 1;
                }
            }
            return out;
        }
        void log(const std::string &s) { std::fprintf(stderr, "[sa-mods] %s\n", s.c_str()); }

        // [sa] new objects: the largest collision entry (header included) the game's COLFILE loader takes. The loader (fileload.nm
        // 0x8923a0) reads each entry's body (size - 0x18 bytes) into a static buffer at 0x89BB80 without a bound check: the buffer is the
        // last 32768 bytes of the overlay's bss, the game heap follows at 0x8A5110 (a bigger entry overwrote the heap: the load
        // stopped at "Loading MODnnn.COL"). SA_MAPMODS_COL_MAX=n overrides
        size_t colFileMaxEntry()
        {
            static const size_t v = [] {
                // [sa] SA_MAPMODS_COL_BIG=0: the loader's own 32 KB buffer (sa_newids.cpp colFileReadHook gives bigger entries a 1 MB block)
                const bool bigEntries = sa_env::defaultOn("SA_MAPMODS_COL_BIG");
                const auto e = sa_env::optInt("SA_MAPMODS_COL_MAX");
                return e ? static_cast<size_t>(std::max(1024, *e)) : bigEntries ? static_cast<size_t>(1040000) : static_cast<size_t>(32000);
            }();
            return v;
        }

        // [sa] new objects (docs/MODS_MAPS.md): the data files a Mod Loader style list (gtadat.txt, loader.txt: `IDE path`, `IPL path`,
        // `COLFILE 0 path`, `IMG path` lines) names: leaf name (lower case) -> kind (IDE / IPL / COLFILE / IMG)
        bool parseDataList(const fs::path &file, std::map<std::string, std::string> &out)
        {
            std::ifstream in(file);
            if (!in)
                return false;
            std::string line;
            while (std::getline(in, line))
            {
                const size_t h = line.find('#');
                if (h != std::string::npos)
                    line.resize(h);
                line = trim(line);
                const size_t sp = line.find_first_of(" \t");
                if (sp == std::string::npos)
                    continue;
                std::string kind = lower(line.substr(0, sp)), rest = trim(line.substr(sp));
                if (kind == "colfile") // `COLFILE 0 path`: the slot number first
                {
                    const size_t s2 = rest.find_first_of(" \t");
                    if (s2 == std::string::npos)
                        continue;
                    rest = trim(rest.substr(s2));
                }
                else if (kind != "ide" && kind != "ipl" && kind != "img")
                    continue;
                const size_t b = rest.find_last_of("\\/");
                const std::string leaf = lower(b == std::string::npos ? rest : rest.substr(b + 1));
                if (!leaf.empty())
                    out[leaf] = kind == "colfile" ? "COLFILE" : kind == "ide" ? "IDE" : kind == "ipl" ? "IPL" : "IMG";
            }
            return true;
        }

        // [sa] M3: an ini by section (lower-case names): the raw lines of each section (comments and blanks dropped).
        // Lines before the first section are under "".
        using sa_util::iniSections;
        bool splitKv(const std::string &line, std::string &k, std::string &v)
        {
            if (!sa_util::splitLine(line, k, v))
                return false;
            if (v.size() >= 2 && v.front() == '"' && v.back() == '"')
                v = v.substr(1, v.size() - 2);
            return !k.empty();
        }
        // '*' and '?' wildcards, case-insensitive ('/' and '\' are the same)
        bool wildcard(const std::string &pattern, const std::string &text)
        {
            auto norm = [](std::string s) {
                for (char &c : s)
                    c = c == '\\' ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                return s;
            };
            const std::string p = norm(pattern), t = norm(text);
            size_t pi = 0, ti = 0, star = std::string::npos, mark = 0;
            while (ti < t.size())
            {
                if (pi < p.size() && (p[pi] == '?' || p[pi] == t[ti]))
                    ++pi, ++ti;
                else if (pi < p.size() && p[pi] == '*')
                    star = pi++, mark = ti;
                else if (star != std::string::npos)
                    pi = star + 1, ti = ++mark;
                else
                    return false;
            }
            while (pi < p.size() && p[pi] == '*')
                ++pi;
            return pi == p.size();
        }
        // files a mod folder holds that are not disc files: the mod's own settings, scripts and their saved data
        bool ownFile(const std::string &rel, const std::string &lleaf)
        {
            const std::string r = lower(rel);
            if (lleaf == "mod.ini" || lleaf == "mod.toml" || lleaf == "mod.json" || lleaf.rfind("readme", 0) == 0)
                return true;
            if (r.rfind("scripts/", 0) == 0 || r.rfind("save/", 0) == 0)
                return true;
            return lleaf.size() > 4 && lleaf.compare(lleaf.size() - 4, 4, ".lua") == 0;
        }
        // The layout a mod folder follows, from its top-level names (reported by the mod manager).
        std::string layoutOf(const std::vector<std::string> &rels)
        {
            static const char *tree[] = {"models/", "data/", "anim/", "cleo/", "text/", "audio/", "movies/", "gta3.img/", "modloader/"};
            bool gameTree = false, scripts = false, loose = false;
            for (const std::string &r : rels)
            {
                const std::string l = lower(r);
                if (l.find('/') == std::string::npos)
                {
                    if (l != "mod.ini" && l != "mod.toml" && l != "mod.json" && l.rfind("readme", 0) != 0)
                        loose = true;
                    continue;
                }
                bool t = false;
                for (const char *p : tree)
                    if (l.rfind(p, 0) == 0)
                        t = true;
                if (t)
                    gameTree = true;
                else if (l.rfind("scripts/", 0) == 0)
                    scripts = true;
                else
                    loose = true;
            }
            if (gameTree)
                return "game tree (models/ data/ anim/ cleo/ ... as in the game folder)";
            if (loose)
                return "loose files (Mod Loader style: original file names)";
            if (scripts)
                return "Lua scripts";
            return "";
        }
    }

    fs::path rootDirectory(const fs::path &dataDir, const fs::path &iniPath)
    {
        if (sa_env::off("SA_MODS"))
            return {};
        if (const char *e = sa_env::nonEmpty("SA_MODS_DIR"))
            return fs::u8path(e);
        const std::vector<std::string> ini = iniValues(iniPath, "mods_dir");
        if (!ini.empty() && !ini.back().empty())
            return fs::u8path(ini.back());
        return dataDir / "mods";
    }


    fs::path languagesDirectory(const fs::path &dataDir)
    {
        if (sa_env::off("SA_LANGUAGES"))
            return {};
        if (const char *e = sa_env::nonEmpty("SA_LANGUAGES_DIR"))
            return fs::u8path(e);
        return dataDir / "languages";
    }

    // [sa] A European disc has TEXT/FRENCH.GXT ... that the USA disc lacks. A file with that name in the languages folder (or in
    // its TEXT sub folder) is served to the game as that disc file: same bytes, same table loader. Never replaces a disc file.
    void ModDisc::addLanguageTables(Snapshot &snap) const
    {
        std::error_code ec;
        if (m_langDir.empty() || !fs::is_directory(m_langDir, ec))
            return;
        static const char *const names[] = {"FRENCH.GXT", "GERMAN.GXT", "ITALIAN.GXT", "SPANISH.GXT"};
        for (const char *n : names)
        {
            const std::string key = std::string("TEXT/") + n;
            IsoEntry e;
            if (m_iso.find(key, e) && !e.isDirectory)
                continue; // the disc has it
            for (const fs::path &dir : {m_langDir, m_langDir / "TEXT", m_langDir / "text"})
            {
                if (!fs::is_directory(dir, ec))
                    continue;
                bool done = false;
                for (const fs::directory_entry &de : fs::directory_iterator(dir, ec))
                {
                    std::string leaf = de.path().filename().string();
                    for (char &c : leaf)
                        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                    if (leaf != n || !de.is_regular_file(ec))
                        continue;
                    std::ifstream in(de.path(), std::ios::binary);
                    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), {});
                    // a GXT v4 table starts with its version word and "TABL"
                    if (bytes.size() < 16 || bytes.size() > kMaxFileBytes || std::memcmp(bytes.data() + 4, "TABL", 4) != 0)
                    {
                        std::fprintf(stderr, "[sa-mods] languages: %s is not a GXT text table, ignored\n", de.path().string().c_str());
                        continue;
                    }
                    snap.loose[key] = File{"languages", de.path(), std::make_shared<const std::vector<uint8_t>>(std::move(bytes)), true};
                    std::fprintf(stderr, "[sa-mods] languages: %s <- %s\n", key.c_str(), de.path().string().c_str());
                    done = true;
                    break;
                }
                if (done)
                    break;
            }
        }
    }

    bool ModDisc::hasLanguageTable(const std::string &file) const
    {
        IsoEntry e;
        const std::string key = "TEXT/" + file;
        if (m_iso.find(key, e) && !e.isDirectory)
            return true;
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_snap && m_snap->loose.count(key) != 0;
    }

    ModDisc::ModDisc(const IsoImage &iso, fs::path root, fs::path languagesDir) : m_iso(iso), m_root(std::move(root)), m_langDir(std::move(languagesDir))
    {
        m_logTrace = sa_env::isSet("SA_MODS_TRACE"); // 1: served reads and loose lookups, 2: every lookup and read
        m_logAll = sa_env::firstIs("SA_MODS_TRACE", '2');
        m_realTotal = m_iso.totalSectors();
        loadArchives();
        loadSideArchives();
        loadDirectoryRecords();
        for (const auto &[path, entry] : m_iso.entries())
        {
            if (entry.isDirectory)
                continue;
            const size_t slash = path.rfind('/');
            m_basenames[lower(slash == std::string::npos ? path : path.substr(slash + 1))].push_back(path);
        }
        rescan(true);
    }

    // The archive directory (gta3.img: VER2, 16243 entries of 32 bytes after an 8 byte header) and both copies of the archive.
    void ModDisc::loadArchives()
    {
        for (const char *key : kArchives)
        {
            IsoEntry e;
            if (!m_iso.find(key, e))
                break;
            Archive a;
            a.key = IsoImage::normalizePath(key);
            a.realLba = a.lba = e.lba;
            a.bytes = e.size;
            if (!m_arch.empty() && e.size != m_arch[0].bytes)
                break; // not a copy
            m_arch.push_back(a);
        }
        if (m_arch.empty())
            return;
        const uint8_t *p = m_iso.sectorPtr(m_arch[0].realLba);
        const uint32_t bytes = m_arch[0].bytes;
        if (!p || bytes < 16 || std::memcmp(p, "VER2", 4) != 0)
        {
            m_arch.clear();
            return;
        }
        uint32_t n;
        std::memcpy(&n, p + 4, 4);
        const uint64_t dirBytes = 8ull + 32ull * n;
        std::vector<uint8_t> dir(dirBytes);
        if (n == 0 || dirBytes > bytes || !m_iso.readBytes(static_cast<uint64_t>(m_arch[0].realLba) * kSector, dirBytes, dir.data()))
        {
            m_arch.clear();
            return;
        }
        m_imgSectors = bytes / kSector;
        m_origCount = n;
        m_img.resize(n);
        for (uint32_t i = 0; i < n; ++i)
        {
            const uint8_t *r = &dir[8 + 32 * i];
            uint16_t sz;
            std::memcpy(&m_img[i].off, r, 4);
            std::memcpy(&sz, r + 4, 2);
            m_img[i].sectors = sz;
            char name[25] = {};
            std::memcpy(name, r + 8, 24);
            m_img[i].name = lower(name);
            m_imgByName.emplace(m_img[i].name, static_cast<int>(i));
        }
        m_imgByOff.resize(n);
        for (uint32_t i = 0; i < n; ++i)
            m_imgByOff[i] = static_cast<int>(i);
        std::sort(m_imgByOff.begin(), m_imgByOff.end(), [&](int a, int b) { return m_img[a].off < m_img[b].off; });
        m_imgExt.assign(n, -1);
        m_extNext = m_imgSectors;
    }

    // [sa] The other archives matched by entry name (after gta3.img). SA_MODS_OTHERIMG=0: none (their entries match nothing).
    void ModDisc::loadSideArchives()
    {
        if (sa_env::off("SA_MODS_OTHERIMG"))
            return;
        static const char *const kSide[][2] = {{"MODELS/CUTSCENE.IMG", "cutscene.img"},
                                               {"MODELS/PLAYER.IMG", "player.img"},
                                               {"MODELS/GTA_INT.IMG", "gta_int.img"},
                                               {"ANIM/CUTS.IMG", "cuts.img"}};
        for (const auto &k : kSide)
        {
            IsoEntry e;
            if (!m_iso.find(k[0], e) || e.isDirectory || e.size < 16)
                continue;
            const uint8_t *p = m_iso.sectorPtr(e.lba);
            if (!p || std::memcmp(p, "VER2", 4) != 0)
                continue;
            uint32_t n;
            std::memcpy(&n, p + 4, 4);
            const uint64_t dirBytes = 8ull + 32ull * n;
            std::vector<uint8_t> dir(dirBytes);
            if (n == 0 || dirBytes > e.size || !m_iso.readBytes(static_cast<uint64_t>(e.lba) * kSector, dirBytes, dir.data()))
                continue;
            SideArchive a;
            a.key = IsoImage::normalizePath(k[0]);
            a.label = k[1];
            a.lba = e.lba;
            a.bytes = e.size;
            a.entries.resize(n);
            for (uint32_t i = 0; i < n; ++i)
            {
                const uint8_t *r = &dir[8 + 32 * i];
                uint16_t sz;
                std::memcpy(&a.entries[i].off, r, 4);
                std::memcpy(&sz, r + 4, 2);
                a.entries[i].sectors = sz;
                char name[25] = {};
                std::memcpy(name, r + 8, 24);
                a.entries[i].name = lower(name);
                if (static_cast<uint64_t>(a.entries[i].off) + sz <= e.size / kSector)
                    a.byName.emplace(a.entries[i].name, static_cast<int>(i));
            }
            m_side.push_back(std::move(a));
        }
    }

    int ModDisc::sideOf(const std::string &lowerName) const
    {
        for (size_t i = 0; i < m_side.size(); ++i)
            if (m_side[i].byName.count(lowerName))
                return static_cast<int>(i);
        return -1;
    }

    uint32_t ModDisc::windowSectors() const { return m_virtual ? kWindow : m_imgSectors; }

    uint32_t ModDisc::totalSectors() const
    {
        return active() ? std::max(m_realTotal, m_fileBase + kFileBudget) : m_realTotal;
    }

    void ModDisc::loadDirectoryRecords()
    {
        auto le32 = [](const uint8_t *p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; };
        const uint8_t *pvd = m_iso.sectorPtr(16);
        if (!pvd)
            return;
        struct Dir
        {
            uint32_t lba, size;
            std::string prefix;
            int depth;
        };
        std::vector<Dir> todo{{le32(pvd + 156 + 2), le32(pvd + 156 + 10), "", 0}};
        while (!todo.empty())
        {
            const Dir d = todo.back();
            todo.pop_back();
            const uint8_t *base = m_iso.sectorPtr(d.lba);
            if (!base || d.depth > 8 || static_cast<uint64_t>(d.lba) + sectorsOf(d.size) > m_iso.totalSectors())
                continue;
            for (uint32_t pos = 0; pos < d.size;)
            {
                const uint8_t len = base[pos];
                if (len == 0)
                {
                    pos = (pos / kSector + 1) * kSector;
                    continue;
                }
                const uint8_t *rec = base + pos;
                const uint8_t nameLen = rec[32];
                if (!(nameLen == 1 && (rec[33] == 0 || rec[33] == 1)))
                {
                    std::string name(reinterpret_cast<const char *>(rec + 33), nameLen);
                    if (const size_t semi = name.find(';'); semi != std::string::npos)
                        name.resize(semi);
                    const std::string full = IsoImage::normalizePath(d.prefix.empty() ? name : d.prefix + "/" + name);
                    if (rec[25] & 2)
                        todo.push_back({le32(rec + 2), le32(rec + 10), full, d.depth + 1});
                    else
                        m_dirRecs.push_back({static_cast<uint64_t>(d.lba) * kSector + pos, full});
                }
                pos += len;
            }
        }
        std::sort(m_dirRecs.begin(), m_dirRecs.end(), [](const DirRec &a, const DirRec &b) { return a.byteOffset < b.byteOffset; });
    }

    namespace
    {
        // [sa] PC models / dictionaries the host drawer accepted: file path -> (size, mtime, accept note). See SA_MODS_PCCACHE.
        struct PcAccepted
        {
            uint64_t size = 0;
            int64_t stamp = 0;
            std::string note;
        };
        std::mutex &pcAcceptMutex()
        {
            static std::mutex m;
            return m;
        }
        std::unordered_map<std::string, PcAccepted> &pcAcceptCache()
        {
            static std::unordered_map<std::string, PcAccepted> c;
            return c;
        }
    } // namespace

    std::shared_ptr<ModDisc::Snapshot> ModDisc::scan(std::string &logOut) const
    {
        auto snap = std::make_shared<Snapshot>();
        std::error_code ec;
        if (m_root.empty() || !fs::is_directory(m_root, ec))
        {
            addLanguageTables(*snap);
            return snap;
        }
        // One folder per mod under the mods folder; a folder named "modloader" is an alias: its sub folders are mods too, so a
        // Mod Loader archive unpacks as it is. Folder name hints (ours): a "#" in front or ".disabled" at the end = off,
        // "[p70]" anywhere in the name = priority 70.
        std::vector<std::string> names;
        std::unordered_map<std::string, fs::path> dirOf;
        std::unordered_map<std::string, int> hintPrio;
        std::set<std::string> hintOff;
        auto addMods = [&](const fs::path &base, bool alias) {
            for (const fs::directory_entry &d : fs::directory_iterator(base, ec))
            {
                const std::string n = d.path().filename().string();
                if (!d.is_directory(ec) || n.empty() || n[0] == '.' || n == "_install") // [sa] _install = the mods inbox
                    continue;
                if (!alias && lower(n) == "modloader")
                    continue;
                std::string key = n;
                if (dirOf.count(key))
                    key = "modloader/" + n;
                names.push_back(key);
                dirOf[key] = d.path();
                if (n[0] == '#' || (n.size() > 9 && lower(n).compare(n.size() - 9, 9, ".disabled") == 0))
                    hintOff.insert(lower(key));
                if (const size_t b = n.find("[p"); b != std::string::npos)
                    if (const size_t e = n.find(']', b); e != std::string::npos && e > b + 2)
                        hintPrio[lower(key)] = std::atoi(n.substr(b + 2, e - b - 2).c_str());
            }
        };
        addMods(m_root, false);
        if (fs::is_directory(m_root / "modloader", ec))
            addMods(m_root / "modloader", true);
        auto dirFor = [&](const std::string &n) { return dirOf.count(n) ? dirOf[n] : m_root / n; };

        // [sa] M3 load order. Priority 1..100 (default 50, higher wins, 0 = off), from (later overrides): the mod's own mod.ini
        // `priority=`, a modloader.ini dropped into the folder ([Profiles.<profile>.Priority] / IgnoreMods / IgnoreFiles), our
        // mods.ini ([priority] section). Same priority: mods not named in mods.ini `order=` first, by name, then the order= list.
        const fs::path rootIni = m_root / "mods.ini";
        const std::vector<std::string> order = splitList(iniValues(rootIni, "order"));
        std::vector<std::string> ignoreMods = splitList(iniValues(rootIni, "disable"));
        std::vector<std::string> ignoreFiles = splitList(iniValues(rootIni, "ignore_files"));
        std::unordered_map<std::string, int> prio; // lower-case mod name -> priority
        for (const fs::path &ml : {m_root / "modloader.ini", m_root / "modloader" / "modloader.ini"})
        if (fs::is_regular_file(ml, ec))
        {
            auto sec = iniSections(ml);
            std::string profile = "default", k, v;
            for (const std::string &l : sec["folder.config"])
                if (splitKv(l, k, v) && lower(k) == "profile" && !v.empty())
                    profile = lower(v);
            const std::string base = "profiles." + profile + ".";
            for (const std::string &l : sec[base + "priority"])
                if (splitKv(l, k, v))
                    prio[lower(k)] = std::atoi(v.c_str());
            for (const std::string &l : sec[base + "ignoremods"])
                ignoreMods.push_back(l);
            for (const std::string &l : sec[base + "excludemods"])
                ignoreMods.push_back(l);
            for (const std::string &l : sec[base + "ignorefiles"])
                ignoreFiles.push_back(l);
            logOut += "modloader.ini: profile " + profile + ", " + std::to_string(prio.size()) + " priorities\n";
        }
        {
            std::string k, v;
            // [sa] the map is a named local: `for (... : iniSections(rootIni)["priority"])` read the vector after the temporary
            // map was destroyed (a range-for keeps only the subscript's result alive, not the map it points into)
            auto sec = iniSections(rootIni);
            for (const std::string &l : sec["priority"])
                if (splitKv(l, k, v))
                    prio[lower(k)] = std::atoi(v.c_str());
        }
        // [sa] mod manager state (written by the in-game manager): overrides every other source
        std::unordered_map<std::string, int> managerOn; // lower-case mod name -> 0 / 1
        std::unordered_map<std::string, std::string> managerAllow; // [sa] lower-case mod name -> "cleo_globals,..."
        if (const fs::path st = m_root / "modmanager.ini"; fs::is_regular_file(st, ec))
        {
            auto sec = iniSections(st);
            std::string k, v;
            for (const std::string &l : sec["priority"])
                if (splitKv(l, k, v))
                    prio[lower(k)] = std::atoi(v.c_str());
            for (const std::string &l : sec["enabled"])
                if (splitKv(l, k, v))
                    managerOn[lower(k)] = !sa_util::falsy(v) ? 1 : 0;
            for (const std::string &l : sec["allow"])
                if (splitKv(l, k, v))
                    managerAllow[lower(k)] = lower(v);
        }
        struct Entry
        {
            std::string name;
            int priority = 50, orderIdx = -1;
        };
        std::vector<Entry> seq;
        for (const std::string &n : names)
        {
            Entry e{n, 50, -1};
            const std::vector<std::string> own = iniValues(dirFor(n) / "mod.ini", "priority");
            if (!own.empty())
                e.priority = std::atoi(own.back().c_str());
            if (auto h = hintPrio.find(lower(n)); h != hintPrio.end())
                e.priority = h->second;
            if (auto p = prio.find(lower(n)); p != prio.end())
                e.priority = p->second;
            for (size_t i = 0; i < order.size(); ++i)
                if (lower(order[i]) == lower(n))
                    e.orderIdx = static_cast<int>(i);
            seq.push_back(e);
        }
        std::sort(seq.begin(), seq.end(), [](const Entry &a, const Entry &b) {
            if (a.priority != b.priority)
                return a.priority < b.priority;
            if (a.orderIdx != b.orderIdx)
                return a.orderIdx < b.orderIdx;
            return lower(a.name) < lower(b.name);
        });

        std::unordered_map<std::string, std::vector<File>> looseCands; // all mods' copies of a loose file, in load order
        // where each candidate's report lives: (mod index in snap->mods, entry index)
        using Slot = std::pair<size_t, size_t>;
        std::unordered_map<std::string, Slot> imgOwner;                       // winner of an archive entry
        std::vector<sa::carlogic::Served> logicSeen;                          // [sa] CARLOGIC: what this scan made of each PC vehicle
        std::unordered_map<std::string, Slot> pcOwner;                        // [sa] winner of a PC-format model / dictionary name
        std::unordered_map<std::string, std::vector<Slot>> looseSlots;        // parallel to looseCands
        // [sa] new IDs (sa_newids.h): archives a mod adds, and loose .dff / .txd files with names the disc does not have.
        // SA_MODS_NEWENTRIES=1: the older experiment instead (new entries appended to gta3.img's directory).
        static const bool newEntries = sa_env::isSet("SA_MODS_NEWENTRIES");
        const bool useNewIds = newids::enabled() && !newEntries;
        struct NewSrc
        {
            std::string name, lname; // as the mod names it / lowercase
            std::string mod;
            fs::path file;
            std::shared_ptr<const std::vector<uint8_t>> data;
            Slot report{0, 0};
        };
        struct ArchSrc
        {
            std::string key; // normalized disc path of the new archive (MODELS/MYTHS.IMG)
            std::string mod;
            fs::path file;
            std::vector<NewSrc> items;
        };
        std::vector<ArchSrc> newArchives;
        std::vector<NewSrc> newLoose;
        // [sa] new objects (docs/MODS_MAPS.md): a mod's own .ide / .ipl / .col files (no disc file of their name) become new disc
        // files DATA/MAPS/MODnnn.* with a gta.dat line each: (gta.dat kind IDE / IPL / COLFILE, disc path), in scan order
        const bool newObjects = useNewIds && mapmods::objectsEnabled();
        std::vector<std::pair<std::string, std::string>> newDataFiles;
        int newDataSeq = 0;
        std::set<std::string> colNames; // lower-case model names the mods' COLFILE data has entries for
        for (const Entry &en : seq)
        {
            const std::string &name = en.name;
            ModInfo mi;
            mi.name = name;
            mi.dir = dirFor(name);
            mi.priority = en.priority;
            const std::vector<std::string> enabled = iniValues(dirFor(name) / "mod.ini", "enabled");
            const bool ignored = std::any_of(ignoreMods.begin(), ignoreMods.end(), [&](const std::string &p) { return wildcard(p, name); });
            const bool folderOff = hintOff.count(lower(name)) != 0;
            mi.enabled = !ignored && !folderOff && en.priority > 0 && (enabled.empty() || !sa_util::falsy(enabled.back()));
            if (folderOff)
                mi.reason = "folder name starts with # or ends with .disabled";
            else if (ignored)
                mi.reason = "named in a disable list (mods.ini / modloader.ini)";
            else if (en.priority <= 0)
                mi.reason = "priority 0";
            else if (!mi.enabled)
                mi.reason = "mod.ini enabled=0";
            if (auto st = managerOn.find(lower(name)); st != managerOn.end())
            {
                mi.enabled = st->second != 0;
                mi.reason = mi.enabled ? "" : "turned off in the mod manager";
                if (mi.enabled && mi.priority <= 0)
                    mi.priority = 1;
            }
            {
                const fs::path ini = dirFor(name) / "mod.ini";
                auto one = [&](const char *key) { const std::vector<std::string> v = iniValues(ini, key); return v.empty() ? std::string() : v.back(); };
                mi.title = one("name");
                mi.author = one("author");
                mi.version = one("version");
                mi.description = one("description");
                mi.category = lower(one("category"));
                mi.pack = one("pack");
                mi.id = one("id");
                mi.updateUrl = one("update_url");
                mi.homepage = one("homepage");
                mi.needs = splitList(iniValues(ini, "requires"));
                jsonMeta(dirFor(name) / "mod.json", mi); // [sa] a mod.json fills what mod.ini leaves out (SA_MODS_META=0: mod.ini only)
                std::string icon = one("icon");
                std::error_code pe;
                if (!icon.empty() && fs::is_regular_file(dirFor(name) / fs::u8path(icon), pe))
                    mi.preview = (dirFor(name) / fs::u8path(icon)).string();
                else
                    for (const char *cand : {"preview.png", "icon.png", "preview.jpg", "preview.jpeg", "icon.jpg", "thumbnail.png"})
                        if (mi.preview.empty() && fs::is_regular_file(dirFor(name) / cand, pe))
                            mi.preview = (dirFor(name) / cand).string();
            }
            const std::vector<std::string> mergeOpt = iniValues(dirFor(name) / "mod.ini", "merge");
            const bool whole = !mergeOpt.empty() && sa_util::falsy(mergeOpt.back());
            // [sa] a mod that ships a whole disc archive (a PC gta3.img / player.img / gta_int.img / cutscene.img / cuts.img): its entries
            // are unpacked once into <mod>/_unpacked_<name>/ and then go through the normal per-file matching (PC-format models,
            // priority, conflicts). More than 2000 entries (a vanilla copy) is not unpacked unless mod.ini says img_full=1.
            // SA_MODS_UNPACK_IMG=0: as before (not unpacked)
            std::map<std::string, std::string> imgNotes; // rel path of the archive -> what became of it
            if (sa_env::defaultOn("SA_MODS_UNPACK_IMG") && mi.enabled)
            {
                const std::vector<std::string> full = iniValues(dirFor(name) / "mod.ini", "img_full");
                const bool allowFull = !full.empty() && !sa_util::falsy(full.back());
                std::vector<fs::path> imgs;
                for (fs::recursive_directory_iterator it(dirFor(name), ec), endIt; !ec && it != endIt; it.increment(ec))
                    if (it->is_regular_file(ec) && lower(it->path().extension().string()) == ".img" &&
                        lower(it->path().parent_path().filename().string()).rfind("_unpacked_", 0) != 0)
                    {
                        const std::string l = lower(it->path().filename().string());
                        if (l == "gta3.img" || l == "player.img" || l == "gta_int.img" || l == "cutscene.img" || l == "cuts.img")
                            imgs.push_back(it->path());
                    }
                for (const fs::path &img : imgs)
                {
                    const std::string rel = img.lexically_relative(dirFor(name)).generic_string();
                    std::ifstream in(img, std::ios::binary);
                    uint8_t hdr[8] = {};
                    in.read(reinterpret_cast<char *>(hdr), 8);
                    if (!in || std::memcmp(hdr, "VER2", 4) != 0)
                    {
                        imgNotes[rel] = "IMG archive that is not the PC v2 layout: not unpacked";
                        continue;
                    }
                    uint32_t count;
                    std::memcpy(&count, hdr + 4, 4);
                    if (count > 2000 && !allowFull)
                    {
                        imgNotes[rel] = "whole-game IMG with " + std::to_string(count) + " entries (a vanilla copy would replace everything): not unpacked; mod.ini img_full=1 unpacks it, or switch it off";
                        continue;
                    }
                    if (count > 40000)
                    {
                        imgNotes[rel] = "IMG with an impossible entry count: not unpacked";
                        continue;
                    }
                    const fs::path outDir = img.parent_path() / ("_unpacked_" + lower(img.stem().string()));
                    const fs::path marker = outDir / ".unpacked";
                    const std::string stamp = std::to_string(fs::file_size(img, ec)) + "/" + std::to_string(static_cast<long long>(fs::last_write_time(img, ec).time_since_epoch().count()));
                    std::string have;
                    {
                        std::ifstream mk(marker);
                        std::getline(mk, have);
                    }
                    size_t written = 0;
                    if (have != stamp)
                    {
                        fs::create_directories(outDir, ec);
                        struct E { uint32_t off; uint16_t s1, s2; char nm[24]; };
                        std::vector<E> dir(count);
                        in.read(reinterpret_cast<char *>(dir.data()), static_cast<std::streamsize>(count * sizeof(E)));
                        for (const E &e : dir)
                        {
                            std::string n(e.nm, strnlen(e.nm, 24));
                            if (n.empty() || n.find('/') != std::string::npos || n.find('\\') != std::string::npos || n.find("..") != std::string::npos)
                                continue;
                            size_t bytes = static_cast<size_t>(e.s1 ? e.s1 : e.s2) * 2048u;
                            if (!bytes || bytes > (96u << 20))
                                continue;
                            std::vector<char> buf(bytes);
                            in.clear();
                            in.seekg(static_cast<std::streamoff>(e.off) * 2048);
                            in.read(buf.data(), static_cast<std::streamsize>(bytes));
                            size_t got = static_cast<size_t>(in.gcount());
                            if (!got)
                                continue;
                            const std::string le = lower(fs::path(n).extension().string());
                            uint32_t chunk;
                            if ((le == ".dff" || le == ".txd") && got >= 12)
                            {
                                std::memcpy(&chunk, buf.data() + 4, 4);
                                if (chunk + 12u <= got)
                                    got = chunk + 12u;
                            }
                            std::ofstream out(outDir / n, std::ios::binary | std::ios::trunc);
                            out.write(buf.data(), static_cast<std::streamsize>(got));
                            ++written;
                        }
                        std::ofstream(marker) << stamp << "\n" << written << "\n";
                    }
                    else
                    {
                        std::ifstream mk(marker);
                        std::string l1;
                        std::getline(mk, l1);
                        mk >> written;
                    }
                    imgNotes[rel] = "IMG archive of " + std::to_string(count) + " entries: unpacked into " + outDir.filename().string() + "/ (" + std::to_string(written) +
                                    " files), they are matched like loose files; mod.ini ignorefiles or switching the mod off turns it off";
                }
            }
            std::vector<fs::path> files;
            for (fs::recursive_directory_iterator it(dirFor(name), ec), endIt; !ec && it != endIt; it.increment(ec))
                if (it->is_regular_file(ec) && it->path().filename() != ".unpacked")
                    files.push_back(it->path());
            std::sort(files.begin(), files.end());
            {
                std::vector<std::string> rels;
                for (const fs::path &f : files)
                    rels.push_back(f.lexically_relative(dirFor(name)).generic_string());
                mi.layout = layoutOf(rels);
            }
            std::vector<std::string> modIgnore = splitList(iniValues(dirFor(name) / "mod.ini", "ignorefiles"));
            for (const std::string &x : splitList(iniValues(dirFor(name) / "mod.ini", "ignore_files")))
                modIgnore.push_back(x);
            const size_t modIdx = snap->mods.size();
            // [sa] new objects: a Mod Loader style list (gtadat.txt / loader.txt) names the data files the mod loads
            std::map<std::string, std::string> dataList;
            bool haveDataList = false;
            if (newObjects && mi.enabled)
                for (const fs::path &f : files)
                {
                    const std::string l = lower(f.filename().string());
                    if (l == "gtadat.txt" || l == "loader.txt")
                        haveDataList |= parseDataList(f, dataList);
                }
            for (const fs::path &file : files)
            {
                const std::string leaf = file.filename().string();
                const std::string lleaf = lower(leaf);
                const std::string rel = file.lexically_relative(dirFor(name)).generic_string();
                if (leaf.empty() || leaf[0] == '.')
                    continue;
                const std::string ext = formats::extensionOf(lleaf);
                const formats::Handler *h = formats::find(ext);
                FileReport fr;
                fr.rel = rel;
                fr.ext = ext;
                fr.what = h ? h->what : "file";
                {
                    std::error_code se;
                    fr.bytes = fs::file_size(file, se);
                }
                auto addReport = [&](FileStatus st, const std::string &detail) -> size_t {
                    fr.status = st;
                    fr.detail = detail;
                    mi.entries.push_back(fr);
                    return mi.entries.size() - 1;
                };
                if (lleaf == "mod.ini" || lleaf == "mod.toml" || lleaf == "mod.json" || lleaf.rfind("readme", 0) == 0 || rel == "modloader.ini")
                    continue;
                if (!mi.preview.empty() && fs::path(mi.preview) == file) // the mod's own preview picture is not a game file
                    continue;
                if (!mi.enabled)
                {
                    addReport(FileStatus::Disabled, "mod is off");
                    continue;
                }
                if (lower(rel).rfind("save/", 0) == 0)
                    continue;
                // [sa] a PC default.dat (a modloader pack such as DBTransform ships one) lists IMG / IDE / IPL files by path like gta.dat does,
                // but the console reads DATA/DEFAULT.DAT at start with no check: a line for an archive the disc lacks (\MODELS\DBALL.IMG)
                // made the game search the disc for it forever and never leave the loading screen. Refused with a reason;
                // SA_MODS_DEFAULT_DAT=1 lets it through.
                if (lleaf == "default.dat")
                {
                    if (!sa_env::is1("SA_MODS_DEFAULT_DAT"))
                    {
                        addReport(FileStatus::Unsupported, "PC default.dat: lists archives and data files by path for the PC loader; the console reads its own at start and hangs on a missing archive. Not used (the mod's own files still load by name)");
                        snap->unmatched.push_back(name + "/" + rel + " (PC default.dat, not used)");
                        continue;
                    }
                }
                if (haveDataList && (lleaf == "gtadat.txt" || lleaf == "loader.txt")) // [sa] new objects: read, not a game file
                {
                    addReport(FileStatus::Loaded, "lists the data files this mod loads (" + std::to_string(dataList.size()) + " IDE / IPL / COLFILE / IMG lines): read by the new objects layer");
                    continue;
                }
                if (ownFile(rel, lleaf)) // scripts/ and *.lua
                {
                    addReport(FileStatus::Script, "Lua script: runs inside the game (see lua list)");
                    continue;
                }
                if (std::any_of(modIgnore.begin(), modIgnore.end(), [&](const std::string &p) { return wildcard(p, rel) || wildcard(p, leaf); }) ||
                    std::any_of(ignoreFiles.begin(), ignoreFiles.end(),
                                [&](const std::string &p) { return wildcard(p, rel) || wildcard(p, leaf) || wildcard(p, name + "/" + rel); }))
                {
                    addReport(FileStatus::Skipped, "named in an ignore list");
                    continue;
                }
                // [sa] compiled CLEO scripts run through the host CLEO layer (sa_cleo.h); SA_CLEO=0: reported as not loaded (old)
                if (const std::string ext = lower(fs::path(leaf).extension().string());
                    cleo::enabled() && (ext == ".cs" || ext == ".cs3" || ext == ".cs4" || ext == ".csa" || ext == ".csi"))
                {
                    addReport(FileStatus::Script, ext == ".csi" ? "CLEO script: started on request (cleo start)"
                                                                : "CLEO script: runs through the CLEO layer (see cleo list)");
                    continue;
                }
                // [sa] new IDs: an IMG archive the disc does not have (models/myths.img) becomes a new disc file the game loads through
                // its gta.dat IMG line; its PC-format models get console stand-ins (built after all mods are read)
                // [sa] script archives: a PC mod's data/script/script.img and data/Paths/carrec.img have the PS2 layout (VER2, same entry
                // names) and replace the disc files as they are, next to the main.scm they were compiled with (SA_MODS_SCRIPTIMG=0: ignored)
                bool scriptImg = false;
                if (ext == ".img")
                {
                    const std::string nk = IsoImage::normalizePath(rel);
                    scriptImg = (nk == "DATA/SCRIPT/SCRIPT.IMG" || nk == "DATA/PATHS/CARREC.IMG") && sa_env::defaultOn("SA_MODS_SCRIPTIMG");
                }
                // [sa] texture dictionaries inside an archive the disc does not have (a texture pack's rosa_a.img): the ones that bear a disc
                // dictionary's name, or all of them when the archive holds nothing else (or is too big for the new models below), are read
                // in place by the host drawer and the texture mods, whatever the archive's size. SA_MODS_IMGTXD=0: not looked at
                std::set<std::string> taken;
                if (ext == ".img" && !scriptImg && !imgNotes.count(rel) && sa_env::defaultOn("SA_MODS_IMGTXD"))
                {
                    const formats::Handler *txdH = formats::find(".txd");
                    std::vector<sa::imgtxd::Entry> dir;
                    IsoEntry de;
                    const std::string nk = IsoImage::normalizePath(rel);
                    if (txdH && txdH->probe && txdH->hostDrawable && !m_iso.find(nk, de) && !m_iso.find("MODELS/" + IsoImage::normalizePath(leaf), de) &&
                        sa::imgtxd::readArchiveDirectory(file, dir))
                    {
                        const bool tooBig = fr.bytes > (512ull << 20); // the limit of the new models' archive below
                        const bool onlyTxd = std::all_of(dir.begin(), dir.end(), [](const sa::imgtxd::Entry &x) { return formats::extensionOf(x.name) == ".txd"; });
                        std::error_code te;
                        const auto t = fs::last_write_time(file, te);
                        const int64_t stamp = te ? 0 : static_cast<int64_t>(t.time_since_epoch().count());
                        std::ifstream in(file, std::ios::binary);
                        size_t matched = 0, others = 0;
                        for (const sa::imgtxd::Entry &x : dir)
                        {
                            if (formats::extensionOf(x.name) != ".txd")
                                continue;
                            const auto bn = m_basenames.find(x.name);
                            const bool onDisc = m_imgByName.count(x.name) || sideOf(x.name) >= 0 || (bn != m_basenames.end() && bn->second.size() == 1);
                            if (!onDisc && !onlyTxd && !tooBig)
                                continue;
                            std::vector<uint8_t> head;
                            if (!sa::imgtxd::readRange(in, x.offset, std::min<uint64_t>(x.bytes, 64), head) || txdH->probe(head).format != formats::Format::Pc)
                                continue;
                            taken.insert(x.name);
                            ++(onDisc ? matched : others);
                            // as in the PC game's Mod Loader, a file beside the archive in the same mod wins over the archive's entry
                            if (const auto have = snap->pc.find(x.name); have != snap->pc.end() && have->second.mod == name && !have->second.length)
                                continue;
                            PcFile pf{name, nullptr, file, sa::imgtxd::dictionaryBytes(head, x.bytes), stamp, !m_imgByName.count(x.name)};
                            pf.offset = x.offset;
                            pf.length = pf.bytes;
                            if (auto o = pcOwner.find(x.name); o != pcOwner.end()) // an earlier mod's file of that name
                            {
                                FileReport &lost = snap->mods[o->second.first].entries[o->second.second];
                                lost.status = FileStatus::Overridden;
                                lost.by = name;
                                lost.detail = "replaced by " + name + " (higher priority)";
                                pcOwner.erase(o);
                            }
                            snap->pc[x.name] = std::move(pf);
                        }
                        const size_t left = dir.size() - taken.size();
                        if (!taken.empty() && (onlyTxd || tooBig || !useNewIds))
                        {
                            addReport(FileStatus::Loaded, "texture archive: " + std::to_string(matched) + " dictionaries replace the disc's textures by name, read from the archive" +
                                                              (others ? ", " + std::to_string(others) + " more hold shared textures" : "") +
                                                              (left ? "; " + std::to_string(left) + " other entries (models ...) not loaded" + (tooBig ? ": the archive is over 512 MB" : "") : ""));
                            ++mi.files;
                            continue;
                        }
                        if (!taken.empty())
                            snap->newNotes.push_back(name + "/" + rel + ": " + std::to_string(matched) + " dictionaries replace the disc's textures by name, read from the archive");
                    }
                }
                if (useNewIds && ext == ".img" && !scriptImg)
                {
                    std::string key = IsoImage::normalizePath(rel);
                    if (key.rfind("MODELS/", 0) != 0)
                        key = "MODELS/" + IsoImage::normalizePath(leaf);
                    IsoEntry de;
                    std::vector<newids::ImgItem> dir;
                    auto bytes = std::make_shared<std::vector<uint8_t>>();
                    std::error_code se;
                    const uint64_t sz = fs::file_size(file, se);
                    if (!m_iso.find(key, de) && key.size() <= 28 && !se && sz >= 8 && sz <= (512ull << 20))
                    {
                        bytes->resize(static_cast<size_t>(sz));
                        std::ifstream in(file, std::ios::binary);
                        if (in && in.read(reinterpret_cast<char *>(bytes->data()), static_cast<std::streamsize>(sz)) && newids::readImgDirectory(*bytes, dir))
                        {
                            ArchSrc a{key, name, file, {}};
                            for (const newids::ImgItem &it : dir)
                            {
                                const std::string ln = lower(it.name);
                                const std::string iext = formats::extensionOf(ln);
                                // [sa] new objects: a collision file inside the archive (Pp.col) is loaded by a COLFILE line
                                if (newObjects && iext == ".col" && it.offset > 0)
                                {
                                    const size_t cat = static_cast<size_t>(it.offset) * kSector;
                                    const size_t cn = std::min<size_t>(static_cast<size_t>(it.sectors) * kSector, bytes->size() - std::min(cat, bytes->size()));
                                    if (cn == 0 || cn > kMaxFileBytes)
                                        continue;
                                    std::vector<uint8_t> raw(bytes->begin() + static_cast<std::ptrdiff_t>(cat), bytes->begin() + static_cast<std::ptrdiff_t>(cat + cn));
                                    auto colOut = std::make_shared<std::vector<uint8_t>>();
                                    conv::ColScan cs;
                                    std::string cerr;
                                    if (sa_env::off("SA_MODS_COL"))
                                        *colOut = std::move(raw);
                                    else if (!conv::convertCol(raw, *colOut, cs, cerr))
                                    {
                                        snap->newNotes.push_back(key + "/" + it.name + ": collision file not used: " + cerr);
                                        continue;
                                    }
                                    else if (cs.col3 + cs.col4 == 0)
                                        *colOut = std::move(raw);
                                    const std::vector<std::string> big = conv::limitColEntries(*colOut, colFileMaxEntry()); // [sa] the game's COLFILE buffer
                                    for (const std::string &cn : conv::colEntryNames(*colOut))
                                        colNames.insert(lower(cn));
                                    if (!big.empty())
                                        snap->newNotes.push_back(key + "/" + it.name + ": " + std::to_string(big.size()) + " collision entries over " + std::to_string(colFileMaxEntry()) +
                                                                 " bytes left out (the game's COLFILE buffer): " + big[0] + (big.size() > 1 ? ", ..." : ""));
                                    char kb[48];
                                    std::snprintf(kb, sizeof(kb), "DATA/MAPS/MOD%03d.COL", newDataSeq++);
                                    snap->loose[kb] = File{name, file, colOut, false};
                                    newDataFiles.emplace_back("COLFILE", kb);
                                    snap->newNotes.push_back(key + "/" + it.name + " -> " + kb + ": collision, " + std::to_string(cs.coll + cs.col2 + cs.col3 + cs.col4) +
                                                             " entries (" + std::to_string(cs.col3 + cs.col4) + " converted from COL3/4), COLFILE line");
                                    continue;
                                }
                                if ((iext != ".dff" && iext != ".txd") || it.name.size() > 23 || taken.count(ln))
                                    continue;
                                const size_t at = static_cast<size_t>(it.offset) * kSector;
                                const size_t n = std::min<size_t>(static_cast<size_t>(it.sectors) * kSector, bytes->size() - std::min(at, bytes->size()));
                                if (n == 0)
                                    continue;
                                auto part = std::make_shared<std::vector<uint8_t>>(bytes->begin() + static_cast<std::ptrdiff_t>(at),
                                                                                    bytes->begin() + static_cast<std::ptrdiff_t>(at + n));
                                a.items.push_back(NewSrc{it.name, ln, name, file, std::move(part), {}});
                            }
                            fr.target = key;
                            const size_t ri = addReport(FileStatus::Loaded, "new archive " + key + ": " + std::to_string(a.items.size()) +
                                                                                " models and texture dictionaries, loaded as part of MODELS/MODADD.IMG (control command newids lists them)");
                            mi.entries[ri].restart = true; // [sa] the new ids go into the archive directory the game reads at start
                            for (NewSrc &s : a.items)
                                s.report = {modIdx, ri};
                            newArchives.push_back(std::move(a));
                            ++mi.files;
                            continue;
                        }
                    }
                }
                // [sa] audio files with a host handler (sound mods, sa_sfxmod.h) go on to acceptLoose below
                if (h && !scriptImg && (h->kind == formats::Kind::Program || h->kind == formats::Kind::Archive ||
                          (h->kind == formats::Kind::Audio && !h->acceptLoose)))
                {
                    addReport(FileStatus::Unsupported, imgNotes.count(rel) ? imgNotes[rel] : h->unsupported);
                    snap->unmatched.push_back(name + "/" + rel + " (" + (h->kind == formats::Kind::Program ? "PC-only program, never loaded" : "archive, not unpacked") + ")");
                    continue;
                }
                if (h && h->hostFirst && h->acceptLoose && !scriptImg) // [sa] text tables (sa_textmod.h): the host merges them by key, before any disc path / cleo/ folder match
                {
                    formats::HostFile hf{name, rel, file, nullptr};
                    std::string note;
                    const bool ok = h->acceptLoose(hf, note);
                    if (!ok)
                        snap->unmatched.push_back(name + "/" + rel + " (" + note + ")");
                    addReport(ok ? FileStatus::Loaded : FileStatus::Skipped, note);
                    mi.files += ok ? 1 : 0;
                    continue;
                }
                if (lower(rel).rfind("cleo/", 0) == 0)
                {
                    addReport(FileStatus::Unsupported, cleo::enabled() ? "CLEO folder file (PC CLEO's own data): not read here; the mod's CLEO scripts still run through the game's own CLEO layer" : "CLEO folder file: the CLEO layer is off (SA_CLEO=0)");
                    snap->unmatched.push_back(name + "/" + rel + " (CLEO data, not used)");
                    continue;
                }
                const std::string norm2 = IsoImage::normalizePath(rel);
                // 1. the disc path (data/handling.cfg), 2. a gta3.img entry name anywhere in the mod, 3. a unique disc file name
                std::string looseKey;
                bool isImg = false;
                int side = -1; // [sa] an entry of another archive (cutscene.img ...)
                IsoEntry e;
                if (m_iso.find(norm2, e) && !e.isDirectory)
                    looseKey = norm2;
                else if (m_imgByName.count(lleaf))
                    isImg = true;
                else if ((side = sideOf(lleaf)) >= 0)
                    isImg = true;
                else if (auto b = m_basenames.find(lleaf); b != m_basenames.end() && b->second.size() == 1)
                    looseKey = b->second.front();
                // [sa] new objects: a data file of a mod that no disc file or archive entry has (Fr_kl.IDE, ProjectProps.ide, a placement
                // .ipl, cc_fr.col) is served as a new disc file; the merged gta.dat gets its line (below). A mod with a gtadat.txt /
                // loader.txt list only gets the files it lists, as the PC game's Mod Loader would load them
                std::string newDataKind;
                if (newObjects && !isImg && side < 0 && looseKey.empty() && (ext == ".ide" || ext == ".ipl" || ext == ".col"))
                {
                    if (haveDataList && !dataList.count(lleaf))
                    {
                        snap->unmatched.push_back(name + "/" + rel + " (not listed in the mod's gtadat.txt / loader.txt)");
                        addReport(FileStatus::Skipped, "not listed in the mod's gtadat.txt / loader.txt: the PC game would not load it either");
                        continue;
                    }
                    char kb[48];
                    std::snprintf(kb, sizeof(kb), "DATA/MAPS/MOD%03d.%s", newDataSeq++, ext == ".ide" ? "IDE" : ext == ".ipl" ? "IPL" : "COL");
                    looseKey = kb;
                    newDataKind = ext == ".ide" ? "IDE" : ext == ".ipl" ? "IPL" : "COLFILE";
                }
                // [sa] world objects: a dictionary named after a disc model that is no dictionary of the disc (lamppost3.txd beside
                // lamppost3.dff: the map object's textures, its disc dictionary has another name) is the host drawer's when it is
                // PC-format (sa_moddraw.h); never served to the game. SA_MODDRAW_WORLD=0: unmatched, as before
                bool modelTxd = false;
                if (!isImg && looseKey.empty() && lleaf.size() > 4 && lleaf.compare(lleaf.size() - 4, 4, ".txd") == 0 &&
                    m_imgByName.count(lleaf.substr(0, lleaf.size() - 4) + ".dff"))
                {
                    modelTxd = sa_env::defaultOn("SA_MODDRAW_WORLD");
                }
                // [sa] paintjobs: sultan4.txd / sultanpaintjob4.txd of a disc car are the host drawer's too (sa_paintjobs.h)
                if (!modelTxd && !isImg && looseKey.empty() && sa::paintjobs::on())
                {
                    std::string pbase;
                    int pn = 0;
                    modelTxd = sa::paintjobs::parseName(lleaf, pbase, pn) && m_imgByName.count(pbase + ".dff");
                    if (!modelTxd && lleaf == "vehshare.txd") // the PC game's shared vehicle textures under their other name
                        modelTxd = true;
                }
                // [sa] M4: a .dff / .txd the disc does not have becomes a new archive entry (models of new ids, see docs/MODS.md)
                // EXPERIMENTAL, off by default (SA_MODS_NEWENTRIES=1, gta3.img's directory has room for 12): superseded by new IDs below
                bool isNew = false;
                // [sa] new IDs: a loose .dff / .txd of a new name, kept for MODELS/MODADD.IMG if an IDE line names it or it is a ped
                if (useNewIds && !isImg && !modelTxd && looseKey.empty() && lleaf.size() > 4 && lleaf.size() <= 23 &&
                    (lleaf.compare(lleaf.size() - 4, 4, ".dff") == 0 || lleaf.compare(lleaf.size() - 4, 4, ".txd") == 0))
                {
                    std::error_code se;
                    const uint64_t sz = fs::file_size(file, se);
                    auto data = std::make_shared<std::vector<uint8_t>>();
                    if (!se && sz > 0 && sz <= kMaxFileBytes)
                    {
                        data->resize(static_cast<size_t>(sz));
                        std::ifstream in(file, std::ios::binary);
                        if (in && in.read(reinterpret_cast<char *>(data->data()), static_cast<std::streamsize>(sz)))
                        {
                            fr.target = "MODELS/MODADD.IMG/" + lleaf;
                            const size_t ri = addReport(FileStatus::Unmatched, ext == ".txd" ? "no texture dictionary of this name on the PS2 disc, so it is not loaded (PC-only names such as effectsPC.txd, and .txd files a PC CLEO script loads itself, are not supported)"
                                                                                      : "no file or archive entry of that name on the disc, and no IDE line of a mod names it");
                            mi.entries[ri].restart = true; // [sa] new model id: the archive directory is read at start
                            newLoose.push_back(NewSrc{leaf, lleaf, name, file, std::move(data), {modIdx, ri}});
                            continue;
                        }
                    }
                }
                if (newEntries && !isImg && !modelTxd && looseKey.empty() && lleaf.size() > 4 &&
                    (lleaf.compare(lleaf.size() - 4, 4, ".dff") == 0 || lleaf.compare(lleaf.size() - 4, 4, ".txd") == 0) && lleaf.size() <= 24)
                    isNew = true;
                if (!isImg && !isNew && !modelTxd && looseKey.empty() && h && h->acceptLoose) // [sa] loose textures (sa_texmod.h)
                {
                    formats::HostFile hf{name, rel, file, nullptr};
                    std::string note;
                    if (h->acceptLoose(hf, note))
                    {
                        addReport(FileStatus::Loaded, note);
                        ++mi.files;
                        continue;
                    }
                    snap->unmatched.push_back(name + "/" + rel + " (" + note + ")");
                    addReport(FileStatus::Skipped, note);
                    continue;
                }
                if (!isImg && !isNew && !modelTxd && looseKey.empty() && h && !h->planned.empty())
                {
                    snap->unmatched.push_back(name + "/" + rel + " (planned: " + h->what + ")");
                    addReport(FileStatus::Planned, h->planned);
                    continue;
                }
                if (!isImg && !isNew && !modelTxd && looseKey.empty())
                {
                    snap->unmatched.push_back(name + "/" + rel);
                    addReport(FileStatus::Unmatched, ext == ".txd" ? "no texture dictionary of this name on the PS2 disc, so it is not loaded (PC-only names such as effectsPC.txd, and .txd files a PC CLEO script loads itself, are not supported)"
                              : h && h->kind == formats::Kind::Disc
                                  ? "no file or archive entry of that name on the disc (a model id the PS2 game does not have?)"
                                  : "matches no file of the disc");
                    continue;
                }
                const std::string imgTarget = (side >= 0 ? m_side[size_t(side)].label : std::string("gta3.img")) + "/" + lleaf;
                fr.target = isImg ? imgTarget : modelTxd ? std::string("host model drawer") : looseKey;
                const uint64_t size = fs::file_size(file, ec);
                // [sa] a retexture pack's PC texture dictionaries can be big (JeffersonRetextured: laeroads2s.txd 75 MB, jeffers4_lae.txd 121 MB,
                // uncompressed). Skipped at 64 MB, the PC models that name them were drawn with no texture (grey roads and ground). A
                // .txd / .dff may be up to 256 MB now (the mod manager's limit). SA_MODS_BIGPC=0: the old 64 MB limit for every file
                static const bool bigPc = sa_env::defaultOn("SA_MODS_BIGPC");
                const uint64_t maxBytes = bigPc && (ext == ".txd" || ext == ".dff") ? 256ull * 1024 * 1024 : kMaxFileBytes;
                if (ec || size == 0 || size > maxBytes)
                {
                    const std::string why = size > maxBytes ? "over " + std::to_string(maxBytes >> 20) + " MB" : "empty or unreadable";
                    logOut += "skip " + name + "/" + rel + " (" + why + ")\n";
                    addReport(FileStatus::Skipped, why + "; the disc's file stays");
                    continue;
                }
                // [sa] a PC .dff / .txd the host drawer already accepted (same path, size and time) is not read again: a pack of
                // hundreds of MB of models was read in full at every rescan (every mod switch). SA_MODS_PCCACHE=0: read every time
                static const bool pcCacheOn = sa_env::defaultOn("SA_MODS_PCCACHE");
                const bool pcExt = ext == ".dff" || ext == ".txd";
                std::string cachedNote;
                bool cachedPc = false;
                int64_t fileStamp = 0;
                if (pcCacheOn && pcExt && (isImg || modelTxd || !looseKey.empty()) && h && h->hostDrawable && h->acceptPc)
                {
                    std::error_code te;
                    const auto t = fs::last_write_time(file, te);
                    if (!te)
                    {
                        fileStamp = static_cast<int64_t>(t.time_since_epoch().count());
                        std::lock_guard<std::mutex> cl(pcAcceptMutex());
                        auto &cache = pcAcceptCache();
                        if (auto ci = cache.find(file.string()); ci != cache.end() && ci->second.size == size && ci->second.stamp == fileStamp)
                        {
                            cachedNote = ci->second.note;
                            cachedPc = true;
                        }
                    }
                }
                auto data = std::make_shared<std::vector<uint8_t>>(cachedPc ? 0 : static_cast<size_t>(size));
                std::ifstream in;
                if (!cachedPc)
                    in.open(file, std::ios::binary);
                if (!cachedPc && (!in || !in.read(reinterpret_cast<char *>(data->data()), static_cast<std::streamsize>(size))))
                {
                    logOut += "skip " + name + "/" + rel + " (read error, the disc file stays)\n";
                    addReport(FileStatus::Skipped, "read error");
                    continue;
                }
                // [sa] a binary IPL (`bnry`: a stream IPL of a PC map mod such as LS Property Pack's lahills_stream0.ipl) carries PC model ids
                // and no names, so it cannot be translated to the PS2 ids; laid over the disc's stream it would place other models (and
                // stalled the load). It stays out: the disc's stream stays. SA_MAPMODS_BNRY=1 serves it as it is (old behaviour)
                if (ext == ".ipl" && (isImg || side >= 0) && data->size() >= 4 && std::memcmp(data->data(), "bnry", 4) == 0 && mapmods::enabled())
                {
                    static const bool keepBnry = sa_env::is1("SA_MAPMODS_BNRY");
                    if (!keepBnry)
                    {
                        snap->unmatched.push_back(name + "/" + rel + " (binary IPL: PC model ids, not usable; the disc's stream stays)");
                        addReport(FileStatus::Skipped, "binary IPL with PC model ids (no names to translate them): left out, the disc's stream stays (SA_MAPMODS_BNRY=1 serves it)");
                        logOut += "skip " + name + "/" + rel + " (binary IPL, PC model ids)\n";
                        continue;
                    }
                }
                // [sa] loose .dff / .txd too (models/generic/vehicle.txd): a PC-format one would be served to the game
                if ((isImg || isNew || modelTxd || !looseKey.empty()) && h && h->probe) // (isImg: gta3.img or another archive)
                {
                    formats::Probe pr;
                    if (cachedPc)
                        pr.format = formats::Format::Pc;
                    else
                        pr = h->probe(*data);
                    if (pr.format == formats::Format::Pc)
                    {
                        formats::HostFile hf{name, rel, file, data};
                        std::string note = cachedNote;
                        if (cachedPc || (h->hostDrawable && h->acceptPc && h->acceptPc(hf, note)))
                        {
                            if (!cachedPc && pcCacheOn && pcExt && fileStamp != 0 && (isImg || modelTxd || !looseKey.empty()))
                            {
                                std::lock_guard<std::mutex> cl(pcAcceptMutex());
                                pcAcceptCache()[file.string()] = PcAccepted{size, fileStamp, note};
                            }
                            if (isImg || modelTxd || !looseKey.empty()) // [sa] the host model drawer (sa_moddraw.h) reads them from the snapshot
                            {
                                // the bytes are not kept: a pack holds hundreds of MB of PC models, read when first drawn
                                PcFile pf{name, nullptr, file, size, 0, !isImg}; // [sa] cutscene.img models too
                                std::error_code te;
                                const auto t = fs::last_write_time(file, te);
                                if (!te)
                                    pf.stamp = static_cast<int64_t>(t.time_since_epoch().count());
                                snap->pc[lleaf] = std::move(pf);
                            }
                            std::string logicNote; // [sa] CARLOGIC S2: a PC vehicle's logic stand-in is served as the disc entry (SA_CARLOGIC=0: not)
                            std::shared_ptr<const std::vector<uint8_t>> logicBytes;
                            if (isImg && side < 0 && ext == ".dff")
                            {
                                if (snap->logic.erase(lleaf)) // an earlier mod's stand-in of this name is replaced by this PC file
                                    snap->img.erase(lleaf);
                                const auto it = m_imgByName.find(lleaf);
                                if (sa::carlogic::enabled() && it != m_imgByName.end() && static_cast<uint32_t>(it->second) < m_origCount && !m_arch.empty())
                                {
                                    std::error_code te;
                                    const auto t = fs::last_write_time(file, te);
                                    sa::carlogic::Built lb = sa::carlogic::standInFor(
                                        file.string(), size, te ? 0 : static_cast<int64_t>(t.time_since_epoch().count()), lleaf.substr(0, lleaf.size() - 4), name,
                                        [&](std::vector<uint8_t> &d) {
                                            const ImgEntry &ie = m_img[static_cast<size_t>(it->second)];
                                            d.resize(static_cast<size_t>(ie.sectors) * kSector);
                                            return m_iso.readBytes((static_cast<uint64_t>(m_arch[0].realLba) + ie.off) * kSector, d.size(), d.data());
                                        });
                                    logicSeen.push_back(lb.info);
                                    if (lb.ok)
                                        logicBytes = lb.bytes;
                                    logicNote = (lb.ok ? "; served to the game: " : "; the disc's entry stays for the game: ") + lb.info.note;
                                }
                            }
                            const size_t pri = addReport(FileStatus::PcFormat, "PC-format " + h->what + ": loaded by the host drawer" + (note.empty() ? "" : " (" + note + ")") + logicNote);
                            if (logicBytes)
                            {
                                File lf{name, file, logicBytes, whole};
                                imgOwner[lleaf] = {modIdx, pri};
                                snap->logic[lleaf] = logicBytes;
                                snap->img[lleaf] = std::move(lf);
                            }
                            // [sa] two mods with a PC-format file of one name (two MP5 models): the later one is drawn, the earlier one was
                            // still reported as loaded and no conflict showed. Now it is OVERRIDDEN with a conflict (SA_MODS_PCCONFLICT=0: old)
                            if (sa_env::defaultOn("SA_MODS_PCCONFLICT"))
                            {
                                if (auto o = pcOwner.find(lleaf); o != pcOwner.end() && o->second.first != modIdx)
                                {
                                    FileReport &lost = snap->mods[o->second.first].entries[o->second.second];
                                    lost.status = FileStatus::Overridden;
                                    lost.by = name;
                                    lost.detail = "replaced by " + name + " (higher priority)";
                                    const std::string ctarget = "gta3.img/" + lleaf;
                                    Conflict *c = nullptr;
                                    for (Conflict &x : snap->conflicts)
                                        if (x.target == ctarget)
                                            c = &x;
                                    if (!c)
                                    {
                                        snap->conflicts.push_back({ctarget, name, {snap->mods[o->second.first].name}, "", false});
                                    }
                                    else
                                    {
                                        c->losers.push_back(c->winner);
                                        c->winner = name;
                                    }
                                }
                                pcOwner[lleaf] = {modIdx, pri};
                            }
                            ++mi.files;
                            continue;
                        }
                        snap->unmatched.push_back(name + "/" + rel + " (" + pr.note + "; not loaded" + (isNew ? ")" : ", the disc's " + lleaf + " stays)"));
                        addReport(FileStatus::PcFormat, formats::pcMessage(*h) + " (" + pr.note + "); the disc's " + lleaf + " stays");
                        continue;
                    }
                    if (pr.format == formats::Format::Invalid)
                    {
                        snap->unmatched.push_back(name + "/" + rel + " (" + pr.note + "; not loaded)");
                        addReport(FileStatus::Skipped, pr.note + "; the disc's file stays");
                        continue;
                    }
                }
                if (modelTxd) // [sa] a console-format dictionary of a model's name: no disc dictionary to replace
                {
                    snap->unmatched.push_back(name + "/" + rel);
                    addReport(FileStatus::Unmatched, "matches no file of the disc");
                    continue;
                }
                // [sa] animations are merged by name into the disc's file, COL3 / COL4 collision becomes COL2 (sa_modconv.h);
                // SA_MODS_IFP=0 / SA_MODS_IFP_MERGE=0 / SA_MODS_COL=0: served as they are (the old behaviour)
                std::string convNote;
                if (!isNew && (ext == ".ifp" || ext == ".col"))
                {
                    std::string err;
                    if (ext == ".ifp" && !sa_env::off("SA_MODS_IFP") && !sa_env::off("SA_MODS_IFP_MERGE"))
                    {
                        std::vector<uint8_t> disc;
                        IsoEntry de;
                        bool have = false;
                        if (isImg)
                        {
                            const auto it = m_imgByName.find(lleaf);
                            if (it != m_imgByName.end() && static_cast<uint32_t>(it->second) < m_origCount && !m_arch.empty())
                            {
                                const ImgEntry &ie = m_img[static_cast<size_t>(it->second)];
                                disc.resize(static_cast<size_t>(ie.sectors) * kSector);
                                have = m_iso.readBytes((static_cast<uint64_t>(m_arch[0].realLba) + ie.off) * kSector, disc.size(), disc.data());
                            }
                        }
                        else if (m_iso.find(looseKey, de) && !de.isDirectory && de.size <= kMaxFileBytes)
                        {
                            disc.resize(de.size);
                            have = m_iso.readBytes(static_cast<uint64_t>(de.lba) * kSector, de.size, disc.data());
                        }
                        conv::IfpMerge mg;
                        if (have && !conv::mergeIfp(disc, *data, mg, err))
                        {
                            snap->unmatched.push_back(name + "/" + rel + " (" + err + "; not loaded)");
                            addReport(FileStatus::Skipped, "animation file not used: " + err + "; the disc's file stays");
                            logOut += "skip " + name + "/" + rel + " (" + err + ")\n";
                            continue;
                        }
                        if (have)
                        {
                            convNote = "; " + mg.note();
                            data = std::make_shared<std::vector<uint8_t>>(std::move(mg.data));
                        }
                        logOut += "ifp " + name + "/" + rel + ": " + (have ? mg.note() : std::string("no disc copy to merge with, served as it is")) + "\n";
                    }
                    else if (ext == ".col" && !sa_env::off("SA_MODS_COL"))
                    {
                        conv::ColScan cs;
                        auto out = std::make_shared<std::vector<uint8_t>>();
                        if (!conv::convertCol(*data, *out, cs, err))
                        {
                            snap->unmatched.push_back(name + "/" + rel + " (" + err + "; not loaded)");
                            addReport(FileStatus::Skipped, "collision file not used: " + err + "; the disc's file stays");
                            continue;
                        }
                        const int converted = cs.col3 + cs.col4;
                        if (converted)
                        {
                            convNote = "; " + std::to_string(converted) + " of " + std::to_string(cs.coll + cs.col2 + converted) +
                                       " entries converted from COL" + (cs.col4 ? "3/4" : "3") + " to COL2 (shadow mesh dropped)";
                            data = std::move(out);
                        }
                        else
                            convNote = "; " + std::to_string(cs.coll + cs.col2) + " entries (" + (cs.coll ? "COLL" : "COL2") + "), as they are";
                        logOut += "col " + name + "/" + rel + convNote.substr(1) + "\n";
                        if (newDataKind == "COLFILE") // [sa] new objects: the game's file buffer holds entries up to colFileMaxEntry() bytes
                        {
                            const std::vector<std::string> big = conv::limitColEntries(*data, colFileMaxEntry());
                            for (const std::string &cn : conv::colEntryNames(*data))
                                colNames.insert(lower(cn));
                            if (!big.empty())
                            {
                                convNote += "; " + std::to_string(big.size()) + " entries over " + std::to_string(colFileMaxEntry()) + " bytes left out (the game's COLFILE buffer): ";
                                for (size_t k = 0; k < big.size() && k < 6; ++k)
                                    convNote += (k ? ", " : "") + big[k];
                                if (big.size() > 6)
                                    convNote += ", ...";
                            }
                        }
                    }
                }
                File f{name, file, std::move(data), whole};
                if (side >= 0) // [sa] laid over the entry in place: it cannot grow (these archives are not moved)
                {
                    const ImgEntry &se = m_side[size_t(side)].entries[size_t(m_side[size_t(side)].byName.at(lleaf))];
                    if (sectorsOf(f.data->size()) > se.sectors)
                    {
                        const std::string why = "bigger than the " + imgTarget + " entry (" + std::to_string(se.sectors) +
                                                " sectors): only gta3.img entries can grow";
                        snap->unmatched.push_back(name + "/" + rel + " (" + why + ")");
                        addReport(FileStatus::Skipped, why);
                        continue;
                    }
                }
                // the earlier archive entry of this name (mod `owner`, report `entry`): a duplicate when it is this mod's own,
                // else overridden by this one (higher priority); true = overridden (the caller records the conflict)
                auto markLost = [&](size_t owner, size_t entry) {
                    FileReport &lost = owner == modIdx ? mi.entries[entry] : snap->mods[owner].entries[entry];
                    lost.by = name;
                    if (owner == modIdx)
                    {
                        lost.status = FileStatus::Duplicate;
                        lost.detail = "duplicate in the same mod, kept " + rel;
                        return false;
                    }
                    lost.status = FileStatus::Overridden;
                    lost.detail = "replaced by " + name + " (higher priority)";
                    return true;
                };
                const size_t ri = addReport(FileStatus::Loaded, (isImg ? "replaces the archive entry " + (side >= 0 ? imgTarget : lleaf) : isNew ? "new archive entry (experimental)" : !newDataKind.empty() ? "new disc file " + looseKey + ", loaded by a gta.dat " + newDataKind + " line" : "replaces " + looseKey) + convNote);
                if (isNew || (!isImg && side < 0))
                    mi.entries[ri].restart = true; // [sa] a new archive entry or a loose disc file: read once at start
                if (isNew)
                    snap->added[lleaf] = std::move(f);
                else if (isImg && side >= 0)
                {
                    if (auto o = imgOwner.find(imgTarget); o != imgOwner.end())
                    {
                        // [sa] same mod twice: informational only (SA_MODS_DUP=0: old Overridden + conflict)
                        if (markLost(o->second.first, o->second.second))
                            snap->conflicts.push_back({imgTarget, name, {snap->mods[o->second.first].name}, "", false});
                    }
                    imgOwner[imgTarget] = {modIdx, ri};
                    snap->side[lleaf] = std::move(f);
                }
                else if (isImg)
                {
                    if (auto o = imgOwner.find(lleaf); o != imgOwner.end())
                    {
                        if (markLost(o->second.first, o->second.second)) // [sa] same mod twice: informational only, no conflict
                        {
                        Conflict *c = nullptr;
                        for (Conflict &x : snap->conflicts)
                            if (x.target == "gta3.img/" + lleaf)
                                c = &x;
                        if (!c)
                        {
                            snap->conflicts.push_back({"gta3.img/" + lleaf, name, {}, "", false});
                            c = &snap->conflicts.back();
                            c->losers.push_back(o->second.first == modIdx ? name : snap->mods[o->second.first].name);
                        }
                        else
                            c->losers.push_back(c->winner);
                        c->winner = name;
                        }
                    }
                    imgOwner[lleaf] = {modIdx, ri};
                    snap->img[lleaf] = std::move(f);
                }
                else
                {
                    if (!newDataKind.empty())
                        newDataFiles.emplace_back(newDataKind, looseKey);
                    looseCands[looseKey].push_back(std::move(f));
                    looseSlots[looseKey].push_back({modIdx, ri});
                }
                ++mi.files;
            }
            snap->mods.push_back(mi);
        }
        sa::carlogic::publish(std::move(logicSeen));
        // [sa] declared dependencies: `requires` names another installed, enabled mod by id, folder name or title
        for (ModInfo &m : snap->mods)
            for (const std::string &need : m.needs)
            {
                const std::string n = lower(need);
                const bool found = std::any_of(snap->mods.begin(), snap->mods.end(), [&](const ModInfo &o) {
                    return &o != &m && o.enabled && (lower(o.id) == n || lower(o.name) == n || lower(o.title) == n);
                });
                if (!found)
                    m.missing.push_back(need);
            }

        // [sa] permissions: a mod with CLEO scripts may need to write the game's script globals (docs/CLEO.md); granted by
        // modmanager.ini [allow] or the mod's own mod.ini. SA_MODS_ALLOW=0: nothing is offered (mod.ini only, as before)
        for (ModInfo &m : snap->mods)
        {
            const bool scripts = std::any_of(m.entries.begin(), m.entries.end(), [](const FileReport &f) {
                return f.status == FileStatus::Script && f.detail.rfind("CLEO script", 0) == 0;
            });
            if (scripts)
                m.wants.push_back("cleo_globals");
            std::string granted = managerAllow.count(lower(m.name)) ? managerAllow[lower(m.name)] : std::string();
            for (const std::string &v : iniValues(m.dir / "mod.ini", "permissions"))
                granted += "," + lower(v);
            for (const char *p : {"cleo_globals", "cleo_any", "cleo_memory", "native_any"})
                if (granted.find(p) != std::string::npos)
                    m.allowed.push_back(p);
        }

        // [sa] new vehicles (docs/MODS_IDS.md "New vehicles"): the mods' `cars` lines with an id the disc's vehicles.ide does not
        // have. Each gets a PS2 model id (the mod's when the disc leaves it free, else the lowest free id from 612 up), a donor (the
        // disc vehicle of the same type, the one with the same handling name first) whose model is the console stand-in and whose
        // audio settings it uses, and the donor's handling name when the disc has no handling line of its own name.
        struct NewCar
        {
            int modId = -1, id = -1;
            std::string model, type, handling, mod;
            const DiscVehicle *donor = nullptr;
            bool hasModel = false; // a model file the game can load (the disc's, or a new entry of MODADD.IMG)
        };
        std::map<std::string, NewCar> newCars; // model name (lower case) -> car
        static const bool newCarsOn = sa_env::defaultOn("SA_NEWIDS_CARS");
        const int newCarsMax = sa_env::intClamped("SA_NEWIDS_CARS_MAX", newids::kMaxNewVehicles, 0, newids::kMaxNewVehicles);
        if (useNewIds && newCarsOn)
        {
            const DiscFacts &disc = discFacts(m_iso);
            std::vector<bool> taken = disc.used; // + every id a mod's IDE line uses for something else
            std::vector<std::pair<std::vector<std::string>, std::string>> lines; // cars records with new ids, mod
            for (const auto &[key, cands] : looseCands)
            {
                if (key.size() < 4 || key.compare(key.size() - 4, 4, ".IDE") != 0)
                    continue;
                for (const File &c : cands)
                    if (c.data)
                        eachRecord(*c.data, [&](const std::string &sec, const std::vector<std::string> &f) {
                            if (!isIdSection(sec))
                                return;
                            const int id = intOf(f[0]);
                            const bool discCar = std::any_of(disc.vehicles.begin(), disc.vehicles.end(), [&](const DiscVehicle &v) { return v.id == id; });
                            if (sec == "cars" && f.size() >= 11 && !discCar)
                                lines.emplace_back(f, c.mod);
                            else if (id >= 0 && id < static_cast<int>(taken.size()))
                                taken[static_cast<size_t>(id)] = true;
                        });
            }
            std::string up;
            for (const auto &[f, mod] : lines)
            {
                NewCar car;
                car.modId = intOf(f[0]);
                car.model = lower(f[1]);
                car.type = lower(f[3]);
                car.handling = f[4];
                for (char &ch : car.handling)
                    ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
                car.mod = mod;
                if (std::any_of(disc.vehicles.begin(), disc.vehicles.end(), [&](const DiscVehicle &v) { return v.model == car.model; }))
                {
                    // the archive's entry of that name belongs to the disc's id (the streaming set-up finds models by name): a
                    // second id would never get its model loaded
                    snap->newNotes.push_back("vehicle " + car.model + " (" + mod + "): id " + f[0] + " for a disc vehicle's model: not added (one id a model)");
                    continue;
                }
                for (const DiscVehicle &v : disc.vehicles)
                    if (!car.donor && v.type == car.type && v.handling == car.handling)
                        car.donor = &v;
                for (const DiscVehicle &v : disc.vehicles)
                    if (!car.donor && v.type == car.type)
                        car.donor = &v;
                if (auto it = newCars.find(car.model); it != newCars.end())
                {
                    car.id = it->second.id; // a later mod's line for the same model keeps the id
                    it->second = car;
                    continue;
                }
                if (!car.donor)
                {
                    snap->newNotes.push_back("vehicle " + car.model + " (" + mod + "): type '" + car.type + "' no disc vehicle has: not added");
                    continue;
                }
                if (static_cast<int>(newCars.size()) >= newCarsMax)
                {
                    snap->newNotes.push_back("vehicle " + car.model + " (" + mod + "): over " + std::to_string(newCarsMax) + " new vehicles: not added");
                    continue;
                }
                if (car.modId >= 0 && car.modId < static_cast<int>(taken.size()) && !taken[static_cast<size_t>(car.modId)])
                    car.id = car.modId;
                else
                    for (int i = 612; i < static_cast<int>(taken.size()); ++i)
                        if (!taken[static_cast<size_t>(i)])
                        {
                            car.id = i;
                            break;
                        }
                if (car.id < 0)
                {
                    snap->newNotes.push_back("vehicle " + car.model + " (" + mod + "): no free model id left: not added");
                    continue;
                }
                taken[static_cast<size_t>(car.id)] = true;
                newCars[car.model] = car;
            }
        }

        // [sa] shared texture dictionaries (a texture pack's `txdp` lines, sa_imgtxd.h): a parent the host reads from a mod's archive is
        // looked up by the texture mods, and its lines leave the IDE text, which would cost the game a dictionary slot per parent
        {
            std::vector<std::pair<std::string, std::string>> parents;
            const auto hostOwned = [&](const std::string &p) {
                const std::string n = p + ".txd";
                const auto f = snap->pc.find(n);
                return f != snap->pc.end() && f->second.length && !m_imgByName.count(n) && !m_basenames.count(n);
            };
            for (auto &[key, cands] : looseCands)
                if (key.size() > 4 && key.compare(key.size() - 4, 4, ".IDE") == 0)
                    for (File &c : cands)
                        if (c.data)
                            if (auto out = sa::imgtxd::takeTxdParents(*c.data, hostOwned, parents); out.size() != c.data->size())
                                c.data = std::make_shared<std::vector<uint8_t>>(std::move(out));
            for (const auto &[child, parent] : parents)
                snap->txdParents[child] = parent;
            if (!parents.empty())
                snap->newNotes.push_back("texture archives: " + std::to_string(snap->txdParents.size()) + " dictionaries share textures through the mods' own parents (txdp lines, read by the host)");
        }

        // [sa] map mods (sa_mapmods.h, docs/MODS_MAPS.md): the IDE and text IPL files of PC map mods use the PC game's model ids;
        // every id is rewritten by the model's NAME to the PS2 id (SA_MAPMODS=0: as the mods ship them, the old behaviour).
        // This runs before MODADD.IMG is built: a name the disc does not have gets a free slot when the mod ships a model the game
        // can load (new objects: SA_MAPMODS_OBJECTS=0 leaves them out), and the archive build needs those ids
        mapmods::Remapper mapRm;
        std::set<std::string> objectTxds; // lower-case texture dictionary names of the new objects
        if (mapmods::enabled())
        {
            auto isMapKey = [](const std::string &k, const char *ext) {
                return k.size() > 4 && k.compare(k.size() - 4, 4, ext) == 0 && k != "DATA/VEHICLES.IDE" && k != "DATA/PEDS.IDE";
            };
            bool any = false;
            for (const auto &[key, cands] : looseCands)
                any = any || isMapKey(key, ".IDE") || isMapKey(key, ".IPL");
            if (any)
            {
                static std::mutex baseMutex;
                static std::unique_ptr<mapmods::Remapper> base;
                static const IsoImage *baseOf = nullptr;
                mapmods::Remapper rm;
                {
                    std::lock_guard<std::mutex> lock(baseMutex);
                    if (!base || baseOf != &m_iso)
                    {
                        base = std::make_unique<mapmods::Remapper>();
                        baseOf = &m_iso;
                        std::vector<uint8_t> bytes;
                        for (const auto &[path, e] : m_iso.entries())
                            if (isMapKey(path, ".IDE") && !e.isDirectory && e.size <= kMaxFileBytes)
                            {
                                bytes.resize(e.size);
                                if (m_iso.readBytes(static_cast<uint64_t>(e.lba) * kSector, e.size, bytes.data()))
                                    base->addDiscIde(bytes);
                            }
                    }
                    rm = *base;
                }
                for (const auto &[key, cands] : looseCands)
                    if (isMapKey(key, ".IDE"))
                        for (const File &c : cands)
                            if (c.data)
                                rm.addModIde(c.mod, *c.data);
                // new objects: a model file of the name the game can load (PC or PS2 format, not a ped), and its dictionary on the
                // disc or among the mods' files
                std::set<std::string> dffOk, txdHave;
                if (newObjects)
                {
                    const formats::Handler *dh = formats::find(".dff");
                    auto consider = [&](const NewSrc &s) {
                        const std::string &l = s.lname;
                        if (l.size() < 5 || !s.data)
                            return;
                        const std::string b = l.substr(0, l.size() - 4);
                        if (l.compare(l.size() - 4, 4, ".dff") == 0)
                        {
                            const formats::Probe pr = dh && dh->probe ? dh->probe(*s.data) : formats::Probe{};
                            if (pr.format != formats::Format::Invalid && !newids::isSkinnedDff(*s.data))
                                dffOk.insert(b);
                        }
                        else
                            txdHave.insert(b);
                    };
                    for (const NewSrc &s : newLoose)
                        consider(s);
                    for (const ArchSrc &a : newArchives)
                        for (const NewSrc &s : a.items)
                            consider(s);
                }
                std::vector<bool> reserved = discFacts(m_iso).used; // every id of the disc's IDE files (peds and vehicles too) + the ids the new vehicles took
                reserved.resize(::gtasa::wideids::kModelSlots, false);
                for (const auto &[model, car] : newCars)
                    if (car.id >= 0 && car.id < static_cast<int>(::gtasa::wideids::kModelSlots))
                        reserved[static_cast<size_t>(car.id)] = true;
                rm.assign(static_cast<int>(::gtasa::wideids::kModelSlots),
                          newObjects ? std::function<bool(const std::string &, const std::string &)>([&](const std::string &n, const std::string &txd) {
                              if (!dffOk.count(n))
                                  return false;
                              return txdHave.count(txd) || rm.discHasTxd(txd) || m_imgByName.count(txd + ".txd") || sideOf(txd + ".txd") >= 0;
                          })
                                     : std::function<bool(const std::string &, const std::string &)>([](const std::string &, const std::string &) { return false; }), // SA_MAPMODS_OBJECTS=0: new names get no slot
                          &reserved);
                for (const mapmods::NewModel &nm : rm.newModels())
                    objectTxds.insert(nm.txd);
                size_t files = 0;
                for (auto &[key, cands] : looseCands)
                {
                    const bool ide = isMapKey(key, ".IDE"), ipl = isMapKey(key, ".IPL");
                    if (!ide && !ipl)
                        continue;
                    for (File &c : cands)
                    {
                        if (!c.data)
                            continue;
                        auto out = std::make_shared<std::vector<uint8_t>>(ide ? rm.rewriteIde(c.mod, *c.data) : rm.rewriteIpl(c.mod, *c.data));
                        if (ipl && mapmods::Remapper::iplAlignEnabled())
                        {
                            // [sa] JEFFBUILD: a mod IPL replacing a disc text IPL keeps the disc's entry order (the disc's stream IPLs point at their LODs by index)
                            const auto de = m_iso.entries().find(key);
                            if (de != m_iso.entries().end() && !de->second.isDirectory && de->second.size <= kMaxFileBytes)
                            {
                                std::vector<uint8_t> db(de->second.size);
                                size_t kept = 0, moved = 0;
                                if (m_iso.readBytes(static_cast<uint64_t>(de->second.lba) * kSector, de->second.size, db.data()))
                                {
                                    auto aligned = mapmods::Remapper::alignIplToDisc(*out, db, kept, moved);
                                    if (moved || kept)
                                    {
                                        *out = std::move(aligned);
                                        snap->newNotes.push_back("map mods: " + c.mod + ": " + key + " keeps the disc's entry order for the disc's stream IPLs' LODs (" +
                                                                 std::to_string(moved) + " entries moved, " + std::to_string(kept) + " disc-only entries kept; SA_MAPMODS_IPLALIGN=0 off)");
                                    }
                                }
                            }
                        }
                        if (*out != *c.data)
                            ++files;
                        c.data = std::move(out);
                    }
                }
                snap->newNotes.push_back("map mods: ids rewritten by model name in " + std::to_string(files) + " IDE / IPL file(s): IDE " +
                                         std::to_string(rm.ideChanged) + " of " + std::to_string(rm.ideLines) + " lines changed, " + std::to_string(rm.ideDropped) +
                                         " left out; IPL " + std::to_string(rm.iplChanged) + " of " + std::to_string(rm.iplLines) + " lines changed, " +
                                         std::to_string(rm.iplPlaceholder) + " left out");
                for (const std::string &n : rm.notes)
                    snap->newNotes.push_back("map mods: " + n);
                mapmods::setModIplInstLines(rm.iplLines); // [sa] sa_limits.cpp: ptr node pools for the mods' IPLs
                snap->placed = rm.placed; // [sa] Mod places page
                mapRm = std::move(rm);
            }
        }

        // [sa] new IDs (sa_newids.h): the archives of new models, each a new disc file plus its gta.dat IMG line
        std::vector<std::string> imgLines;
        if (useNewIds && (!newArchives.empty() || !newLoose.empty()))
        {
            auto reportAt = [&](const Slot &sl) -> FileReport & { return snap->mods[sl.first].entries[sl.second]; };
            // the names the mods' IDE lines use (a loose model is only added when something can refer to it, or it is a ped)
            std::set<std::string> ideNames;
            for (const auto &[key, cands] : looseCands)
            {
                if (key.size() < 4 || key.compare(key.size() - 4, 4, ".IDE") != 0)
                    continue;
                for (const File &c : cands)
                {
                    std::string tok;
                    for (uint8_t ch : *c.data)
                    {
                        if (std::isalnum(ch) || ch == '_')
                            tok.push_back(static_cast<char>(std::tolower(ch)));
                        else if (!tok.empty())
                            ideNames.insert(std::move(tok)), tok.clear();
                    }
                    if (!tok.empty())
                        ideNames.insert(tok);
                }
            }
            auto baseOf = [](const std::string &ln) { return ln.substr(0, ln.size() - 4); };
            {
                ArchSrc add{"MODELS/MODADD.IMG", "", {}, {}};
                std::set<std::string> chosen;
                for (int pass = 0; pass < 2; ++pass) // dff first, then the dictionaries of the chosen models
                    for (NewSrc &s : newLoose)
                    {
                        const bool dff = s.lname.compare(s.lname.size() - 4, 4, ".dff") == 0;
                        if (dff != (pass == 0))
                            continue;
                        const std::string base = baseOf(s.lname);
                        const bool take = ideNames.count(base) || (dff ? newids::isSkinnedDff(*s.data) : (chosen.count(base) != 0 || objectTxds.count(base) != 0));
                        FileReport &r = reportAt(s.report);
                        if (!take)
                        {
                            snap->unmatched.push_back(s.mod + "/" + r.rel);
                            continue;
                        }
                        if (dff)
                            chosen.insert(base);
                        if (add.mod.empty())
                            add.mod = s.mod;
                        else if (add.mod.find(s.mod) == std::string::npos)
                            add.mod += "+" + s.mod;
                        r.status = FileStatus::Loaded;
                        r.target = "MODELS/MODADD.IMG/" + s.lname;
                        r.detail = "new model entry in MODELS/MODADD.IMG (control command newids lists it)";
                        add.items.push_back(s);
                    }
                // Everything goes into ONE archive: the game's archive table has 8 entries and the disc uses 6 (gta3, gta_int,
                // carrec, script, cutscene, player); a third new archive would push PLAYER.IMG out. The mods' own archives are
                // folded in (a later mod's entry of the same name wins), and their IMG lines are dropped from gta.dat below.
                std::vector<NewSrc> all;
                std::unordered_map<std::string, size_t> at;
                for (ArchSrc *src : {static_cast<ArchSrc *>(nullptr), &add})
                {
                    std::vector<ArchSrc *> list;
                    if (!src)
                        for (ArchSrc &a : newArchives)
                            list.push_back(&a);
                    else
                        list.push_back(src);
                    for (ArchSrc *a : list)
                        for (NewSrc &s : a->items)
                        {
                            if (auto it = at.find(s.lname); it != at.end())
                            {
                                snap->newNotes.push_back(s.lname + ": " + s.mod + " replaces " + all[it->second].mod + "'s");
                                all[it->second] = s;
                                continue;
                            }
                            at[s.lname] = all.size();
                            all.push_back(s);
                        }
                }
                std::string mods;
                for (const ArchSrc &a : newArchives)
                    if (mods.find(a.mod) == std::string::npos)
                        mods += (mods.empty() ? "" : "+") + a.mod;
                if (!add.mod.empty())
                    mods += (mods.empty() ? "" : "+") + add.mod;
                newArchives.clear();
                if (!all.empty())
                    newArchives.push_back(ArchSrc{"MODELS/MODADD.IMG", mods, {}, std::move(all)});
            }
            // console stand-ins: a disc model of the same kind (sa_newids.h); its bytes as on the disc
            auto discEntry = [&](const std::string &ln, std::vector<uint8_t> &out) {
                const auto it = m_imgByName.find(ln);
                if (it == m_imgByName.end() || m_arch.empty() || static_cast<uint32_t>(it->second) >= m_origCount)
                    return false;
                const ImgEntry &e = m_img[static_cast<size_t>(it->second)];
                out.resize(static_cast<size_t>(e.sectors) * kSector);
                return m_iso.readBytes((static_cast<uint64_t>(m_arch[0].realLba) + e.off) * kSector, out.size(), out.data());
            };
            const char *pedDonorEnv = sa_env::nonEmpty("SA_NEWIDS_PED_DONOR");
            const std::string pedDonor = lower(pedDonorEnv ? pedDonorEnv : "male01");
            const fs::path cacheDir = m_root / ".cache" / "newids";
            int nextVirtualPed = newids::kFirstVirtualPed;
            const bool pedTxdStandIn = sa_env::is1("SA_NEWIDS_PED_TXD");
            int pedTxdSkipped = 0, txdShared = 0;
            const formats::Handler *dffH = formats::find(".dff"), *txdH = formats::find(".txd");
            // [sa] new objects: the console stand-in of a PC-format object model is a small one-atomic map object of the disc (the
            // donor) with its dictionary; the host drawer draws the PC model in its place (a world object, sa_moddraw.h)
            std::unordered_map<std::string, const mapmods::NewModel *> objByName;
            for (const mapmods::NewModel &om : mapRm.newModels())
                objByName[om.name] = &om;
            std::string objDonorDff, objDonorTxd;
            if (!objByName.empty())
            {
                std::vector<std::pair<std::string, std::string>> cands = {{"kmb_ramp", "kmb_ramp_txd"}, {"kmb_plank", "kmb_plkx"}, {"kmb_paper_code", "kmb_paperx"},
                                                                          {"newtowerdoor1", "towerdoor"}, {"od_copwindows", "copshop"}, {"tiny_rock", "rock"}};
                if (const char *ev = sa_env::nonEmpty("SA_MAPMODS_OBJECT_DONOR")) // dff[:txd] base names of a disc model
                {
                    const std::string v = lower(ev);
                    const size_t c = v.find(':');
                    cands.insert(cands.begin(), {v.substr(0, c), c == std::string::npos ? v.substr(0, c) : v.substr(c + 1)});
                }
                for (const auto &[d, t] : cands)
                {
                    std::vector<uint8_t> db, tb;
                    if (discEntry(d + ".dff", db) && discEntry(t + ".txd", tb) && newids::tagStandIn(db, 1) > 0)
                    {
                        objDonorDff = d;
                        objDonorTxd = t;
                        break;
                    }
                }
                snap->newNotes.push_back(objDonorDff.empty() ? "new objects: no usable donor model on the disc: PC objects are left out"
                                                             : "new objects: console stand-in donor " + objDonorDff + ".dff + " + objDonorTxd + ".txd");
            }
            // [sa] texture dictionary slots (3610, the disc fills 3604): a new object whose dictionary is PC format needs no console
            // dictionary of its own, the host drawer reads the PC one by the model's name (aliased below). Its IDE line names the donor's
            // dictionary instead, so the game takes no slot (and no stand-in entry) for it. SA_NEWIDS_TXD_SHARE=0 = one slot per dictionary
            std::set<std::string> txdShare;
            if (!objDonorTxd.empty() && sa_env::defaultOn("SA_NEWIDS_TXD_SHARE") && txdH && txdH->probe)
            {
                for (const ArchSrc &a : newArchives)
                    for (const NewSrc &s : a.items)
                        if (s.data && s.lname.size() > 4 && s.lname.compare(s.lname.size() - 4, 4, ".txd") == 0 && !m_imgByName.count(s.lname) &&
                            objectTxds.count(baseOf(s.lname)) && txdH->probe(*s.data).format == formats::Format::Pc)
                            txdShare.insert(baseOf(s.lname));
                if (!txdShare.empty())
                {
                    std::unordered_map<std::string, std::string> to;
                    for (const std::string &t : txdShare)
                        to[t] = objDonorTxd;
                    size_t changed = 0;
                    for (auto &[key, cands] : looseCands)
                        if (key.size() > 4 && key.compare(key.size() - 4, 4, ".IDE") == 0 && key != "DATA/VEHICLES.IDE" && key != "DATA/PEDS.IDE")
                            for (File &c : cands)
                                if (c.data)
                                    if (auto out = mapRm.substituteTxd(*c.data, to, changed); out != *c.data)
                                        c.data = std::make_shared<std::vector<uint8_t>>(std::move(out));
                    snap->newNotes.push_back("new objects: " + std::to_string(txdShare.size()) + " PC dictionaries share " + objDonorTxd + ".txd (" + std::to_string(changed) +
                                             " IDE lines): no texture dictionary slot each");
                }
            }
            for (ArchSrc &a : newArchives)
            {
                std::vector<newids::BuildItem> items;
                std::set<std::string> seen;
                std::unordered_map<std::string, std::string> donorOf; // base -> donor base (stand-in dff), for its dictionary
                std::unordered_map<std::string, size_t> modelAt;      // base -> index in snap->newModels
                std::set<std::string> skippedModels;                  // bases of models left out (their dictionaries go too)
                std::set<std::string> dffBases;                       // the models of this archive
                for (const NewSrc &s : a.items)
                    if (s.lname.compare(s.lname.size() - 4, 4, ".dff") == 0)
                        dffBases.insert(baseOf(s.lname));
                // dictionaries after models, so that a PC dictionary takes the donor its model got
                std::stable_sort(a.items.begin(), a.items.end(), [](const NewSrc &x, const NewSrc &y) {
                    const bool xd = x.lname.compare(x.lname.size() - 4, 4, ".dff") == 0, yd = y.lname.compare(y.lname.size() - 4, 4, ".dff") == 0;
                    return xd && !yd;
                });
                // the PC file for the host drawer: written next to the mods (once: kept while its size matches), listed in snap->pc
                auto cachePcFile = [&](const NewSrc &s) {
                    std::error_code ce;
                    const fs::path dir = cacheDir / lower(fs::path(a.key).filename().string());
                    fs::create_directories(dir, ce);
                    const fs::path pcPath = dir / s.lname;
                    if (fs::file_size(pcPath, ce) != s.data->size() || ce)
                    {
                        std::ofstream out(pcPath, std::ios::binary | std::ios::trunc);
                        out.write(reinterpret_cast<const char *>(s.data->data()), static_cast<std::streamsize>(s.data->size()));
                    }
                    snap->pc[s.lname] = PcFile{s.mod, nullptr, pcPath, s.data->size(), static_cast<int64_t>(newids::nameTag(s.lname)) ^ static_cast<int64_t>(s.data->size()) << 24, false};
                };
                for (const NewSrc &s : a.items)
                {
                    // [sa] new objects: a PC dictionary of a name the disc has (an object's dictionary the disc already holds): the game
                    // keeps the disc's; the host drawer reads the PC one (and sa_texmod lays its textures over the disc dictionary's)
                    if (s.lname.compare(s.lname.size() - 4, 4, ".txd") == 0 && m_imgByName.count(s.lname) && objectTxds.count(baseOf(s.lname)) && txdH && txdH->probe &&
                        txdH->probe(*s.data).format == formats::Format::Pc && seen.insert(s.lname).second)
                    {
                        cachePcFile(s);
                        snap->newNotes.push_back(a.key + "/" + s.name + ": the disc has a dictionary of that name: the game keeps it, the host drawer uses the PC one");
                        continue;
                    }
                    if (!seen.insert(s.lname).second || m_imgByName.count(s.lname))
                    {
                        snap->newNotes.push_back(a.key + "/" + s.name + ": skipped (" + (m_imgByName.count(s.lname) ? "gta3.img has that name: put it in the mod folder as a replacement" : "twice in the archive") + ")");
                        continue;
                    }
                    const bool dff = s.lname.compare(s.lname.size() - 4, 4, ".dff") == 0;
                    const std::string base = baseOf(s.lname);
                    if (!dff && skippedModels.count(base))
                    {
                        snap->newNotes.push_back(a.key + "/" + s.name + ": skipped (its model was)");
                        continue;
                    }
                    const formats::Handler *h = dff ? dffH : txdH;
                    const formats::Probe pr = h && h->probe ? h->probe(*s.data) : formats::Probe{};
                    if (pr.format == formats::Format::Invalid)
                    {
                        if (dff)
                            skippedModels.insert(base);
                        snap->newNotes.push_back(a.key + "/" + s.name + ": skipped (" + pr.note + ")");
                        continue;
                    }
                    newids::NewModel nm;
                    nm.name = base;
                    nm.archive = a.key;
                    nm.mod = s.mod;
                    nm.kind = dff ? (newids::isSkinnedDff(*s.data) ? "ped" : "vehicle/object") : "texture";
                    const auto car = dff ? newCars.find(base) : newCars.end(); // [sa] new vehicles
                    if (car != newCars.end())
                    {
                        nm.kind = "vehicle";
                        nm.ideId = car->second.id;
                        nm.pcId = car->second.modId;
                        nm.donorId = car->second.donor->id;
                        nm.donor = car->second.donor->model;
                    }
                    if (const auto ob = dff && car == newCars.end() && nm.kind != "ped" ? objByName.find(base) : objByName.end(); ob != objByName.end())
                    {
                        // [sa] new objects: the model of an `objs` line of a mod (the id mapmods gave it)
                        nm.kind = "object";
                        nm.ideId = ob->second->id;
                        nm.pcId = ob->second->pcId;
                        nm.hasTxd = true;
                        nm.hasCol = colNames.count(base) != 0;
                    }
                    std::shared_ptr<const std::vector<uint8_t>> served = s.data;
                    if (pr.format == formats::Format::Pc && !dff && !dffBases.count(base) && !objectTxds.count(base))
                    {
                        // a PC dictionary no new model is named after (vehshare.txd of a tuning pack): a stand-in would only make an
                        // unused slot; the IDE guard points such lines at a disc dictionary
                        snap->newNotes.push_back(a.key + "/" + s.name + ": skipped (a PC-format dictionary without a new model of its name)");
                        continue;
                    }
                    if (pr.format == formats::Format::Pc && !dff && txdShare.count(base))
                    {
                        // [sa] shared donor dictionary (see txdShare above): only the PC file for the host drawer, no archive entry
                        cachePcFile(s);
                        ++txdShared;
                        continue;
                    }
                    if (pr.format == formats::Format::Pc && !dff && !pedTxdStandIn)
                    {
                        // [sa] a special character's PC dictionary gets no console stand-in: the game gives every .txd entry of an archive
                        // a texture dictionary slot (the store has 3610, the disc fills 3604), 52 Misterix peds filled it and the pause menu
                        // froze. RequestSpecialModel finds no slot of the ped's name and takes its default dictionary; the host drawer reads
                        // the PC dictionary by name from the cache file below. SA_NEWIDS_PED_TXD=1 = a stand-in per ped (old behaviour)
                        if (const auto m = modelAt.find(base); m != modelAt.end() && snap->newModels[m->second].virtualId >= 0 && snap->newModels[m->second].kind == "ped")
                        {
                            cachePcFile(s);
                            snap->newModels[m->second].hasTxd = true;
                            ++pedTxdSkipped;
                            continue;
                        }
                    }
                    if (pr.format == formats::Format::Pc)
                    {
                        std::string donor;
                        if (dff && nm.kind == "ped")
                            donor = pedDonor;
                        else if (car != newCars.end())
                            donor = car->second.donor->model;
                        else if (nm.kind == "object")
                            donor = objDonorDff;
                        else if (!dff && objectTxds.count(base))
                            donor = objDonorTxd; // [sa] new objects: a dictionary some object's IDE line names
                        else if (!dff)
                            donor = donorOf.count(base) ? donorOf[base] : pedDonor;
                        auto bytes = std::make_shared<std::vector<uint8_t>>();
                        if (donor.empty() || !discEntry(donor + (dff ? ".dff" : ".txd"), *bytes))
                        {
                            if (dff)
                                skippedModels.insert(base);
                            snap->newNotes.push_back(a.key + "/" + s.name + ": skipped (a PC-format " + nm.kind + " model: no console stand-in for this kind yet" +
                                                     (donor.empty() ? "" : ", donor " + donor + " not on the disc") + ")");
                            continue;
                        }
                        if (dff)
                        {
                            const size_t tagged = newids::tagStandIn(*bytes, newids::nameTag(base));
                            if (tagged == 0)
                                snap->newNotes.push_back(a.key + "/" + s.name + ": stand-in " + donor + " has no NOP to tag: the drawer may draw it for " + donor + " too");
                            donorOf[base] = donor;
                        }
                        // the PC file for the host drawer: written next to the mods (the drawer reads models when first drawn)
                        cachePcFile(s);
                        snap->standIn[s.lname] = bytes;
                        served = bytes;
                        nm.pc = true;
                        nm.donor = donor;
                    }
                    if (dff)
                    {
                        if (car != newCars.end())
                            car->second.hasModel = true;
                        if (nm.kind == "ped" && !ideNames.count(base))
                            nm.virtualId = nextVirtualPed++;
                        modelAt[base] = snap->newModels.size();
                        snap->newModels.push_back(nm);
                    }
                    else if (auto m = modelAt.find(base); m != modelAt.end())
                        snap->newModels[m->second].hasTxd = true;
                    else
                        snap->newModels.push_back(nm);
                    items.push_back(newids::BuildItem{s.name, std::move(served)});
                }
                if (items.empty())
                    continue;
                auto bytes = std::make_shared<std::vector<uint8_t>>(newids::buildImg(items));
                if (bytes->size() > kMaxFileBytes * 2)
                {
                    snap->newNotes.push_back(a.key + ": not loaded (" + std::to_string(bytes->size() >> 20) + " MB, over 128 MB)");
                    continue;
                }
                snap->newNotes.push_back(a.key + " <- " + a.mod + ": " + std::to_string(items.size()) + " entries, " + std::to_string(bytes->size() >> 10) + " KB" +
                                         (txdShared ? ", " + std::to_string(txdShared) + " object dictionaries shared with the donor (no slot)" : "") +
                                         (pedTxdSkipped ? ", " + std::to_string(pedTxdSkipped) + " ped dictionaries without a stand-in (no texture dictionary slot each)" : ""));
                snap->loose[a.key] = File{a.mod, a.file.empty() ? fs::path(a.key) : a.file, std::move(bytes), false};
                std::string line = "IMG " + a.key;
                std::replace(line.begin(), line.end(), '/', '\\');
                imgLines.push_back(line);
            }
            // [sa] new objects: the host drawer looks for a model's own dictionary under the model's name; the dictionary an object's
            // IDE line names (shared by many objects) is offered under each of their names
            for (const auto &[n, om] : objByName)
                if (const auto t = snap->pc.find(om->txd + ".txd"); t != snap->pc.end() && !snap->pc.count(n + ".txd"))
                    snap->pc[n + ".txd"] = t->second;
        }

        // [sa] WEAPIDE (docs/MODS.md "Data files"): `weap` lines in a mod's other IDE files (a PC weapon pack's Weapons.ide /
        // wpanims.ide, served as a new disc file DATA/MAPS/MODnnn.IDE) would each make a NEW weapon model info: the PS2's store
        // (CModelInfo::AddWeaponModel 0x28BB40, 51 entries, no bound check) holds the disc's 50, so the second such line was
        // written past it and the boot stopped (guest JALR to 0 at 0x28BB8C). They are moved into the merge of DATA/DEFAULT.IDE,
        // where a line for a disc weapon id changes that weapon's line and a new id needs a free store entry (guards in
        // sa_mods_merge.cpp). SA_MODS_WEAPIDE=0: as shipped (the old behaviour).
        const bool weapIde = sa_env::defaultOn("SA_MODS_WEAPIDE");
        std::vector<std::string> animBlocks; // the disc's .ifp archive entries, lower case, no extension
        if (weapIde)
        {
            for (const auto &[n, i] : m_imgByName)
                if (n.size() > 4 && n.compare(n.size() - 4, 4, ".ifp") == 0)
                    animBlocks.push_back(n.substr(0, n.size() - 4));
            std::sort(animBlocks.begin(), animBlocks.end());
            struct Moved
            {
                Slot slot;
                File file;
            };
            std::vector<Moved> moved;
            for (auto &[key, cands] : looseCands)
            {
                if (key == "DATA/DEFAULT.IDE" || key.size() < 4 || key.compare(key.size() - 4, 4, ".IDE") != 0)
                    continue;
                const std::vector<Slot> &slots = looseSlots[key];
                for (size_t ci = 0; ci < cands.size() && ci < slots.size(); ++ci)
                {
                    File &c = cands[ci];
                    if (!c.data)
                        continue;
                    size_t lines = 0;
                    std::vector<uint8_t> keep, weap;
                    merge::splitWeapLines(*c.data, keep, weap, lines);
                    if (!lines)
                        continue;
                    std::fprintf(stderr, "[mods] %s (%s): %zu weap line(s) moved into the DATA/DEFAULT.IDE merge (the PS2 weapon model store has no room for a second copy of a weapon)\n",
                                 key.c_str(), c.mod.c_str(), lines);
                    snap->merges.push_back("weap " + key + " (" + c.mod + "): " + std::to_string(lines) + " weap line(s) moved into the DATA/DEFAULT.IDE merge");
                    moved.push_back(Moved{slots[ci], File{c.mod, c.path, std::make_shared<std::vector<uint8_t>>(std::move(weap)), false}});
                    c.data = std::make_shared<std::vector<uint8_t>>(std::move(keep));
                }
            }
            if (!moved.empty())
            {
                // in load order (the mod index of the report slot) among the mods' own copies of default.ide
                std::vector<Moved> all;
                auto &dc = looseCands["DATA/DEFAULT.IDE"];
                auto &ds = looseSlots["DATA/DEFAULT.IDE"];
                for (size_t i = 0; i < dc.size() && i < ds.size(); ++i)
                    all.push_back(Moved{ds[i], dc[i]});
                for (Moved &m : moved)
                    all.push_back(std::move(m));
                std::stable_sort(all.begin(), all.end(), [](const Moved &a, const Moved &b) { return a.slot.first < b.slot.first; });
                dc.clear();
                ds.clear();
                for (Moved &m : all)
                {
                    ds.push_back(m.slot);
                    dc.push_back(std::move(m.file));
                }
            }
        }

        // [sa] M3 data files: text files several mods (or one mod, partially) change are merged by key (sa_mods_merge.h);
        // other kinds and `merge=0` mods replace the whole file (the last one wins). The result is also written to
        // <mods>/.cache/merged/<disc path> for inspection.
        auto reportOf = [&](const Slot &sl) -> FileReport & { return snap->mods[sl.first].entries[sl.second]; };
        // [sa] the vehicle names the merged vehicles.ide will know (disc + every mod's copy), for the carmods guard
        std::vector<std::string> vehicleNames;
        {
            IsoEntry e;
            std::vector<uint8_t> disc;
            if (m_iso.find("DATA/VEHICLES.IDE", e) && e.size <= kMaxFileBytes)
            {
                disc.resize(e.size);
                if (m_iso.readBytes(static_cast<uint64_t>(e.lba) * kSector, e.size, disc.data()))
                    merge::vehicleNames(disc, vehicleNames);
            }
            if (auto v = looseCands.find("DATA/VEHICLES.IDE"); v != looseCands.end())
                for (const auto &c : v->second)
                    if (c.data)
                        merge::vehicleNames(*c.data, vehicleNames);
            for (const auto &[name, car] : newCars) // [sa] wide ids: new mod vehicles from custom .ide files also belong in cargrp.dat / carmods.dat
                if (car.hasModel)
                    vehicleNames.push_back(name);
        }
        merge::Context mergeCtx;
        mergeCtx.readDisc = [this](const std::string &path, std::vector<uint8_t> &out) { // [sa] data files (sa_mod_datafiles.h)
            IsoEntry e;
            if (!m_iso.find(path, e) || e.size > kMaxFileBytes)
                return false;
            out.resize(e.size);
            return m_iso.readBytes(static_cast<uint64_t>(e.lba) * kSector, e.size, out.data());
        };
        mergeCtx.vehicles = vehicleNames.empty() ? nullptr : &vehicleNames;
        if (weapIde) // [sa] WEAPIDE (sa_mods_merge.h Context): 51 = the PS2's weapon model store
        {
            mergeCtx.weaponFree = std::max(0, 51 - discFacts(m_iso).weapons);
            mergeCtx.animBlocks = animBlocks.empty() ? nullptr : &animBlocks;
        }
        if (useNewIds && newCarsOn) // [sa] new vehicles: the id / handling chosen above (refused: no loadable model, or not listed)
        {
            const DiscFacts &disc = discFacts(m_iso);
            mergeCtx.handlingNames = &disc.handlings;
            mergeCtx.newVehicle = [&newCars, &disc](std::vector<std::string> &f, std::string &why) {
                const auto it = newCars.find(lower(f[1]));
                if (it == newCars.end())
                {
                    why = "not added (newids notes says why)";
                    return false;
                }
                const NewCar &c = it->second;
                if (!c.hasModel)
                {
                    why = "no model " + c.model + ".dff the game can load (a mod file of that name, PC or PS2 format)";
                    return false;
                }
                std::string w;
                if (std::to_string(c.id) != f[0])
                {
                    w = "id " + f[0] + " -> " + std::to_string(c.id) + " (" + (c.modId >= static_cast<int>(::gtasa::wideids::kModelSlots) || c.modId < 0 ? "beyond the PS2's model slots" : "the disc uses it") + ")";
                    f[0] = std::to_string(c.id);
                }
                if (std::find(disc.handlings.begin(), disc.handlings.end(), c.handling) == disc.handlings.end())
                {
                    w += std::string(w.empty() ? "" : ", ") + "handling " + f[4] + " -> " + c.donor->handling + " (no handling line of that name on the disc)";
                    f[4] = c.donor->handling;
                }
                why = w.empty() ? "stand-in " + c.donor->model : w + ", stand-in " + c.donor->model;
                return true;
            };
        }
        for (auto &[key, cands] : looseCands)
        {
            const std::vector<Slot> &slots = looseSlots[key];
            // the files before `from` lose to a later whole replacement; the others are merged or (not mergeable) lose to the last
            auto loses = [&](size_t i, const std::string &by) {
                FileReport &r = reportOf(slots[i]);
                if (cands[i].mod == by) // [sa] a second copy inside the same mod: informational, kept = the later copy
                {
                    r.status = FileStatus::Duplicate;
                    r.by = by;
                    r.detail = "duplicate in the same mod, kept " + reportOf(slots.back()).rel;
                    return;
                }
                r.status = FileStatus::Overridden;
                r.by = by;
                r.detail = "replaced by " + by + " (higher priority)";
            };
            const merge::Kind kind = merge::kindOf(key);
            if (kind == merge::Kind::None)
            {
                if (cands.size() > 1)
                {
                    snap->merges.push_back("file " + key + ": " + std::to_string(cands.size()) + " mods, not a mergeable kind, " + cands.back().mod + " wins whole");
                    Conflict c{key, cands.back().mod, {}, "not a mergeable kind: the last mod replaces the file whole", false};
                    for (size_t i = 0; i + 1 < cands.size(); ++i)
                    {
                        loses(i, cands.back().mod);
                        if (cands[i].mod != cands.back().mod && std::find(c.losers.begin(), c.losers.end(), cands[i].mod) == c.losers.end())
                            c.losers.push_back(cands[i].mod);
                    }
                    if (!c.losers.empty()) // [sa] copies inside one mod are no conflict
                        snap->conflicts.push_back(std::move(c));
                }
                snap->loose[key] = cands.back();
                continue;
            }
            size_t first = 0;
            for (size_t i = 0; i < cands.size(); ++i)
                if (cands[i].whole && kind != merge::Kind::DataFile) // [sa] data files: always against the disc's file (a PC copy must be converted)
                    first = i;
            const bool wholeBase = cands[first].whole && kind != merge::Kind::DataFile;
            for (size_t i = 0; i < first; ++i)
                loses(i, cands[first].mod);
            std::vector<uint8_t> vanilla;
            const std::vector<uint8_t> *base = nullptr;
            if (wholeBase)
                base = cands[first].data.get();
            else
            {
                IsoEntry e;
                if (!m_iso.find(key, e) || e.size > kMaxFileBytes)
                {
                    snap->loose[key] = cands.back();
                    continue;
                }
                vanilla.resize(e.size);
                if (!m_iso.readBytes(static_cast<uint64_t>(e.lba) * kSector, e.size, vanilla.data()))
                {
                    snap->loose[key] = cands.back();
                    continue;
                }
                base = &vanilla;
            }
            std::vector<merge::Source> srcs;
            std::string who = wholeBase ? cands[first].mod + "(whole)" : std::string();
            for (size_t i = wholeBase ? first + 1 : 0; i < cands.size(); ++i)
            {
                srcs.push_back({cands[i].mod, cands[i].data.get()});
                who += (who.empty() ? "" : "+") + cands[i].mod;
            }
            mergeCtx.discPath = key; // [sa] data files (sa_mod_datafiles.h)
            merge::Result r = merge::run(kind, *base, srcs, mergeCtx);
            auto data = std::make_shared<std::vector<uint8_t>>(std::move(r.bytes));
            snap->merges.push_back("merge " + key + " (" + merge::kindName(kind) + ") <- " + who + ": changed " + std::to_string(r.changed) +
                                   ", added " + std::to_string(r.added) + ", conflicts " + std::to_string(r.conflicts) + ", misfit " + std::to_string(r.misfits));
            for (size_t i = first; i < cands.size(); ++i)
            {
                FileReport &fr = reportOf(slots[i]);
                fr.status = FileStatus::Merged;
                fr.detail = std::string("merged into ") + key + " (" + merge::kindName(kind) + "): " + std::to_string(r.changed) + " lines changed, " +
                            std::to_string(r.added) + " added" + (r.misfits ? ", " + std::to_string(r.misfits) + " misfit lines NOT applied (column count differs from the PS2 format)" : "") + (r.conflicts ? ", " + std::to_string(r.conflicts) + " conflicts (the later mod wins)" : "");
            }
            if (r.conflicts > 0)
            {
                Conflict c{key, cands.back().mod, {}, std::to_string(r.conflicts) + " lines changed by more than one mod", true};
                for (size_t i = first; i + 1 < cands.size(); ++i)
                    c.losers.push_back(cands[i].mod);
                for (const std::string &n : r.notes)
                    c.note += "; " + n;
                snap->conflicts.push_back(std::move(c));
            }
            for (const std::string &n : r.notes)
                snap->merges.push_back("  conflict " + n);
            for (const std::string &n : r.guardNotes) // [sa] PS2 guards (sa_mods_merge.h Context)
                snap->merges.push_back("  guard " + n);
            if (r.guarded)
                std::fprintf(stderr, "[mods] %s: %zu mod lines rewritten or refused for the PS2 game (mods report: 'guard')\n", key.c_str(), r.guarded);
            const fs::path dump = m_root / ".cache" / "merged" / fs::u8path(key);
            fs::create_directories(dump.parent_path(), ec);
            if (std::ofstream out(dump, std::ios::binary); out)
                out.write(reinterpret_cast<const char *>(data->data()), static_cast<std::streamsize>(data->size()));
            snap->loose[key] = File{who, cands.back().path, std::move(data), false};
        }
        // [sa] PC map mods: IPL instances of models this game does not have are dropped (guardTextIpl)
        if (sa_env::defaultOn("SA_MODS_IPL_GUARD"))
        {
            std::vector<bool> known = discFacts(m_iso).used;
            for (const auto &[key, f] : snap->loose) // the merged IDE files: disc + every mod's lines
                if (key.size() > 4 && key.compare(key.size() - 4, 4, ".IDE") == 0 && f.data)
                    eachRecord(*f.data, [&](const std::string &sec, const std::vector<std::string> &fl) {
                        const int id = isIdSection(sec) ? intOf(fl[0]) : -1;
                        if (id >= 0 && id < static_cast<int>(known.size()))
                            known[static_cast<size_t>(id)] = true;
                    });
            for (const auto &[n, c] : newCars)
                if (c.id >= 0 && c.id < static_cast<int>(known.size()))
                    known[static_cast<size_t>(c.id)] = true;
            for (auto &[key, f] : snap->loose)
            {
                if (key.size() <= 4 || key.compare(key.size() - 4, 4, ".IPL") != 0 || !f.data)
                    continue;
                int dropped = 0;
                std::vector<uint8_t> fixed = guardTextIpl(*f.data, known, dropped);
                if (dropped > 0)
                {
                    f.data = std::make_shared<std::vector<uint8_t>>(std::move(fixed));
                    snap->merges.push_back("  guard " + key + " (" + f.mod + "): " + std::to_string(dropped) + " instances of models this game does not have dropped");
                    std::fprintf(stderr, "[mods] %s: %d IPL instances of unknown models dropped\n", key.c_str(), dropped);
                }
            }
        }
        // [sa] new IDs: gta.dat names the new archive (after its own IMG lines, so the disc's archives keep their numbers); an IMG
        // line for an archive neither the disc nor the mods have (a mod archive folded into MODELS/MODADD.IMG) is dropped: the game
        // would read its "directory" from the start of the disc
        if (useNewIds && (!imgLines.empty() || !newDataFiles.empty() || snap->loose.count("DATA/GTA.DAT")))
        {
            std::vector<uint8_t> base;
            std::string who = "new models";
            if (auto it = snap->loose.find("DATA/GTA.DAT"); it != snap->loose.end())
            {
                base = *it->second.data;
                who = it->second.mod;
            }
            else if (IsoEntry e; m_iso.find("DATA/GTA.DAT", e) && e.size <= kMaxFileBytes)
            {
                base.resize(e.size);
                if (!m_iso.readBytes(static_cast<uint64_t>(e.lba) * kSector, e.size, base.data()))
                    base.clear();
            }
            if (!base.empty())
            {
                auto norm = [](std::string s) {
                    s = lower(trim(s));
                    std::replace(s.begin(), s.end(), '/', '\\');
                    std::string o;
                    for (char c : s)
                        if (!(std::isspace(static_cast<unsigned char>(c)) && !o.empty() && std::isspace(static_cast<unsigned char>(o.back()))))
                            o.push_back(std::isspace(static_cast<unsigned char>(c)) ? ' ' : c);
                    return o;
                };
                const std::string text(base.begin(), base.end());
                std::string out;
                std::set<std::string> have;
                size_t lastImgEnd = std::string::npos, lastIdeEnd = std::string::npos, lastColEnd = std::string::npos, lastIplEnd = std::string::npos;
                int dropped = 0, added = 0;
                for (size_t p = 0; p < text.size();)
                {
                    const size_t q = text.find('\n', p);
                    const size_t end = q == std::string::npos ? text.size() : q + 1;
                    const std::string raw = text.substr(p, end - p), l = norm(raw);
                    p = end;
                    if (l.rfind("img ", 0) == 0)
                    {
                        const std::string path = IsoImage::normalizePath(trim(raw.substr(raw.find_first_not_of(" \t") + 3)));
                        IsoEntry e;
                        if (!m_iso.find(path, e) && !snap->loose.count(path))
                        {
                            snap->newNotes.push_back("gta.dat: line dropped, no such archive: " + trim(raw));
                            ++dropped;
                            continue;
                        }
                        out += raw;
                        lastImgEnd = out.size();
                    }
                    else
                    {
                        // [sa] map mods: an IDE / IPL / COLFILE line of a mod's own gta.dat (a PC map mod ships one) whose file is not a disc
                        // file: the mod's copy is served as DATA/MAPS/MODnnn.* with a line of its own (added below), so this one goes
                        if (mapmods::objectsEnabled() && (l.rfind("ide ", 0) == 0 || l.rfind("ipl ", 0) == 0 || l.rfind("colfile ", 0) == 0))
                        {
                            std::string rest = trim(raw.substr(raw.find_first_not_of(" \t")));
                            rest = trim(rest.substr(rest.find_first_of(" \t") == std::string::npos ? rest.size() : rest.find_first_of(" \t")));
                            if (l.rfind("colfile ", 0) == 0)
                                rest = trim(rest.substr(rest.find_first_of(" \t") == std::string::npos ? rest.size() : rest.find_first_of(" \t")));
                            const std::string path = IsoImage::normalizePath(rest);
                            IsoEntry fe;
                            if (!path.empty() && !m_iso.find(path, fe) && !snap->loose.count(path))
                            {
                                snap->newNotes.push_back("gta.dat: line dropped, no such file on the disc (a mod's own copy is served under another name): " + trim(raw));
                                ++dropped;
                                continue;
                            }
                        }
                        out += raw;
                        if (l.rfind("ide ", 0) == 0)
                            lastIdeEnd = out.size();
                        else if (l.rfind("colfile ", 0) == 0)
                            lastColEnd = out.size();
                        else if (l.rfind("ipl ", 0) == 0)
                            lastIplEnd = out.size();
                    }
                    have.insert(l);
                }
                // [sa] new objects: the mods' own data files (their IDE before the IPLs, the COLFILE lines between)
                int dataAdded = 0;
                if (!newDataFiles.empty())
                {
                    std::string ide, col, ipl;
                    for (const auto &[kind, key] : newDataFiles)
                    {
                        std::string path = key;
                        std::replace(path.begin(), path.end(), '/', '\\');
                        (kind == "IDE" ? ide : kind == "IPL" ? ipl : col) += (kind == "COLFILE" ? "COLFILE 0 " : kind + " ") + path + "\r\n";
                        ++dataAdded;
                    }
                    auto at = [&](std::string &txt, size_t pos) {
                        if (pos == std::string::npos)
                            pos = out.size();
                        if (pos > 0 && out[pos - 1] != '\n')
                            txt = "\r\n" + txt;
                        out.insert(pos, txt);
                    };
                    const size_t colPos = lastColEnd != std::string::npos ? std::max(lastColEnd, lastIdeEnd == std::string::npos ? 0 : lastIdeEnd) : lastIdeEnd;
                    if (!ipl.empty())
                        at(ipl, lastIplEnd);
                    if (!col.empty())
                        at(col, colPos);
                    if (!ide.empty())
                        at(ide, lastIdeEnd);
                    snap->loose["DATA/GTA.DAT"] = File{who + "+new data files", fs::path("DATA/GTA.DAT"),
                                                       std::make_shared<std::vector<uint8_t>>(out.begin(), out.end()), false};
                    snap->newNotes.push_back("gta.dat: " + std::to_string(dataAdded) + " IDE / IPL / COLFILE line(s) added for the mods' own data files");
                }
                std::string add;
                for (const std::string &l : imgLines)
                    if (!have.count(norm(l)))
                    {
                        add += l + "\r\n";
                        ++added;
                    }
                if (added || dropped)
                {
                    if (lastImgEnd != std::string::npos && lastImgEnd > 0 && out[lastImgEnd - 1] != '\n')
                        add = "\r\n" + add;
                    out.insert(lastImgEnd == std::string::npos ? 0 : lastImgEnd, add);
                    snap->loose["DATA/GTA.DAT"] = File{who + "+new models", fs::path("DATA/GTA.DAT"),
                                                       std::make_shared<std::vector<uint8_t>>(out.begin(), out.end()), false};
                }
                if (added || dropped || !imgLines.empty())
                    snap->newNotes.push_back("gta.dat: " + std::to_string(added) + " IMG line(s) added, " + std::to_string(dropped) + " dropped");
            }
        }
        for (ModInfo &m : snap->mods)
        {
            m.files = 0;
            for (const FileReport &f : m.entries)
                if (f.status == FileStatus::Loaded || f.status == FileStatus::Merged || f.status == FileStatus::Script || (f.status == FileStatus::PcFormat && f.detail.find("loaded by") != std::string::npos))
                    ++m.files;
        }
        addLanguageTables(*snap);
        return snap;
    }


    void ModDisc::adopt(const std::shared_ptr<Snapshot> &snap, bool initial, std::string &summary)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        size_t truncated = 0, relocated = 0;
        // 0. [sa] M4: new archive entries. The directory has room for 12 more records before the first file's sector; they are
        // placed behind the archive like moved entries and appended to the directory the game reads at boot (header count too).
        std::vector<int> grow;
        auto refuse = [&](const std::string &mod, const std::string &target, const std::string &why) {
            for (ModInfo &m : snap->mods)
                if (m.name == mod)
                    for (FileReport &f : m.entries)
                        if (f.target == target && (f.status == FileStatus::Loaded || f.status == FileStatus::Merged))
                        {
                            f.status = FileStatus::Skipped;
                            f.detail = "not applied, the disc's file stays: " + why;
                        }
        };
        {
            uint32_t firstOff = ~0u;
            for (uint32_t i = 0; i < m_origCount; ++i)
                firstOff = std::min(firstOff, m_img[i].off);
            for (auto it = snap->added.begin(); it != snap->added.end(); ++it)
            {
                if (m_imgByName.count(it->first))
                {
                    snap->img[it->first] = it->second; // created by an earlier scan: now an ordinary replacement
                    continue;
                }
                const uint32_t sectors = sectorsOf(it->second.data->size());
                if (!initial)
                {
                    log("new entry " + it->first + " from " + it->second.mod + ": needs a restart (the game has read its archive directory)");
                    continue;
                }
                if (sectors > kMaxSizeSectors || (8ull + 32ull * (m_img.size() + 1)) > static_cast<uint64_t>(firstOff) * kSector)
                {
                    log("new entry " + it->first + " from " + it->second.mod + ": no room in the archive directory (12 records) or over 4095 sectors");
                    continue;
                }
                ImgEntry e;
                e.off = 0;
                e.sectors = 0; // grows into the extension below
                e.name = it->first;
                m_img.push_back(e);
                m_imgExt.push_back(-1);
                m_imgByOff.push_back(static_cast<int>(m_img.size()) - 1);
                m_imgByName.emplace(e.name, static_cast<int>(m_img.size()) - 1);
                snap->img[it->first] = it->second;
                log("new entry " + it->first + " <- " + it->second.mod + " (" + std::to_string(it->second.data->size()) + " bytes)");
            }
            std::sort(m_imgByOff.begin(), m_imgByOff.end(), [&](int a, int b) { return m_img[a].off < m_img[b].off; });
        }
        // 1. which entries the files outgrow (only the first scan can move them: the game has not read its directory yet)
        for (auto it = snap->img.begin(); it != snap->img.end();)
        {
            const int idx = m_imgByName[it->first];
            const uint32_t sectors = sectorsOf(it->second.data->size());
            if (sectors > kMaxSizeSectors)
            {
                log("skip " + it->first + " from " + it->second.mod + ": " + std::to_string(sectors) + " sectors, the streaming table holds up to 4095");
                refuse(it->second.mod, "gta3.img/" + it->first, "too big for the streaming table (over 4095 sectors)");
                it = snap->img.erase(it);
                continue;
            }
            if (initial && sectors > m_img[idx].sectors)
                grow.push_back(idx);
            ++it;
        }
        if (initial)
        {
            // [sa] CARS10: the window is kept even when nothing outgrows its entry now, so a mod turned on later can move there too
            // (sa_imgmove.h; SA_MODS_LIVEMOVE=0: only when an entry needs it, as before)
            m_virtual = !grow.empty() || sa::imgmove::liveMoveOn();
            if (m_virtual) // both copies get an address space of their own behind the image, so the extension exists in both
                for (size_t i = 0; i < m_arch.size(); ++i)
                    m_arch[i].lba = m_realTotal + static_cast<uint32_t>(i) * kWindow;
            m_fileBase = m_fileNext = m_realTotal + (m_virtual ? static_cast<uint32_t>(m_arch.size()) * kWindow : 0);
            for (int idx : grow)
            {
                const uint32_t sectors = sectorsOf(snap->img[m_img[idx].name].data->size());
                // [sa] CARLOGIC S2: the game streams a car's txd and the dff right behind it as ONE read (txd offset, the sizes added up).
                // A dff that moved alone was read from its old place (the disc's data). The txd moves along, right before it
                // (SA_MODS_PAIRMOVE=0: alone, as before)
                int txd = -1;
                static const bool pairMove = sa_env::defaultOn("SA_MODS_PAIRMOVE");
                if (pairMove && m_imgExt[idx] < 0 && m_img[idx].name.size() > 4 && m_img[idx].name.compare(m_img[idx].name.size() - 4, 4, ".dff") == 0)
                {
                    const std::string tn = m_img[idx].name.substr(0, m_img[idx].name.size() - 4) + ".txd";
                    if (auto t = m_imgByName.find(tn); t != m_imgByName.end() && m_imgExt[t->second] < 0 && m_img[t->second].off + m_img[t->second].sectors == m_img[idx].off &&
                                                       std::find(grow.begin(), grow.end(), t->second) == grow.end())
                        txd = t->second;
                }
                const uint32_t txdSectors = txd >= 0 ? m_img[txd].sectors : 0;
                if (m_extNext + txdSectors + sectors > std::min<uint32_t>(kWindow, m_imgSectors + kExtBudget))
                    continue; // no room: stays in place (cut)
                if (txd >= 0)
                {
                    m_ext.push_back(Ext{m_extNext, txdSectors, txd});
                    m_imgExt[txd] = static_cast<int>(m_ext.size()) - 1;
                    m_extNext += txdSectors;
                }
                m_ext.push_back(Ext{m_extNext, sectors, idx});
                m_imgExt[idx] = static_cast<int>(m_ext.size()) - 1;
                m_extNext += sectors;
            }
        }
        // 1a. [sa] CARS10: an entry that outgrows its place after boot (a car mod turned on in game: its CARLOGIC stand-in carries
        // the PC file's collision mesh) moves behind the archive as at boot, with the txd the game reads in the same request, and
        // the game's CStreamingInfo words are pointed there on the game thread (sa_imgmove.h). It stays cut when the game cannot
        // stream it (bigger than its streaming buffer), when there is no room left, or with SA_MODS_LIVEMOVE=0 (as before).
        std::set<int> liveMoved;
        std::map<int, std::string> liveWhy; // entry -> why it stays cut
        if (!initial && sa::imgmove::liveMoveOn())
        {
            auto placeOf = [&](int i, uint32_t &pos, uint32_t &sec) {
                pos = m_imgExt[i] >= 0 ? m_ext[m_imgExt[i]].rel : m_img[i].off;
                sec = m_imgExt[i] >= 0 ? m_ext[m_imgExt[i]].sectors : m_img[i].sectors;
            };
            auto needOf = [&](int i, uint32_t cap) { // the sectors entry i takes now: its override's, at least its place's
                const auto f = snap->img.find(m_img[i].name);
                return f == snap->img.end() ? cap : std::max(cap, sectorsOf(f->second.data->size()));
            };
            const bool canPatch = sa::imgmove::canRetarget();
            const uint32_t maxSectors = sa::imgmove::bufferSectors();
            std::vector<sa::imgmove::Move> moves;
            std::vector<std::string> names;
            for (const auto &kv : snap->img)
                names.push_back(kv.first);
            std::sort(names.begin(), names.end(), [](const std::string &a, const std::string &b) { // a model's .dff before its .txd
                const bool da = a.size() > 4 && a.compare(a.size() - 4, 4, ".dff") == 0, db = b.size() > 4 && b.compare(b.size() - 4, 4, ".dff") == 0;
                return da != db ? da : a < b;
            });
            for (const std::string &name : names)
            {
                const int idx = m_imgByName[name];
                uint32_t pos = 0, cap = 0;
                placeOf(idx, pos, cap);
                const uint32_t sectors = needOf(idx, cap);
                if (sectors <= cap || liveMoved.count(idx))
                    continue;
                // the txd right before the dff: the game streams the two as one read (CARLOGIC S2 pair move)
                int txd = -1;
                uint32_t txdPos = 0, txdCap = 0, txdSectors = 0;
                if (name.size() > 4 && name.compare(name.size() - 4, 4, ".dff") == 0)
                    if (auto t = m_imgByName.find(name.substr(0, name.size() - 4) + ".txd"); t != m_imgByName.end() && !liveMoved.count(t->second))
                    {
                        placeOf(t->second, txdPos, txdCap);
                        if (txdPos + txdCap == pos)
                            txd = t->second, txdSectors = needOf(t->second, txdCap);
                    }
                if (!m_virtual)
                    liveWhy[idx] = "no room was kept behind the archive at boot: restart to apply";
                else if (!canPatch)
                    liveWhy[idx] = "the game's streaming info cannot be updated now (no game-thread hook or streaming not up): restart to apply";
                else if (maxSectors && std::max(sectors, txdSectors) > maxSectors)
                    liveWhy[idx] = "bigger than the game's streaming buffer, " + std::to_string(maxSectors) + " sectors (sized at boot from the biggest entry): restart to apply";
                else if (m_extNext + txdSectors + sectors > std::min<uint32_t>(kWindow, m_imgSectors + kExtBudget))
                    liveWhy[idx] = "no room left behind the archive: restart to apply";
                if (liveWhy.count(idx))
                    continue;
                if (txd >= 0)
                {
                    moves.push_back({m_img[txd].name, txdCap << 20 | txdPos, txdSectors << 20 | m_extNext});
                    m_ext.push_back(Ext{m_extNext, txdSectors, txd});
                    m_imgExt[txd] = static_cast<int>(m_ext.size()) - 1;
                    m_extNext += txdSectors;
                    liveMoved.insert(txd);
                }
                moves.push_back({name, cap << 20 | pos, sectors << 20 | m_extNext});
                m_ext.push_back(Ext{m_extNext, sectors, idx});
                m_imgExt[idx] = static_cast<int>(m_ext.size()) - 1;
                m_extNext += sectors;
                liveMoved.insert(idx);
            }
            sa::imgmove::queueMoves(std::move(moves)); // applied after m_snap below (the game reads the new place only once it is served)
        }
        for (const auto &[name, f] : snap->img)
        {
            const int idx = m_imgByName[name];
            const uint32_t sectors = sectorsOf(f.data->size());
            std::string how = "in place";
            uint32_t cap = m_img[idx].sectors;
            if (m_imgExt[idx] >= 0)
            {
                cap = m_ext[m_imgExt[idx]].sectors;
                how = "moved to sector " + std::to_string(m_ext[m_imgExt[idx]].rel) + " of the archive (" +
                      (liveMoved.count(idx) ? "now: the game's streaming info follows" : "directory patched") + ")";
                if (initial || liveMoved.count(idx))
                    ++relocated;
            }
            if (sectors > cap)
            {
                const auto why = liveWhy.find(idx);
                how = "TRUNCATED to " + std::to_string(cap) + " sectors (" +
                      (initial ? "no room behind the archive" : why != liveWhy.end() ? why->second : "bigger than the entry the game knows: restart to apply") + ")";
                ++truncated;
            }
            log("img " + name + " <- " + f.mod + "/" + f.path.filename().string() + " (" + std::to_string(f.data->size()) + " bytes, " + how + ")");
        }
        // 1b. [sa] entries of the other archives, in place (sizes were checked by the scan)
        snap->sideRepl.clear();
        for (const auto &[name, f] : snap->side)
        {
            const int a = sideOf(name);
            if (a < 0)
                continue;
            const ImgEntry &e = m_side[size_t(a)].entries[size_t(m_side[size_t(a)].byName.at(name))];
            snap->sideRepl.push_back({a, e.off, e.sectors, &f});
            log(m_side[size_t(a)].label + " " + name + " <- " + f.mod + "/" + f.path.filename().string() + " (" + std::to_string(f.data->size()) + " bytes, in place)");
        }
        std::sort(snap->sideRepl.begin(), snap->sideRepl.end(), [](const Snapshot::SideRepl &x, const Snapshot::SideRepl &y) {
            return x.archive != y.archive ? x.archive < y.archive : x.off < y.off;
        });
        // 2. loose files get a virtual slot (a bigger file than the slot gets a new one)
        for (auto it = snap->loose.begin(); it != snap->loose.end();)
        {
            if (it->first == "DATA/SCRIPT/MAIN.SCM") // [sa] the PS2 loader's tables have no bounds check: refuse a script set that would overflow them
            {
                const std::vector<uint8_t> &d = *it->second.data;
                std::string why;
                auto u32at = [&](size_t o) { return o + 4 <= d.size() ? uint32_t(d[o]) | uint32_t(d[o + 1]) << 8 | uint32_t(d[o + 2]) << 16 | uint32_t(d[o + 3]) << 24 : 0xFFFFFFFFu; };
                size_t o = 0;
                int jumps = 0;
                size_t seg[4] = {0, 0, 0, 0};
                while (jumps < 4 && o + 7 <= d.size() && d[o] == 2 && d[o + 1] == 0 && d[o + 2] == 1)
                {
                    seg[jumps++] = o;
                    const uint32_t t = u32at(o + 3);
                    if (t <= o || t >= d.size())
                        break;
                    o = t;
                }
                if (jumps < 4)
                    why = "not a main.scm of the SA layout (no header jump chain)";
                else if (u32at(seg[1] + 8) > 395)
                    why = "more than 395 model names (the PS2 game's table holds 395)";
                else if (u32at(seg[2] + 8) > 200000)
                    why = "main script and variables over 200000 bytes (what the PS2 game reads)";
                else if (u32at(seg[2] + 12) > 69000)
                    why = "a mission over 69000 bytes (what the PS2 game reads)";
                else if ((u32at(seg[2] + 16) & 0xFFFFu) > 200)
                    why = "more than 200 missions (the PS2 game's table holds 200)";
                if (!why.empty() && sa_env::defaultOn("SA_MODS_SCM_LIMITS"))
                {
                    log("file " + it->first + ": refused, " + why);
                    refuse(it->second.mod, it->first, why);
                    it = snap->loose.erase(it);
                    continue;
                }
            }
            const uint32_t need = sectorsOf(it->second.data->size());
            auto cur = m_fileSlotOf.find(it->first);
            if (cur == m_fileSlotOf.end() || m_fileSlots[cur->second].sectors < need)
            {
                if (m_fileNext + need > m_fileBase + kFileBudget)
                {
                    log("file " + it->first + ": no free virtual sectors, the disc file stays");
                    refuse(it->second.mod, it->first, "no free virtual sectors left behind the image");
                    it = snap->loose.erase(it);
                    continue;
                }
                m_fileSlots.push_back(FileSlot{m_fileNext, need, it->first});
                m_fileSlotOf[it->first] = static_cast<int>(m_fileSlots.size()) - 1;
                m_fileNext += need;
            }
            log("file " + it->first + " <- " + it->second.mod + "/" + it->second.path.filename().string() + " (" +
                std::to_string(it->second.data->size()) + " bytes, slot lba " + std::to_string(m_fileSlots[m_fileSlotOf[it->first]].lba) + ")");
            ++it;
        }
        for (const std::string &u : snap->unmatched)
            log("no match, ignored: " + u);
        for (const std::string &m : snap->merges)
            log(m);
        for (const auto &kv : snap->img)
            m_touched.insert(kv.first);
        for (const std::string &n : snap->newNotes) // [sa] new IDs
            log("newids: " + n);
        if (!snap->newModels.empty() || initial)
            newids::publish(snap->newModels, snap->newNotes);
        m_snap = snap;
        ++m_gen;
        {
            // [sa] per loose file (not one string) so restartNeeded() can leave out the files the game reads again while playing
            std::map<std::string, std::string> parts;
            for (const auto &kv : snap->loose)
                parts[kv.first] = kv.second.mod + ":" + std::to_string(kv.second.data->size());
            if (initial)
                m_bootParts = parts;
            m_curParts = std::move(parts);
        }
        m_active = m_virtual || !snap->img.empty() || !snap->loose.empty() || !m_fileSlots.empty() || !snap->side.empty() || m_sideServed;
        m_sideServed = m_sideServed || !snap->side.empty(); // [sa] a rescan that drops them still has to give back the disc bytes
        summary = "mods=" + std::to_string(snap->mods.size()) + " img=" + std::to_string(snap->img.size()) +
                  (snap->side.empty() ? "" : " other_img=" + std::to_string(snap->side.size())) +
                  " loose=" + std::to_string(snap->loose.size()) + " unmatched=" + std::to_string(snap->unmatched.size()) +
                  " moved=" + std::to_string(relocated) + " truncated=" + std::to_string(truncated) +
                  (m_virtual ? " archives=moved" : "");
    }

    std::string ModDisc::rescan(bool initial)
    {
        if (m_img.empty())
            return "error gta3.img directory not found";
        std::string slog;
        const auto t0 = std::chrono::steady_clock::now();
        auto snap = scan(slog);
        const auto t1 = std::chrono::steady_clock::now();
        if (!slog.empty())
            log(slog.substr(0, slog.size() - 1));
        std::string summary;
        adopt(snap, initial, summary);
        const auto ms = [](auto a, auto b) { return static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(b - a).count()); };
        log("scan: " + summary + ", root " + m_root.string() + " [scan " + std::to_string(ms(t0, t1)) + " ms, adopt " +
            std::to_string(ms(t1, std::chrono::steady_clock::now())) + " ms]");
        return "ok " + summary;
    }

    std::string ModDisc::reload() { return rescan(false); }

    std::string ModDisc::list() const
    {
        std::shared_ptr<const Snapshot> snap;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            snap = m_snap;
        }
        if (!snap)
            return "ok none";
        std::string out = "ok root=" + m_root.string() + " reads=" + std::to_string(servedReads()) + (m_virtual ? " archives=moved" : "") + sa::imgmove::statusFields();
        for (const ModInfo &m : snap->mods)
            out += " ;; mod " + m.name + (m.enabled ? "" : " (disabled: " + m.reason + ")") + " priority=" + std::to_string(m.priority) + " files=" + std::to_string(m.files);
        for (const std::string &m : snap->merges)
            out += " ;; " + m;
        std::vector<std::string> lines;
        for (const auto &[k, f] : snap->img)
            lines.push_back("img " + k + " <- " + f.mod + " (" + std::to_string(f.data->size()) + " bytes)");
        for (const auto &[k, f] : snap->loose)
            lines.push_back("file " + k + " <- " + f.mod + " (" + std::to_string(f.data->size()) + " bytes)");
        for (const auto &[k, f] : snap->side)
            if (const int a = sideOf(k); a >= 0)
                lines.push_back(m_side[size_t(a)].label + " " + k + " <- " + f.mod + " (" + std::to_string(f.data->size()) + " bytes)");
        std::sort(lines.begin(), lines.end());
        for (const std::string &l : lines)
            out += " ;; " + l;
        for (const auto &[k, f] : snap->pc)
            out += " ;; pc " + k + " <- " + f.mod + " (" + std::to_string(f.bytes) + " bytes, PC format: drawn by the host model drawer)";
        for (const std::string &u : snap->unmatched)
            out += " ;; unmatched " + u;
        return out;
    }

    std::unordered_map<std::string, std::string> ModDisc::txdParents() const // [sa]
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_snap ? m_snap->txdParents : std::unordered_map<std::string, std::string>{};
    }

    std::unordered_map<std::string, ModDisc::PcFile> ModDisc::pcFiles() const // [sa]
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_snap ? m_snap->pc : std::unordered_map<std::string, PcFile>{};
    }

    bool ModDisc::discImgEntry(const std::string &lowerName, std::vector<uint8_t> &out, bool otherArchives) const // [sa]
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_snap) // [sa] new IDs: a new model's console stand-in is "the disc's model" the drawer maps the PC model onto
            if (auto s = m_snap->standIn.find(lowerName); s != m_snap->standIn.end())
            {
                out = *s->second;
                return true;
            }
        const auto it = m_imgByName.find(lowerName);
        if (it == m_imgByName.end() || m_arch.empty() || static_cast<uint32_t>(it->second) >= m_origCount)
        {
            const int a = otherArchives ? sideOf(lowerName) : -1; // [sa] cutscene.img ...
            if (a < 0)
                return false;
            const SideArchive &sa = m_side[size_t(a)];
            const ImgEntry &e = sa.entries[size_t(sa.byName.at(lowerName))];
            out.resize(static_cast<size_t>(e.sectors) * kSector);
            return m_iso.readBytes((static_cast<uint64_t>(sa.lba) + e.off) * kSector, out.size(), out.data());
        }
        const ImgEntry &e = m_img[static_cast<size_t>(it->second)];
        out.resize(static_cast<size_t>(e.sectors) * kSector);
        return m_iso.readBytes((static_cast<uint64_t>(m_arch[0].realLba) + e.off) * kSector, out.size(), out.data());
    }

    bool ModDisc::logicStandIn(const std::string &lowerName, std::vector<uint8_t> &out) const // [sa] CARLOGIC
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_snap)
            return false;
        const auto it = m_snap->logic.find(lowerName);
        if (it == m_snap->logic.end())
            return false;
        out = *it->second;
        return true;
    }

    std::vector<std::string> ModDisc::discImgNames(const std::string &lowerExt) const // [sa]
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        std::vector<std::string> out;
        for (uint32_t i = 0; i < m_origCount && i < m_img.size(); ++i)
        {
            const std::string &n = m_img[i].name;
            if (n.size() > lowerExt.size() && n.compare(n.size() - lowerExt.size(), lowerExt.size(), lowerExt) == 0)
                out.push_back(n);
        }
        return out;
    }

    std::vector<std::string> ModDisc::discInteriorNames(const std::string &lowerExt) const // [sa]
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        std::vector<std::string> out;
        for (const SideArchive &a : m_side)
            if (a.label == "gta_int.img")
                for (const ImgEntry &e : a.entries)
                    if (e.name.size() > lowerExt.size() && e.name.compare(e.name.size() - lowerExt.size(), lowerExt.size(), lowerExt) == 0 && !m_imgByName.count(e.name))
                        out.push_back(e.name);
        return out;
    }

    std::vector<std::string> ModDisc::discLooseFiles(const std::string &lowerExt) const // [sa]
    {
        std::vector<std::string> out;
        for (const auto &[leaf, paths] : m_basenames)
            if (leaf.size() > lowerExt.size() && leaf.compare(leaf.size() - lowerExt.size(), lowerExt.size(), lowerExt) == 0)
                out.insert(out.end(), paths.begin(), paths.end());
        std::sort(out.begin(), out.end());
        return out;
    }

    bool ModDisc::discLooseFile(const std::string &normalizedPath, std::vector<uint8_t> &out) const // [sa]
    {
        IsoEntry e;
        if (!m_iso.find(normalizedPath, e) && normalizedPath.rfind("TEXT/", 0) == 0) // [sa] a language table from the languages folder
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            auto f = m_snap ? m_snap->loose.find(normalizedPath) : decltype(m_snap->loose.end()){};
            if (!m_snap || f == m_snap->loose.end() || !f->second.data)
                return false;
            out = *f->second.data;
            return true;
        }
        if (!m_iso.find(normalizedPath, e) || e.isDirectory || e.size > (256u << 20))
            return false;
        out.resize(e.size);
        return m_iso.readBytes(static_cast<uint64_t>(e.lba) * kSector, e.size, out.data());
    }

    bool ModDisc::discLooseRange(const std::string &normalizedPath, uint64_t offset, size_t bytes, std::vector<uint8_t> &out) const // [sa]
    {
        IsoEntry e;
        if (!m_iso.find(normalizedPath, e) || e.isDirectory || offset > e.size || bytes > e.size - offset)
            return false;
        out.resize(bytes);
        return m_iso.readBytes(static_cast<uint64_t>(e.lba) * kSector + offset, bytes, out.data());
    }

    std::vector<ModDisc::ModEntry> ModDisc::enabledMods() const
    {
        std::shared_ptr<const Snapshot> snap;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            snap = m_snap;
        }
        std::vector<ModEntry> out;
        if (snap)
            for (const ModInfo &m : snap->mods)
                if (m.enabled)
                    out.push_back({m.name, m.dir});
        return out;
    }

    std::map<std::string, mapmods::Remapper::ModPlaced> ModDisc::placements() const
    {
        std::shared_ptr<const Snapshot> snap;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            snap = m_snap;
        }
        return snap ? snap->placed : std::map<std::string, mapmods::Remapper::ModPlaced>{};
    }

    std::vector<ModDisc::ModReport> ModDisc::reports() const
    {
        std::shared_ptr<const Snapshot> snap;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            snap = m_snap;
        }
        std::vector<ModReport> out = snap ? snap->mods : std::vector<ModReport>{};
        // [sa] a data file the game reads again while playing (sa_hotreload_kinds.h) is not a restart file any more
        for (ModReport &m : out)
            for (FileReport &f : m.entries)
                if (f.restart && !f.target.empty() && hotreload::isLive(f.target))
                    f.restart = false;
        return out;
    }

    std::vector<ModDisc::Conflict> ModDisc::conflicts() const
    {
        std::shared_ptr<const Snapshot> snap;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            snap = m_snap;
        }
        return snap ? snap->conflicts : std::vector<Conflict>{};
    }

    bool ModDisc::restartNeeded() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        // [sa] a file that changed since boot needs the restart unless its loader runs again while the game plays
        // (sa_hotreload_kinds.h; mods.hot_reload_world off or a failed reload: every changed file needs it, as before)
        for (const auto *a : {&m_bootParts, &m_curParts})
            for (const auto &kv : *a)
            {
                auto b = m_bootParts.find(kv.first);
                auto c = m_curParts.find(kv.first);
                const std::string bp = b == m_bootParts.end() ? std::string() : b->second;
                const std::string cp = c == m_curParts.end() ? std::string() : c->second;
                if (bp != cp && !hotreload::isLive(kv.first))
                    return true;
            }
        return false;
    }

    bool ModDisc::modNeedsRestart(const std::string &mod) const // [sa] SA_MODS_RESTART_PER_MOD=0: any mod (the old, global answer)
    {
        if (!sa_env::defaultOn("SA_MODS_RESTART_PER_MOD"))
            return restartNeeded();
        for (const ModReport &m : reports())
            if (m.name == mod)
                for (const FileReport &f : m.entries)
                    if (f.restart && (f.status == FileStatus::Loaded || f.status == FileStatus::Merged))
                        return true;
        return false;
    }

    namespace
    {
        // modmanager.ini: [enabled] name=0|1, [priority] name=N. Rewritten whole by the manager.
        struct ManagerState
        {
            std::vector<std::pair<std::string, int>> enabled, priority;
            std::vector<std::pair<std::string, std::string>> allow; // [sa] mod -> "perm,perm"
            static void put(std::vector<std::pair<std::string, int>> &v, const std::string &name, int value)
            {
                for (auto &kv : v)
                    if (lower(kv.first) == lower(name))
                    {
                        kv.second = value;
                        return;
                    }
                v.emplace_back(name, value);
            }
        };
        ManagerState readState(const fs::path &path)
        {
            ManagerState st;
            auto sec = iniSections(path);
            std::string k, v;
            for (const std::string &l : sec["enabled"])
                if (splitKv(l, k, v))
                    st.enabled.emplace_back(k, !sa_util::falsy(v) ? 1 : 0);
            for (const std::string &l : sec["priority"])
                if (splitKv(l, k, v))
                    st.priority.emplace_back(k, std::atoi(v.c_str()));
            for (const std::string &l : sec["allow"])
                if (splitKv(l, k, v))
                    st.allow.emplace_back(k, v);
            return st;
        }
        bool writeState(const fs::path &path, const ManagerState &st)
        {
            std::ofstream out(path, std::ios::trunc);
            if (!out)
                return false;
            out << modinstall::managerIniText(st.enabled, st.priority, st.allow);
            return static_cast<bool>(out);
        }
    }

    bool ModDisc::setEnabled(const std::string &mod, bool on)
    {
        const std::vector<ModReport> rep = reports();
        if (std::none_of(rep.begin(), rep.end(), [&](const ModReport &m) { return m.name == mod; }))
            return false;
        const fs::path path = m_root / "modmanager.ini";
        ManagerState st = readState(path);
        ManagerState::put(st.enabled, mod, on ? 1 : 0);
        return writeState(path, st);
    }

    bool ModDisc::setPermission(const std::string &mod, const std::string &perm, bool on)
    {
        const std::vector<ModReport> rep = reports();
        if (std::none_of(rep.begin(), rep.end(), [&](const ModReport &m) { return m.name == mod; }))
            return false;
        const fs::path path = m_root / "modmanager.ini";
        ManagerState st = readState(path);
        std::string cur;
        size_t at = st.allow.size();
        for (size_t i = 0; i < st.allow.size(); ++i)
            if (lower(st.allow[i].first) == lower(mod))
                cur = st.allow[i].second, at = i;
        std::vector<std::string> parts;
        {
            std::stringstream ss(cur);
            std::string t;
            while (std::getline(ss, t, ','))
                if (!trim(t).empty() && lower(trim(t)) != lower(perm))
                    parts.push_back(trim(t));
        }
        if (on)
            parts.push_back(perm);
        std::string joined;
        for (const std::string &t : parts)
            joined += (joined.empty() ? "" : ",") + t;
        if (at == st.allow.size())
            st.allow.emplace_back(mod, joined);
        else
            st.allow[at].second = joined;
        return writeState(path, st);
    }

    bool ModDisc::movePriority(const std::string &mod, int direction)
    {
        std::vector<ModReport> rep = reports(); // load order, lowest priority first
        rep.erase(std::remove_if(rep.begin(), rep.end(), [](const ModReport &m) { return m.priority <= 0; }), rep.end());
        const auto it = std::find_if(rep.begin(), rep.end(), [&](const ModReport &m) { return m.name == mod; });
        if (it == rep.end())
            return false;
        const long i = it - rep.begin(), j = i + (direction > 0 ? 1 : -1);
        if (j < 0 || j >= static_cast<long>(rep.size()))
            return false;
        std::swap(rep[static_cast<size_t>(i)], rep[static_cast<size_t>(j)]);
        const fs::path path = m_root / "modmanager.ini";
        ManagerState st = readState(path);
        const int step = std::max(1, 99 / static_cast<int>(std::max<size_t>(1, rep.size())));
        for (size_t k = 0; k < rep.size(); ++k)
            ManagerState::put(st.priority, rep[k].name, std::min(100, 1 + static_cast<int>(k) * step));
        return writeState(path, st);
    }

    bool ModDisc::touchedImg(const std::string &name) const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_touched.count(lower(name)) != 0;
    }

    std::string ModDisc::imgEntryAt(uint32_t sectorOffset) const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (const Ext &e : m_ext)
            if (e.rel == sectorOffset)
                return m_img[e.img].name;
        auto it = std::lower_bound(m_imgByOff.begin(), m_imgByOff.end(), sectorOffset, [&](int i, uint32_t o) { return m_img[i].off < o; });
        for (; it != m_imgByOff.end() && m_img[*it].off == sectorOffset; ++it)
            if (m_imgExt[*it] < 0)
                return m_img[*it].name;
        return {};
    }

    // Where the game finds a disc file that a mod replaced (loose file) or that moved (an archive); m_mutex held.
    bool ModDisc::target(const std::string &key, uint32_t &lba, uint32_t &size, const Snapshot &snap) const
    {
        if (m_virtual)
            for (const Archive &a : m_arch)
                if (a.key == key)
                {
                    lba = a.lba;
                    size = a.bytes;
                    return true;
                }
        auto f = snap.loose.find(key);
        auto s = m_fileSlotOf.find(key);
        if (f == snap.loose.end() || s == m_fileSlotOf.end())
            return false;
        lba = m_fileSlots[s->second].lba;
        size = static_cast<uint32_t>(f->second.data->size());
        return true;
    }

    bool ModDisc::findFile(const std::string &key, uint32_t &lsn, uint32_t &sizeBytes) const
    {
        if (!active())
            return false;
        if (m_logAll)
            std::fprintf(stderr, "[sa-mods] findFile %s\n", key.c_str());
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_snap || !target(key, lsn, sizeBytes, *m_snap))
            return false;
        if (m_logTrace)
            std::fprintf(stderr, "[sa-mods] lookup %s -> lba %u, %u bytes\n", key.c_str(), lsn, sizeBytes);
        return true;
    }

    bool ModDisc::locate(const std::string &key, uint32_t &lsn, uint32_t &sizeBytes) const // [sa]
    {
        if (findFile(key, lsn, sizeBytes))
            return true;
        IsoEntry e;
        if (!m_iso.find(key, e) || e.isDirectory)
            return false;
        lsn = e.lba;
        sizeBytes = e.size;
        return true;
    }

    std::string ModDisc::looseFingerprint(const std::string &key) const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_snap)
            return {};
        const auto f = m_snap->loose.find(key);
        if (f == m_snap->loose.end() || !f->second.data)
            return {};
        uint64_t h = 1469598103934665603ull; // FNV-1a
        for (uint8_t b : *f->second.data)
            h = (h ^ b) * 1099511628211ull;
        char buf[17];
        std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(h));
        return std::string(buf, 8);
    }

    void ModDisc::patchListing(std::string_view dirPath, std::vector<IPS2DiscImage::DirEntry> &entries) const
    {
        if (!active())
            return;
        const std::string dir = IsoImage::normalizePath(dirPath);
        for (IPS2DiscImage::DirEntry &e : entries)
        {
            if (e.isDirectory)
                continue;
            findFile(dir.empty() ? e.name : dir + "/" + e.name, e.lsn, e.sizeBytes);
        }
    }

    // An entry's bytes [at, at + count) as the game gets them: the override, else the original; zero padded.
    void ModDisc::serveEntryBytes(int img, const std::vector<uint8_t> *data, uint64_t at, size_t count, uint8_t *dst) const
    {
        std::memset(dst, 0, count);
        if (data)
        {
            if (at < data->size())
                std::memcpy(dst, data->data() + at, std::min<uint64_t>(count, data->size() - at));
            return;
        }
        const uint64_t size = static_cast<uint64_t>(m_img[img].sectors) * kSector;
        if (at < size)
            m_iso.readBytes(static_cast<uint64_t>(m_arch[0].realLba + m_img[img].off) * kSector + at,
                            static_cast<size_t>(std::min<uint64_t>(count, size - at)), dst);
    }

    // Bytes [relByte, + count) of an archive as the game reads them (dst: zero or the ISO's bytes at the real place).
    void ModDisc::serveArchive(const Archive &a, const Snapshot &snap, uint64_t relByte, size_t count, uint8_t *dst) const
    {
        const uint64_t end = relByte + count, imgBytes = static_cast<uint64_t>(m_imgSectors) * kSector;
        bool touched = false;
        if (a.lba != a.realLba && relByte < imgBytes) // a moved archive: the original bytes first
            m_iso.readBytes(static_cast<uint64_t>(a.realLba) * kSector + relByte, static_cast<size_t>(std::min<uint64_t>(count, imgBytes - relByte)), dst);
        // the directory: entries that moved point behind the archive
        const uint64_t dirLo = 8, dirHi = 8 + 32ull * m_img.size();
        if (m_img.size() > m_origCount && relByte < 8 && end > 4) // the header: entry count including the added entries
        {
            const uint32_t n = static_cast<uint32_t>(m_img.size());
            for (uint64_t x = std::max<uint64_t>(relByte, 4); x < std::min<uint64_t>(end, 8); ++x)
                dst[x - relByte] = static_cast<uint8_t>(n >> (8 * (x - 4)));
            touched = true;
        }
        if (relByte < dirHi && end > dirLo)
        {
            const uint64_t lo = std::max(relByte, dirLo), hi = std::min(end, dirHi);
            for (uint64_t i = (lo - dirLo) / 32; i <= (hi - 1 - dirLo) / 32; ++i)
            {
                if (m_imgExt[i] < 0)
                    continue;
                const Ext &e = m_ext[m_imgExt[i]];
                uint8_t rec[6];
                const uint16_t sz = static_cast<uint16_t>(e.sectors);
                std::memcpy(rec, &e.rel, 4);
                std::memcpy(rec + 4, &sz, 2);
                const uint64_t r0 = dirLo + 32 * i;
                uint8_t full[32] = {};
                std::memcpy(full, rec, 6);
                size_t len = 6;
                if (i >= m_origCount) // an added entry: the whole record (offset, size, 0, name)
                {
                    std::memcpy(full + 8, m_img[i].name.c_str(), std::min<size_t>(m_img[i].name.size(), 23));
                    len = 32;
                }
                for (uint64_t x = std::max(lo, r0); x < std::min(hi, r0 + len); ++x)
                    dst[x - relByte] = full[x - r0];
                touched = true;
            }
        }
        // entries replaced in place
        if (!snap.img.empty() && relByte < imgBytes)
        {
            const uint32_t relLo = static_cast<uint32_t>(relByte / kSector);
            auto it = std::upper_bound(m_imgByOff.begin(), m_imgByOff.end(), relLo, [&](uint32_t o, int i) { return o < m_img[i].off; });
            if (it != m_imgByOff.begin())
                --it; // the entry that starts at or before the read
            for (; it != m_imgByOff.end(); ++it)
            {
                const ImgEntry &e = m_img[*it];
                const uint64_t lo = static_cast<uint64_t>(e.off) * kSector, hi = lo + static_cast<uint64_t>(e.sectors) * kSector;
                if (lo >= end)
                    break;
                if (hi <= relByte || m_imgExt[*it] >= 0)
                    continue;
                auto f = snap.img.find(e.name);
                if (f == snap.img.end())
                    continue;
                const uint64_t from = std::max(relByte, lo), to = std::min(end, hi);
                serveEntryBytes(*it, f->second.data.get(), from - lo, static_cast<size_t>(to - from), dst + (from - relByte));
                touched = true;
                if (m_logTrace)
                    std::fprintf(stderr, "[sa-mods] read %s sector %llu: %s in place\n", a.key.c_str(), (unsigned long long)(relByte / kSector), e.name.c_str());
            }
        }
        // entries moved behind the archive
        for (const Ext &e : m_ext)
        {
            const uint64_t lo = static_cast<uint64_t>(e.rel) * kSector, hi = lo + static_cast<uint64_t>(e.sectors) * kSector;
            if (hi <= relByte || lo >= end)
                continue;
            auto f = snap.img.find(m_img[e.img].name);
            const uint64_t from = std::max(relByte, lo), to = std::min(end, hi);
            serveEntryBytes(e.img, f == snap.img.end() ? nullptr : f->second.data.get(), from - lo, static_cast<size_t>(to - from), dst + (from - relByte));
            touched = true;
            if (m_logTrace)
                std::fprintf(stderr, "[sa-mods] read %s sector %llu: %s moved\n", a.key.c_str(), (unsigned long long)(relByte / kSector), m_img[e.img].name.c_str());
        }
        if (touched)
            m_servedReads.fetch_add(1, std::memory_order_relaxed);
    }

    bool ModDisc::read(uint64_t offset, size_t byteCount, void *destination) const
    {
        if (!active() || byteCount == 0)
            return m_iso.readBytes(offset, byteCount, destination);
        auto *dst = static_cast<uint8_t *>(destination);
        const uint64_t end = offset + byteCount, realEnd = static_cast<uint64_t>(m_realTotal) * kSector;
        if (m_logAll)
            std::fprintf(stderr, "[sa-mods] read offset=%llu bytes=%zu (lba %llu)\n", (unsigned long long)offset, byteCount, (unsigned long long)(offset / kSector));
        bool ok = true;
        if (offset < realEnd)
        {
            const size_t realN = static_cast<size_t>(std::min<uint64_t>(byteCount, realEnd - offset));
            ok = m_iso.readBytes(offset, realN, destination);
            if (realN < byteCount)
                std::memset(dst + realN, 0, byteCount - realN);
        }
        else
            std::memset(dst, 0, byteCount); // virtual sectors the mods do not fill read as zeros
        std::lock_guard<std::mutex> lock(m_mutex);
        const std::shared_ptr<const Snapshot> snap = m_snap;
        if (!snap)
            return ok;
        bool touched = false;
        // 1. the archives (both copies): the directory, in-place entries, entries moved behind the archive
        for (const Archive &a : m_arch)
        {
            const uint64_t wLo = static_cast<uint64_t>(a.lba) * kSector, wHi = wLo + static_cast<uint64_t>(windowSectors()) * kSector;
            if (offset < wHi && end > wLo)
            {
                const uint64_t lo = std::max(offset, wLo), hi = std::min(end, wHi);
                serveArchive(a, *snap, lo - wLo, static_cast<size_t>(hi - lo), dst + (lo - offset));
            }
        }
        // 1b. [sa] entries of the other archives replaced in place (cutscene.img ...)
        if (!snap->sideRepl.empty())
            for (size_t a = 0; a < m_side.size(); ++a)
            {
                const SideArchive &sa = m_side[a];
                const uint64_t aLo = static_cast<uint64_t>(sa.lba) * kSector, aHi = aLo + sa.bytes;
                if (offset >= aHi || end <= aLo)
                    continue;
                for (const Snapshot::SideRepl &r : snap->sideRepl)
                {
                    if (r.archive != static_cast<int>(a))
                        continue;
                    const uint64_t lo = aLo + static_cast<uint64_t>(r.off) * kSector, hi = lo + static_cast<uint64_t>(r.sectors) * kSector;
                    if (hi <= offset || lo >= end)
                        continue;
                    const std::vector<uint8_t> &data = *r.file->data;
                    const uint64_t from = std::max(offset, lo), to = std::min(end, hi);
                    for (uint64_t x = from; x < to; ++x)
                        dst[x - offset] = x - lo < data.size() ? data[x - lo] : 0;
                    touched = true;
                    if (m_logTrace)
                        std::fprintf(stderr, "[sa-mods] read %s sector %llu: %s in place\n", sa.label.c_str(),
                                     (unsigned long long)((from - aLo) / kSector), r.file->path.filename().string().c_str());
                }
            }
        // 2. the ISO directories the game parses itself: records of moved / replaced files point at their virtual location
        if (!m_dirRecs.empty())
        {
            auto it = std::lower_bound(m_dirRecs.begin(), m_dirRecs.end(), offset > 64 ? offset - 64 : 0,
                                       [](const DirRec &r, uint64_t o) { return r.byteOffset < o; });
            for (; it != m_dirRecs.end() && it->byteOffset < end; ++it)
            {
                uint32_t lba, size;
                if (it->byteOffset + 18 <= offset || !target(it->key, lba, size, *snap))
                    continue;
                uint8_t rec[16]; // record bytes 2..17: location LE/BE, size LE/BE
                for (int k = 0; k < 4; ++k)
                {
                    rec[k] = static_cast<uint8_t>(lba >> (8 * k));
                    rec[4 + k] = static_cast<uint8_t>(lba >> (8 * (3 - k)));
                    rec[8 + k] = static_cast<uint8_t>(size >> (8 * k));
                    rec[12 + k] = static_cast<uint8_t>(size >> (8 * (3 - k)));
                }
                for (uint64_t x = std::max(offset, it->byteOffset + 2); x < std::min(end, it->byteOffset + 18); ++x)
                    dst[x - offset] = rec[x - it->byteOffset - 2];
                touched = true;
                if (m_logTrace)
                    std::fprintf(stderr, "[sa-mods] directory record %s -> lba %u, %u bytes\n", it->key.c_str(), lba, size);
            }
        }
        // 3. loose files in their virtual slots
        if (!m_fileSlots.empty() && end > static_cast<uint64_t>(m_fileBase) * kSector)
        {
            auto it = std::upper_bound(m_fileSlots.begin(), m_fileSlots.end(), static_cast<uint32_t>(offset / kSector),
                                       [](uint32_t l, const FileSlot &s) { return l < s.lba; });
            if (it != m_fileSlots.begin())
                --it;
            for (; it != m_fileSlots.end(); ++it)
            {
                const uint64_t lo = static_cast<uint64_t>(it->lba) * kSector, hi = lo + static_cast<uint64_t>(it->sectors) * kSector;
                if (lo >= end)
                    break;
                if (hi <= offset)
                    continue;
                const uint64_t from = std::max(offset, lo), to = std::min(end, hi);
                auto f = snap->loose.find(it->key);
                if (f != snap->loose.end())
                {
                    const std::vector<uint8_t> &data = *f->second.data;
                    for (uint64_t x = from; x < to; ++x)
                        dst[x - offset] = x - lo < data.size() ? data[x - lo] : 0;
                }
                else // no override any more: the original file's bytes
                {
                    IsoEntry e;
                    std::memset(dst + (from - offset), 0, static_cast<size_t>(to - from));
                    if (m_iso.find(it->key, e) && from - lo < e.size)
                        m_iso.readBytes(static_cast<uint64_t>(e.lba) * kSector + (from - lo),
                                        static_cast<size_t>(std::min<uint64_t>(to - from, e.size - (from - lo))), dst + (from - offset));
                }
                touched = true;
                if (m_logTrace)
                    std::fprintf(stderr, "[sa-mods] read lba=%llu file %s\n", (unsigned long long)(offset / kSector), it->key.c_str());
            }
        }
        if (touched)
            m_servedReads.fetch_add(1, std::memory_order_relaxed);
        if (!ok && m_logTrace)
            std::fprintf(stderr, "[sa-mods] read FAILED offset=%llu bytes=%zu (lba %llu)\n", (unsigned long long)offset, byteCount, (unsigned long long)(offset / kSector));
        return ok;
    }

    namespace
    {
        ModDisc *g_mods = nullptr;
    }
    ModDisc *current() { return g_mods; }

    // mods list | mods reload
    void install(ModDisc *mods)
    {
        g_mods = mods;
        if (!mods)
            return;
        sa::imgmove::install(); // [sa] CARS10: the game-thread side of entries that outgrow their place after boot
        ps2control::addCommand("mods", [](const std::string &args, ps2control::Reply reply) {
            const std::string trimmed = trim(args);
            const size_t sp = trimmed.find_first_of(" \t");
            const std::string verb = lower(trimmed.substr(0, sp));
            const std::string rest = sp == std::string::npos ? "" : trim(trimmed.substr(sp));
            if (!g_mods)
                return reply("error mods are off (SA_MODS=0)");
            if (verb == "list")
                return reply(g_mods->list());
            if (verb == "reload")
                return reply(g_mods->reload());
            if (std::string out; modmgr::command(verb, rest, out))
                return reply(out);
            reply("error usage: mods list|reload|report [mod]|conflicts|enable NAME|disable NAME|up NAME|down NAME|install PATH|drop PATH|formats|ui open|close");
        });
    }
}
