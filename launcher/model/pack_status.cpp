#include "pack_status.h"

#include "core/i18n.h"
#include "json.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>

#include "util/sha256.h" // SHA-256: the one copy
#include "util/zip.h"    // the zip central directory: the shared reader
#if defined(SA_MODS_ZLIB)
#include "../../src/game/sa_mod_install_zlib.h"
#endif

#ifndef _WIN32
#include <sys/stat.h>
#endif

namespace launcher::pack
{
    namespace fs = std::filesystem;

    namespace
    {
        Expect g_expect;
        bool g_expectSet = false;

        using Sha256 = sa_util::Sha256; // src/util/sha256.h: the one copy

        // ---- a zip, read through its central directory --------------------------------------------------------------
        struct ZipEntry
        {
            std::string name;
            uint16_t method = 0;
            uint64_t compressed = 0, size = 0, offset = 0;
        };


        class Zip
        {
        public:
            // false: not a zip (code "not_pack"), or unreadable
            bool open(const fs::path &path)
            {
                m_in.open(path, std::ios::binary);
                if (!m_in)
                    return false;
                m_in.seekg(0, std::ios::end);
                const int64_t total = int64_t(m_in.tellg());
                if (total < 22)
                    return false;
                sa_util::zip::End end;
                const bool found = sa_util::zip::findEnd(m_in, uint64_t(total), end);
                if (!m_in || !found)
                    return false;
                const uint32_t count = end.entries, dirSize = end.dirSize, dirOffset = end.dirOffset;
                if (count == 0xFFFF || dirSize == 0xFFFFFFFFu || dirOffset == 0xFFFFFFFFu || int64_t(dirOffset) + dirSize > total)
                    return false; // zip64: a pack is never that large
                std::vector<uint8_t> dir(dirSize);
                m_in.seekg(dirOffset);
                m_in.read(reinterpret_cast<char *>(dir.data()), dirSize);
                if (!m_in)
                    return false;
                size_t p = 0;
                for (uint32_t i = 0; i < count; ++i)
                {
                    sa_util::zip::DirEntry de;
                    if (sa_util::zip::readDirEntry(dir, p, de) != sa_util::zip::DirRead::Ok)
                        return false;
                    ZipEntry entry;
                    entry.method = de.method;
                    entry.compressed = de.compressed;
                    entry.size = de.size;
                    entry.offset = de.localOffset;
                    entry.name = std::move(de.name);
                    m_entries.push_back(entry);
                }
                return true;
            }
            const ZipEntry *find(const std::string &name) const
            {
                for (const ZipEntry &e : m_entries)
                    if (e.name == name)
                        return &e;
                return nullptr;
            }
            // where an entry's data starts (after its local header); 0 on a bad header
            uint64_t dataStart(const ZipEntry &e)
            {
                uint64_t start = 0;
                return sa_util::zip::dataStart(m_in, e.offset, start) ? start : 0;
            }
            // the entry's bytes in chunks: false when it can't be read or inflated (`code`: unreadable, no_inflate)
            bool read(const ZipEntry &e, const Inflater &inflate, uint64_t limit, const std::function<bool(const uint8_t *, size_t)> &sink,
                      std::string &code)
            {
                const uint64_t start = dataStart(e);
                if (!start || e.size > limit || e.compressed > limit)
                {
                    code = "unreadable";
                    return false;
                }
                m_in.clear();
                m_in.seekg(std::streamoff(start));
                if (e.method == 0)
                {
                    std::vector<uint8_t> buf(1 << 16);
                    uint64_t left = e.size;
                    while (left)
                    {
                        const size_t n = size_t(std::min<uint64_t>(left, buf.size()));
                        m_in.read(reinterpret_cast<char *>(buf.data()), std::streamsize(n));
                        if (!m_in || !sink(buf.data(), n))
                        {
                            code = "unreadable";
                            return false;
                        }
                        left -= n;
                    }
                    return true;
                }
#if defined(SA_MODS_ZLIB)
                if (e.method == 8)
                    return inflateStream(e, sink, code); // chunks in, chunks out: a library of hundreds of MB never sits in memory
#endif
                if (e.method != 8 || !inflate)
                {
                    code = "no_inflate";
                    return false;
                }
                std::vector<uint8_t> packed(size_t(e.compressed)), plain;
                m_in.read(reinterpret_cast<char *>(packed.data()), std::streamsize(packed.size()));
                if (!m_in || !inflate(packed.data(), packed.size(), size_t(e.size), plain) || plain.size() != e.size)
                {
                    code = "unreadable";
                    return false;
                }
                if (!sink(plain.data(), plain.size()))
                {
                    code = "unreadable";
                    return false;
                }
                return true;
            }

