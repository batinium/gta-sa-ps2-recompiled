// See disc_files.h.
#include "core/mods/disc_files.h"

#include "core/mods/mod_status.h" // the answer per mod the launcher shows
#include "util/bytes.h"
#include "util/file_io.h"
#include "util/kv.h"
#include "util/str.h"
#include "util/u8path.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <set>
#include <utility>

namespace fs = std::filesystem;

namespace core::discfiles
{
    namespace
    {
        constexpr uint32_t kSector = gtasa::IsoImage::kSectorSize;
        constexpr size_t kRecord = 32, kNameAt = 8, kNameRoom = 24; // a .dir entry
        constexpr uint32_t kRunOut = 150;                           // empty sectors behind the last file, as a disc has
        constexpr uint64_t kLargestFile = 0x7FFFFFFFull;            // a PS2 game's file sizes are signed 32-bit numbers

        uint32_t sectorsFor(uint64_t bytes) { return static_cast<uint32_t>((bytes + kSector - 1) / kSector); }
        std::string normal(std::string_view path) { return gtasa::IsoImage::normalizePath(path); }
        std::string leafType(const std::string &leaf)
        {
            const size_t dot = leaf.rfind('.');
            return dot == std::string::npos ? std::string() : leaf.substr(dot);
        }

        // The same as far as a game can tell: packing tools fill the rest of an entry's last sector with zeroes, spaces or line ends
        bool sameContent(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b)
        {
            const size_t both = std::min(a.size(), b.size());
            const size_t differs = static_cast<size_t>(std::mismatch(a.begin(), a.begin() + static_cast<std::ptrdiff_t>(both), b.begin()).first - a.begin());
            const auto filler = [&](const std::vector<uint8_t> &v) {
                return v.size() - differs < kSector && std::all_of(v.begin() + static_cast<std::ptrdiff_t>(differs), v.end(), [](uint8_t c) { return c == 0 || c == ' ' || c == '\r' || c == '\n'; });
            };
            return (differs == a.size() && differs == b.size()) || (filler(a) && filler(b));
        }

        // read by people, or by the mod manager: no word about them ([core] also the makers' leftovers: shortcuts, notes, layered
        // pictures, so a pack is not "partly" for its OneNote files)
        bool nothingForTheGame(const std::string &lowerLeaf)
        {
            return lowerLeaf.empty() || lowerLeaf[0] == '.' || sa_util::startsWith(lowerLeaf, "readme") ||
                   sa_util::isOneOf(leafType(lowerLeaf), {"", ".txt", ".md", ".nfo", ".rtf", ".doc", ".docx", ".pdf", ".url", ".html", ".htm", ".ini", ".json", ".toml", ".jpg", ".jpeg", ".png", ".tga",
                                                        ".dds", ".bmp", ".gif", ".ico", ".db", ".log"}) ||
                   std::string_view(" .lnk .diz .bak .tmp .psd .xcf .one .onetoc2 ").find(" " + leafType(lowerLeaf) + " ") != std::string_view::npos;
        }

        // [core] A folder a mod keeps the untouched game files in ("Backup", "Backup2", "Original"): never used. Its copy of an archive
        // tells which entries of the mod's own copy are the game's (a PC mod's full archive of the PC version): those stay the disc's.
        bool inBackupFolder(const std::string &rel)
        {
            const std::vector<std::string> parts = sa_util::splitParts(sa_util::lower(rel), '/');
            for (size_t i = 0; i + 1 < parts.size(); ++i)
                if (sa_util::startsWith(parts[i], "backup") || sa_util::isOneOf(parts[i], {"original", "originals", "original files", "vanilla"}))
                    return true;
            return false;
        }

        std::string lastIniWord(const fs::path &file, const std::string &key) // the last line with that key, whatever the section
        {
            std::string out;
            for (const auto &[section, lines] : sa_util::iniSections(file))
                for (const std::string &line : lines)
                    if (std::string k, v; sa_util::splitLine(line, k, v) && sa_util::lower(k) == key)
                        out = v;
            return out;
        }
    }

    struct Overlay::Source
    {
        fs::path path;
        std::string rel; // below the mod's folder, '/' between the folders
        uint64_t size = 0;
        size_t mod = 0;
        mutable std::ifstream file;
        mutable std::mutex mutex; // the game's threads read at the same time
        mutable uint32_t failed = 0;

