#include "saves_native.h"
#include "saves_formats.h"
#include "json.h"

#include "debug/bundle.h" // writeZip: the zip writer the report uses
#include "util/bytes.h"
#include "util/clock.h"
#include "util/file_io.h"
#include "util/playtime.h"
#include "util/quicksave_file.h"
#include "util/str.h"
#include "util/u8path.h"
#include "util/zip.h"
#ifdef SA_MODS_ZLIB
#include "util/zlib_util.h"
#include <zlib.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <map>
#include <set>
#include <system_error>

namespace launcher::savesnative
{
    namespace fs = std::filesystem;

    namespace
    {
        CardGame g_card;
        constexpr const char *kOrderFile = ".ps2x-order";
        constexpr const char *kManifest = "backup.json";
        constexpr uint64_t kMaxInput = 64ull << 20;  // the biggest file read whole (a card is 8.4 MB, a zip of saves far less)
        constexpr uint64_t kMaxEntry = 16ull << 20;  // one file inside a zip, a folder or a card
        constexpr size_t kMaxFiles = 600;

        using sa_util::pathOf; // UTF-8 text as a path
        using sa_util::u8;     // a path as UTF-8 text

        struct Fail
        {
            std::string code, message;
        };

        Outcome savesFailure(const std::string &code, const std::string &message)
        {
            Outcome o;
            o.errorCode = code;
            o.errorMessage = message;
            return o;
        }

        // ---- names ---------------------------------------------------------------------------------------------------
        // The card's names on the host: what the runtime's encodeMcName does (characters a host refuses, control and high bytes
        // and '%' as %XX), so a card folder written here is read back by the game as it wrote it.
        std::string toHostName(const std::string &name)
        {
            static const char *const kHex = "0123456789ABCDEF";
            const size_t keep = name.find_last_not_of(". ") + 1;
            std::string out;
            for (size_t i = 0; i < name.size(); ++i)
            {
                const unsigned char c = static_cast<unsigned char>(name[i]);
                if (c < 0x20u || c >= 0x7Fu || c == '%' || std::strchr("<>:\"/\\|?*", c) || i >= keep)
                {
                    out.push_back('%');
                    out.push_back(kHex[c >> 4]);
                    out.push_back(kHex[c & 0xFu]);
                }
                else
                    out.push_back(static_cast<char>(c));
            }
            return out;
        }

        int hexVal(char c)
        {
            return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        }

        std::string fromHostName(const std::string &host)
        {
            std::string out;
            for (size_t i = 0; i < host.size(); ++i)
            {
                if (host[i] == '%' && i + 2 < host.size() + 0 && hexVal(host[i + 1]) >= 0 && hexVal(host[i + 2]) >= 0)
                {
                    out.push_back(static_cast<char>(hexVal(host[i + 1]) * 16 + hexVal(host[i + 2])));
                    i += 2;
                }
                else
                    out.push_back(host[i]);
            }
            return out;
        }

        // the card's name `guest` in a zip: [stories] as on the host when it can have a ':', which no zip path may have here
        std::string zipName(const std::string &guest) { return g_card.saveSize ? toHostName(guest) : guest; }

        using sa_util::leafName; // the part of a path after its last slash

        std::string parentOf(const std::string &rel)
        {
            const size_t s = rel.find_last_of('/');
            return s == std::string::npos ? std::string() : rel.substr(0, s);
        }

        bool isSaveFolderName(const std::string &name)
        {
            return sa_util::startsWith(sa_util::upper(name), g_card.prefix);
        }

        // ---- files ---------------------------------------------------------------------------------------------------
        bool readLimited(const fs::path &p, uint64_t limit, std::vector<uint8_t> &out, std::string &why)
        {
            std::error_code ec;
            const uint64_t size = fs::file_size(p, ec);
            if (ec)
            {
                why = "can't read " + u8(p.filename());
                return false;
            }
            if (size > limit)
            {
                why = u8(p.filename()) + " is too big to be a save";
                return false;
            }
            std::ifstream in(p, std::ios::binary);
            out.assign(static_cast<size_t>(size), 0);
            if (size)
                in.read(reinterpret_cast<char *>(out.data()), static_cast<std::streamsize>(size));
            if (!in)
            {
                why = "can't read " + u8(p.filename());
                return false;
            }
            return true;
        }

        // through a .part file, renamed when whole: a stopped import leaves no half-written save
        bool writeWhole(const fs::path &target, const std::vector<uint8_t> &bytes)
        {
            std::error_code ec;
            fs::create_directories(target.parent_path(), ec);
            const fs::path part = target.string() + ".part";
            {
                std::ofstream out(part, std::ios::binary | std::ios::trunc);
                if (!bytes.empty())
                    out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
                out.flush();
                if (!out)
                {
                    fs::remove(part, ec);
                    return false;
                }
            }
            fs::rename(part, target, ec);
            if (ec)
            {
                fs::remove(target, ec);
                ec.clear();
                fs::rename(part, target, ec);
            }
            return !ec;
        }

        constexpr const char *kStamp = "%Y%m%d-%H%M%S"; // the backups' names (backup.py's)

        // ---- the PS2 save ----------------------------------------------------------------------------------------------
        bool isSave(const std::vector<uint8_t> &d)
        {
            return d.size() == kSaveSize && std::memcmp(d.data(), "BLOCK", 5) == 0;
        }

        // The version word after the first BLOCK tag. The game compares it with its own before loading anything and answers
        // another value with "Save game is not compatible with this version": PC saves have the same size and tag.
        constexpr uint32_t kGameVersion = 0x641DDC4Cu; // SLUS-20946; PC 1.0 writes 0x35DA8175
        bool gameLoads(const std::vector<uint8_t> &d)
        {
            const uint32_t v = d[5] | (d[6] << 8) | (d[7] << 16) | (static_cast<uint32_t>(d[8]) << 24);
            return v == kGameVersion;
        }

        // the last mission passed, as the header holds it (ASCII at byte 9): the game names a save's file after it
        std::string saveTitle(const std::vector<uint8_t> &d)
        {
            std::string t;
            for (size_t i = 9; i < d.size() && i < 9 + 100 && d[i]; ++i)
                t.push_back(d[i] >= 0x20 && d[i] < 0x7F && !std::strchr("<>:\"/\\|?*", d[i]) ? static_cast<char>(d[i]) : '_');
            return sa_util::trim(t);
        }

        // "3  Title.b" -> 3 ; 0 for a name that does not start with a number
        int slotNumber(const std::string &name)
        {
            size_t i = 0;
            int n = 0;
            while (i < name.size() && std::isdigit(static_cast<unsigned char>(name[i])) && i < 3)
                n = n * 10 + (name[i++] - '0');
            return i > 0 && i < name.size() && name[i] == ' ' ? n : 0;
        }

        bool endsB(const std::string &name) { return sa_util::endsWith(sa_util::lower(name), ".b"); }

        // a PC save is named GTASAsf<n>.b: n is the slot it came from
        int pcSlot(const std::string &name)
        {
            const std::string l = sa_util::lower(name);
            if (l.rfind("gtasasf", 0) == 0 && l.size() >= 10 && std::isdigit(static_cast<unsigned char>(l[7])))
                return l[7] - '0';
            return 0;
        }

        // [stories] a save file of a game with saveSize: its size, its tag, and the sum of its bytes in the last four
        const char *slotProblem(const uint8_t *d, size_t size, const CardGame &card = g_card)
        {
            const size_t tag = std::strlen(card.saveTag);
            if (size < card.saveSize || card.saveSize < tag + 4 || std::memcmp(d, card.saveTag, tag) != 0)
                return "The file is not a save.";
            uint32_t sum = 0;
            for (size_t i = 0; i < card.saveSize - 4; ++i)
                sum += d[i];
            return sum == sa_util::le32(d + card.saveSize - 4) ? "" : "The save is damaged.";
        }
        const char *quickProblem(const std::string &bytes) { return slotProblem(reinterpret_cast<const uint8_t *>(bytes.data()), bytes.size()); }
        bool gameTakes(const std::vector<uint8_t> &d) { return d.size() == g_card.saveSize && !*slotProblem(d.data(), d.size()); }

        // what the folder's own files are (never anything else is copied from a source)
        bool isSupportFile(const std::string &name)
        {
            const std::string l = sa_util::lower(name);
            if (g_card.saveFile && *g_card.saveFile == '#') // a save starts with its slot's number
                return l.empty() || !std::isdigit(static_cast<unsigned char>(l[0]));
            if (g_card.saveFile) // all but its saves
                return !sa_util::startsWith(l, sa_util::lower(g_card.saveFile));
            return l == "icon.sys" || l == "gallery.dat" || sa_util::endsWith(l, ".icn") || sa_util::endsWith(l, ".ico") ||
                   sa_util::upper(name) == sa_util::upper(g_card.folder);
        }

        bool countsAsSave(const std::string &name, const std::vector<uint8_t> &data)
        {
            return g_card.saveFile ? !isSupportFile(name) : endsB(name) && isSave(data);
        }

        // ---- a source: what an import reads ------------------------------------------------------------------------------
        struct File
        {
            std::string rel; // '/' separated, the card's (guest) names
            std::vector<uint8_t> data;
        };

        struct Source
        {
            std::string kind; // "save file", "save folder", "zip", "memory card"
            std::vector<File> files;
            std::vector<std::string> order; // guest names, the source folder's card order when it knows it
            uint64_t total = 0;
            std::string chosen;  // the name of the folder that was chosen itself
            uint64_t played = 0; // seconds: a zip of ours carries the time played (util/playtime.h)
        };

        bool addSourceFile(Source &s, const std::string &rel, std::vector<uint8_t> data, std::string &why)
        {
            if (s.files.size() >= kMaxFiles)
            {
                why = "too many files in it for a save";
                return false;
            }
            s.total += data.size();
            if (s.total > kMaxInput)
            {
                why = "it is too big for a save";
                return false;
            }
            s.files.push_back({rel, std::move(data)});
            return true;
        }

        bool isSafeRelPath(const std::string &rel)
        {
            if (rel.empty() || rel[0] == '/' || rel.find('\\') != std::string::npos || rel.find(':') != std::string::npos)
                return false;
            for (const std::string &part : sa_util::splitParts(rel, '/'))
                if (part == "..")
                    return false;
            return true;
        }

        bool loadFolder(const fs::path &dir, Source &s, std::string &why)
        {
            s.kind = "save folder";
            s.chosen = fromHostName(u8((dir.has_filename() ? dir : dir.parent_path()).filename()));
            std::error_code ec;
            for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end;
                 it.increment(ec))
            {
                if (it.depth() > 4)
                {
                    it.disable_recursion_pending();
                    continue;
                }
                if (!it->is_regular_file(ec))
                    continue;
                const fs::path rel = fs::relative(it->path(), dir, ec);
                std::string text;
                for (const auto &part : rel)
                    text += (text.empty() ? "" : "/") + fromHostName(u8(part));
                if (leafName(text) == kOrderFile)
                {
                    std::vector<uint8_t> b;
                    if (readLimited(it->path(), 1 << 20, b, why))
                        for (const std::string &line : sa_util::splitParts(std::string(b.begin(), b.end()), '\n'))
                        {
                            std::string n = line;
                            if (!n.empty() && n.back() == '\r')
                                n.pop_back();
                            if (!n.empty())
                                s.order.push_back(fromHostName(n));
                        }
                    why.clear();
                    continue;
                }
                if (leafName(text)[0] == '.' || sa_util::endsWith(text, ".part"))
                    continue;
                std::vector<uint8_t> b;
                if (fs::file_size(it->path(), ec) > kMaxEntry)
                    continue; // never a save
                if (!readLimited(it->path(), kMaxEntry, b, why))
                    return false;
                if (!addSourceFile(s, text, std::move(b), why))
                    return false;
            }
            return true;
        }

