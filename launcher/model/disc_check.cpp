#include "disc_check.h"

#include "core/game.h"
#include "core/text.h"
#include "documents.h"
#include "system.h"

#include "core/i18n.h"

#include "disc/iso_image.h"
#include "util/file_io.h" // openRead: a picked document's descriptor
#include "util/sha1.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>

namespace fs = std::filesystem;

namespace launcher
{
    namespace
    {
        DiscResult fail(const char *code, std::string message, std::string boot = {})
        {
            return {false, code, std::move(message), std::move(boot), {}};
        }

        // SYSTEM.CNF's "BOOT2 = cdrom0:\SLUS_209.46;1" -> "SLUS_209.46"
        std::string bootExecutable(std::string_view cnf)
        {
            const size_t at = cnf.find("BOOT2");
            if (at == std::string_view::npos)
                return {};
            size_t start = cnf.find_first_of(":\\", at + 5);
            if (start == std::string_view::npos)
                return {};
            while (start < cnf.size() && (cnf[start] == ':' || cnf[start] == '\\' || cnf[start] == '/'))
                ++start;
            size_t end = start;
            while (end < cnf.size() && cnf[end] != ';' && cnf[end] != '\r' && cnf[end] != '\n' && cnf[end] != ' ')
                ++end;
            return std::string(cnf.substr(start, end - start));
        }

        // other PS2 GTA discs players may have, by their boot executable (the message only names them)
        std::string otherRelease(const std::string &boot)
        {
            if (!core::kGame.namesOtherDiscs)
                return boot.rfind("SLES", 0) == 0 || boot.rfind("SCES", 0) == 0 ? tr("a European (PAL) release") : "";
            if (boot.rfind("SLES_525", 0) == 0)
                return tr("a European (PAL) release");
            if (boot == "SLUS_214.23")
                return "GTA: Liberty City Stories";
            if (boot == "SLUS_215.90")
                return "GTA: Vice City Stories";
            if (boot == "SLUS_205.52")
                return "GTA: Vice City";
            if (boot == "SLUS_200.62")
                return "GTA III";
            return "";
        }

        // What a .bin / .img holds, read from its first sectors: 1 = a plain image (2048-byte sectors, the disc's own: renaming
        // it to .iso works), 2 = raw CD-style sectors of 2352 bytes (renaming does not work), 0 = neither or unreadable. The
        // volume descriptor "CD001" sits in sector 16, after a 16 or 24 byte header in a raw sector.
        int imageSectors(const fs::path &path)
        {
            std::ifstream in = sa_util::openRead(path);
            auto has = [&in](std::streamoff at) {
                char id[5] = {};
                in.clear();
                in.seekg(at);
                in.read(id, 5);
                return in && std::string(id, 5) == "CD001";
            };
            if (has(std::streamoff(16) * 2048 + 1))
                return 1;
            if (has(std::streamoff(16) * 2352 + 16 + 1) || has(std::streamoff(16) * 2352 + 24 + 1))
                return 2;
            return 0;
        }

        // an image the game reads: plain, or compressed
        bool isDiscName(const fs::path &file)
        {
            const std::string ext = core::lowerAscii(pathText(file.extension()));
            return ext == ".iso" || ext == ".chd";
        }