        bool read(uint64_t at, size_t n, void *dst) const
        {
            const std::lock_guard<std::mutex> lock(mutex);
            errno = 0;
            if (!file.is_open())
                file = sa_util::openRead(path);
            const bool open = file.is_open();
            file.clear();
            file.seekg(static_cast<std::streamoff>(at));
            file.read(static_cast<char *>(dst), static_cast<std::streamsize>(n));
            const size_t got = open ? static_cast<size_t>(file.gcount()) : 0;
            if (got == n)
                return true;
            const int why = errno;
            // the game may ask again without end: say why, the first times and then now and then
            if (++failed <= 5 || failed % 300 == 0)
            {
                std::error_code ec;
                const uint64_t now = std::filesystem::file_size(path, ec);
                std::fprintf(stderr, "[mods] read %u of %s failed: %s, wanted %zu bytes at %llu, got %zu; the file has %lld bytes (%llu at the start; %s; errno %d)\n",
                             failed, rel.c_str(), open ? "it is open" : "it cannot be opened", n, static_cast<unsigned long long>(at), got,
                             ec ? -1ll : static_cast<long long>(now), static_cast<unsigned long long>(size), ec ? ec.message().c_str() : "it is there", why);
            }
            return false;
        }
        std::vector<uint8_t> bytes(uint64_t at, uint64_t n) const // short when the file ends earlier
        {
            std::vector<uint8_t> out(static_cast<size_t>(at < size ? std::min(n, size - at) : 0));
            if (!out.empty() && !read(at, out.size(), out.data()))
                out.clear();
            return out;
        }
    };

    // what the mods want, before anything gets its place
    struct Overlay::Work
    {
        struct Pick // an entry of an archive
        {
            const Source *source = nullptr;
            uint64_t at = 0, length = 0;
            std::string name;
        };
        struct Pack
        {
            const Archive *archive = nullptr;
            std::string stem, group; // "SCRIPTS": the .img's name; the .dir's folder
            std::vector<DirRecord> records;
            std::map<std::string, size_t> byName; // lower case -> the first record of that name
            gtasa::IsoEntry image;
            std::map<std::string, Pick> picks; // lower case
        };
        std::vector<Pack> packs;
        std::vector<std::map<uint32_t, Pick>> indexed; // [core] per Rules::indexed: key -> the mod's entry
        std::map<std::string, const Source *> whole; // normalised path
    };

    std::vector<DirRecord> parseDir(const std::vector<uint8_t> &raw)
    {
        std::vector<DirRecord> out;
        for (size_t p = 0; p + kRecord <= raw.size(); p += kRecord)
        {
            const char *name = reinterpret_cast<const char *>(raw.data() + p + kNameAt);
            out.push_back({std::string(name, strnlen(name, kNameRoom)), sa_util::le32(raw.data() + p), sa_util::le32(raw.data() + p + 4)});
        }
        return out;
    }

    std::vector<std::string> modsInOrder(const fs::path &modsRoot)
    {
        std::map<std::string, std::string> on, order; // the mod manager's word, by lower-case folder name
        auto sections = sa_util::iniSections(modsRoot / "modmanager.ini");
        for (const auto &[section, into] : {std::pair<const char *, std::map<std::string, std::string> *>{"enabled", &on}, {"priority", &order}})
            for (const std::string &line : sections[section])
                if (std::string k, v; sa_util::splitLine(line, k, v))
                    (*into)[sa_util::lower(k)] = v;
        std::vector<std::pair<int, std::string>> found;
        std::error_code ec;
        for (const fs::directory_entry &d : fs::directory_iterator(modsRoot, ec))
        {
            const std::string name = sa_util::u8(d.path().filename()), key = sa_util::lower(name);
            std::error_code e2;
            if (!d.is_directory(e2) || name[0] == '.' || name == "_install")
                continue;
            const auto said = on.find(key);
            if (sa_util::falsy(said != on.end() ? said->second : lastIniWord(d.path() / "mod.ini", "enabled")))
                continue;
            const auto placed = order.find(key);
            const int priority = static_cast<int>(sa_util::wholeNumberOr(placed != order.end() ? placed->second : lastIniWord(d.path() / "mod.ini", "priority"), 50));
            if (priority > 0)
                found.emplace_back(priority, name);
        }
        std::sort(found.begin(), found.end(), [](const auto &a, const auto &b) {
            return a.first != b.first ? a.first < b.first : sa_util::lower(a.second) < sa_util::lower(b.second);
        });
        std::vector<std::string> out;
        for (auto &f : found)
            out.push_back(std::move(f.second));
        return out;
    }

    Overlay::~Overlay() = default;