        bool safeTransferPath(const std::string &path)
        {
            if (!isSafeRelPath(path) || path.size() > 768 || path.find("//") != std::string::npos)
                return false;
            for (unsigned char c : path)
                if (c < 32 || c == 127)
                    return false;
            for (const std::string &part : sa_util::splitParts(path, '/'))
                if (part.empty() || part.size() > 255 || part.back() == '.' || part.back() == ' ')
                    return false;
            return true;
        }

        bool loadZip(const fs::path &path, Source &s, std::string &why, bool verbatim = false, bool strict = false)
        {
#ifdef SA_MODS_ZLIB
            s.kind = "zip";
            std::ifstream in(path, std::ios::binary);
            uint64_t fileSize = 0;
            sa_util::zip::End end;
            std::vector<uint8_t> dir;
            why = sa_util::zip::openArchive(in, fileSize, end, dir, kMaxFiles * 2, 4u << 20, "zip64 files are not supported");
            if (!why.empty())
                return false;
            if (strict && (fileSize > kMaxInput || end.entries > kMaxFiles))
                return false;
            std::set<std::string> names;
            size_t pos = 0;
            for (uint64_t i = 0; i < end.entries; ++i)
            {
                sa_util::zip::DirEntry e;
                if (sa_util::zip::readDirEntry(dir, pos, e) != sa_util::zip::DirRead::Ok)
                {
                    why = "damaged zip (bad central directory entry)";
                    return false;
                }
                std::string name = e.name;
                if (strict)
                {
                    const bool dir = !name.empty() && name.back() == '/';
                    const std::string key = dir ? name.substr(0, name.size() - 1) : name;
                    const unsigned kind = (e.externalAttributes >> 16) & 0170000u;
                    if (!safeTransferPath(key) || !names.insert(sa_util::lower(key)).second || (e.flags & 1) ||
                        (kind && kind != (dir ? 0040000u : 0100000u)) || (dir && e.size) || e.size > kMaxEntry || e.zip64 || e.bad64)
                        return false;
                }
                std::replace(name.begin(), name.end(), '\\', '/');
                if (name.empty() || name.back() == '/' || (!verbatim && name.rfind("__MACOSX/", 0) == 0) || name.find("/__MACOSX/") != std::string::npos ||
                    leafName(name).rfind("._", 0) == 0 || leafName(name) == ".DS_Store")
                    continue;
                if (!isSafeRelPath(name))
                {
                    why = "the zip holds an unsafe path (" + name + ")";
                    return false;
                }
                if (e.size > kMaxEntry || e.zip64)
                    continue; // too big for any file of a save folder
                if (e.flags & 1)
                {
                    why = "the zip is encrypted";
                    return false;
                }
                std::vector<uint8_t> data;
                const std::string err = sa_util::zip::readEntry(
                    in, fileSize, name, e.localOffset, e.method, e.compressed, e.size, e.crc,
                    [](const uint8_t *d, size_t n, size_t limit, std::vector<uint8_t> &o) { return sa_util::zlibInflate(d, n, true, limit, o); }, data);
                if (!err.empty())
                {
                    why = err;
                    return false;
                }
                if (!verbatim && name == sa_util::playtime::kFile)
                {
                    s.played = sa_util::playtime::secondsIn(std::string(data.begin(), data.end()));
                    continue;
                }
                if (!verbatim && leafName(name) == kOrderFile)
                {
                    for (const std::string &line : sa_util::splitParts(std::string(data.begin(), data.end()), '\n'))
                    {
                        std::string n = line;
                        if (!n.empty() && n.back() == '\r')
                            n.pop_back();
                        if (!n.empty())
                            s.order.push_back(fromHostName(n));
                    }
                    continue;
                }
                if (!verbatim && g_card.saveSize) // its names can have a ':' ("1: In the beginning"), which are kept as on the host
                    name = name.substr(0, name.size() - leafName(name).size()) + fromHostName(leafName(name));
                if (!addSourceFile(s, name, std::move(data), why))
                    return false;
            }
            return true;
#else
            (void)path;
            (void)s;
            why = "this build cannot open zip files: unzip it first and choose the folder";
            return false;
#endif
        }

        // ---- a PS2 memory card image (PCSX2's .ps2; 8 MB, 8.65 MB with the spare bytes) -------------------------------------
        class Card
        {
        public:
            explicit Card(const std::vector<uint8_t> &image) : m_img(image) {}

            bool open(std::string &why)
            {
                if (m_img.size() < 0x200 || std::memcmp(m_img.data(), "Sony PS2 Memory Card Format ", 28) != 0)
                {
                    why = "not a PS2 memory card image (it is empty or not formatted: save to it once in the emulator)";
                    return false;
                }
                m_page = le16(0x28);
                const unsigned ppc = le16(0x2A);
                m_clusters = le32(0x30);
                m_allocOffset = le32(0x34);
                m_root = le32(0x3C);
                if (m_page != 512 && m_page != 1024)
                {
                    why = "unsupported memory card page size";
                    return false;
                }
                if (ppc == 0 || ppc > 8 || m_clusters == 0 || m_clusters > (1u << 20))
                {
                    why = "damaged memory card (bad size fields)";
                    return false;
                }
                m_clusterBytes = m_page * ppc;
                m_pagesPerCluster = ppc;
                const uint64_t pages = static_cast<uint64_t>(m_clusters) * ppc;
                if (m_img.size() == pages * (m_page + 16))
                    m_stride = m_page + 16; // with the spare bytes (error correction) after each page
                else if (m_img.size() == pages * m_page)
                    m_stride = m_page;
                else
                {
                    why = "damaged memory card (size does not fit its fields)";
                    return false;
                }
                for (int i = 0; i < 32; ++i)
                    m_ifc[i] = le32(0x50 + 4 * i);
                return true;
            }

            struct Entry
            {
                unsigned mode = 0, length = 0, cluster = 0;
                std::string name;
            };

            // the entries of the root folder
            bool listRoot(std::vector<Entry> &out, std::string &why) { return listDir(m_root, 0, out, why); }
            bool listFolder(const Entry &dir, std::vector<Entry> &out, std::string &why) { return listDir(dir.cluster, dir.length, out, why); }

            bool readFileData(const Entry &e, std::vector<uint8_t> &out, std::string &why)
            {
                if (e.length > kMaxEntry)
                {
                    why = "a file on the card is too big";
                    return false;
                }
                return readChain(e.cluster, e.length, out, why);
            }

        private:
            const std::vector<uint8_t> &m_img;
            unsigned m_page = 0, m_pagesPerCluster = 0, m_stride = 0, m_clusters = 0, m_allocOffset = 0, m_root = 0, m_clusterBytes = 0;
            uint32_t m_ifc[32] = {};

            unsigned le16(size_t o) const { return sa_util::le16(&m_img[o]); }
            unsigned le32(size_t o) const { return sa_util::le32(&m_img[o]); }

            // an absolute cluster's bytes
            bool cluster(uint32_t abs, std::vector<uint8_t> &out) const
            {
                if (abs >= m_clusters)
                    return false;
                out.resize(m_clusterBytes);
                for (unsigned p = 0; p < m_pagesPerCluster; ++p)
                    std::memcpy(&out[p * m_page], &m_img[(static_cast<size_t>(abs) * m_pagesPerCluster + p) * m_stride], m_page);
                return true;
            }

            // the FAT entry of a cluster counted from the allocatable area
            bool fat(uint32_t rel, uint32_t &entry) const
            {
                const uint32_t per = m_clusterBytes / 4;
                const uint32_t fatCluster = rel / per, ifcIndex = fatCluster / per;
                std::vector<uint8_t> a, b;
                if (ifcIndex >= 32 || !cluster(m_ifc[ifcIndex], a))
                    return false;
                const uint32_t fatAbs = sa_util::le32(&a[(fatCluster % per) * 4]);
                if (!cluster(fatAbs, b))
                    return false;
                entry = sa_util::le32(&b[(rel % per) * 4]);
                return true;
            }

            bool readChain(uint32_t first, uint64_t length, std::vector<uint8_t> &out, std::string &why) const
            {
                out.clear();
                uint32_t n = first;
                for (unsigned guard = 0; guard <= m_clusters; ++guard)
                {
                    std::vector<uint8_t> c;
                    if (!cluster(m_allocOffset + n, c))
                    {
                        why = "damaged memory card (a cluster is outside the card)";
                        return false;
                    }
                    out.insert(out.end(), c.begin(), c.end());
                    if (out.size() >= length)
                    {
                        out.resize(static_cast<size_t>(length));
                        return true;
                    }
                    uint32_t e = 0;
                    if (!fat(n, e) || !(e & 0x80000000u) || (e & 0x7FFFFFFFu) == 0x7FFFFFFFu)
                    {
                        why = "damaged memory card (a file ends early)";
                        return false;
                    }
                    n = e & 0x7FFFFFFFu;
                }
                why = "damaged memory card (a chain loops)";
                return false;
            }

            bool listDir(uint32_t first, unsigned count, std::vector<Entry> &out, std::string &why) const
            {
                std::vector<uint8_t> raw;
                if (count == 0) // the root: its own "." entry says how many there are
                {
                    if (!readChain(first, 512, raw, why))
                        return false;
                    count = sa_util::le32(&raw[4]);
                }
                if (count == 0 || count > 4096)
                {
                    why = "damaged memory card (bad folder size)";
                    return false;
                }
                if (!readChain(first, static_cast<uint64_t>(count) * 512, raw, why))
                    return false;
                for (unsigned i = 0; i < count; ++i)
                {
                    const uint8_t *e = &raw[i * 512];
                    Entry en;
                    en.mode = sa_util::le16(e);
                    en.length = sa_util::le32(e + 4);
                    en.cluster = sa_util::le32(e + 0x10);
                    en.name.assign(reinterpret_cast<const char *>(e + 0x40), strnlen(reinterpret_cast<const char *>(e + 0x40), 32));
                    if (!(en.mode & 0x8000u) || en.name == "." || en.name == "..")
                        continue; // deleted, or the folder's own links
                    out.push_back(en);
                }
                return true;
            }
        };

