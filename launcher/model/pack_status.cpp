#include "pack_status.h"

#include "core/game.h"
#include "core/i18n.h"
#include "fixes.h"
#include "json.h"
#include "util/env.h" // environment switches: the one parser

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>

#include "util/file_io.h" // openRead: a picked document's descriptor
#include "util/str.h"
#include "util/sha256.h" // SHA-256: the one copy
#include "util/zip.h"    // the zip central directory: the shared reader
#if defined(SA_MODS_ZLIB)
#include "../../src/core/mods/mod_install_zlib.h"
#endif

#ifndef _WIN32
#include <sys/stat.h>
#endif
#if defined(__ANDROID__) && defined(__aarch64__)
#include <sys/auxv.h>
#endif

namespace launcher::pack
{
    namespace fs = std::filesystem;

    namespace
    {
        Expect g_expect;
        bool g_expectSet = false;
        bool g_expectGiven = false; // setExpected: a test's own
        std::string g_contents;     // SA_PACK_CONTENT as given: one id, or "<title>=<id>,..." when there are several titles

        std::string contentOf(const std::string &title)
        {
            if (!core::kSeveralTitles)
                return g_contents;
            for (const std::string &one : sa_util::splitParts(g_contents, ','))
                if (one.rfind(title + "=", 0) == 0)
                    return one.substr(title.size() + 1);
            return {};
        }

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
                m_in = sa_util::openRead(path);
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
                if (end.zip64 || end.dirOffset + end.dirSize > uint64_t(total))
                    return false; // zip64: a pack is never that large
                std::vector<uint8_t> dir;
                if (!sa_util::zip::readDirectory(m_in, end, dir))
                    return false;
                size_t p = 0;
                for (uint64_t i = 0; i < end.entries; ++i)
                {
                    sa_util::zip::DirEntry de;
                    if (sa_util::zip::readDirEntry(dir, p, de) != sa_util::zip::DirRead::Ok || de.zip64)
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
            bool hasPaths() const
            {
                return std::any_of(m_entries.begin(), m_entries.end(), [](const ZipEntry &e) { return e.name.find_first_of("/\\:") != std::string::npos; });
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
                { // chunks in, chunks out: a library of hundreds of MB never sits in memory
                    uint64_t got = 0;
                    const bool ok = sa_util::zlibInflateStream(m_in, e.compressed, e.size, [&](const uint8_t *p, size_t n) {
                        got += n;
                        return sink(p, n);
                    });
                    if (!ok || got != e.size)
                        code = "unreadable";
                    return ok && got == e.size;
                }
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
            s.commit = info["commit"].str();
            s.content = info["content"].str();
            s.revision = int(info["content_rev"].num(0));
            s.arch = packArch(info["arch"].str());
            s.made = int64_t(info["made"].num());
        }
    }

    std::string fileEnding() { return fs::path(core::packFileName()).extension().string(); }

    fs::path installedIn(const fs::path &app)
    {
        const std::string given = sa_env::strOr("SA_PACK_DIR");
        const fs::path base = given.empty() ? app / "pack" : sa_util::pathOf(given);
        return core::kSeveralTitles ? base / core::packGame() : base;
    }

    std::string packArch(const std::string &arch) { return arch.empty() ? "armv8.2" : arch; }

    std::string cpuBaseline()
    {
        if (const char *cpu = sa_env::nonEmpty("SA_PACK_CPU"))
            return cpu;
#if defined(__ANDROID__) && defined(__aarch64__)
        // arm64 Linux's HWCAP bits (asm/hwcap.h): CRC32 7, ATOMICS 8 (LSE), ASIMDRDM 12 (SQRDMLAH): what -march=armv8.2-a code uses
        constexpr unsigned long kNeeded = (1ul << 7) | (1ul << 8) | (1ul << 12);
        return (getauxval(AT_HWCAP) & kNeeded) == kNeeded ? "armv8.2" : "armv8.0";
#else
        return {};
#endif
    }