        private:
#if defined(SA_MODS_ZLIB)
            // Method 8 with zlib, one 64 KB buffer each way: the entry is inflated as it is read and handed to `sink` in
            // pieces (the stream is positioned at the entry's data). Without this a phone would hold the whole compressed
            // library and then the whole plain one. `code`: unreadable (short read, a bad stream, a size that is not the
            // entry's) or no_inflate
            bool inflateStream(const ZipEntry &e, const std::function<bool(const uint8_t *, size_t)> &sink, std::string &code)
            {
                z_stream z{};
                if (inflateInit2(&z, -MAX_WBITS) != Z_OK)
                {
                    code = "no_inflate";
                    return false;
                }
                std::vector<uint8_t> in(1 << 16), out(1 << 16);
                uint64_t left = e.compressed, produced = 0;
                int rc = Z_OK;
                bool ok = true;
                while (ok && rc != Z_STREAM_END)
                {
                    if (z.avail_in == 0)
                    {
                        const size_t n = size_t(std::min<uint64_t>(left, in.size()));
                        if (n == 0)
                        {
                            ok = false; // the data ended before the stream did
                            break;
                        }
                        m_in.read(reinterpret_cast<char *>(in.data()), std::streamsize(n));
                        if (!m_in)
                        {
                            ok = false;
                            break;
                        }
                        left -= n;
                        z.next_in = in.data();
                        z.avail_in = uInt(n);
                    }
                    z.next_out = out.data();
                    z.avail_out = uInt(out.size());
                    rc = ::inflate(&z, Z_NO_FLUSH);
                    if (rc != Z_OK && rc != Z_STREAM_END)
                    {
                        ok = false;
                        break;
                    }
                    const size_t got = out.size() - z.avail_out;
                    produced += got;
                    if (produced > e.size || (got && !sink(out.data(), got)))
                        ok = false;
                }
                inflateEnd(&z);
                if (!ok || rc != Z_STREAM_END || produced != e.size)
                {
                    code = "unreadable";
                    return false;
                }
                return true;
            }
#endif
            std::ifstream m_in;
            std::vector<ZipEntry> m_entries;
        };

        std::string readSmall(Zip &zip, const ZipEntry &e, const Inflater &inflate, std::string &code)
        {
            std::string text;
            zip.read(e, inflate, 1 << 20, [&](const uint8_t *p, size_t n) {
                text.append(reinterpret_cast<const char *>(p), n);
                return true;
            }, code);
            return text;
        }

        bool fileSha256(const fs::path &path, std::string &hex)
        {
            std::ifstream in(path, std::ios::binary);
            if (!in)
                return false;
            Sha256 sha;
            std::vector<uint8_t> buf(1 << 16);
            while (in)
            {
                in.read(reinterpret_cast<char *>(buf.data()), std::streamsize(buf.size()));
                sha.update(buf.data(), size_t(in.gcount()));
            }
            hex = sha.hex();
            return true;
        }

        Status failure(State state, const char *code)
        {
            Status s;
            s.state = state;
            s.code = code;
            return s;
        }