        bool loadCard(const std::vector<uint8_t> &image, Source &s, std::string &why)
        {
            s.kind = "memory card";
            Card card(image);
            if (!card.open(why))
                return false;
            std::vector<Card::Entry> root;
            if (!card.listRoot(root, why))
                return false;
            for (const Card::Entry &d : root)
            {
                if (!(d.mode & 0x20u) || !isSaveFolderName(d.name))
                    continue;
                std::vector<Card::Entry> inside;
                if (!card.listFolder(d, inside, why))
                    return false;
                for (const Card::Entry &f : inside)
                {
                    if (!(f.mode & 0x10u))
                        continue;
                    if (f.length > kMaxEntry)
                        continue;
                    std::vector<uint8_t> data;
                    if (!card.readFileData(f, data, why))
                        return false;
                    s.order.push_back(f.name); // the card's own directory order
                    if (!addSourceFile(s, d.name + "/" + f.name, std::move(data), why))
                        return false;
                }
            }
            return true;
        }

        // a .psu, .max, .cbs or .psv: one save folder in one file (saves_formats.h); only the game's folder is taken
        enum class FolderFile { Psu, Max, Cbs, Psv };
        bool loadFolderFile(const std::vector<uint8_t> &data, FolderFile kind, Source &s, std::string &why)
        {
            const char *ext = kind == FolderFile::Max ? ".max" : kind == FolderFile::Cbs ? ".cbs" : kind == FolderFile::Psv ? ".psv" : ".psu";
            s.kind = kind == FolderFile::Max ? "max file" : kind == FolderFile::Cbs ? "cbs file" : kind == FolderFile::Psv ? "psv file" : "psu file";
            std::string folder;
            std::vector<formats::Item> items;
            if (!(kind == FolderFile::Max   ? formats::parseMax(data, folder, items, why)
                  : kind == FolderFile::Cbs ? formats::parseCbs(data, folder, items, why)
                  : kind == FolderFile::Psv ? formats::parsePsv(data, folder, items, why)
                                            : formats::parsePsu(data, folder, items, why)))
                return false;
            if (!isSaveFolderName(folder))
            {
                why = std::string("that ") + ext + " file is a save of another game (its folder is " + folder + ")";
                return false;
            }
            for (formats::Item &i : items)
            {
                s.order.push_back(i.name);
                if (!addSourceFile(s, folder + "/" + i.name, std::move(i.data), why))
                    return false;
            }
            return true;
        }

        bool loadSource(const fs::path &path, Source &s, std::string &why)
        {
            std::error_code ec;
            if (fs::is_directory(path, ec))
                return loadFolder(path, s, why);
            if (!fs::is_regular_file(path, ec))
            {
                why = "that file isn't there (it may be in cloud storage that is not downloaded yet)";
                return false;
            }
            std::vector<uint8_t> data;
            if (!readLimited(path, kMaxInput, data, why))
                return false;
            if (data.size() >= 4 && std::memcmp(data.data(), "PK\x03\x04", 4) == 0)
                return loadZip(path, s, why);
            if (data.size() >= 28 && std::memcmp(data.data(), "Sony PS2 Memory Card Format ", 28) == 0)
                return loadCard(data, s, why);
            if (formats::looksLikeMax(data) || sa_util::endsWith(sa_util::lower(u8(path.filename())), ".max"))
                return loadFolderFile(data, FolderFile::Max, s, why);
            if (formats::looksLikeCbs(data) || sa_util::endsWith(sa_util::lower(u8(path.filename())), ".cbs"))
                return loadFolderFile(data, FolderFile::Cbs, s, why);
            if (g_card.psv && (formats::looksLikePsv(data) || sa_util::endsWith(sa_util::lower(u8(path.filename())), ".psv")))
                return loadFolderFile(data, FolderFile::Psv, s, why);
            if (sa_util::endsWith(sa_util::lower(u8(path.filename())), ".psu") || (!isSave(data) && formats::looksLikePsu(data)))
                return loadFolderFile(data, FolderFile::Psu, s, why);
            if (data.size() >= 8 && std::all_of(data.begin(), data.begin() + 8, [](uint8_t b) { return b == 0xFF; }))
            {
                why = "that memory card image is empty (nothing was saved to it)";
                return false;
            }
            s.kind = "save file";
            return addSourceFile(s, fromHostName(u8(path.filename())), std::move(data), why);
        }

        // ---- the card on the host ------------------------------------------------------------------------------------------
        fs::path cardFolder(const fs::path &dataDir) { return dataDir / "mc0" / g_card.folder; }

        // the names in an order file, the card's (guest) names, empty lines left out
        std::vector<std::string> orderLines(const fs::path &file)
        {
            std::vector<std::string> names;
            for (const std::string &line : sa_util::splitParts(sa_util::readFile(file), '\n'))
            {
                const std::string n = fromHostName(sa_util::trimChars(line, "\r"));
                if (!n.empty())
                    names.push_back(n);
            }
            return names;
        }

        // the file names of a card folder (guest names), in the card's order: the order file's, then the rest by name
        std::vector<std::string> cardFileNames(const fs::path &dir)
        {
            std::vector<std::string> present;
            std::error_code ec;
            for (const auto &e : fs::directory_iterator(dir, ec))
            {
                const std::string host = u8(e.path().filename());
                if (e.is_regular_file(ec) && host[0] != '.' && !sa_util::endsWith(host, ".part"))
                    present.push_back(fromHostName(host));
            }
            std::sort(present.begin(), present.end());
            std::vector<std::string> out;
            for (const std::string &line : orderLines(dir / kOrderFile))
            {
                auto it = std::find(present.begin(), present.end(), line);
                if (it != present.end() && std::find(out.begin(), out.end(), line) == out.end())
                    out.push_back(line);
            }
            for (const std::string &n : present)
                if (std::find(out.begin(), out.end(), n) == out.end())
                    out.push_back(n);
            return out;
        }

        void writeOrder(const fs::path &dir, const std::vector<std::string> &names)
        {
            std::string text;
            for (const std::string &n : names)
                text += toHostName(n) + "\n";
            sa_util::writeFile(dir / kOrderFile, text);
        }

        // ---- JSON text out ----------------------------------------------------------------------------------------------
        std::string num(double v)
        {
            char b[48];
            std::snprintf(b, sizeof(b), "%.0f", v);
            return b;
        }

        bool deflateEntry(const uint8_t *data, size_t size, std::vector<uint8_t> &out)
        {
#ifdef SA_MODS_ZLIB
            return sa_util::zlibDeflateRaw(data, size, out);
#else
            (void)data;
            (void)size;
            (void)out;
            return false; // the entries are stored
#endif
        }

        int64_t mtimeOf(const fs::path &p)
        {
            std::error_code ec;
            const auto t = fs::last_write_time(p, ec);
            if (ec)
                return 0;
            return std::chrono::duration_cast<std::chrono::seconds>(t.time_since_epoch() - fs::file_time_type::clock::now().time_since_epoch() +
                                                                    std::chrono::system_clock::now().time_since_epoch()).count();
        }

        // ---- list / backup / restore (tools/backup.py's format) -----------------------------------------------------------
        fs::path backupFolder(const fs::path &dataDir) { return dataDir / "backups"; }
        constexpr const char *kCards[] = {"mc0", "mc1", "mc0_freeroam"}; // the last: multiplayer's free roam (docs/SAVES.md)
        bool onCard(const std::string &rel, const std::string &card) { return rel.rfind(card + "/", 0) == 0; }

        struct CardEntry
        {
            std::string rel; // "mc0/BASLUS.../1  Into the Country.b" as on the host
            bool dir = false;
            int64_t mtime = 0;
            fs::path full;
        };

        std::vector<CardEntry> cardEntries(const fs::path &dataDir)
        {
            std::vector<CardEntry> out;
            std::error_code ec;
            for (const char *card : kCards)
            {
                const fs::path base = dataDir / card;
                if (!fs::is_directory(base, ec))
                    continue;
                for (fs::recursive_directory_iterator it(base, ec), end; !ec && it != end; it.increment(ec))
                {
                    CardEntry e;
                    e.full = it->path();
                    e.dir = it->is_directory(ec);
                    e.rel = u8(fs::relative(it->path(), dataDir, ec).generic_u8string());
                    e.mtime = mtimeOf(it->path());
                    out.push_back(e);
                }
                CardEntry root;
                root.rel = card;
                root.dir = true;
                root.full = base;
                root.mtime = mtimeOf(base);
                out.push_back(root);
            }
            // parents before children; .ps2x-order carries the card order, so the rest stays by name
            std::sort(out.begin(), out.end(), [](const CardEntry &a, const CardEntry &b) {
                const auto da = std::count(a.rel.begin(), a.rel.end(), '/'), db = std::count(b.rel.begin(), b.rel.end(), '/');
                return da != db ? da < db : a.rel < b.rel;
            });
            return out;
        }

        int countSaves(const std::vector<std::string> &rels)
        {
            int n = 0;
            for (const std::string &r : rels)
            {
                const std::vector<std::string> parts = sa_util::splitParts(r, '/');
                if (parts.size() >= 3 && isSaveFolderName(parts[parts.size() - 2]) && !isSupportFile(fromHostName(parts.back())) && parts.back()[0] != '.')
                    ++n;
            }
            return n;
        }

        Outcome backup(const fs::path &dataDir, std::string name, bool quiet = false)
        {
            const std::vector<CardEntry> entries = cardEntries(dataDir);
            if (entries.empty())
                return savesFailure("no_card", "no memory card in " + u8(dataDir) + " (the game hasn't saved yet)");
            if (name.empty())
                name = "saves-" + sa_clock::localStamp(kStamp);
            std::error_code ec;
            fs::create_directories(backupFolder(dataDir), ec);
            const fs::path out = backupFolder(dataDir) / pathOf(name + ".zip");
            std::vector<sa_debug::Entry> zip;
            std::string manifest = "{\"created\": " + num(static_cast<double>(std::time(nullptr))) + ", \"source\": " + jsonQuote(u8(dataDir)) +
                                   ", \"entries\": [";
            bool first = true;
            std::vector<std::string> files;
            for (const CardEntry &e : entries)
            {
                manifest += std::string(first ? "" : ", ") + "{\"path\": " + jsonQuote(e.rel) + ", \"dir\": " + (e.dir ? "true" : "false") +
                            ", \"ctime\": " + num(static_cast<double>(e.mtime)) + ", \"mtime\": " + num(static_cast<double>(e.mtime)) + "}";
                first = false;
                if (e.dir)
                {
                    zip.push_back({e.rel + "/", {}, true});
                    continue;
                }
                sa_debug::Entry z;
                z.name = e.rel;
                std::string why;
                if (!readLimited(e.full, kMaxInput, z.data, why))
                    return savesFailure("backup_failed", why);
                files.push_back(e.rel);
                zip.push_back(std::move(z));
            }
            manifest += "]}";
            sa_debug::Entry m;
            m.name = kManifest;
            m.data.assign(manifest.begin(), manifest.end());
            zip.insert(zip.begin(), std::move(m));
            std::string error;
            if (!sa_debug::writeZip(u8(out), zip, deflateEntry, error))
                return savesFailure("backup_failed", error);
            const int saves = countSaves(files);
            Outcome o;
            o.ok = true;
            o.json = "{\"result\": \"ok\", \"path\": " + jsonQuote(u8(out)) + ", \"name\": " + jsonQuote(name) + ", \"saves\": " + std::to_string(saves) + "}";
            (void)quiet;
            return o;
        }

