#include "saves_native.h"
#include "saves_formats.h"
#include "json.h"

#include "debug/bundle.h" // writeZip: the zip writer the report uses
#include "util/bytes.h"
#include "util/clock.h"
#include "util/file_io.h"
#include "util/str.h"
#include "util/u8path.h"
#include "util/zip.h"
#ifdef SA_MODS_ZLIB
#include "util/zlib_util.h"
#include <zlib.h>
#endif

#include <algorithm>
#include <chrono>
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

    const char *const kSaveFolder = "BASLUS-20946GTA50000";

    namespace
    {
        constexpr const char *kPrefix = "BASLUS-20946"; // SLUS-20946, the game's disc: its folders on the card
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

        using sa_util::leafName; // the part of a path after its last slash

        std::string parentOf(const std::string &rel)
        {
            const size_t s = rel.find_last_of('/');
            return s == std::string::npos ? std::string() : rel.substr(0, s);
        }

        bool isSaveFolderName(const std::string &name)
        {
            return sa_util::startsWith(sa_util::upper(name), kPrefix);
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

        // what the folder's own files are (never anything else is copied from a source)
        bool isSupportFile(const std::string &name)
        {
            const std::string l = sa_util::lower(name);
            return l == "icon.sys" || l == "gallery.dat" || sa_util::endsWith(l, ".icn") || sa_util::endsWith(l, ".ico") ||
                   sa_util::upper(name) == sa_util::upper(kSaveFolder);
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

        bool loadZip(const fs::path &path, Source &s, std::string &why, bool verbatim = false)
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
            size_t pos = 0;
            for (uint32_t i = 0; i < end.entries; ++i)
            {
                sa_util::zip::DirEntry e;
                if (sa_util::zip::readDirEntry(dir, pos, e) != sa_util::zip::DirRead::Ok)
                {
                    why = "damaged zip (bad central directory entry)";
                    return false;
                }
                std::string name = e.name;
                std::replace(name.begin(), name.end(), '\\', '/');
                if (name.empty() || name.back() == '/' || (!verbatim && name.rfind("__MACOSX/", 0) == 0) || name.find("/__MACOSX/") != std::string::npos ||
                    leafName(name).rfind("._", 0) == 0 || leafName(name) == ".DS_Store")
                    continue;
                if (!isSafeRelPath(name))
                {
                    why = "the zip holds an unsafe path (" + name + ")";
                    return false;
                }
                if (e.size > kMaxEntry)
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

        // a .psu or a .max: one save folder in one file (saves_formats.h); only the game's folder is taken
        bool loadFolderFile(const std::vector<uint8_t> &data, bool max, Source &s, std::string &why)
        {
            s.kind = max ? "max file" : "psu file";
            std::string folder;
            std::vector<formats::Item> items;
            if (!(max ? formats::parseMax(data, folder, items, why) : formats::parsePsu(data, folder, items, why)))
                return false;
            if (!isSaveFolderName(folder))
            {
                why = std::string("that ") + (max ? ".max" : ".psu") + " file is a save of another game (its folder is " + folder + ")";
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
                return loadFolderFile(data, true, s, why);
            if (sa_util::endsWith(sa_util::lower(u8(path.filename())), ".psu") || (!isSave(data) && formats::looksLikePsu(data)))
                return loadFolderFile(data, false, s, why);
            if (data.size() >= 8 && std::all_of(data.begin(), data.begin() + 8, [](uint8_t b) { return b == 0xFF; }))
            {
                why = "that memory card image is empty (nothing was saved to it)";
                return false;
            }
            s.kind = "save file";
            return addSourceFile(s, fromHostName(u8(path.filename())), std::move(data), why);
        }

        // ---- the card on the host ------------------------------------------------------------------------------------------
        fs::path cardFolder(const fs::path &dataDir) { return dataDir / "mc0" / kSaveFolder; }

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
            for (const char *card : {"mc0", "mc1"})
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
            std::sort(found.begin(), found.end(), [](const S &a, const S &b) { return a.time > b.time; });
            int slot = 0;
            for (const S &s : found)
            {
                ++slot;
                saves += std::string(slot > 1 ? ", " : "") + "{\"slot\": " + std::to_string(slot) + ", \"name\": " + jsonQuote(s.name) +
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
            // everything checked before the card is touched: only mc0 / mc1 paths, no way out of the data folder
            for (const File &f : src.files)
                if (f.rel != kManifest && (!isSafeRelPath(f.rel) || (f.rel.rfind("mc0/", 0) != 0 && f.rel.rfind("mc1/", 0) != 0)))
                    return savesFailure("bad_backup", "that backup holds a file outside the memory card (" + f.rel + ")");
            for (const char *card : {"mc0", "mc1"})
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

        // ---- export -----------------------------------------------------------------------------------------------------------
        Outcome exportSaves(const fs::path &dataDir, const fs::path &destIn)
        {
            const fs::path dir = cardFolder(dataDir);
            std::error_code ec;
            if (!fs::is_directory(dir, ec) || cardFileNames(dir).empty())
                return savesFailure("no_card", "there are no saves to export yet: save in the game first");
            fs::path dest = destIn;
            if (fs::is_directory(dest, ec) || dest.empty())
                dest /= pathOf("GTASA-saves-" + sa_clock::localStamp(kStamp) + ".zip");
            else if (sa_util::lower(u8(dest.extension())) != ".zip")
                dest += ".zip";
            std::vector<sa_debug::Entry> zip;
            int saves = 0;
            for (const std::string &n : cardFileNames(dir))
            {
                sa_debug::Entry e;
                e.name = std::string(kSaveFolder) + "/" + n;
                std::string why;
                if (!readLimited(dir / pathOf(toHostName(n)), kMaxInput, e.data, why))
                    return savesFailure("export_failed", why);
                saves += endsB(n) && isSave(e.data) ? 1 : 0;
                zip.push_back(std::move(e));
            }
            sa_debug::Entry order; // the card's order, so the saves come back in the same slots
            order.name = std::string(kSaveFolder) + "/" + kOrderFile;
            for (const std::string &n : cardFileNames(dir))
            {
                const std::string h = toHostName(n) + "\n";
                order.data.insert(order.data.end(), h.begin(), h.end());
            }
            zip.push_back(std::move(order));
            fs::create_directories(dest.parent_path(), ec);
            std::string error;
            if (!sa_debug::writeZip(u8(dest), zip, deflateEntry, error))
                return savesFailure("export_failed", error);
            Outcome o;
            o.ok = true;
            o.json = "{\"result\": \"ok\", \"path\": " + jsonQuote(u8(dest)) + ", \"saves\": " + std::to_string(saves) + ", \"message\": " +
                     jsonQuote("Exported " + std::to_string(saves) + (saves == 1 ? " save" : " saves") + " to " + u8(dest.filename())) + "}";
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
        Outcome exportOneSave(const fs::path &dataDir, const std::string &name, const fs::path &destIn, const std::string &format)
        {
            const fs::path dir = cardFolder(dataDir);
            std::error_code ec;
            const std::vector<std::string> all = fs::is_directory(dir, ec) ? cardFileNames(dir) : std::vector<std::string>();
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
            if (!isSave(items[std::find(names.begin(), names.end(), name) - names.begin()].data))
                return savesFailure("export_failed", name + " is not a PS2 save (it does not have the save header)");
            const fs::path dest = exportTarget(destIn, "GTASA-save-" + fileSafe(name) + "-" + sa_clock::localStamp("%Y%m%d"), "." + format);
            std::vector<uint8_t> bytes;
            if (format == "psu")
            {
                if (!formats::buildPsu(kSaveFolder, items, sa_clock::localStamp("%Y%m%d%H%M%S"), bytes, why))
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
                    zip.push_back({std::string(kSaveFolder) + "/" + i.name, std::move(i.data), false});
                }
                sa_debug::Entry order;
                order.name = std::string(kSaveFolder) + "/" + kOrderFile;
                order.data.assign(orderText.begin(), orderText.end());
                zip.push_back(std::move(order));
                fs::create_directories(dest.parent_path(), ec);
                std::string error;
                if (!sa_debug::writeZip(u8(dest), zip, deflateEntry, error))
                    return savesFailure("export_failed", error);
            }
            return exportDone(dest, 1, "the save " + name.substr(0, name.size() - (endsB(name) ? 2 : 0)));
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
                saves += endsB(i.name) && isSave(i.data) ? 1 : 0;
            std::vector<uint8_t> image;
            if (!formats::buildCardImage(kSaveFolder, items, sa_clock::localStamp("%Y%m%d%H%M%S"), image, why))
                return savesFailure("export_failed", why);
            const fs::path dest = exportTarget(destIn, "GTASA-memory-card-" + sa_clock::localStamp("%Y%m%d"), ".ps2");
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

        Outcome importSaves(const fs::path &dataDir, const fs::path &path)
        {
            Source src;
            std::string why;
            if (!loadSource(path, src, why))
                return savesFailure("import_failed", why);

            std::vector<Candidate> saves;
            std::vector<std::string> rejected;
            std::vector<const File *> support;
            std::set<std::string> otherFolders;
            for (const File &f : src.files)
            {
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
            if (saves.empty())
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
                    return savesFailure("slots_full", "All " + std::to_string(kMaxSlots) + " save slots are in use; nothing more was imported" +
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
                if (sa_util::upper(name) == sa_util::upper(kSaveFolder))
                    name = kSaveFolder;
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
                return l == "icon.sys" ? 0 : (sa_util::endsWith(l, ".icn") || sa_util::endsWith(l, ".ico")) ? 1 : sa_util::upper(n) == sa_util::upper(kSaveFolder) ? 2 : l == "gallery.dat" ? 4 : 3;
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

            std::string message;
            if (added.empty())
                message = skipped.empty() ? "Nothing new to import." : "That save is already on the card.";
            else
            {
                message = "Imported " + std::to_string(added.size()) + (added.size() == 1 ? " save: " : " saves: ");
                for (size_t i = 0; i < added.size(); ++i)
                    message += (i ? ", " : "") + added[i].substr(0, added[i].size() - 2);
                message += ".";
                if (!skipped.empty())
                    message += " " + std::to_string(skipped.size()) + " already there.";
                if (!rejected.empty())
                    message += " " + std::to_string(rejected.size()) + " file(s) were not saves and were left out.";
                if (!backupName.empty())
                    message += " Your saves were backed up first (" + backupName + ").";
            }
            Outcome o;
            o.ok = true;
            o.json = "{\"result\": \"ok\", \"message\": " + jsonQuote(message) + ", \"imported\": " + jsonList(added) + ", \"skipped\": " +
                     jsonList(skipped) + ", \"rejected\": " + jsonList(rejected) + ", \"backup\": " + jsonQuote(backupName) + ", \"kind\": " +
                     jsonQuote(src.kind) + "}";
            return o;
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