        void readInfo(const Json &info, Status &s)
        {
            s.size = uint64_t(std::max(0.0, info["size"].num()));
            s.source = info["source"].str();
            s.abi = info["abi"].str();
            s.made = int64_t(info["made"].num());
        }
    }

    const Expect &expected()
    {
        if (!g_expectSet)
        {
#ifdef SA_PACK_ABI
            g_expect.abi = SA_PACK_ABI;
#endif
            if (const char *env = std::getenv("SA_PACK_ABI"); env && *env)
                g_expect.abi = env;
#ifdef SA_PACK_COMMIT
            g_expect.commit = SA_PACK_COMMIT;
#endif
            if (const char *env = std::getenv("SA_PACK_COMMIT"); env && *env)
                g_expect.commit = env;
            g_expectSet = true;
        }
        return g_expect;
    }

    void setExpected(const Expect &expect)
    {
        g_expect = expect;
        g_expectSet = true;
    }

    Inflater defaultInflater()
    {
#if defined(SA_MODS_ZLIB)
        return gtasa::modinstall::inflateZlib;
#else
        return {};
#endif
    }

    fs::path PackSource::openablePath() const
    {
        if (fd < 0)
            return path;
#if defined(__ANDROID__) || defined(__linux__)
        return fs::path("/proc/self/fd/" + std::to_string(fd));
#else
        return fs::path("/dev/fd/" + std::to_string(fd));
#endif
    }

    // pack.json against the app (the order the Java importer of the first Android launcher checked in)
    Status checkInfo(const std::string &packJson, const Expect &expect)
    {
        bool ok = false;
        const Json info = Json::parse(packJson, &ok);
        if (!ok || !info.isObject())
            return failure(State::Bad, "no_info");
        Status s;
        readInfo(info, s);
        if (int64_t(info["format"].num(-1)) != int64_t(expect.format))
            s.state = State::Bad, s.code = "format";
        else if (info["game"].str() != expect.game)
            s.state = State::Bad, s.code = "game";
        else if (!expect.abi.empty() && info["abi"].str() != expect.abi)
            s.state = State::Old, s.code = "abi";
        else if (!expect.commit.empty() && !info["commit"].str().empty() && info["commit"].str() != expect.commit)
            s.state = State::Old, s.code = "commit";
        else if (info["elf_sha1"].str() != expect.elfSha1)
            s.state = State::Bad, s.code = "elf";
        else if (info["library"].str() != expect.library)
            s.state = State::Bad, s.code = "library";
        else
            s.state = State::Ready, s.code = "ok";
        return s;
    }

    Status inspect(const fs::path &packDir, const Expect &expect, bool deep)
    {
        std::error_code ec;
        const fs::path lib = packDir / expect.library;
        if (!fs::is_regular_file(lib, ec))
            return Status(); // none
        std::ifstream in(packDir / kInfoName, std::ios::binary);
        if (!in)
            return failure(State::Bad, "no_info");
        const std::string text((std::istreambuf_iterator<char>(in)), {});
        Status s = checkInfo(text, expect);
        if (s.state == State::Bad && s.code == "no_info")
            return s;
        // the file on disk is what runs: its size is what it says it is
        const uint64_t onDisk = fs::file_size(lib, ec);
        if (s.state == State::Ready || s.state == State::Old)
        {
            bool ok = false;
            const Json info = Json::parse(text, &ok);
            if (ec || onDisk != uint64_t(info["size"].num(-1)))
            {
                s.state = State::Bad;
                s.code = "size";
            }
            else if (deep)
            {
                std::string hex;
                if (!fileSha256(lib, hex) || hex != info["sha256"].str())
                {
                    s.state = State::Bad;
                    s.code = "damaged";
                }
                else
                    s.verified = true;
            }
        }
        if (!ec)
            s.size = onDisk;
        return s;
    }