        Outcome listCard(const fs::path &dataDir)
        {
            std::string saves = "[";
            struct S
            {
                std::string name, folder;
                int64_t time;
                uint64_t size;
            };
            std::vector<S> found;
            std::error_code ec;
            const fs::path root = dataDir / "mc0";
            std::vector<fs::path> folders;
            for (const auto &e : fs::directory_iterator(root, ec))
                if (e.is_directory(ec) && isSaveFolderName(fromHostName(u8(e.path().filename()))))
                    folders.push_back(e.path());
            std::sort(folders.begin(), folders.end());
            for (const fs::path &f : folders)
                for (const std::string &n : cardFileNames(f))
                {
                    if (isSupportFile(n) || n[0] == '.')
                        continue;
                    const fs::path full = f / pathOf(toHostName(n));
                    found.push_back({n, u8(f.filename()), mtimeOf(full), static_cast<uint64_t>(fs::file_size(full, ec))});
                }
            const bool numbered = g_card.saveFile && *g_card.saveFile == '#'; // "3 Title" or "3: Title": the game's own slot, not the newest first
            std::sort(found.begin(), found.end(), [numbered](const S &a, const S &b) { return numbered ? a.name < b.name : a.time > b.time; });
            int count = 0;
            for (const S &s : found)
            {
                const size_t digits = numbered ? s.name.find_first_not_of("0123456789") : 0;
                const int slot = numbered ? std::atoi(s.name.c_str()) : count + 1;
                std::string title = s.name, shot;
                if (numbered && digits != std::string::npos)
                    title = sa_util::trim(s.name.substr(digits + (s.name[digits] == ':' ? 1 : 0)));
                // the slot's picture, which the game writes as it saves
                if (const fs::path p = dataDir / "save_shots" / ("slot" + std::to_string(slot) + ".png"); numbered && fs::is_regular_file(p, ec))
                    shot = ", \"shot\": " + jsonQuote(u8(p)) + ", \"shot_time\": " + num(static_cast<double>(mtimeOf(p)));
                saves += std::string(count++ ? ", " : "") + "{\"slot\": " + std::to_string(slot) + shot + ", \"name\": " + jsonQuote(title) +
                         ", \"folder\": " + jsonQuote(s.folder) + ", \"file\": " + jsonQuote(s.name) + ", \"time\": " + num(static_cast<double>(s.time)) +
                         ", \"size\": " + num(static_cast<double>(s.size)) + "}";
            }
            saves += "]";

            struct B
            {
                std::string name, path, saves;
                int64_t time;
                uint64_t size;
            };
            std::vector<B> backups;
            for (const auto &e : fs::directory_iterator(backupFolder(dataDir), ec))
            {
                if (!e.is_regular_file(ec) || e.path().extension() != ".zip")
                    continue;
                B b;
                b.name = u8(e.path().stem());
                b.path = u8(e.path());
                b.size = fs::file_size(e.path(), ec);
                Source src;
                std::string why;
#ifdef SA_MODS_ZLIB
                if (!loadZip(e.path(), src, why))
                    continue;
                // the manifest is kept out of the files by the folder's rules: count the game's files
                int count = 0;
                for (const File &f : src.files)
                {
                    if (f.rel == kManifest)
                    {
                        const std::string text(f.data.begin(), f.data.end());
                        const size_t at = text.find("\"created\":");
                        b.time = at == std::string::npos ? 0 : std::atoll(text.c_str() + at + 10);
                        continue;
                    }
                    if (isSaveFolderName(leafName(parentOf(f.rel))) && !isSupportFile(fromHostName(leafName(f.rel))) && leafName(f.rel)[0] != '.')
                        ++count;
                }
                b.saves = std::to_string(count) + " saves";
#else
                b.time = mtimeOf(e.path());
                b.saves = "";
#endif
                backups.push_back(b);
            }
            std::sort(backups.begin(), backups.end(), [](const B &a, const B &b) { return a.time > b.time; });
            std::string bj = "[";
            for (size_t i = 0; i < backups.size(); ++i)
                bj += std::string(i ? ", " : "") + "{\"name\": " + jsonQuote(backups[i].name) + ", \"path\": " + jsonQuote(backups[i].path) +
                      ", \"time\": " + num(static_cast<double>(backups[i].time)) + ", \"saves\": " + jsonQuote(backups[i].saves) +
                      ", \"size\": " + num(static_cast<double>(backups[i].size)) + "}";
            bj += "]";
            Outcome o;
            o.ok = true;
            o.json = "{\"result\": \"ok\", \"backups\": " + bj + ", \"saves\": " + saves + ", \"data\": " + jsonQuote(u8(dataDir)) + "}";
            return o;
        }

        Outcome restoreFromBackup(const fs::path &dataDir, const std::string &nameIn)
        {
            const std::string name = sa_util::endsWith(nameIn, ".zip") ? nameIn.substr(0, nameIn.size() - 4) : nameIn;
            const fs::path path = backupFolder(dataDir) / pathOf(name + ".zip");
            std::error_code ec;
            if (name.find('/') != std::string::npos || name.find('\\') != std::string::npos || !fs::is_regular_file(path, ec))
                return savesFailure("no_backup", "no backup " + u8(path));
            Source src;
            std::string why;
            if (!loadZip(path, src, why, true))
                return savesFailure("bad_backup", why);
            const File *manifest = nullptr;
            for (const File &f : src.files)
                if (f.rel == kManifest)
                    manifest = &f;
            if (!manifest)
                return savesFailure("bad_backup", "that zip is not a backup of the memory card");
            std::string safety;
            if (!cardEntries(dataDir).empty())
            {
                const Outcome b = backup(dataDir, "before-restore-" + sa_clock::localStamp(kStamp), true);
                if (!b.ok)
                    return b;
                safety = "before-restore";
            }
            // everything checked before the card is touched: only the cards' paths, no way out of the data folder
            for (const File &f : src.files)
                if (f.rel != kManifest && (!isSafeRelPath(f.rel) || std::none_of(std::begin(kCards), std::end(kCards), [&](const char *card) { return onCard(f.rel, card); })))
                    return savesFailure("bad_backup", "that backup holds a file outside the memory card (" + f.rel + ")");
            for (const char *card : kCards) // a backup without free roam's card (an older one) leaves that card alone
                if (card != std::string("mc0_freeroam") || std::any_of(src.files.begin(), src.files.end(), [&](const File &f) { return onCard(f.rel, card); }))
                    fs::remove_all(dataDir / card, ec);
            for (const File &f : src.files)
            {
                if (f.rel == kManifest)
                    continue;
                if (!writeWhole(dataDir / pathOf(f.rel), f.data))
                    return savesFailure("restore_failed", "can't write " + f.rel);
            }
            Outcome o;
            o.ok = true;
            std::vector<std::string> rels;
            for (const File &f : src.files)
                rels.push_back(f.rel);
            o.json = "{\"result\": \"ok\", \"name\": " + jsonQuote(name) + ", \"saves\": " + std::to_string(countSaves(rels)) + "}";
            return o;
        }

        // ---- quick saves and autosaves in an export and an import (docs/SAVES.md) ------------------------------------------------
        namespace quick = sa_util::quicksave;
        fs::path storyQuickSaves(const fs::path &dataDir) { return dataDir / "mc0" / quick::kFolder; }
        std::string counted(size_t n, const char *one, const char *many) { return std::to_string(n) + (n == 1 ? one : many); }

        struct QuickFile
        {
            std::string bytes;
            quick::Info info;
        };
        // one of ours: the game's bytes with our lines behind them (without those it is an ordinary save for a slot)
        bool asQuickSave(const File &f, QuickFile &q)
        {
            const quick::Format form = quickFormat();
            q.bytes.assign(f.data.begin(), f.data.end());
            return q.bytes.size() > form.size && q.bytes.compare(form.size, std::strlen(form.mark), form.mark) == 0 && quick::readSaveInfo(q.bytes, q.info, form);
        }
        // Adds the newest of each kind beside those that are there; nothing is overwritten or taken away. The number added, -1: one could not be written.
        int addQuickSaves(const fs::path &folder, std::vector<QuickFile> &found, int &there)
        {
            std::stable_sort(found.begin(), found.end(), [](const QuickFile &a, const QuickFile &b) { return a.info.time > b.info.time; });
            std::set<std::string> have;
            for (const quick::Info &i : quick::listSaves(folder, quickFormat()))
                if (std::string b; sa_util::readFile(i.path, b))
                    have.insert(std::move(b));
            std::map<quick::Kind, int> taken;
            int added = 0;
            for (QuickFile &q : found)
            {
                if (++taken[q.info.kind] > quick::kKeep)
                    continue;
                if (!have.insert(q.bytes).second)
                {
                    ++there;
                    continue;
                }
                if (!writeWhole(quick::freshSavePath(folder, q.info), std::vector<uint8_t>(q.bytes.begin(), q.bytes.end())))
                    return -1;
                ++added;
            }
            return added;
        }

        // ---- export -----------------------------------------------------------------------------------------------------------
        Outcome exportSaves(const fs::path &dataDir, const fs::path &destIn)
        {
            const fs::path dir = cardFolder(dataDir);
            std::error_code ec;
            const std::vector<quick::Info> quicks = quick::listSaves(storyQuickSaves(dataDir), quickFormat());
            if (quicks.empty() && (!fs::is_directory(dir, ec) || cardFileNames(dir).empty()))
                return savesFailure("no_card", "there are no saves to export yet: save in the game first");
            fs::path dest = destIn;
            if (fs::is_directory(dest, ec) || dest.empty())
                dest /= pathOf(std::string(g_card.exportName) + "-saves-" + sa_clock::localStamp(kStamp) + ".zip");
            else if (sa_util::lower(u8(dest.extension())) != ".zip")
                dest += ".zip";
            std::vector<sa_debug::Entry> zip;
            int saves = 0;
            for (const std::string &n : cardFileNames(dir))
            {
                sa_debug::Entry e;
                e.name = std::string(g_card.folder) + "/" + zipName(n);
                std::string why;
                if (!readLimited(dir / pathOf(toHostName(n)), kMaxInput, e.data, why))
                    return savesFailure("export_failed", why);
                saves += countsAsSave(n, e.data) ? 1 : 0;
                zip.push_back(std::move(e));
            }
            sa_debug::Entry order; // the card's order, so the saves come back in the same slots
            order.name = std::string(g_card.folder) + "/" + kOrderFile;
            for (const std::string &n : cardFileNames(dir))
            {
                const std::string h = toHostName(n) + "\n";
                order.data.insert(order.data.end(), h.begin(), h.end());
            }
            zip.push_back(std::move(order));
            for (const quick::Info &q : quicks)
            {
                sa_debug::Entry e;
                e.name = std::string(quick::kFolder) + "/" + u8(q.path.filename());
                std::string why;
                if (!readLimited(q.path, kMaxEntry, e.data, why))
                    return savesFailure("export_failed", why);
                zip.push_back(std::move(e));
            }
            if (const uint64_t played = sa_util::playtime::totalSeconds(dataDir, g_card.gameId))
            {
                const std::string t = sa_util::playtime::fileText(played);
                sa_debug::Entry e;
                e.name = sa_util::playtime::kFile;
                e.data.assign(t.begin(), t.end());
                zip.push_back(std::move(e));
            }
            fs::create_directories(dest.parent_path(), ec);
            std::string error;
            if (!sa_debug::writeZip(u8(dest), zip, deflateEntry, error))
                return savesFailure("export_failed", error);
            Outcome o;
            o.ok = true;
            o.json = "{\"result\": \"ok\", \"path\": " + jsonQuote(u8(dest)) + ", \"saves\": " + std::to_string(saves) + ", \"quick\": " + std::to_string(quicks.size()) + ", \"message\": " +
                     jsonQuote("Exported " + counted(static_cast<size_t>(saves), " save", " saves") + (quicks.empty() ? "" : " and " + counted(quicks.size(), " quick save or autosave", " quick saves and autosaves")) + " to " + u8(dest.filename())) + "}";
            return o;
        }