    Overlay::Overlay(const gtasa::IsoImage &iso, const Rules &rules, const fs::path &modsRoot, const std::vector<Layer> &under) : m_iso(iso)
    {
        m_next = (std::max(iso.totalSectors(), iso.declaredSectors()) + 31u) & ~15u;
        std::vector<Layer> order = under; // [core] the layers, then the mods
        for (const std::string &folder : modsInOrder(modsRoot))
        {
            const fs::path root = modsRoot / sa_util::pathOf(folder);
            order.push_back({folder, lastIniWord(root / "mod.ini", "name"), root});
        }
        const size_t layers = under.size();
        Work work;
        std::map<std::string, size_t> imageOf, dirOf; // normalised path -> the archive
        for (const Archive &a : rules.archives)
        {
            gtasa::IsoEntry dir;
            Work::Pack pack;
            if (!iso.find(a.dir, dir) || !iso.find(a.img, pack.image) || dir.isDirectory || pack.image.isDirectory)
                continue;
            std::vector<uint8_t> raw(dir.size);
            if (!iso.readBytes(static_cast<uint64_t>(dir.lba) * kSector, raw.size(), raw.data()))
                continue;
            pack.archive = &a;
            const std::string path = sa_util::lower(normal(a.dir)), leaf = sa_util::leafName(path);
            pack.stem = leaf.substr(0, leaf.rfind('.'));
            pack.group = path.find('/') == std::string::npos ? std::string() : sa_util::leafName(path.substr(0, path.rfind('/')));
            pack.records = parseDir(raw);
            for (size_t i = 0; i < pack.records.size(); ++i)
                pack.byName.emplace(sa_util::lower(pack.records[i].name), i);
            ArchiveSize &size = m_archives[normal(a.dir)];
            size.entries = static_cast<uint32_t>(pack.records.size());
            size.bytes = pack.image.size;
            for (const DirRecord &r : pack.records)
                size.largest = std::max<uint64_t>(size.largest, uint64_t{r.sectors} * kSector);
            dirOf[normal(a.dir)] = imageOf[normal(a.img)] = work.packs.size();
            for (const std::string &copy : sa_util::splitParts(a.copies, '|'))
                if (!copy.empty())
                    imageOf[normal(copy)] = work.packs.size();
            work.packs.push_back(std::move(pack));
        }
        work.indexed.resize(rules.indexed.size());
        if (order.empty())
            return;

        std::map<std::string, std::vector<std::string>> byLeaf; // a file's name on the disc -> its paths
        for (const auto &[path, e] : iso.entries())
            if (!e.isDirectory)
                byLeaf[sa_util::leafName(path)].push_back(path);
        const auto isFixed = [&](const std::string &path) {
            return std::any_of(rules.fixed.begin(), rules.fixed.end(), [&](const std::string &f) { return path == f || (f.back() == '/' && sa_util::startsWith(path, f)); });
        };
        // a mod's file that is one of the disc's: by the end of its path, so folders around the game's own do not matter
        const auto discPath = [&](const std::string &rel) -> std::string {
            std::string path = normal(rel);
            for (;;)
            {
                gtasa::IsoEntry e;
                const bool alone = path.find('/') == std::string::npos;
                if (alone)
                {
                    const auto named = byLeaf.find(path);
                    return named != byLeaf.end() && named->second.size() == 1 ? named->second[0] : std::string();
                }
                if (iso.find(path, e) && !e.isDirectory)
                    return path;
                path.erase(0, path.find('/') + 1);
            }
        };
        // gives an entry or a file to a mod; the one that had it is told
        const auto taken = [&](const Source *before, const Source &now, const std::string &what) {
            ++m_mods[now.mod].files;
            m_mods[now.mod].types.insert(leafType(sa_util::lower(what)));
            if (!before || before->mod == now.mod)
                return m_mods[now.mod].files -= before != nullptr, void();
            ModUse &lost = m_mods[before->mod];
            --lost.files;
            lost.lost.push_back(what);
            lost.lostTo.push_back(m_mods[now.mod].title);
        };
        const auto takeEntry = [&](Work::Pack &pack, const Source &s, const std::string &name, uint64_t at, uint64_t length) {
            Work::Pick &p = pack.picks[sa_util::lower(name)];
            taken(p.source, s, name);
            p = {&s, at, length, name};
        };
        const auto isOther = [&](const std::string &name) {
            const std::string type = leafType(sa_util::lower(name));
            return !type.empty() && std::string_view(rules.otherSystem).find(" " + type + " ") != std::string_view::npos;
        };
        const auto discEntry = [&](const Work::Pack &pack, const DirRecord &r) {
            std::vector<uint8_t> out(size_t{r.sectors} * kSector);
            if (!iso.readBytes((uint64_t{pack.image.lba} + r.at) * kSector, out.size(), out.data()))
                out.clear();
            return out;
        };

        for (const Layer &each : order)
        {
            const size_t mod = m_mods.size();
            const std::string &folder = each.name, &title = each.title;
            const fs::path &root = each.root;
            m_mods.emplace_back();
            m_mods.back().folder = folder;
            m_mods.back().title = title.empty() ? folder : title;
            m_mods.back().layer = mod < layers;
            std::vector<fs::path> files;
            std::error_code ec;
            for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
                if (std::error_code e2; it->is_regular_file(e2))
                    files.push_back(it->path());
            std::sort(files.begin(), files.end());
            std::map<size_t, std::pair<const Source *, const Source *>> archives; // archive -> its .dir and .img in this mod
            std::map<size_t, std::pair<const Source *, const Source *>> backups;  // ... in a backup folder of it (inBackupFolder)
            for (const fs::path &file : files)
            {
                auto source = std::make_unique<Source>();
                source->path = file;
                source->rel = sa_util::u8Generic(file.lexically_relative(root));
                source->size = fs::file_size(file, ec);
                source->mod = mod;
                if (rules.convert) // [core] a script's source, compiled; a file of the game's own script loader
                {
                    const Converted c = rules.convert(folder, file, source->rel);
                    if (c.kind == Converted::Used)
                    {
                        ++m_mods[mod].files;
                        m_mods[mod].types.insert(leafType(sa_util::lower(source->rel)));
                        continue;
                    }
                    if (c.kind == Converted::Broken)
                    {
                        m_mods[mod].broken.push_back(c.error);
                        continue;
                    }
                    if (c.kind == Converted::Replaced)
                    {
                        source->path = c.path;
                        source->rel = c.rel;
                        source->size = fs::file_size(c.path, ec);
                    }
                }
                const Source &s = *source;
                const std::string leaf = sa_util::leafName(s.rel), low = sa_util::lower(leaf);
                const std::string own = each.newFiles.empty() ? std::string() : sa_util::lower(each.newFiles) + "/"; // [core] Layer::newFiles
                const bool atItsPath = !own.empty() && sa_util::startsWith(sa_util::lower(s.rel), own);
                const std::string path = atItsPath ? normal(s.rel.substr(own.size())) : discPath(s.rel);
                ModUse &use = m_mods[mod];
                const auto keep = [&] { m_sources.push_back(std::move(source)); };
                const bool backup = inBackupFolder(s.rel);
                if (backup && (dirOf.count(path) || imageOf.count(path)))
                {
                    auto &pair = backups[dirOf.count(path) ? dirOf[path] : imageOf[path]];
                    (dirOf.count(path) ? pair.first : pair.second) = &s;
                    keep();
                }
                else if (backup)
                    continue;
                else if (!path.empty() && isFixed(path))
                    use.fixed.push_back(s.rel);
                else if (const auto dir = dirOf.find(path); dir != dirOf.end())
                    archives[dir->second].first = &s, keep();
                else if (const auto image = imageOf.find(path); image != imageOf.end())
                    archives[image->second].second = &s, keep();
                else if (!path.empty())
                {
                    if (s.size > kLargestFile)
                    {
                        use.unused.push_back(s.rel);
                        continue;
                    }
                    const Source *&now = work.whole[path];
                    taken(now, s, leaf);
                    now = &s;
                    keep();
                }
                else
                {
                    bool used = false;
                    for (Work::Pack &pack : work.packs) // every archive that has an entry of that name
                        if (pack.byName.count(low))
                            takeEntry(pack, s, pack.records[pack.byName[low]].name, 0, s.size), used = true;
                    const size_t slash = s.rel.rfind('/');
                    const std::string parent = slash == std::string::npos ? std::string() : sa_util::lower(sa_util::leafName(s.rel.substr(0, slash)));
                    for (const bool byFolder : {true, false}) // a new one: the archive of its folder, else the one for its type
                        for (Work::Pack &pack : work.packs)
                            if (const std::string takes = pack.archive->takes; !used && leaf.size() < kNameRoom && takes.find(" " + leafType(low) + " ") != std::string::npos &&
                                                                               (!byFolder || parent == pack.stem || parent == pack.group))
                                takeEntry(pack, s, leaf, 0, s.size), used = true;
                    for (size_t i = 0; i < rules.indexed.size() && !used; ++i) // [core] an entry of a file with its own index
                    {
                        const IndexedFile &x = rules.indexed[i];
                        if (!x.key || parent != x.folder || std::string_view(x.takes).find(" " + leafType(low) + " ") == std::string_view::npos)
                            continue;
                        Work::Pick &p = work.indexed[i][x.key(leaf)];
                        taken(p.source, s, leaf);
                        p = {&s, 0, s.size, leaf};
                        used = true;
                    }
                    if (used)
                        keep();
                    else if (sa_util::isOneOf(leafType(low), {".png", ".dds", ".tga"}) || isOther(low))
                        use.pictures.push_back(file);
                    else if (!nothingForTheGame(low))
                        use.unused.push_back(s.rel);
                }
            }
            for (const auto &[index, pair] : archives)
            {
                Work::Pack &pack = work.packs[index];
                const auto [dir, image] = pair;
                if (!image) // a list without its data
                {
                    m_mods[mod].unused.push_back(dir->rel);
                    continue;
                }
                const std::vector<DirRecord> theirs = dir ? parseDir(dir->bytes(0, dir->size)) : pack.records; // no .dir: laid out as the disc's
                if (std::any_of(theirs.begin(), theirs.end(), [&](const DirRecord &r) { return isOther(r.name); }))
                {
                    m_mods[mod].otherArchives.emplace_back(dir->path, image->path);
                    continue;
                }
                // the backup's entries by name: where the mod's copy has the same bytes, the entry is the game's, not the mod's
                std::map<std::string, DirRecord> kept;
                const auto backup = backups.find(index);
                const Source *backupImage = backup != backups.end() && backup->second.first ? backup->second.second : nullptr;
                if (backupImage)
                    for (const DirRecord &r : parseDir(backup->second.first->bytes(0, backup->second.first->size)))
                        kept.emplace(sa_util::lower(r.name), r);
                for (const DirRecord &r : theirs)
                {
                    const uint64_t at = uint64_t{r.at} * kSector, length = uint64_t{r.sectors} * kSector;
                    if (r.name.empty() || at >= image->size)
                        continue;
                    if (const auto b = kept.find(sa_util::lower(r.name)); b != kept.end())
                    {
                        std::vector<uint8_t> now = image->bytes(at, length), before = backupImage->bytes(uint64_t{b->second.at} * kSector, uint64_t{b->second.sectors} * kSector);
                        if (sameContent(before, now))
                        {
                            ++m_mods[mod].same;
                            continue;
                        }
                    }
                    const auto own = pack.byName.find(sa_util::lower(r.name));
                    if (own != pack.byName.end())
                    {
                        std::vector<uint8_t> now = image->bytes(at, length);
                        now.resize(static_cast<size_t>(length));
                        if (sameContent(discEntry(pack, pack.records[own->second]), now))
                        {
                            ++m_mods[mod].same;
                            continue;
                        }
                    }
                    if (const auto loose = pack.picks.find(sa_util::lower(r.name)); loose != pack.picks.end() && loose->second.source->mod == mod)
                        continue; // the mod brings the entry as a file too: that one
                    takeEntry(pack, *image, r.name, at, std::min(length, image->size - at));
                }
            }
        }

        for (const auto &file : work.whole)
        {
            const std::string &path = file.first;
            placeWhole(path, *file.second);
            for (const std::vector<std::string> &same : rules.copies)
                if (std::any_of(same.begin(), same.end(), [&](const std::string &c) { return normal(c) == path; }))
                    for (const std::string &c : same)
                        if (!work.whole.count(normal(c)) && !m_files.count(normal(c)))
                            placeWhole(normal(c), *file.second); // [core] DISTINCTCOPIES: its own sectors, the same bytes
        }
        for (size_t i = 0; i < work.packs.size(); ++i)
            placeArchive(work, i);
        for (size_t i = 0; i < rules.indexed.size(); ++i)
            placeIndexed(work, rules.indexed[i], i);
        // As on a pressed disc, nothing useful at the very end: a game reads its files in whole buffers, so past the last one's end, and
        // tries for ever when the drive says no (Bully's text archive: 8 sectors at a time).
        if (!m_spans.empty())
            place(Span{}, uint64_t{kRunOut} * kSector);
    }