    namespace
    {
        // reads the archive; installs into `packDir` when it is not empty. Everything is checked before anything is
        // replaced: a pack that fails changes nothing.
        ImportResult readArchive(const PackSource &source, const Expect &expect, const Inflater &inflate, const fs::path &packDir)
        {
            ImportResult result;
            const fs::path path = source.openablePath();
            Zip zip;
            if (!zip.open(path))
            {
                std::error_code ec;
                result.status = failure(State::Bad, fs::exists(path, ec) ? "not_pack" : "unreadable");
                return result;
            }
            const ZipEntry *infoEntry = zip.find(kInfoName), *libEntry = zip.find(expect.library);
            if (!infoEntry)
            {
                result.status = failure(State::Bad, "not_pack");
                return result;
            }
            std::string code;
            const std::string infoText = readSmall(zip, *infoEntry, inflate, code);
            if (infoText.empty())
            {
                result.status = failure(State::Bad, code.empty() ? "no_info" : code.c_str());
                return result;
            }
            Status s = checkInfo(infoText, expect);
            if (s.state != State::Ready)
            {
                result.status = s;
                return result;
            }
            if (!libEntry)
            {
                result.status = failure(State::Bad, "no_library");
                return result;
            }
            const Json info = Json::parse(infoText);
            const uint64_t wantSize = uint64_t(info["size"].num(-1));
            const std::string wantSha = info["sha256"].str();

            const bool install = !packDir.empty();
            std::error_code ec;
            const fs::path part = packDir / (expect.library + ".part");
            std::ofstream out;
            if (install)
            {
                fs::create_directories(packDir, ec);
                fs::remove(part, ec);
                out.open(part, std::ios::binary | std::ios::trunc);
                if (!out)
                {
                    result.status = failure(State::Bad, "store");
                    return result;
                }
            }
            Sha256 sha;
            uint64_t size = 0;
            uint8_t head[4] = {};
            bool writeFailed = false;
            const bool read = zip.read(*libEntry, inflate, uint64_t(4) << 30, [&](const uint8_t *p, size_t n) {
                for (size_t i = 0; i < n && size + i < 4; ++i)
                    head[size + i] = p[i];
                sha.update(p, n);
                size += n;
                if (install)
                {
                    out.write(reinterpret_cast<const char *>(p), std::streamsize(n));
                    if (!out)
                        writeFailed = true;
                }
                return !writeFailed;
            }, code);
            if (install)
                out.close();
            auto fail = [&](const char *why) {
                if (install)
                    fs::remove(part, ec);
                result.status = failure(State::Bad, why);
                return result;
            };
            if (!read)
                return fail(writeFailed ? "no_space" : code.c_str());
            if (head[0] != 0x7F || head[1] != 'E' || head[2] != 'L' || head[3] != 'F')
                return fail("not_elf");
            if (size != wantSize || sha.hex() != wantSha)
                return fail("damaged");
            s.size = size;
            s.verified = true;
            if (install)
            {
                // in place: the old library out, the new one in, read-only (code loaded from the app's folder is never writable)
                const fs::path lib = packDir / expect.library;
                fs::permissions(lib, fs::perms::owner_write, fs::perm_options::add, ec);
                fs::remove(lib, ec);
                fs::rename(part, lib, ec);
                if (ec)
                    return fail("store");
                fs::permissions(lib, fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write, fs::perm_options::remove, ec);
                std::ofstream meta(packDir / kInfoName, std::ios::binary | std::ios::trunc);
                meta << infoText;
                if (!meta)
                    return fail("store");
            }
            result.ok = true;
            result.status = s;
            return result;
        }
    }

    Status verifyArchive(const PackSource &source, const Expect &expect, const Inflater &inflate)
    {
        return readArchive(source, expect, inflate, {}).status;
    }

    ImportResult ArchiveImporter::importPack(const PackSource &source, const fs::path &packDir, const Expect &expect)
    {
        if (packDir.empty())
            return {false, failure(State::Bad, "store")};
        return readArchive(source, expect, m_inflate, packDir);
    }

    namespace
    {
        ArchiveImporter g_default;
        PackImporter *g_importer = nullptr;
    }