        // ---- export of one save, and of the card as a memory card image --------------------------------------------------------
        // the file to write: `dest` itself (given the extension), or "<base>.<ext>" inside it when it is a folder
        fs::path exportTarget(const fs::path &dest, const std::string &base, const std::string &ext)
        {
            std::error_code ec;
            if (dest.empty() || fs::is_directory(dest, ec))
                return dest / pathOf(base + ext);
            return sa_util::lower(u8(dest.extension())) == ext ? dest : fs::path(dest.string() + ext);
        }

        // "1  Into the Country.b" -> "1_Into_the_Country": a file name every system takes
        std::string fileSafe(const std::string &name)
        {
            std::string out;
            for (char c : name.substr(0, name.size() - (endsB(name) ? 2 : 0)))
            {
                const bool ok = std::isalnum(static_cast<unsigned char>(c)) || c == '-';
                if (ok)
                    out.push_back(c);
                else if (!out.empty() && out.back() != '_')
                    out.push_back('_');
            }
            while (!out.empty() && out.back() == '_')
                out.pop_back();
            return out.empty() ? "save" : out;
        }

        bool readCardItems(const fs::path &dir, const std::vector<std::string> &names, std::vector<formats::Item> &items, std::string &why)
        {
            for (const std::string &n : names)
            {
                formats::Item it;
                it.name = n;
                if (!readLimited(dir / pathOf(toHostName(n)), kMaxEntry, it.data, why))
                    return false;
                items.push_back(std::move(it));
            }
            return true;
        }

        Outcome exportDone(const fs::path &dest, int saves, const std::string &what)
        {
            Outcome o;
            o.ok = true;
            o.json = "{\"result\": \"ok\", \"path\": " + jsonQuote(u8(dest)) + ", \"saves\": " + std::to_string(saves) + ", \"message\": " +
                     jsonQuote("Exported " + what + " to " + u8(dest.filename())) + "}";
            return o;
        }

        // One save (the file called `name` on the card) with the folder's icon files and data file, as a folder zip ("zip") or a
        // .psu ("psu"). The gallery and the other saves are not part of it.
        Outcome exportOneSave(const fs::path &dataDir, std::string name, const fs::path &destIn, const std::string &format)
        {
            const fs::path dir = cardFolder(dataDir);
            std::error_code ec;
            const std::vector<std::string> all = fs::is_directory(dir, ec) ? cardFileNames(dir) : std::vector<std::string>();
            if (g_card.saveSize && std::find(all.begin(), all.end(), name) == all.end())
                name = fromHostName(name); // backup.py lists the names as they are on the host ("1%3A In the beginning")
            if (std::find(all.begin(), all.end(), name) == all.end() || isSupportFile(name) || name[0] == '.')
                return savesFailure("no_save", "that save is not on the card (any more)");
            if (format != "zip" && format != "psu")
                return savesFailure("usage", "unknown export format " + format);
            std::vector<std::string> names;
            for (const std::string &n : all)
                if (n == name || (isSupportFile(n) && sa_util::lower(n) != "gallery.dat"))
                    names.push_back(n);
            std::vector<formats::Item> items;
            std::string why;
            if (!readCardItems(dir, names, items, why))
                return savesFailure("export_failed", why);
            const std::vector<uint8_t> &saved = items[size_t(std::find(names.begin(), names.end(), name) - names.begin())].data;
            if (g_card.saveSize ? !gameTakes(saved) : !isSave(saved))
                return savesFailure("export_failed", name + " is not a PS2 save (it does not have the save header)");
            const fs::path dest = exportTarget(destIn, std::string(g_card.exportName) + "-save-" + fileSafe(name) + "-" + sa_clock::localStamp("%Y%m%d"), "." + format);
            std::vector<uint8_t> bytes;
            if (format == "psu")
            {
                if (!formats::buildPsu(g_card.folder, items, sa_clock::localStamp("%Y%m%d%H%M%S"), bytes, why))
                    return savesFailure("export_failed", why);
                fs::create_directories(dest.parent_path(), ec);
                if (!writeWhole(dest, bytes))
                    return savesFailure("export_failed", "can't write " + u8(dest));
            }
            else
            {
                std::vector<sa_debug::Entry> zip;
                std::string orderText;
                for (formats::Item &i : items)
                {
                    orderText += toHostName(i.name) + "\n";
                    zip.push_back({std::string(g_card.folder) + "/" + zipName(i.name), std::move(i.data), false});
                }
                sa_debug::Entry order;
                order.name = std::string(g_card.folder) + "/" + kOrderFile;
                order.data.assign(orderText.begin(), orderText.end());
                zip.push_back(std::move(order));
                fs::create_directories(dest.parent_path(), ec);
                std::string error;
                if (!sa_debug::writeZip(u8(dest), zip, deflateEntry, error))
                    return savesFailure("export_failed", error);
            }
            return exportDone(dest, 1, "the save " + name.substr(0, name.size() - (endsB(name) ? 2 : 0)));
        }

        // A quick save or autosave (docs/SAVES.md) as the game's own save file, which every import takes: the lines of ours behind it stay out.
        Outcome exportQuickSave(const fs::path &dataDir, const std::string &name, const fs::path &destIn)
        {
            std::string bytes, why;
            quick::Info info;
            if (!isSafeRelPath(name) || name.find('/') != std::string::npos || !sa_util::readFile(storyQuickSaves(dataDir) / pathOf(name), bytes))
                return savesFailure("no_save", "that save is gone");
            const quick::Format form = quickFormat();
            if (!quick::readSaveInfo(bytes, info, form))
                return savesFailure("export_failed", (form.problem ? form.problem : &quick::saveProblem)(bytes));
            // [stories] a save file on its own cannot go back into a folder, so theirs stays the quick save it is, which import takes
            const bool whole = g_card.saveSize != 0;
            const fs::path dest = exportTarget(destIn, std::string(g_card.exportName) + "-" + (info.kind == quick::Kind::Auto ? "autosave" : "quick-save") + sa_clock::localStamp("-%Y%m%d-%H%M%S", info.time), whole ? quick::kEnding : ".b");
            std::error_code ec;
            fs::create_directories(dest.parent_path(), ec);
            if (!writeWhole(dest, std::vector<uint8_t>(bytes.begin(), whole ? bytes.end() : bytes.begin() + quick::kSaveSize)))
                return savesFailure("export_failed", "can't write " + u8(dest));
            return exportDone(dest, 1, "the save " + info.title);
        }

        // The card as a PS2 memory card image (8 MB, PCSX2's raw form) with the game's folder on it.
        Outcome exportCardImage(const fs::path &dataDir, const fs::path &destIn)
        {
            const fs::path dir = cardFolder(dataDir);
            std::error_code ec;
            if (!fs::is_directory(dir, ec) || cardFileNames(dir).empty())
                return savesFailure("no_card", "there are no saves to export yet: save in the game first");
            std::vector<formats::Item> items;
            std::string why;
            if (!readCardItems(dir, cardFileNames(dir), items, why))
                return savesFailure("export_failed", why);
            int saves = 0;
            for (const formats::Item &i : items)
                saves += countsAsSave(i.name, i.data) ? 1 : 0;
            std::vector<uint8_t> image;
            if (!formats::buildCardImage(g_card.folder, items, sa_clock::localStamp("%Y%m%d%H%M%S"), image, why))
                return savesFailure("export_failed", why);
            const fs::path dest = exportTarget(destIn, std::string(g_card.exportName) + "-memory-card-" + sa_clock::localStamp("%Y%m%d"), ".ps2");
            fs::create_directories(dest.parent_path(), ec);
            if (!writeWhole(dest, image))
                return savesFailure("export_failed", "can't write " + u8(dest));
            return exportDone(dest, saves, std::to_string(saves) + (saves == 1 ? " save" : " saves") + " as a memory card image");
        }

        // ---- import -------------------------------------------------------------------------------------------------------------
        struct Candidate
        {
            std::string origin;       // the name it had in the source
            std::vector<uint8_t> data;
            std::string title;
            int preferred = 0;        // the slot it came from, when the name says
        };

        std::string sizeWhy(const File &f)
        {
            if (isSave(f.data))
                return f.rel + " is a PC save or one from another release: this game cannot load it (only saves of the PS2 USA version)";
            if (f.data.size() == kSaveSize)
                return f.rel + " is the size of a PS2 save but does not start with the save header (BLOCK)";
            return f.rel + " is " + std::to_string(f.data.size()) + " bytes: a PS2 save is " + std::to_string(kSaveSize) +
                   " (a PC save of another version can't be used as it is)";
        }

        // THE call site for a PC save (GTASAsf<n>.b, a PC version word): turn it into the PS2 save it stands for. While this
        // answers false the import lists the file as refused (sizeWhy). A converter (launcher/model/save_convert.h) is called
        // from here and nowhere else: return true with the 202,752 byte PS2 save in `ps2`.
        bool convertPcSave(const std::vector<uint8_t> &pc, std::vector<uint8_t> &ps2, std::string &why)
        {
            (void)pc;
            (void)ps2;
            why.clear();
            return false;
        }

        // a PC save the converter turned into a PS2 one becomes a candidate like the others
        bool addConvertedPc(const File &f, std::vector<Candidate> &saves)
        {
            std::vector<uint8_t> ps2;
            std::string why;
            if (!isSave(f.data) || !convertPcSave(f.data, ps2, why) || !isSave(ps2) || !gameLoads(ps2))
                return false;
            Candidate c;
            c.origin = leafName(f.rel);
            c.title = saveTitle(ps2);
            c.preferred = slotNumber(c.origin) ? slotNumber(c.origin) : pcSlot(c.origin);
            c.data = std::move(ps2);
            saves.push_back(std::move(c));
            return true;
        }