    uint32_t Overlay::place(Span span, uint64_t length)
    {
        span.first = m_next;
        span.sectors = std::max(1u, sectorsFor(length));
        m_next += span.sectors;
        m_spans.push_back(std::move(span));
        return m_spans.back().first;
    }

    // [core] DISTINCTCOPIES: a disc may keep a file several times under other names (Rules::copies, Archive::copies). Each has its
    // own first sector there, and a game may check that (one that finds two copies at the same sector takes the disc as broken and
    // changes how it runs). So a copy gets sectors of its own here too, laid out as the first: the same spans again, nothing read twice.
    Overlay::Placed Overlay::mirror(size_t firstSpan, uint32_t start, uint32_t size)
    {
        const size_t end = m_spans.size();
        const uint32_t at = m_next;
        for (size_t i = firstSpan; i < end; ++i)
        {
            Span s = m_spans[i];
            if (s.first - start != m_next - at) // a hole between them stays a hole
                m_next = at + (s.first - start);
            const uint32_t sectors = s.sectors;
            place(std::move(s), uint64_t{sectors} * kSector);
        }
        return {at, size};
    }

    void Overlay::placeWhole(const std::string &path, const Source &source)
    {
        Span s;
        s.source = &source;
        s.length = source.size;
        m_files[path] = {place(std::move(s), source.size), static_cast<uint32_t>(source.size)};
    }