    const Expect &expected()
    {
        if (!g_expectSet)
        {
            // compile-time values (CMake / tools/android.py), then the environment (desktop runs, tests)
#ifdef SA_PACK_ABI
            g_expect.abi = SA_PACK_ABI;
#endif
#ifdef SA_PACK_CONTENT
            g_contents = SA_PACK_CONTENT;
#endif
#ifdef SA_PACK_LAYOUT
            g_expect.layout = SA_PACK_LAYOUT;
#endif
#ifdef SA_PACK_MIN_REVISION
            g_expect.minRevision = SA_PACK_MIN_REVISION;
#endif
#ifdef SA_PACK_REVISION
            g_expect.revision = SA_PACK_REVISION;
#endif
            g_expect.abi = sa_env::strOr("SA_PACK_ABI", g_expect.abi);
            g_contents = sa_env::strOr("SA_PACK_CONTENT", g_contents);
            g_expect.layout = sa_env::strOr("SA_PACK_LAYOUT", g_expect.layout);
            g_expect.minRevision = sa_env::intOr("SA_PACK_MIN_REVISION", g_expect.minRevision);
            g_expect.revision = sa_env::intOr("SA_PACK_REVISION", g_expect.revision);
            g_expect.cpu = cpuBaseline();
            g_expectSet = true;
        }
        if (!g_expectGiven)
        {
            g_expect.game = core::packGame();
            g_expect.elfSha1 = core::openTitle().elfSha1;
            g_expect.library = "lib" + g_expect.game + "_game.so";
            g_expect.content = contentOf(g_expect.game);
        }
        return g_expect;
    }

    void setExpected(const Expect &expect)
    {
        g_expect = expect;
        g_expectSet = g_expectGiven = true;
    }

    Inflater defaultInflater()
    {
#if defined(SA_MODS_ZLIB)
        return core::modinstall::inflateZipEntry;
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

    // "A=1,B=2" -> pairs; the names both layouts have must have the same numbers (a name only one has is not compared: a
    // pack from before a table existed)
    static bool layoutsAgree(const std::string &a, const std::string &b)
    {
        auto parse = [](const std::string &text) {
            std::vector<std::pair<std::string, std::string>> out;
            size_t at = 0;
            while (at < text.size())
            {
                size_t end = text.find(',', at);
                end = end == std::string::npos ? text.size() : end;
                const std::string item = text.substr(at, end - at);
                if (const size_t eq = item.find('='); eq != std::string::npos)
                    out.emplace_back(item.substr(0, eq), item.substr(eq + 1));
                at = end + 1;
            }
            return out;
        };
        const auto left = parse(a), right = parse(b);
        for (const auto &l : left)
            for (const auto &r : right)
                if (l.first == r.first && l.second != r.second)
                    return false;
        return true;
    }

    // pack.json against the app (the order the Java importer of the first Android launcher checked in). Only what stops a pack
    // from working refuses it; the commit never does, and another content id only sets Status::newer (see Expect)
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
        else if (s.revision < expect.minRevision)
            s.state = State::Old, s.code = "revision"; // the app depends on a change in the pack's code (tools/pack_content.py MIN_REVISION)
        else if (!expect.layout.empty() && !info["layout"].str().empty() && !layoutsAgree(expect.layout, info["layout"].str()))
            s.state = State::Old, s.code = "layout"; // the tables sit elsewhere in the pack than in the app: it would read other memory
        else if (expect.cpu == "armv8.0" && s.arch != "armv8.0")
            s.state = State::Old, s.code = "arch"; // an armv8.2 pack on a phone with no LSE atomics: SIGILL, so never started
        else if (info["elf_sha1"].str() != expect.elfSha1)
            s.state = State::Bad, s.code = "elf";
        else if (info["library"].str() != expect.library)
            s.state = State::Bad, s.code = "library";
        else
        {
            s.state = State::Ready, s.code = "ok";
            if (!expect.content.empty() && s.content != expect.content)
                s.newer = true, s.code = s.content.empty() ? "unknown" : "newer";
            if (s.revision < expect.revision) // it plays, but lacks a fix every player should have
                s.fixWanted = expect.revision, s.code = "fix";
        }
        return s;
    }

    namespace
    {
        std::mutex g_swap; // held while an import changes the two files over: a status read meanwhile leaves the ".old" ones alone

        fs::path besidePack(const fs::path &file, const char *ending)
        {
            fs::path p = file;
            return p += ending;
        }

        // The app was stopped while a new pack was changed over: its two files come back when the new ones are not both there, else what is
        // left of them goes. The order of the renames is readArchive's.
        void finishSwap(const fs::path &lib, const fs::path &info)
        {
            std::error_code ec;
            const fs::path oldLib = besidePack(lib, ".old"), oldInfo = besidePack(info, ".old");
            const bool hasLib = fs::is_regular_file(oldLib, ec), hasInfo = fs::is_regular_file(oldInfo, ec);
            if (!hasLib && !hasInfo)
                return;
            if (fs::is_regular_file(lib, ec) && fs::is_regular_file(info, ec))
            {
                fs::remove(oldLib, ec);
                fs::remove(oldInfo, ec);
                return;
            }
            ec.clear();
            if (hasLib)
                fs::rename(oldLib, lib, ec); // (over the new one)
            if (hasInfo && !ec)
                fs::rename(oldInfo, info, ec);
            fs::remove(besidePack(info, ".part"), ec);
            fs::remove(besidePack(lib, ".part"), ec);
            fs::permissions(lib, fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write, fs::perm_options::remove, ec);
        }
    }