        // the files of the game's folder in a source, by the card's name
        struct FolderPick
        {
            std::map<std::string, const File *> files;
            size_t saves = 0;
            std::vector<std::string> damaged; // [stories] save files the game would not take: left out
        };
        FolderPick gameFolderIn(const Source &src)
        {
            FolderPick p;
            // [stories] the chosen folder itself is another game's on a memory card ("BASLUS-..."): its loose files are not ours
            const std::string chosen = sa_util::upper(src.chosen);
            const bool foreign = g_card.saveSize && chosen.size() > 6 && chosen[0] == 'B' && chosen[6] == '-' && chosen != sa_util::upper(g_card.folder);
            for (const File &f : src.files) // a file on its own is no save of such a game
            {
                const std::string folder = leafName(parentOf(f.rel));
                // the game's folder, or the chosen folder is it
                if (sa_util::upper(folder) != sa_util::upper(g_card.folder) && !(folder.empty() && src.kind != "save file" && !foreign))
                    continue;
                const std::string name = leafName(f.rel);
                if (g_card.saveSize && !isSupportFile(name) && !gameTakes(f.data))
                    p.damaged.push_back(name);
                else if (p.files.emplace(name, &f).second && !isSupportFile(name))
                    ++p.saves;
            }
            return p;
        }

        // [stories] the title of this launcher the save belongs to instead; null: none of them
        const char *otherTitleOf(const fs::path &path)
        {
            const CardGame mine = g_card;
            const char *found = nullptr;
            for (int i = 0; i < mine.otherCount && !found; ++i)
            {
                g_card = mine.others[i];
                Source src;
                std::string why;
                if (!loadSource(path, src, why))
                    continue;
                QuickFile q;
                if (gameFolderIn(src).saves || std::any_of(src.files.begin(), src.files.end(), [&](const File &f) { return gameTakes(f.data) || asQuickSave(f, q); }))
                    found = mine.others[i].title;
            }
            g_card = mine;
            return found;
        }

        // a game whose save files belong together: the folder in the source takes the place of the one on the card
        Outcome importFolder(const fs::path &dataDir, const Source &src, const fs::path &path)
        {
            FolderPick pick = gameFolderIn(src);
            std::map<std::string, const File *> &files = pick.files;
            const size_t saves = pick.saves;
            std::vector<QuickFile> quicks;
            if (g_card.saveSize)
                for (const File &f : src.files)
                    if (QuickFile q; asQuickSave(f, q))
                        quicks.push_back(std::move(q));
            if (!saves && quicks.empty())
            {
                if (const char *other = otherTitleOf(path))
                    return savesFailure("other_title", std::string("That is a save of ") + other + ". Open the " + other + " tab and import it there. Nothing was changed.");
                if (!pick.damaged.empty())
                    return savesFailure("no_save", pick.damaged.front() + " is damaged or not a save of this game. Nothing was changed.");
            }
            // [stories] the game lists the saves behind the folder's own three files: what the source lacks of them stays as it is on the card
            std::vector<File> kept;
            if (g_card.saveSize && saves)
            {
                std::vector<std::string> names;
                for (const std::string &n : cardFileNames(cardFolder(dataDir)))
                    if (isSupportFile(n) && !files.count(n))
                        names.push_back(n);
                kept.reserve(names.size());
                for (const std::string &n : names)
                {
                    File f{n, {}};
                    std::string why;
                    if (!readLimited(cardFolder(dataDir) / pathOf(toHostName(n)), kMaxEntry, f.data, why))
                        return savesFailure("import_failed", why + "; nothing was imported");
                    kept.push_back(std::move(f));
                    files.emplace(n, &kept.back());
                }
                if (files.size() < saves + 3)
                    return savesFailure("no_folder", std::string("The save's folder is not complete: icon.sys and the files beside it are missing, and the game would not list the save. Choose the whole folder ") + g_card.folder + ", or save in the game once first.");
            }
            if (!saves && quicks.empty())
                return savesFailure("no_save", std::string("No PS2 save of this game found in that ") + src.kind + ". Its folder on a memory card is " + g_card.folder + ".");
            std::string backupName;
            if (!cardEntries(dataDir).empty())
            {
                backupName = "before-import-" + sa_clock::localStamp(kStamp);
                if (const Outcome b = backup(dataDir, backupName, true); !b.ok)
                    return savesFailure("backup_failed", "can't back up your saves first (" + b.errorMessage + "); nothing was imported");
            }
            int quickThere = 0;
            const int quickAdded = quicks.empty() ? 0 : addQuickSaves(storyQuickSaves(dataDir), quicks, quickThere);
            if (quickAdded < 0)
                return savesFailure("import_failed", "can't write a quick save into the memory card's folder");
            const std::string backedUp = backupName.empty() ? "" : " Your saves were backed up first (" + backupName + ").";
            std::string quickText = quickAdded ? counted(size_t(quickAdded), " quick save or autosave.", " quick saves and autosaves.") : std::string();
            if (!saves)
            {
                Outcome o;
                o.ok = true;
                o.json = "{\"result\": \"ok\", \"message\": " + jsonQuote(quickAdded ? "Imported " + quickText + backedUp : std::string("Nothing new to import.")) +
                         ", \"saves\": 0, \"quick\": " + std::to_string(quickAdded) + ", \"backup\": " + jsonQuote(backupName) + ", \"kind\": " + jsonQuote(src.kind) + "}";
                return o;
            }
            // whole beside it first, so a full disk changes nothing on the card
            const fs::path dir = cardFolder(dataDir), fresh = dataDir / "mc0" / ".import";
            std::error_code ec;
            fs::remove_all(fresh, ec);
            std::vector<std::string> order;
            for (const std::string &n : src.order)
                if (files.count(n) && std::find(order.begin(), order.end(), n) == order.end())
                    order.push_back(n);
            for (const File &f : kept) // as they stood on the card
                order.push_back(f.rel);
            for (const auto &[name, file] : files)
            {
                if (std::find(order.begin(), order.end(), name) == order.end())
                    order.push_back(name);
                if (!writeWhole(fresh / pathOf(toHostName(name)), file->data))
                {
                    fs::remove_all(fresh, ec);
                    return savesFailure("import_failed", "can't write " + name + " into the memory card");
                }
            }
            if (g_card.saveSize) // the folder's own files are the first on the card, whatever the source says
                std::stable_partition(order.begin(), order.end(), [](const std::string &n) { return isSupportFile(n); });
            writeOrder(fresh, order);
            fs::remove_all(dir, ec);
            fs::rename(fresh, dir, ec);
            if (ec)
                return savesFailure("import_failed", "can't put the saves on the memory card" + (backupName.empty() ? std::string() : " (restore " + backupName + ")"));
            if (src.played > sa_util::playtime::totalSeconds(dataDir, g_card.gameId))
                sa_util::playtime::adoptSeconds(dataDir, g_card.gameId, src.played);
            if (quickAdded)
                quickText = " Also " + quickText;
            if (!pick.damaged.empty())
                quickText += " Left out, damaged or not a save: " + sa_util::join(pick.damaged, ", ") + ".";
            Outcome o;
            o.ok = true;
            o.json = "{\"result\": \"ok\", \"message\": " +
                     jsonQuote("Imported " + counted(saves, " save", " saves") + "." + quickText + backedUp) +
                     ", \"saves\": " + std::to_string(saves) + (g_card.saveSize ? ", \"quick\": " + std::to_string(quickAdded) : "") + ", \"backup\": " + jsonQuote(backupName) + ", \"kind\": " + jsonQuote(src.kind) + "}";
            return o;
        }