        // a bare executable: the right file, or another one
        DiscResult checkElf(const fs::path &path)
        {
            std::ifstream in = sa_util::openRead(path);
            std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), {});
            if (bytes.size() < 4 || bytes[0] != 0x7F || bytes[1] != 'E' || bytes[2] != 'L' || bytes[3] != 'F')
                return fail("not_iso", tr("This isn't a disc image (.iso) or a PS2 executable."));
            const std::string sha1 = gtasa::sha1Hex(bytes.data(), bytes.size());
            for (const core::Title &t : core::kTitles)
                if (sha1 == t.elfSha1)
                {
                    DiscResult r = fail("elf_only", trf("Choose the whole disc image (.iso), not just {0}.", {t.elfName}), t.elfName);
                    r.game = t.id;
                    return r;
                }
            return fail("unsupported_build", trf("Wrong program file (sha1 {0}). Only USA {1} works.", {sha1, core::openTitle().version}));
        }
    }

    DiscResult checkDisc(const fs::path &picked)
    {
        // a phone's picker gives an address (content://...), read through a descriptor: the file name is the provider's
        const bool document = documents::isUri(picked);
        const fs::path path = documents::openable(picked);
        std::error_code ec;
        if (!fs::is_regular_file(path, ec))
            return fail("not_found", trf("File not found: {0}", {pathText(picked)}));
        const std::string ext = core::lowerAscii(document ? fs::path(documents::displayName(picked)).extension().string() : pathText(path.extension()));
        if (ext == ".cue")
            return fail("not_iso", tr("A .cue file only describes the disc. Choose the .bin image it names (a plain one can be renamed to .iso), or make an .iso."));
        if (ext == ".bin" || ext == ".img")
        {
            const int kind = imageSectors(path);
            if (kind == 1)
                return fail("not_iso", trf("This {0} file is a plain disc image. Rename it, or a copy, to end in .iso and choose that.", {ext}));
            if (kind == 2)
                return fail("not_iso", trf("This {0} image has raw 2352-byte sectors, so renaming it does not work. Convert it to .iso on a computer (for example with bchunk, "
                                           "AnyBurn or ImgBurn), or make an .iso from your disc again.", {ext}));
            return fail("not_iso", trf("This {0} file is not a plain disc image. Convert it to .iso on a computer (for example with bchunk, AnyBurn or ImgBurn), "
                                       "or make an .iso from your disc again.", {ext}));
        }
        if (ext == ".mdf" || ext == ".nrg")
            return fail("not_iso", trf("Convert this {0} image to .iso on a computer first (for example with AnyBurn or ImgBurn).", {ext}));
        if (ext == ".cso" || ext == ".zso")
            return fail("not_iso", trf("Decompress this {0} file to .iso on a computer first with maxcso: maxcso --decompress game{0} -o game.iso", {ext}));
        if (ext == ".zip" || ext == ".7z" || ext == ".rar" || ext == ".gz")
            return fail("not_iso", tr("Extract the .iso from this archive first (7-Zip on Windows, the Archive Utility on a Mac, unzip or 7z on Linux)."));

        if (ext != ".iso" && ext != ".chd")
        {
            // SLUS_209.46 copied off the disc, or another file without .iso: an executable is said as such
            std::ifstream in = sa_util::openRead(path);
            char magic[4] = {};
            in.read(magic, 4);
            if (in && magic[0] == 0x7F && magic[1] == 'E' && magic[2] == 'L' && magic[3] == 'F')
                return checkElf(path);
        }

        gtasa::IsoImage iso;
        if (!iso.open(path) && iso.isCompressed())
        {
            switch (iso.chdFault())
            {
            case gtasa::ChdReader::Fault::NeedsParent:
                return fail("not_iso", tr("This .chd only holds the changes to another .chd, so it can't be used alone. Choose your .iso, or make a .chd from it without a parent."));
            case gtasa::ChdReader::Fault::TooOld:
                return fail("not_iso", tr("This .chd was made by a very old chdman. Choose your .iso, or make the .chd again with a current chdman."));
            case gtasa::ChdReader::Fault::CutOff:
            {
                DiscResult r = fail("truncated", tr("The image is incomplete. Copy the whole file again."));
                r.haveBytes = fs::file_size(path, ec); // how long it should be stands in the part that is missing
                return r;
            }
            default:
                return fail("not_iso", tr("This .chd can't be read. The copy may be damaged: copy it again, or choose your .iso."));
            }
        }
        if (!iso.isOpen())
        {
            // a cut-off image whose directories reach past its end does not open: its own header still says how long it should be
            std::ifstream in = sa_util::openRead(path);
            uint8_t head[96] = {};
            in.seekg(std::streamoff(16) * gtasa::IsoImage::kSectorSize);
            in.read(reinterpret_cast<char *>(head), sizeof head);
            std::error_code sizeEc;
            const uint64_t have = fs::file_size(path, sizeEc);
            const uint64_t want = uint64_t(head[80] | head[81] << 8 | head[82] << 16 | uint32_t(head[83]) << 24) * gtasa::IsoImage::kSectorSize;
            if (in && !sizeEc && head[0] == 1 && std::string(reinterpret_cast<char *>(head) + 1, 5) == "CD001" && want > have)
            {
                DiscResult r = fail("truncated",
                                    trf("The image is incomplete ({0} of {1}). Copy the whole file again.", {sizeLabel(have), sizeLabel(want)}));
                r.haveBytes = have;
                r.wantBytes = want;
                return r;
            }
            return fail("not_iso", trf("This isn't a readable disc image ({0}).", {iso.error()}));
        }
        gtasa::IsoEntry cnf;
        std::string boot;
        if (iso.find("SYSTEM.CNF", cnf) && !cnf.isDirectory && cnf.size < 4096)
        {
            std::string text(cnf.size, '\0');
            if (iso.readBytes(uint64_t(cnf.lba) * gtasa::IsoImage::kSectorSize, text.size(), text.data()))
                boot = bootExecutable(text);
        }
        if (boot.empty())
            return fail("not_ps2", tr("This isn't a PS2 game disc (no SYSTEM.CNF)."));
        std::string upper = boot;
        for (char &c : upper)
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        // the disc of any title this launcher has: the one on the open tab is the caller's business
        const core::Title *found = nullptr;
        for (const core::Title &t : core::kTitles)
            if (upper == t.elfName)
                found = &t;
        if (!found)
        {
            const std::string what = otherRelease(upper);
            return fail("other_release",
                        trf("This disc is {0} ({1}). You need the PS2 USA version, {2}.",
                            {what.empty() ? tr("another game") : what, boot, core::openTitle().version}),
                        boot);
        }
        gtasa::IsoEntry elf;
        if (!iso.find(found->elfName, elf) || elf.isDirectory)
            return fail("not_ps2", trf("{0} is missing. The copy may be damaged.", {found->elfName}), boot);
        // a copy that did not finish: the start of the image is fine (the executable is there), the rest is missing. The image's
        // own volume size (the primary volume descriptor, sector 16) says how long it should be.
        {
            uint8_t pvd[4] = {};
            const uint64_t have = iso.sizeBytes(); // of a .chd: the disc it holds
            uint64_t want = 0;
            if (iso.readBytes(uint64_t(16) * gtasa::IsoImage::kSectorSize + 80, 4, pvd))
                want = uint64_t(pvd[0] | pvd[1] << 8 | pvd[2] << 16 | uint32_t(pvd[3]) << 24) * gtasa::IsoImage::kSectorSize;
            for (const auto &e : iso.entries())
                if (!e.second.isDirectory)
                    want = std::max(want, uint64_t(e.second.lba) * gtasa::IsoImage::kSectorSize + e.second.size);
            if (want > have)
            {
                DiscResult r = fail("truncated",
                                    trf("The image is incomplete ({0} of {1}). Copy the whole file again.", {sizeLabel(have), sizeLabel(want)}), boot);
                r.game = found->id;
                r.haveBytes = have;
                r.wantBytes = want;
                return r;
            }
        }
        std::vector<uint8_t> bytes(elf.size);
        if (!iso.readBytes(uint64_t(elf.lba) * gtasa::IsoImage::kSectorSize, bytes.size(), bytes.data()))
            return fail("not_ps2", trf("{0} can't be read. The copy may be damaged.", {found->elfName}), boot);
        const std::string sha1 = gtasa::sha1Hex(bytes.data(), bytes.size());
        if (sha1 != found->elfSha1)
        {
            DiscResult r = fail("unsupported_build", trf("Wrong game version (sha1 {0}). Only an unmodified {1} works.", {sha1, found->version}), boot);
            r.game = found->id;
            return r;
        }
        return {true, "ok", found->discTitle, boot, found->id};
    }

    const char *gameTitle() { return core::openTitle().title; }

    std::string sizeLabel(uint64_t bytes)
    {
        char buf[32];
        if (bytes >= 1000ull * 1000 * 1000)
            std::snprintf(buf, sizeof buf, "%.1f GB", double(bytes) / 1e9);
        else
            std::snprintf(buf, sizeof buf, "%.0f MB", double(bytes) / 1e6);
        return buf;
    }

    bool insideFolders(const fs::path &file, const std::vector<fs::path> &folders)
    {
        std::error_code ec;
        const fs::path f = fs::weakly_canonical(file, ec);
        if (ec || f.empty())
            return false;
        for (const fs::path &folder : folders)
        {
            if (folder.empty())
                continue;
            const fs::path d = fs::weakly_canonical(folder, ec);
            if (ec || d.empty())
                continue;
            const fs::path rel = f.lexically_relative(d);
            if (!rel.empty() && *rel.begin() != ".." && !rel.is_absolute())
                return true;
        }
        return false;
    }

    bool deleteDiscFile(const fs::path &file, const std::vector<fs::path> &folders, std::string &error)
    {
        std::error_code ec;
        if (documents::isUri(file) || !fs::is_regular_file(file, ec) || !isDiscName(file))
        {
            error = tr("This file can't be deleted from here.");
            return false;
        }
        if (!insideFolders(file, folders))
        {
            error = tr("This file isn't in the app's folder, so delete it yourself.");
            return false;
        }
        if (!fs::remove(file, ec) || ec)
        {
            error = trf("Couldn't delete it: {0}", {ec ? ec.message() : std::string("?")});
            return false;
        }
        return true;
    }

    std::vector<fs::path> discCandidates(const fs::path &root, const core::Title &title)
    {
        std::vector<fs::path> dirs = {root, root / "build"};
        for (Folder f : {Folder::Downloads, Folder::Documents, Folder::Desktop})
            if (fs::path p = f == Folder::Desktop && !core::kGame.scansDesktop ? fs::path() : knownFolder(f); !p.empty())
                dirs.push_back(p);
        std::vector<fs::path> found;
        auto consider = [&](const fs::path &file) {
            std::error_code ec;
            if (!isDiscName(file) || !fs::is_regular_file(file, ec))
                return;
            const uintmax_t size = fs::file_size(file, ec);
            if (ec || size < (512ull << 20) || size > (9ull << 30)) // a DVD image (GTA: San Andreas is ~4.5 GB)
                return;
            if (std::find(found.begin(), found.end(), file) == found.end())
                found.push_back(file);
        };
        for (const fs::path &dir : dirs)
        {
            std::error_code ec;
            for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end;
                 it.increment(ec))
            {
                if (it->is_directory(ec) && dir != root)
                {
                    std::error_code inner;
                    for (fs::directory_iterator sub(it->path(), fs::directory_options::skip_permission_denied, inner), e2;
                         !inner && sub != e2; sub.increment(inner))
                        consider(sub->path());
                }
                else
                    consider(it->path());
            }
        }
        // the likeliest first: a name that says the game's name
        const std::string name = title.fileWord;
        std::stable_sort(found.begin(), found.end(), [&](const fs::path &a, const fs::path &b) {
            const bool va = core::lowerAscii(pathText(a.filename())).find(name) != std::string::npos;
            const bool vb = core::lowerAscii(pathText(b.filename())).find(name) != std::string::npos;
            return va > vb;
        });
        return found;
    }
}