    void Overlay::placeArchive(Work &work, size_t index)
    {
        Work::Pack &pack = work.packs[index];
        if (pack.picks.empty())
            return;
        const Archive &a = *pack.archive;
        const uint32_t start = m_next;
        const size_t firstSpan = m_spans.size();
        const auto discPart = [&](uint32_t sector, uint32_t sectors) {
            Span s;
            s.at = (uint64_t{pack.image.lba} + sector) * kSector;
            s.length = uint64_t{sectors} * kSector;
            return place(std::move(s), uint64_t{sectors} * kSector) - start;
        };
        const auto modPart = [&](const Work::Pick &p) {
            Span s;
            s.source = p.source;
            s.at = p.at;
            s.length = p.length;
            return place(std::move(s), p.length) - start;
        };
        if (!a.tight) // the disc's archive as it is, what changed behind it
            discPart(0, sectorsFor(pack.image.size));
        ArchiveSize &size = m_archives[normal(a.dir)];
        size = {};
        std::vector<uint8_t> dir;
        const auto add = [&](const std::string &name, uint32_t at, uint32_t sectors) {
            sa_util::putLe32(dir, at);
            sa_util::putLe32(dir, sectors);
            const size_t room = dir.size();
            dir.resize(room + kNameRoom);
            // [core] FULLNAMES: a disc's own name may fill the field with no zero behind it, and the game reads all 24 letters. Cut to 23
            // it was another name, and the game went on without that file (Bully: PrefectsSchoolGround.dat, so mission 1_05 never started).
            std::memcpy(dir.data() + room, name.data(), std::min(name.size(), kNameRoom));
            ++size.entries;
            size.largest = std::max<uint64_t>(size.largest, uint64_t{sectors} * kSector);
        };
        std::map<std::string, uint32_t> placed;                    // a name the disc has twice gets one place
        std::map<std::pair<uint32_t, uint32_t>, uint32_t> shared; // ... and entries that share their sectors there share them here
        for (const DirRecord &r : pack.records)
        {
            const std::string low = sa_util::lower(r.name);
            const auto pick = pack.picks.find(low);
            if (pick == pack.picks.end())
            {
                uint32_t at = r.at;
                if (a.tight)
                {
                    const auto [slot, first] = shared.try_emplace({r.at, r.sectors}, 0u);
                    if (first)
                        slot->second = discPart(r.at, r.sectors);
                    at = slot->second;
                }
                add(r.name, at, r.sectors);
            }
            else
            {
                if (!placed.count(low))
                    placed[low] = modPart(pick->second);
                add(r.name, placed[low], std::max(1u, sectorsFor(pick->second.length)));
            }
        }
        for (const auto &[low, pick] : pack.picks)
            if (!pack.byName.count(low))
            {
                add(pick.name, modPart(pick), std::max(1u, sectorsFor(pick.length)));
                ++size.added;
            }
        size.bytes = uint64_t{m_next - start} * kSector;
        const Placed image{start, static_cast<uint32_t>(std::min<uint64_t>(size.bytes, kLargestFile))};
        m_files[normal(a.img)] = image;
        for (const std::string &copy : sa_util::splitParts(a.copies, '|'))
            if (!copy.empty())
                m_files[normal(copy)] = mirror(firstSpan, start, image.size); // [core] DISTINCTCOPIES
        Span list;
        list.length = dir.size();
        list.bytes = std::make_shared<const std::vector<uint8_t>>(std::move(dir));
        const uint32_t length = static_cast<uint32_t>(list.length);
        m_files[normal(a.dir)] = {place(std::move(list), length), length};
    }