    Status inspect(const fs::path &packDir, const Expect &expect, bool deep)
    {
        if (std::unique_lock<std::mutex> alone(g_swap, std::try_to_lock); alone)
            finishSwap(packDir / expect.library, packDir / kInfoName);
        std::error_code ec;
        const fs::path lib = packDir / expect.library;
        if (!fs::is_regular_file(lib, ec))
        {
            Status none;
            if (const char *before = core::openTitle().oldPack; before && fs::is_regular_file(packDir.parent_path().parent_path() / before, ec))
                none.state = State::Old, none.code = "before";
            return none;
        }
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
            if (zip.hasPaths()) // a pack is two files side by side: a file with folders or ".." in it is something else
            {
                result.status = failure(State::Bad, "not_pack");
                return result;
            }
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
                {
                    const std::lock_guard<std::mutex> alone(g_swap);
                    finishSwap(packDir / expect.library, packDir / kInfoName);
                }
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
                // in place: the new library in, read-only (code loaded from the app's folder is never writable). The old one and its
                // description stay beside it until both new ones are there, and come back when that fails
                const fs::path lib = packDir / expect.library, info = packDir / kInfoName;
                const fs::path oldLib = packDir / (expect.library + ".old"), oldInfo = packDir / (std::string(kInfoName) + ".old"), newInfo = packDir / (std::string(kInfoName) + ".part");
                {
                    std::ofstream meta(newInfo, std::ios::binary | std::ios::trunc);
                    meta << infoText;
                    meta.close();
                    if (!meta)
                    {
                        fs::remove(newInfo, ec);
                        return fail("no_space");
                    }
                }
                const std::lock_guard<std::mutex> alone(g_swap);
                constexpr fs::perms kWrite = fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write;
                fs::remove(oldLib, ec);
                fs::remove(oldInfo, ec);
                std::error_code moved;
                const bool hadLib = fs::exists(lib, ec), hadInfo = fs::exists(info, ec);
                if (hadLib)
                {
                    fs::permissions(lib, fs::perms::owner_write, fs::perm_options::add, ec);
                    fs::rename(lib, oldLib, moved);
                }
                const bool libAside = hadLib && !moved;
                if (!moved && hadInfo)
                    fs::rename(info, oldInfo, moved);
                const bool infoAside = hadInfo && !moved;
                if (!moved)
                    fs::rename(part, lib, moved);
                if (!moved)
                    fs::rename(newInfo, info, moved);
                if (moved)
                {
                    fs::remove(newInfo, ec);
                    if (libAside)
                        fs::rename(oldLib, lib, ec); // (over the new one)
                    else if (!hadLib)
                        fs::remove(lib, ec);
                    if (infoAside)
                        fs::rename(oldInfo, info, ec);
                    if (hadLib)
                        fs::permissions(lib, kWrite, fs::perm_options::remove, ec);
                    return fail("store");
                }
                fs::remove(oldLib, ec);
                fs::remove(oldInfo, ec);
                fs::permissions(lib, kWrite, fs::perm_options::remove, ec);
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

    namespace
    {
        Saver &saver()
        {
            static Saver s;
            return s;
        }
    }

    void setSaver(Saver s) { saver() = std::move(s); }
    bool canSave() { return bool(saver()); }

    std::string saveCopy(const fs::path &packDir, const Expect &expect, const std::string &name)
    {
        if (!saver() || !inspect(packDir, expect).ready())
            return {};
        std::ifstream in(packDir / kInfoName, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), {});
        const std::string sha = Json::parse(text)["sha256"].str();
        return sha.empty() ? std::string() : saver()(packDir, expect.library, sha, name);
    }