    PackImporter &importer() { return g_importer ? *g_importer : g_default; }
    void setImporter(PackImporter *importer) { g_importer = importer; }

    // ---- text ------------------------------------------------------------------------------------------------------
    std::string line(const Status &s)
    {
        switch (s.state)
        {
        case State::None: return tr("No game pack yet");
        case State::Ready: return trf("Ready: {0} MB", {std::to_string(long(s.size / 1000000 + (s.size % 1000000 >= 500000 ? 1 : 0)))});
        case State::Old: return tr("Made for another version");
        case State::Bad: break;
        }
        const std::string &c = s.code;
        if (c == "no_info")
            return tr("Pack has no description");
        if (c == "format")
            return tr("Another pack format");
        if (c == "game")
            return tr("Pack for another game");
        if (c == "elf")
            return tr("Made from another disc");
        if (c == "size" || c == "damaged" || c == "not_elf")
            return tr("The pack is damaged");
        if (c == "not_pack")
            return tr("Not a game pack");
        if (c == "no_space" || c == "store")
            return tr("Couldn't store the pack");
        if (c == "unreadable" || c == "no_inflate")
            return tr("Couldn't read the pack");
        return tr("The pack can't be used");
    }

    std::string help(const Status &s)
    {
        switch (s.state)
        {
        case State::None:
            return tr("Make the pack on a computer (Mobile > Prepare game pack), copy the .sapack file here and choose it.");
        case State::Ready:
            return tr("The game pack is ready. Press Play.");
        case State::Old:
            if (s.code == "commit")
                return tr("This pack is from another version. Prepare it again with a matching launcher.");
            return tr("This pack is from another version. Prepare it again with a matching launcher.");
        case State::Bad: break;
        }
        const std::string &c = s.code;
        if (c == "size" || c == "damaged" || c == "not_elf")
            return tr("The pack is damaged. Copy it here again.");
        if (c == "elf")
            return tr("Only GTA: San Andreas PS2 USA v1.03 works.");
        if (c == "no_space" || c == "store")
            return tr("Free some space and try again.");
        return tr("Choose the .sapack file the launcher made on your computer.");
    }

    std::string reason(const Status &s)
    {
        switch (s.state)
        {
        case State::None: return "no pack imported";
        case State::Ready: return "ok";
        case State::Old: return s.code == "commit" ? "the pack was made from another version of the source than this app"
                                                   : "the pack was prepared for another version of the app";
        case State::Bad: break;
        }
        const std::string &c = s.code;
        if (c == "no_info") return "the pack has no description (pack.json)";
        if (c == "format") return "the pack has another format";
        if (c == "game") return "the pack is for another game";
        if (c == "elf") return "the pack was not made from GTA San Andreas (USA, v1.03)";
        if (c == "library") return "the pack names another library";
        if (c == "no_library") return "the pack has no library in it";
        if (c == "not_elf") return "the pack's library is not an Android library";
        if (c == "size") return "the library's size is not the one pack.json says";
        if (c == "damaged") return "the pack is damaged (its checksum does not match)";
        if (c == "not_pack") return "not a game pack";
        if (c == "no_inflate") return "the pack is compressed and this build cannot unpack it";
        if (c == "no_space" || c == "store") return "the pack could not be stored in the app's folder";
        return "the pack could not be read";
    }

    bool demoStatus(const std::string &word, Status &out)
    {
        out = Status();
        if (word == "none")
            return true;
        if (word == "ok")
        {
            out.state = State::Ready;
            out.code = "ok";
            out.size = 213000000;
            out.source = "0.1.0";
            out.verified = true;
            return true;
        }
        if (word == "old")
        {
            out.state = State::Old;
            out.code = "abi";
            out.size = 213000000;
            return true;
        }
        if (word == "bad")
        {
            out.state = State::Bad;
            out.code = "damaged";
            return true;
        }
        return false;
    }
}