    // [core] the disc's index with the mods' entries in it: the new index first (as long as the disc's or longer), the disc's data as it
    // is, then the mods' entries
    void Overlay::placeIndexed(Work &work, const IndexedFile &x, size_t index)
    {
        const std::map<uint32_t, Work::Pick> &picks = work.indexed[index];
        gtasa::IsoEntry e;
        uint8_t head[8];
        if (picks.empty() || !m_iso.find(x.file, e) || e.isDirectory || e.size < sizeof head || !m_iso.readBytes(uint64_t{e.lba} * kSector, sizeof head, head))
            return;
        const uint32_t count = sa_util::le32(head + 4);
        if (uint64_t{count} * 12u + 8u > e.size)
            return;
        std::vector<uint8_t> raw(size_t{count} * 12u);
        if (!m_iso.readBytes(uint64_t{e.lba} * kSector + 8u, raw.size(), raw.data()))
            return;
        struct Entry
        {
            uint32_t at = 0, bytes = 0;
            const Work::Pick *pick = nullptr;
        };
        std::map<uint32_t, Entry> entries;
        uint32_t dataStart = e.size;
        for (uint32_t i = 0; i < count; ++i)
        {
            const uint8_t *r = raw.data() + size_t{i} * 12u;
            entries[sa_util::le32(r)] = {sa_util::le32(r + 4), sa_util::le32(r + 8), nullptr};
            dataStart = std::min(dataStart, sa_util::le32(r + 4));
        }
        dataStart = dataStart / kSector * kSector;
        for (const auto &[key, pick] : picks)
            entries[key].pick = &pick;
        const uint64_t indexBytes = 8u + uint64_t{entries.size()} * 12u;
        const uint32_t headSectors = std::max(sectorsFor(indexBytes), dataStart / kSector);
        auto list = std::make_shared<std::vector<uint8_t>>();
        const uint32_t start = m_next;
        const size_t firstSpan = m_spans.size();
        Span top;
        top.bytes = list;
        top.length = indexBytes;
        place(std::move(top), uint64_t{headSectors} * kSector);
        const uint64_t shift = uint64_t{headSectors} * kSector - dataStart; // what the disc's offsets move by
        Span disc;
        disc.at = uint64_t{e.lba} * kSector + dataStart;
        const uint64_t discBytes = e.size - dataStart;
        disc.length = discBytes;
        place(std::move(disc), discBytes);
        list->insert(list->end(), head, head + 4);
        sa_util::putLe32(*list, static_cast<uint32_t>(entries.size()));
        for (const auto &[key, entry] : entries)
        {
            sa_util::putLe32(*list, key);
            if (entry.pick)
            {
                Span s;
                s.source = entry.pick->source;
                s.length = entry.pick->length;
                sa_util::putLe32(*list, (place(std::move(s), entry.pick->length) - start) * kSector);
                sa_util::putLe32(*list, static_cast<uint32_t>(entry.pick->length));
            }
            else
            {
                sa_util::putLe32(*list, static_cast<uint32_t>(entry.at + shift));
                sa_util::putLe32(*list, entry.bytes);
            }
        }
        const Placed file{start, static_cast<uint32_t>(std::min<uint64_t>(uint64_t{m_next - start} * kSector, kLargestFile))};
        m_files[normal(x.file)] = file;
        for (const std::string &copy : sa_util::splitParts(x.copies, '|'))
            if (!copy.empty())
                m_files[normal(copy)] = mirror(firstSpan, start, file.size); // [core] DISTINCTCOPIES
    }