    // ---- text ------------------------------------------------------------------------------------------------------
    std::string line(const Status &s)
    {
        switch (s.state)
        {
        case State::None: return tr("No game pack yet");
        case State::Ready:
            if (s.fixWanted)
                return tr("Has to be made once more");
            if (s.newer)
                return tr("Works; a newer pack is available");
            return trf("Ready: {0} MB", {std::to_string(long(s.size / 1000000 + (s.size % 1000000 >= 500000 ? 1 : 0)))});
        case State::Old: return s.code == "arch" ? tr("Made for newer phones") : tr("Made for another version: make it again");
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

    // how a pack that does not fit is replaced; the page and the buttons are named by their own texts, so the names match in every language
    static std::string howToReplace(bool canBuildHere)
    {
        std::string how = trf("Make it again on a computer, with the launcher of this version of the app ({0} > {1}). Then copy the {2} file here and choose it.", {tr("Mobile"), tr("Prepare game pack"), fileEnding()});
        if (canBuildHere)
            how += " " + trf("Or press \"{0}\".", {tr("Build on this phone")});
        return how;
    }

    std::string help(const Status &s, bool canBuildHere)
    {
        switch (s.state)
        {
        case State::None:
            return trf("Make the pack on a computer (Mobile > Prepare game pack), copy the {0} file here and choose it.", {fileEnding()});
        case State::Ready:
            if (s.fixWanted)
                return trf("The game pack has to be made once more: {0}.", {fixes::lacking(s.revision, s.fixWanted)}) + " " + tr("Until then you can play with the old one.");
            if (s.newer)
                return tr("This pack works with this version of the app: press Play. A newer pack has the latest changes to the game's recompiled code. Making it takes hours on a phone, so do it when it suits you; nothing asks again.");
            return tr("The game pack is ready. Press Play.");
        case State::Old:
            if (s.code == "arch")
                return tr("This pack was made for phones with a newer processor than this one, and would crash it.") + " " + howToReplace(canBuildHere);
            if (s.code == "before")
                return trf("This update needs a new game pack. Your saves, settings and disc are still here. Make the pack on a computer (Mobile > Prepare game pack), copy the {0} file here and choose it.", {fileEnding()});
            if (s.code == "revision" || s.code == "layout")
                return tr("This version of the app needs a newer pack.") + " " + howToReplace(canBuildHere);
            return tr("This pack was made for another version of the app.") + " " + howToReplace(canBuildHere);
        case State::Bad: break;
        }
        const std::string &c = s.code;
        if (c == "size" || c == "damaged" || c == "not_elf")
            return tr("The pack is damaged. Copy it here again.");
        if (c == "elf")
            return trf("Only {0} PS2 USA {1} works.", {core::openTitle().discName, core::openTitle().version});
        if (c == "no_space" || c == "store")
            return tr("Free some space and try again.");
        return trf("Choose the {0} file the launcher made on your computer.", {fileEnding()});
    }

    std::string reason(const Status &s)
    {
        switch (s.state)
        {
        case State::None: return "no pack imported";
        case State::Ready: return s.code == "fix" ? "ok; the pack works, but it was made before a fix (content_rev " + std::to_string(s.revision) + ", the app has " + std::to_string(s.fixWanted) + "): make it again"
                         : s.code == "newer"     ? "ok; the pack works, a newer one (other content id) can be made"
                         : s.code == "unknown" ? "ok; the pack works, it names no content id (made by 0.1.0 / 0.1.1): a newer one can be made"
                                               : "ok";
        case State::Old: return s.code == "revision" ? "the app needs a pack with a newer content revision than this one's: make it again with this version"
                         : s.code == "layout"        ? "the pack's tables sit at other guest addresses than the app's: make it again with this version"
                         : s.code == "before"      ? "only an older app's game file is there, which this one can't use: the pack has to be made"
                         : s.code == "arch"        ? "the pack was built for " + s.arch + " processors, this phone's is older (armv8.0: no LSE atomics): make it again with this version of the app"
                                                   : "the pack was prepared for another version of the app";
        case State::Bad: break;
        }
        const std::string &c = s.code;
        if (c == "no_info") return "the pack has no description (pack.json)";
        if (c == "format") return "the pack has another format";
        if (c == "game") return "the pack is for another game";
        if (c == "elf") return std::string("the pack was not made from ") + core::openTitle().discName + " (USA, " + core::openTitle().version + ")";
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
        if (word == "newer") // plays, a newer pack can be made
        {
            out.state = State::Ready;
            out.code = "newer";
            out.size = 213000000;
            out.source = "0.1.0";
            out.newer = true;
            out.verified = true;
            return true;
        }
        if (word == "fix") // plays, but made before the casino doors were fixed
        {
            demoStatus("newer", out);
            out.code = "fix";
            out.fixWanted = 1;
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