        Outcome importSaves(const fs::path &dataDir, const fs::path &path)
        {
            Source src;
            std::string why;
            if (!loadSource(path, src, why))
            {
                if (const char *other = otherTitleOf(path)) // a .psu or a card image of the other city
                    return savesFailure("other_title", std::string("That is a save of ") + other + ". Open the " + other + " tab and import it there. Nothing was changed.");
                return savesFailure("import_failed", why);
            }
            if (g_card.saveFile)
                return importFolder(dataDir, src, path);

            std::vector<Candidate> saves;
            std::vector<std::string> rejected;
            std::vector<const File *> support;
            std::set<std::string> otherFolders;
            std::vector<QuickFile> quicks;
            for (const File &f : src.files)
            {
                if (QuickFile q; asQuickSave(f, q))
                {
                    if (("/" + f.rel).find("/mc0_freeroam/") == std::string::npos) // free roam's own stay out of the story's
                        quicks.push_back(std::move(q));
                    continue;
                }
                const std::string name = leafName(f.rel), folder = leafName(parentOf(f.rel));
                if (!folder.empty() && !isSaveFolderName(folder) && src.kind == "memory card")
                    continue;
                if (isSave(f.data) && gameLoads(f.data))
                {
                    Candidate c;
                    c.origin = name;
                    c.data = f.data;
                    c.title = saveTitle(f.data);
                    c.preferred = slotNumber(name) ? slotNumber(name) : pcSlot(name);
                    saves.push_back(std::move(c));
                }
                else if (!isSupportFile(name) && addConvertedPc(f, saves))
                    continue;
                else if ((isSave(f.data) || endsB(name)) && !isSupportFile(name))
                    rejected.push_back(sizeWhy(f));
                else if (isSupportFile(name) && (folder.empty() || isSaveFolderName(folder)))
                    support.push_back(&f);
            }
            if (saves.empty() && quicks.empty())
            {
                std::string msg = "No PS2 save found in that " + src.kind + ".";
                if (!rejected.empty())
                    msg += " " + rejected.front() + ".";
                else
                    msg += " A save file starts with BLOCK and is " + std::to_string(kSaveSize) + " bytes (for example \"1  Into the Country.b\").";
                return savesFailure("no_save", msg);
            }

            const fs::path dir = cardFolder(dataDir);
            std::error_code ec;
            std::vector<std::string> existing;
            if (fs::is_directory(dir, ec))
                existing = cardFileNames(dir);

            // never overwrite: the card as it is goes into a backup first
            std::string backupName;
            if (!cardEntries(dataDir).empty())
            {
                backupName = "before-import-" + sa_clock::localStamp(kStamp);
                const Outcome b = backup(dataDir, backupName, true);
                if (!b.ok)
                    return savesFailure("backup_failed", "can't back up your saves first (" + b.errorMessage + "); nothing was imported");
            }

            int quickThere = 0;
            const int quickAdded = addQuickSaves(storyQuickSaves(dataDir), quicks, quickThere); // they need no slot: first, also when the card is full
            if (quickAdded < 0)
                return savesFailure("import_failed", "can't write a quick save into the memory card's folder");

            // slots in use, and what is there already (the same bytes are not added twice)
            std::set<int> used;
            std::vector<std::vector<uint8_t>> have;
            for (const std::string &n : existing)
            {
                if (isSupportFile(n))
                    continue;
                if (slotNumber(n))
                    used.insert(slotNumber(n));
                std::vector<uint8_t> b;
                std::string ignore;
                if (readLimited(dir / pathOf(toHostName(n)), kMaxEntry, b, ignore))
                    have.push_back(std::move(b));
            }

            std::vector<std::string> added, skipped, written; // names of the saves, of the duplicates, of every file written
            std::vector<std::string> newNames;
            for (Candidate &c : saves)
            {
                if (std::find(have.begin(), have.end(), c.data) != have.end())
                {
                    skipped.push_back(c.title.empty() ? c.origin : c.title);
                    continue;
                }
                int slot = 0;
                if (c.preferred >= 1 && c.preferred <= kMaxSlots && !used.count(c.preferred))
                    slot = c.preferred;
                for (int s = 1; !slot && s <= kMaxSlots; ++s)
                    if (!used.count(s))
                        slot = s;
                if (!slot)
                {
                    return savesFailure("slots_full", "All " + std::to_string(kMaxSlots) + " save slots are in use; " + (quickAdded ? counted(static_cast<size_t>(quickAdded), " quick save or autosave was imported, ", " quick saves and autosaves were imported, ") : std::string()) + "nothing more was imported" +
                                                     (backupName.empty() ? "" : " (your saves were backed up first as " + backupName + ")"));
                }
                used.insert(slot);
                const std::string title = c.title.empty() ? "Imported save" : c.title;
                const std::string name = std::to_string(slot) + "  " + title + ".b";
                if (!writeWhole(dir / pathOf(toHostName(name)), c.data))
                    return savesFailure("import_failed", "can't write " + name + " into the memory card");
                have.push_back(c.data);
                added.push_back(name);
                newNames.push_back(name);
            }

            // the folder's own files (icon, gallery, the data file): only the ones the card does not have
            std::vector<std::string> newSupport;
            for (const File *f : support)
            {
                std::string name = leafName(f->rel);
                if (sa_util::upper(name) == sa_util::upper(g_card.folder))
                    name = g_card.folder;
                if (std::find(existing.begin(), existing.end(), name) != existing.end() || fs::exists(dir / pathOf(toHostName(name)), ec))
                    continue;
                if (!writeWhole(dir / pathOf(toHostName(name)), f->data))
                    return savesFailure("import_failed", "can't write " + name + " into the memory card");
                newSupport.push_back(name);
            }

            // the card's order: what was there, then the folder's own files, the new saves by slot (the game lists a folder in
            // this order; MemoryCard.cpp reads .ps2x-order), the gallery last as the game writes it
            std::vector<std::string> order = existing;
            auto rank = [](const std::string &n) {
                const std::string l = sa_util::lower(n);
                return l == "icon.sys" ? 0 : (sa_util::endsWith(l, ".icn") || sa_util::endsWith(l, ".ico")) ? 1 : sa_util::upper(n) == sa_util::upper(g_card.folder) ? 2 : l == "gallery.dat" ? 4 : 3;
            };
            std::vector<std::string> fresh = newSupport;
            fresh.insert(fresh.end(), newNames.begin(), newNames.end());
            auto place = [&](const std::string &n) { // where the source listed it (its own card order), else after those, by name
                const auto it = std::find(src.order.begin(), src.order.end(), n);
                return it == src.order.end() ? src.order.size() : static_cast<size_t>(it - src.order.begin());
            };
            std::stable_sort(fresh.begin(), fresh.end(), [&](const std::string &a, const std::string &b) {
                if (rank(a) != rank(b))
                    return rank(a) < rank(b);
                return place(a) != place(b) ? place(a) < place(b) : a < b;
            });
            // new support files go before the saves already there only when the folder had none
            order.insert(order.end(), fresh.begin(), fresh.end());
            if (!added.empty() || !newSupport.empty())
                writeOrder(dir, order);

            if (src.played > sa_util::playtime::totalSeconds(dataDir, g_card.gameId)) // the same player's other device: the larger, never the sum
                sa_util::playtime::adoptSeconds(dataDir, g_card.gameId, src.played);

            std::string message;
            if (added.empty())
                message = quickAdded ? "" : skipped.empty() && !quickThere ? "Nothing new to import." : "That save is already on the card.";
            else
            {
                message = "Imported " + std::to_string(added.size()) + (added.size() == 1 ? " save: " : " saves: ");
                for (size_t i = 0; i < added.size(); ++i)
                    message += (i ? ", " : "") + added[i].substr(0, added[i].size() - 2);
                message += ".";
            }
            if (quickAdded)
                message += (message.empty() ? "Imported " : " Also ") + counted(static_cast<size_t>(quickAdded), " quick save or autosave.", " quick saves and autosaves.");
            if (!added.empty() || quickAdded)
            {
                if (!skipped.empty())
                    message += " " + std::to_string(skipped.size()) + " already there.";
                if (!rejected.empty())
                    message += " " + std::to_string(rejected.size()) + " file(s) were not saves and were left out.";
                if (!backupName.empty())
                    message += " Your saves were backed up first (" + backupName + ").";
            }
            Outcome o;
            o.ok = true;
            o.json = "{\"result\": \"ok\", \"message\": " + jsonQuote(message) + ", \"imported\": " + jsonList(added) + ", \"quick\": " + std::to_string(quickAdded) + ", \"skipped\": " +
                     jsonList(skipped) + ", \"rejected\": " + jsonList(rejected) + ", \"backup\": " + jsonQuote(backupName) + ", \"kind\": " +
                     jsonQuote(src.kind) + "}";
            return o;
        }
    }

    void setCard(const CardGame &game) { g_card = game; }

    sa_util::quicksave::Format quickFormat()
    {
        if (!g_card.saveSize)
            return {}; // San Andreas'
        sa_util::quicksave::Format f;
        f.size = g_card.saveSize;
        f.problem = &quickProblem;
        f.header = [](const std::string &, sa_util::quicksave::Info &) {}; // the page shows our own lines only
        if (g_card.quickMark)
            f.mark = g_card.quickMark;
        return f;
    }

    namespace
    {
        // [stories] what of a card goes into the file of all titles: everything on mc0, quick saves too
        bool readTitleCard(const TitleCard &t, std::vector<sa_debug::Entry> &zip, int &saves, std::string &why)
        {
            std::vector<std::string> names;
            for (const CardEntry &e : cardEntries(t.data))
            {
                if (e.dir || !onCard(e.rel, "mc0") || e.rel.rfind("mc0/.", 0) == 0 || sa_util::endsWith(e.rel, ".part"))
                    continue;
                sa_debug::Entry z;
                z.name = t.id + "/" + e.rel;
                if (!readLimited(e.full, kMaxEntry, z.data, why))
                    return false;
                names.push_back(e.rel);
                zip.push_back(std::move(z));
            }
            saves = countSaves(names);
            return true;
        }

        std::string titleSaves(const TitleCard &t, int saves) { return std::string(t.card.title ? t.card.title : t.id.c_str()) + " (" + counted(size_t(saves), " save", " saves") + ")"; }

        // a title before this one has the same data folder (VCS_DATA_DIR gives all titles one)
        bool sharesFolder(const std::vector<TitleCard> &titles, size_t i)
        {
            return std::any_of(titles.begin(), titles.begin() + static_cast<long>(i), [&](const TitleCard &o) { return o.data == titles[i].data; });
        }

        Outcome exportTitlesTo(const std::vector<TitleCard> &titles, const fs::path &to)
        {
            std::vector<sa_debug::Entry> zip;
            std::vector<std::string> what;
            std::string why;
            int all = 0;
            for (size_t i = 0; i < titles.size(); ++i)
            {
                const TitleCard &t = titles[i];
                if (sharesFolder(titles, i))
                    continue; // it is in the file already
                setCard(t.card);
                int saves = 0;
                const size_t before = zip.size();
                if (!readTitleCard(t, zip, saves, why))
                    return savesFailure("export_failed", why);
                if (zip.size() > before)
                    what.push_back(titleSaves(t, saves));
                all += saves;
            }
            if (zip.empty())
                return savesFailure("no_card", "there are no saves to back up yet: save in the game first");
            const std::string note = "The saves of each game as they are on its memory card. Put them back in the launcher: Saves > Restore both games.\n";
            zip.push_back({"README.txt", std::vector<uint8_t>(note.begin(), note.end()), false});
            const fs::path dest = exportTarget(to, "GTAStories-saves-both-" + sa_clock::localStamp(kStamp), ".zip");
            std::error_code ec;
            fs::create_directories(dest.parent_path(), ec);
            if (!sa_debug::writeZip(u8(dest), zip, deflateEntry, why))
                return savesFailure("export_failed", why);
            Source back; // what was written has to read back
            if (!loadZip(dest, back, why, true) || back.files.size() != zip.size())
                return savesFailure("export_failed", "the backup file could not be read back" + (why.empty() ? "" : " (" + why + ")"));
            return exportDone(dest, all, sa_util::join(what, " and "));
        }

        Outcome restoreTitlesFrom(const std::vector<TitleCard> &titles, const fs::path &file)
        {
            Source src;
            std::string why;
            if (!loadZip(file, src, why, true))
                return savesFailure("bad_backup", why + ". Nothing was changed.");
            // which file goes where: <id>/mc0/<folder>/<file>
            std::vector<std::vector<const File *>> parts(titles.size());
            for (const File &f : src.files)
                for (size_t i = 0; i < titles.size(); ++i)
                    if (sa_util::startsWith(f.rel, titles[i].id + "/mc0/") && std::count(f.rel.begin(), f.rel.end(), '/') >= 3)
                        parts[i].push_back(&f);
            const auto inCard = [&](size_t i, const File *f) { return pathOf(f->rel.substr(titles[i].id.size() + 5)); };
            if (std::all_of(parts.begin(), parts.end(), [](const auto &p) { return p.empty(); }))
                return savesFailure("bad_backup", "That file is not a backup of both games. For a save of one game use Import. Nothing was changed.");
            const auto staging = [&](size_t i) { return titles[i].data / "mc0" / ".restore"; };
            std::error_code ec;
            const auto dropStaging = [&] {
                for (size_t i = 0; i < titles.size(); ++i)
                    fs::remove_all(staging(i), ec);
            };
            dropStaging();
            // a copy of what is there first, of every title, and the new files whole beside the cards: until here nothing has changed
            const std::string name = "before-restore-" + sa_clock::localStamp(kStamp);
            std::vector<fs::path> copied;
            for (size_t i = 0; i < titles.size(); ++i)
                if (!parts[i].empty() && !cardEntries(titles[i].data).empty() && std::find(copied.begin(), copied.end(), titles[i].data) == copied.end())
                {
                    setCard(titles[i].card);
                    if (const Outcome b = backup(titles[i].data, name, true); !b.ok)
                        return savesFailure("backup_failed", "Your saves could not be backed up first (" + b.errorMessage + "). Nothing was changed.");
                    copied.push_back(titles[i].data);
                }
            for (size_t i = 0; i < titles.size(); ++i)
                for (const File *f : parts[i])
                    if (!writeWhole(staging(i) / inCard(i, f), f->data))
                    {
                        dropStaging();
                        return savesFailure("restore_failed", "can't write " + f->rel + ". Nothing was changed.");
                    }
            std::vector<std::string> what;
            int all = 0;
            for (size_t i = 0; i < titles.size(); ++i)
            {
                if (parts[i].empty())
                    continue;
                std::vector<fs::path> folders;
                for (const auto &e : fs::directory_iterator(staging(i), ec))
                    folders.push_back(e.path());
                for (const fs::path &from : folders)
                {
                    const fs::path to = titles[i].data / "mc0" / from.filename();
                    fs::remove_all(to, ec);
                    fs::rename(from, to, ec);
                    if (ec)
                        return savesFailure("restore_failed", "can't put " + u8(from.filename()) + " on the memory card" + (!copied.empty() ? " (your saves from before are in the backup " + name + ")" : ""));
                }
                setCard(titles[i].card);
                std::vector<std::string> names;
                for (const File *f : parts[i])
                    names.push_back(f->rel.substr(titles[i].id.size() + 1));
                const int saves = countSaves(names);
                all += saves;
                what.push_back(titleSaves(titles[i], saves));
            }
            dropStaging();
            Outcome o;
            o.ok = true;
            o.json = "{\"result\": \"ok\", \"saves\": " + std::to_string(all) + ", \"backup\": " + jsonQuote(!copied.empty() ? name : "") + ", \"message\": " +
                     jsonQuote("Restored " + sa_util::join(what, " and ") + "." + (!copied.empty() ? " Your saves from before are in the backup " + name + "." : "")) + "}";
            return o;
        }
    }

    namespace
    {
        Outcome titlesJob(Outcome (*job)(const std::vector<TitleCard> &, const fs::path &), const std::vector<TitleCard> &titles, const fs::path &file)
        {
            try
            {
                return job(titles, file);
            }
            catch (const std::exception &e)
            {
                return savesFailure("error", e.what());
            }
        }
    }

    Outcome exportTitles(const std::vector<TitleCard> &titles, const fs::path &dest) { return titlesJob(exportTitlesTo, titles, dest); }
    Outcome restoreTitles(const std::vector<TitleCard> &titles, const fs::path &file) { return titlesJob(restoreTitlesFrom, titles, file); }

    namespace
    {
        // DiscTailor's library can be open on another thread. Never change its
        // selected g_card while checking a transfer for a different title.
        using TransferTitle = core::cards::Title;
        struct CardPlan
        {
            int saves = 0;
            std::set<char> slots;
            std::map<fs::path, const File *> files;
        };

        bool transferSave(const TransferTitle &t, const File &file, bool quickSave)
        {
            const auto &data = file.data;
            const size_t size = t.size ? t.size : quick::kSaveSize;
            if (data.size() < size || (!quickSave && data.size() != size))
                return false;
            if (quickSave)
            {
                const char *mark = t.quickMark ? t.quickMark : quick::kMark;
                if (data.size() - size < std::strlen(mark) || std::memcmp(data.data() + size, mark, std::strlen(mark)))
                    return false;
            }
            if (!t.size)
                return !*quick::saveProblem(std::string(data.begin(), data.begin() + size));
            CardGame card;
            card.saveSize = t.size;
            card.saveTag = t.tag;
            return !*slotProblem(data.data(), data.size(), card);
        }

        bool planEntry(CardPlan &plan, const TransferTitle &t, const File &file, bool quickSave)
        {
            std::string name = leafName(file.rel);
            const std::string lower = sa_util::lower(name);
            if (quickSave)
            {
                if (!sa_util::endsWith(name, quick::kEnding) || name.front() == '.' ||
                    name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-.") != std::string::npos)
                    return false;
                ++plan.saves; // the embedded title marker and checksum already matched
            }
            else if (name == kOrderFile)
            {
                if (file.data.size() > 65536)
                    return false;
                for (const auto &line : sa_util::splitParts(std::string(file.data.begin(), file.data.end()), '\n'))
                {
                    const std::string n = sa_util::trimChars(line, "\r");
                    if (!n.empty() && (!safeTransferPath(n) || n.find('/') != std::string::npos))
                        return false;
                }
            }
            else if (name.front() >= '1' && name.front() <= '8')
            {
                if (name.size() < 2 || (name[1] != ' ' && lower.compare(1, 3, "%3a") != 0) ||
                    !plan.slots.insert(name.front()).second || (!t.size && !endsB(name)) || !transferSave(t, file, false))
                    return false;
                if (!t.size)
                    name = toHostName(name); // Stories already uses host names in the ZIP
                ++plan.saves;
            }
            else if (name != t.folder && lower != "icon.sys" && lower != "icon" && lower != "gallery.dat" &&
                     !sa_util::endsWith(lower, ".icn") && !sa_util::endsWith(lower, ".ico"))
                return false;
            return plan.files.emplace(pathOf(quickSave ? quick::kFolder : t.folder) / pathOf(name), &file).second;
        }

        bool emptyCard(const fs::path &projects, const fs::path &rel)
        {
            fs::path path = projects.parent_path();
            for (const auto &part : projects.filename() / rel)
            {
                path /= part;
                const auto status = fs::symlink_status(path);
                if (!fs::exists(status))
                    return true;
                if (!fs::is_directory(status))
                    return false;
            }
            for (const auto &child : fs::directory_iterator(path))
                if (!fs::is_directory(child.symlink_status()) || !fs::is_empty(child.path()))
                    return false;
            return true;
        }

        // Stage and verify the entire batch before claiming any destination.
        // Never replace an existing file, even if it arrived after preflight.
        struct TransferWrites
        {
            fs::path stage;
            std::vector<fs::path> created;
            bool committed = false;

            ~TransferWrites()
            {
                std::error_code ec;
                if (!committed)
                    for (auto it = created.rbegin(); it != created.rend(); ++it)
                        fs::remove(*it, ec); // only our files and empty directories
                if (!stage.empty())
                    fs::remove_all(stage, ec);
            }

            bool publish(const fs::path &projects, const std::map<fs::path, const File *> &entries)
            {
                const auto tmp = projects.parent_path() / (".transfer-cards-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
                if (!fs::create_directory(tmp))
                    return false;
                stage = tmp;
                for (const auto &[rel, file] : entries)
                {
                    const fs::path target = stage / rel;
                    fs::create_directories(target.parent_path());
                    std::vector<uint8_t> back;
                    std::string why;
                    if (!sa_util::writeFile(target, file->data) || !readLimited(target, kMaxEntry, back, why) || back != file->data)
                        return false;
                }
                for (const auto &[rel, file] : entries)
                {
                    fs::path path = projects.parent_path();
                    for (const auto &part : projects.filename() / rel.parent_path())
                    {
                        path /= part;
                        if (!fs::is_directory(fs::symlink_status(path)))
                        {
                            if (!fs::create_directory(path))
                                return false;
                            created.push_back(path);
                        }
                    }
                    fs::path target = projects / rel;
                    created.reserve(created.size() + 1);
#if defined(__ANDROID__) || defined(SA_TEST_EXCLUSIVE_SAVES)
                    // Android can deny links even within private storage. C11 x
                    // reserves a new file exclusively. Track it before writing
                    // so any short write, close or readback error rolls it back.
                    auto *out = std::fopen(target.c_str(), "wbx");
                    if (!out)
                        return false;
                    created.push_back(std::move(target));
                    const auto &bytes = file->data;
                    const size_t n = bytes.empty() ? 0 : std::fwrite(bytes.data(), 1, bytes.size(), out);
                    std::vector<uint8_t> back;
                    std::string why;
                    if (std::fclose(out) != 0 || n != bytes.size() || !readLimited(created.back(), kMaxEntry, back, why) || back != bytes)
                        return false;
#else
                    fs::create_hard_link(stage / rel, target);
                    created.push_back(std::move(target));
#endif
                }
                committed = true;
                return true;
            }
        };
    }

    Outcome importSavesOnly(const fs::path &projects, const fs::path &archive, bool install)
    {
        const auto invalid = [] { return savesFailure("bad_backup", "Invalid or unsupported saves ZIP."); };
        try
        {
            Source src;
            std::string why;
            if (!projects.is_absolute() || !projects.has_filename() || !loadZip(archive, src, why, true, true))
                return invalid();
            bool combined = false;
            std::map<const TransferTitle *, CardPlan> plans;
            for (const File &f : src.files)
            {
                if (f.rel == "README.txt" || f.rel == kManifest || f.rel == sa_util::playtime::kFile)
                    continue;
                const auto parts = sa_util::splitParts(f.rel, '/');
                const bool prefixed = parts.size() == 4;
                if (!(parts.size() == 2 || ((prefixed || parts.size() == 3) && parts[parts.size() - 3] == "mc0")) ||
                    (!plans.empty() && combined != prefixed))
                    return invalid();
                combined = prefixed;
                const std::string &folder = parts[parts.size() - 2];
                const bool isQuick = folder == quick::kFolder;
                const TransferTitle *found = nullptr;
                for (const auto *t : core::cards::all)
                    if ((!combined || (parts.front() == t->id && t->size)) && (isQuick ? transferSave(*t, f, true) : folder == t->folder))
                        found = t;
                if (!found || (!combined && !plans.empty() && !plans.count(found)) || !planEntry(plans[found], *found, f, isQuick))
                    return invalid();
            }
            std::map<fs::path, const File *> entries;
            std::string summary = install ? "Imported saves" : "Verified saves";
            for (const auto *t : core::cards::all)
            {
                const auto &plan = plans[t];
                if (!plan.saves)
                    continue;
                const fs::path card = pathOf(t->project) / t->data / "mc0";
                if (install && !emptyCard(projects, card))
                    return savesFailure("occupied", "A destination card already contains data.");
                for (const auto &[rel, file] : plan.files)
                    if (!entries.emplace(card / rel, file).second)
                        return invalid();
                summary += "\n" + std::string(t->title) + ": " + std::to_string(plan.saves);
            }
            if (entries.empty())
                return invalid();
            Outcome result;
            result.json = "{\"result\":\"ok\",\"message\":" + jsonQuote(summary) + "}";
            if (install && !TransferWrites{}.publish(projects, entries))
                return invalid();
            result.ok = true;
            return result;
        }
        catch (const std::exception &)
        {
            return invalid();
        }
    }

    Outcome run(const fs::path &dataDir, const std::vector<std::string> &args)
    {
        try
        {
            if (args.empty())
                return savesFailure("usage", "no command");
            const std::string &cmd = args[0];
            if (cmd == "list")
                return listCard(dataDir);
            if (cmd == "backup")
                return backup(dataDir, args.size() > 1 ? args[1] : std::string());
            if (cmd == "restore" && args.size() > 1)
                return restoreFromBackup(dataDir, args[1]);
            if (cmd == "import" && args.size() > 1)
                return importSaves(dataDir, pathOf(args[1]));
            if (cmd == "export" && args.size() > 1)
                return exportSaves(dataDir, pathOf(args[1]));
            if (cmd == "export-save" && args.size() > 3) // NAME DEST FORMAT (zip | psu)
                return exportOneSave(dataDir, args[1], pathOf(args[2]), args[3]);
            if (cmd == "export-quick" && args.size() > 2) // FILE DEST
                return exportQuickSave(dataDir, args[1], pathOf(args[2]));
            if (cmd == "export-card" && args.size() > 1)
                return exportCardImage(dataDir, pathOf(args[1]));
            return savesFailure("usage", "unknown command " + cmd);
        }
        catch (const std::exception &e)
        {
            return savesFailure("error", e.what());
        }
    }
}