    bool Overlay::findFile(std::string_view path, uint32_t &lsn, uint32_t &size, bool &isDirectory) const
    {
        if (const auto f = m_files.find(normal(path)); f != m_files.end())
        {
            lsn = f->second.lsn, size = f->second.size, isDirectory = false;
            return true;
        }
        gtasa::IsoEntry e;
        if (!m_iso.find(path, e))
            return false;
        lsn = e.lba, size = e.size, isDirectory = e.isDirectory;
        return true;
    }

    bool Overlay::readDisc(uint64_t offset, size_t n, void *dst) const { return m_iso.readBytes(offset, n, dst); }

    bool Overlay::readSpan(const Span &s, uint64_t at, size_t n, uint8_t *dst) const
    {
        const size_t there = static_cast<size_t>(at < s.length ? std::min<uint64_t>(n, s.length - at) : 0);
        std::memset(dst + there, 0, n - there);
        if (!there)
            return true;
        if (s.source)
            return s.source->read(s.at + at, there, dst);
        if (!s.bytes)
            return readDisc(s.at + at, there, dst);
        std::memcpy(dst, s.bytes->data() + at, there);
        return true;
    }

    bool Overlay::readBytes(uint64_t offset, size_t n, void *dst) const
    {
        const uint64_t behind = m_spans.empty() ? ~0ull : uint64_t{m_spans.front().first} * kSector;
        if (offset + n <= behind)
            return readDisc(offset, n, dst);
        uint8_t *out = static_cast<uint8_t *>(dst);
        bool ok = true;
        while (n)
        {
            const uint32_t sector = static_cast<uint32_t>(offset / kSector);
            const auto next = std::upper_bound(m_spans.begin(), m_spans.end(), sector, [](uint32_t v, const Span &s) { return v < s.first; });
            if (next == m_spans.begin()) // the disc's own part of a read that goes on behind it
            {
                const size_t part = static_cast<size_t>(std::min<uint64_t>(n, behind - offset));
                ok = readDisc(offset, part, out) && ok;
                offset += part, out += part, n -= part;
                continue;
            }
            const Span &s = *std::prev(next);
            const uint64_t at = offset - uint64_t{s.first} * kSector, end = uint64_t{s.sectors} * kSector;
            if (at >= end) // behind the last one
            {
                std::memset(out, 0, n);
                return false;
            }
            const size_t part = static_cast<size_t>(std::min<uint64_t>(n, end - at));
            ok = readSpan(s, at, part, out) && ok;
            offset += part, out += part, n -= part;
        }
        return ok;
    }

    uint32_t Overlay::totalSectors() const { return m_spans.empty() ? m_iso.totalSectors() : m_next; }

    bool Overlay::listDirectory(std::string_view path, std::vector<DirEntry> &out) const
    {
        const auto *kids = m_iso.children(path);
        if (!kids)
            return false;
        out.clear();
        const std::string folder = normal(path);
        for (const auto &[name, e] : *kids)
        {
            const auto f = m_files.find(folder.empty() ? normal(name) : folder + "/" + normal(name));
            const bool ours = f != m_files.end();
            out.push_back(DirEntry{name, ours ? f->second.lsn : e.lba, ours ? f->second.size : e.size, e.isDirectory});
        }
        return true;
    }

    Overlay::ArchiveSize Overlay::archiveSize(std::string_view dir) const
    {
        const auto a = m_archives.find(normal(dir));
        return a == m_archives.end() ? ArchiveSize() : a->second;
    }

    std::string Overlay::report() const
    {
        const auto some = [](const std::vector<std::string> &v) {
            std::string out;
            for (size_t i = 0; i < v.size() && i < 4; ++i)
                out += (i ? ", " : "") + v[i];
            return v.size() > 4 ? out + " ..." : out;
        };
        std::string out;
        for (const ModUse &m : m_mods)
        {
            out += (out.empty() ? "" : "\n") + m.folder + ": " + std::to_string(m.files) + " used";
            if (m.same)
                out += ", " + std::to_string(m.same) + " as on the disc";
            if (!m.lost.empty())
                out += ", " + std::to_string(m.lost.size()) + " replaced by " + m.lostTo[0] + " (" + some(m.lost) + ")";
            if (!m.unused.empty())
                out += ", " + std::to_string(m.unused.size()) + " fit nothing (" + some(m.unused) + ")";
            if (!m.pictures.empty() || !m.otherArchives.empty())
                out += ", pictures: " + std::to_string(m.pictures.size()) + " files, " + std::to_string(m.otherArchives.size()) + " archives";
            if (!m.fixed.empty())
                out += ", " + std::to_string(m.fixed.size()) + " of the program itself, not possible (" + some(m.fixed) + ")";
            if (!m.broken.empty()) // [core]
                out += ", " + std::to_string(m.broken.size()) + " with a mistake (" + m.broken[0] + ")";
        }
        return out.empty() ? "no mods" : out;
    }

    void writeResults(const fs::path &modsRoot, const Overlay &overlay)
    {
        namespace ms = core::modstatus;
        std::error_code ec;
        if (overlay.mods().empty() && !fs::exists(modsRoot / ms::kResultsFile, ec))
            return;
        std::string text = "; written by the game: what each mod did at its last start (the launcher shows it). Deleting this file is safe.\n";
        for (const ModUse &m : overlay.mods())
        {
            if (m.layer) // [core] not a mod of this folder
                continue;
            ms::Record r;
            r.print = ms::printOf(modsRoot / sa_util::pathOf(m.folder));
            r.access = true;
            const int left = static_cast<int>(m.unused.size() + m.fixed.size());
            const std::string leftName = left ? (m.unused.empty() ? m.fixed[0] : m.unused[0]) : std::string();
            if (!m.files && !m.same && m.lost.empty() && m.pictures.empty() && m.otherArchives.empty() && m.broken.empty())
                r.status = left ? ms::Status{ms::Chip::NotSupported, "no_match", 0, ""} : ms::Status{ms::Chip::NoFiles, "no_files", 0, ""};
            else if (!m.files && !m.lost.empty() && m.otherArchives.empty())
                r.status = {ms::Chip::Replaced, "all_replaced", 0, m.lostTo[0]};
            else if (!m.broken.empty()) // [core] a script with a mistake
                r.status = {m.files ? ms::Chip::Partly : ms::Chip::NotSupported, "script_error", static_cast<int>(m.broken.size()), m.broken[0]};
            else if (left)
                r.status = {ms::Chip::Partly, "files_left", left, leftName};
            else if (!m.lost.empty())
                r.status = {ms::Chip::Works, "some_replaced", static_cast<int>(m.lost.size()), m.lostTo[0]};
            else
                r.status = {ms::Chip::Works, "all_used", 0, ""};
            text += "\n" + ms::recordText(m.folder, r);
        }
        if (sa_util::readFile(modsRoot / ms::kResultsFile) != text)
            sa_util::writeFileAtomic(modsRoot / ms::kResultsFile, text);
    }
}
