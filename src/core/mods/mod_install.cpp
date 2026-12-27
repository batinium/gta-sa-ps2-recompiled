// [sa] See core/mods/mod_install.h and docs/MODS.md "On Android and iPad".
#include "core/mods/mod_install.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "util/file_io.h" // writeFile: the shared whole-file write
#include "core/mods/mod_clickteam.h" // an Install Creator installer, read as an archive
#include "core/mods/mod_external.h"
#include "core/mods/mod_kinds.h" // the game's own file types and folders
#include "core/mods/mod_meta.h"
#include "core/mods/mod_pack.h" // which parts of a pack stay off
#include "core/mods/mod_rank.h" // the [wins] lines
#include "core/mods/mod_status.h" // accessRevoked
#include "platform/memory.h"    // what unpacking may take
#include "util/bytes.h" // le16 / le32: the shared byte-buffer reads
#include "util/json_out.h" // the install journal
#include "util/kv.h"    // truthy / ini sections: the shared key=value helpers
#include "util/str.h"   // lower / trim: the shared string helpers
#include "util/u8path.h" // u8 / pathOf: a path as UTF-8 text and back
#include "util/zip.h"   // the zip central directory: the shared reader

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <map>
#include <mutex>
#include <regex>
#include <set>
#include <thread>

namespace fs = std::filesystem;

namespace core::modinstall
{
    namespace
    {
        constexpr uint64_t kNoLimit = ~0ull; // a zip's own size bounds its list (sa_util::zip::openArchive)

        using sa_util::lower;
        using sa_util::trim;
        // dup-ok: lower-case extension of a leaf, dot files have none; the tests and launcher copies are file-local equivalents of the installer's own rules
        std::string extOf(const std::string &leaf)
        {
            const size_t dot = leaf.rfind('.');
            return dot == std::string::npos || dot == 0 ? std::string() : lower(leaf.substr(dot));
        }
        // dup-ok: last part of a zip entry name, forward slash only (a backslash inside a leaf name is kept)
        std::string leafOf(const std::string &rel)
        {
            const size_t s = rel.rfind('/');
            return s == std::string::npos ? rel : rel.substr(s + 1);
        }
        using sa_util::isOneOf; // e is one of the names (src/util/str.h)

        // ---- file types (the loader's table, sa_mod_formats.cpp defaults) ----
        // dup-ok: the installer's CLEO extension list; the launcher one is for its mod page
        bool isCleo(const std::string &e) { return isOneOf(e, {".cs", ".csa", ".csi", ".cs3", ".cs4", ".cm"}); }
        // dup-ok: the installer's image extension list on a text extension; the game one takes a path
        bool isImage(const std::string &e) { return isOneOf(e, {".png", ".jpg", ".jpeg", ".tga", ".dds", ".bmp"}); }
        bool isUseful(const std::string &e) { return isDisc(e) || isData(e) || e == ".lua" || isCleo(e) || isAudio(e) || modkinds::isOfGame(e); }
        bool isKept(const std::string &e) { return isUseful(e) || isImage(e) || isOneOf(e, {".img", ".txt", ".ini"}); }

        // dup-ok: logs with this module's own prefix; each file logs to its own tag
        void say(const std::string &s) { std::fprintf(stderr, "[sa-modinstall] %s\n", s.c_str()); }


        // what was skipped, counted by reason, for Result::notes
        struct Skips
        {
            std::vector<std::pair<std::string, int>> counts;
            void add(const std::string &why)
            {
                if (why == "system")
                    return; // __MACOSX, .DS_Store ...: not worth a note
                for (auto &c : counts)
                    if (c.first == why)
                    {
                        ++c.second;
                        return;
                    }
                counts.emplace_back(why, 1);
            }
            std::vector<std::string> notes() const
            {
                std::vector<std::string> out;
                for (const auto &c : counts)
                    out.push_back(std::to_string(c.second) + " " + c.first + (c.second == 1 ? " file" : " files") + " not installed");
                return out;
            }
        };

        using sa_util::writeFile; // n bytes as the whole file, parent folders made (util/file_io.h)

        // ---- a whole PC game folder: only the mods of modloader/ and CLEO/ (tools/mods.py game_folder_plan, same rules) ----
        constexpr const char *kGameOwn = "the PC game's own files (the game uses its disc's)";
        bool isNativeExt(const std::string &e) { return isOneOf(e, {".asi", ".dll", ".exe", ".cleo", ".bat", ".msi", ".lnk"}); }
        struct GamePlan
        {
            bool isGame = false;
            std::map<std::string, std::string> kept; // rel -> its part (a mod's folder, "modloader/Cars")
            std::vector<LeftOut> left;
        };
        std::vector<std::string> splitSlash(const std::string &rel)
        {
            std::vector<std::string> parts;
            size_t from = 0;
            for (;;)
            {
                const size_t slash = rel.find('/', from);
                parts.push_back(rel.substr(from, slash == std::string::npos ? std::string::npos : slash - from));
                if (slash == std::string::npos)
                    return parts;
                from = slash + 1;
            }
        }
        // the folder that is a whole PC game folder holding modloader/ (its path parts; {} = the top), found = false when none
        bool gameFolderPrefix(const std::vector<std::pair<std::string, uint64_t>> &files, std::vector<std::string> &prefix)
        {
            static const std::set<std::string> gameDirs = {"audio", "models", "anim", "data", "movies", "text"};
            std::vector<std::vector<std::string>> split, seen;
            for (const auto &f : files)
                split.push_back(splitSlash(f.first));
            for (const auto &parts : split)
                for (size_t depth = 0; depth < std::min<size_t>(3, parts.size() - 1); ++depth)
                    if (lower(parts[depth]) == "modloader")
                    {
                        std::vector<std::string> pre(parts.begin(), parts.begin() + static_cast<long>(depth));
                        if (std::find(seen.begin(), seen.end(), pre) == seen.end())
                            seen.push_back(pre);
                    }
            std::stable_sort(seen.begin(), seen.end(), [](const auto &x, const auto &y) { return x.size() < y.size(); });
            for (const auto &pre : seen)
            {
                const size_t n = pre.size();
                std::map<std::string, bool> level;
                for (const auto &parts : split)
                    if (parts.size() > n && std::equal(pre.begin(), pre.end(), parts.begin()))
                        level[lower(parts[n])] = level[lower(parts[n])] || parts.size() > n + 1;
                int dirs = 0;
                bool exe = false;
                for (const auto &[k, folder] : level)
                {
                    dirs += folder && gameDirs.count(k) ? 1 : 0;
                    exe = exe || (!folder && k.size() > 4 && k.compare(k.size() - 4, 4, ".exe") == 0);
                }
                if (dirs >= 2 || exe)
                {
                    prefix = pre;
                    return true;
                }
            }
            return false;
        }
        constexpr const char *kNotChosen = "not chosen"; // a part the player left out (PackOptions::skip)
        bool skippedPart(const std::string &part, const std::vector<std::string> &skip)
        {
            const std::string name = lower(leafOf(part));
            return part.find('/') != std::string::npos &&
                   std::any_of(skip.begin(), skip.end(), [&](const std::string &s) { return !s.empty() && name.find(lower(s)) != std::string::npos; });
        }
        GamePlan planGameFolder(const std::vector<std::pair<std::string, uint64_t>> &files, const std::vector<std::string> &skip)
        {
            GamePlan plan;
            std::vector<std::string> prefix;
            if (!gameFolderPrefix(files, prefix))
                return plan;
            plan.isGame = true;
            const size_t n = prefix.size();
            std::map<std::string, LeftOut> groups; // label -> what was left
            std::map<std::string, uint64_t> partSize;
            std::map<std::string, std::string> partBad;
            std::map<std::string, std::string> keep;
            uint64_t natives = 0, nativeBytes = 0;
            for (const auto &[rel, size] : files)
            {
                const std::vector<std::string> parts = splitSlash(rel);
                const bool inside = parts.size() > n && std::equal(prefix.begin(), prefix.end(), parts.begin());
                const std::string side = inside && parts.size() > n + 1 ? lower(parts[n]) : std::string();
                if (side != "modloader" && side != "cleo")
                {
                    const std::string label = inside ? parts[n] + (parts.size() > n + 1 ? "/" : "") : parts[0] + "/";
                    LeftOut &g = groups[label];
                    g.what = label;
                    g.why = kGameOwn;
                    ++g.files;
                    g.bytes += size;
                    continue;
                }
                if (side == "modloader" && lower(parts[n + 1]) == ".data")
                {
                    LeftOut &g = groups["modloader/.data/"];
                    g.what = "modloader/.data/";
                    g.why = "Mod Loader's own plug-in files (PC code)";
                    ++g.files;
                    g.bytes += size;
                    continue;
                }
                if (isNativeExt(extOf(rel)))
                {
                    ++natives;
                    nativeBytes += size;
                    continue;
                }
                const std::string part = side == "modloader" && parts.size() > n + 2 ? parts[n] + "/" + parts[n + 1] : parts[n];
                keep[rel] = part;
                partSize[part] += size;
                if (skippedPart(part, skip))
                    partBad[part] = kNotChosen;
            }
            for (const auto &[label, g] : groups)
                plan.left.push_back(g);
            if (natives)
                plan.left.push_back({"PC plug-ins (.asi .dll .exe .cleo)", natives, nativeBytes, "native PC code never runs here"});
            for (const auto &[part, why] : partBad)
            {
                uint64_t cnt = 0;
                for (const auto &[rel, pt] : keep)
                    cnt += pt == part;
                plan.left.push_back({part, cnt, partSize[part], why});
            }
            for (const auto &[rel, part] : keep)
                if (!partBad.count(part))
                    plan.kept[rel] = part;
            return plan;
        }

        // ---- progress ----
        // stage / bytes / mods for Options::progress, at most ten times a second; false once the callback said Cancel
        struct Meter
        {
            const Options &o;
            Progress p;
            bool cancelled = false;
            std::chrono::steady_clock::time_point last{};
            explicit Meter(const Options &opt) : o(opt) {}
            bool emit(bool force)
            {
                if (!o.progress)
                    return true;
                const auto now = std::chrono::steady_clock::now();
                if (!force && now - last < std::chrono::milliseconds(100))
                    return !cancelled;
                last = now;
                if (!o.progress(p))
                    cancelled = true;
                return !cancelled;
            }
            bool stage(const char *id, uint64_t total = 0, int mods = 0)
            {
                p = Progress();
                p.stage = id;
                p.bytesTotal = total;
                p.modsTotal = mods;
                return emit(true);
            }
            bool add(uint64_t n, const std::string &mod)
            {
                p.bytesDone = p.bytesTotal ? std::min<uint64_t>(p.bytesTotal, p.bytesDone + n) : p.bytesDone + n;
                const bool changed = mod != p.mod;
                p.mod = mod;
                return emit(changed);
            }
        };
        constexpr const char *kCancelled = "cancelled";

        std::string partLabel(const std::string &part, const std::string &rel) { return part.empty() ? leafOf(rel) : leafOf(part); }

        // What a failed write means: the disk is full, or the system's own words
        std::string writeFailed(const std::string &rel, const fs::path &where)
        {
            std::error_code ec;
            const fs::space_info s = fs::space(where, ec);
            if (errno == ENOSPC || (!ec && s.available < (1u << 20)))
                return "not enough disk space: the disk filled up while " + leafOf(rel) + " was written. Free some space and press Try again.";
            return "cannot write " + rel;
        }


        // skipReason, but a zip inside the source is unpacked to the staging folder: addSoundZips looks into it
        std::string stagingSkip(const std::string &rel)
        {
            return extOf(leafOf(rel)) == ".zip" ? std::string() : skipReason(rel);
        }

        // the files of the zip at `path` with their sizes, safe names only; false: not a readable zip or an unsafe name in it
        bool zipFiles(const fs::path &path, std::vector<std::pair<std::string, uint64_t>> &files)
        {
            std::ifstream in(path, std::ios::binary);
            uint64_t fileSize = 0;
            sa_util::zip::End end;
            std::vector<uint8_t> cd;
            if (!in || !sa_util::zip::openArchive(in, fileSize, end, cd, kNoLimit, kNoLimit, nullptr).empty())
                return false;
            size_t pos = 0;
            sa_util::zip::DirEntry e;
            for (uint64_t n = 0; n < end.entries && sa_util::zip::readDirEntry(cd, pos, e) == sa_util::zip::DirRead::Ok; ++n)
            {
                std::string rel;
                if (!safeRelativePath(e.name, rel))
                    return false;
                if (!rel.empty() && e.name.back() != '/' && e.name.back() != '\\')
                    files.emplace_back(rel, e.size);
            }
            return true;
        }

        // "x/GENRL/Bank_076/sound_001.wav" -> "GENRL/Bank_076/sound_001.wav"; "": not a bank sound
        std::string bankSoundPath(const std::string &rel)
        {
            const size_t file = rel.rfind('/');
            if (file == std::string::npos || !isOneOf(extOf(lower(rel.substr(file + 1))), {".wav", ".mp3", ".ogg"}))
                return {};
            const size_t bank = file == 0 ? std::string::npos : rel.rfind('/', file - 1);
            const size_t start = bank == std::string::npos ? 0 : bank + 1;
            const std::string dir = lower(rel.substr(start, file - start));
            if (dir.size() <= 5 || dir.compare(0, 5, "bank_") != 0 || !std::all_of(dir.begin() + 5, dir.end(), [](unsigned char c) { return std::isdigit(c); }))
                return {};
            if (start == 0)
                return rel;
            const size_t pack = start < 2 ? std::string::npos : rel.rfind('/', start - 2);
            const size_t from = pack == std::string::npos ? 0 : pack + 1;
            const std::string name = lower(rel.substr(from, start - 1 - from));
            return rel.substr(isOneOf(name, {"genrl", "feet", "pain_a", "spc_ea", "spc_fa", "spc_ga", "spc_na", "spc_pa"}) ? from : start);
        }

        // One entry of a zip into the file `to`: in pieces where the build can (Options::inflateStream; a stored entry always), so
        // that one of gigabytes moves the bar, can be cancelled and never sits in memory. It gets the bytes its record says, no more.
        template <class Entry>
        std::string writeZipEntry(std::istream &in, uint64_t fileSize, const Entry &it, const fs::path &to, const Options &o, Meter &meter, const std::string &label)
        {
            if (it.method != 0 && !o.inflateStream)
            {
                std::vector<uint8_t> data;
                if (std::string err = sa_util::zip::readEntry(in, fileSize, it.rel, it.local, it.method, it.csize, it.usize, it.crc, o.inflate, data);
                    !err.empty())
                    return err;
                if (!writeFile(to, data.data(), data.size()))
                    return writeFailed(it.rel, to.parent_path());
                return meter.add(it.usize, label) ? std::string() : kCancelled;
            }
            std::error_code ec;
            fs::create_directories(to.parent_path(), ec);
            errno = 0;
            std::ofstream out(to, std::ios::binary | std::ios::trunc);
            std::string why = out ? std::string() : writeFailed(it.rel, to.parent_path());
            if (!why.empty())
                return why;
            const std::string err = sa_util::zip::copyEntry(
                in, fileSize, it.rel, it.local, it.method, it.csize, it.usize, it.crc, o.inflateStream,
                [&](const uint8_t *p, size_t n) {
                    if (!out.write(reinterpret_cast<const char *>(p), static_cast<std::streamsize>(n)))
                        why = writeFailed(it.rel, to.parent_path());
                    else if (!meter.add(n, label))
                        why = kCancelled;
                    return why.empty();
                },
                "stopped");
            out.close();
            if (!why.empty())
                return why;
            return !err.empty() ? err : out ? std::string() : writeFailed(it.rel, to.parent_path());
        }

        // What an archive holds, and what of it an install writes: the checks on its list, the same for a zip and for the built-in .7z /
        // .rar reader, before a byte is unpacked. `left` and the free space come out of it too.
        struct Packed
        {
            std::string rel;
            uint16_t method; // a zip's
            uint32_t crc;
            uint64_t csize, usize, local;
            size_t index = 0; // the reader's entry
        };
        struct Checked
        {
            std::vector<Packed> items;
            GamePlan plan;
            std::map<std::string, int> leftIn; // files still to come of each part of a PC game folder
        };
        std::string checkPacked(const std::vector<Packed> &all, const char *what, const Options &o, Skips &skips,
                                std::vector<LeftOut> &left, const fs::path &spaceAt, Meter &meter, Checked &out, bool raw = false)
        {
            // a whole PC game folder: only its mods (the plan), the rest is said in `left`
            std::vector<std::pair<std::string, uint64_t>> listing;
            for (const Packed &it : all)
                listing.emplace_back(it.rel, it.usize);
            if (raw && all.size() > 1024)
                return "too many files in the archive";
            if (raw)
            {
                std::set<std::string> names;
                for (const Packed &it : all)
                    if (!names.insert(lower(it.rel)).second)
                        return "the archive contains duplicate paths";
            }
            if (!raw)
                out.plan = planGameFolder(listing, o.pack.skip);
            const GamePlan &plan = out.plan;
            if (plan.isGame)
                left = plan.left;
            uint64_t totalBytes = 0;
            for (const Packed &it : all)
            {
                const std::string &rel = it.rel;
                if (plan.isGame && !plan.kept.count(rel))
                    continue;
                if (const std::string why = raw ? std::string() : stagingSkip(lower(rel)); !why.empty())
                {
                    skips.add(why);
                    continue;
                }
                if (it.method != 0 && it.method != 8)
                    return "unsupported compression method " + std::to_string(it.method) + " in " + rel;
                if (it.usize > ~0ull - totalBytes)
                    return "damaged " + std::string(what) + " (its sizes cannot be right)";
                totalBytes += it.usize;
                if (raw && totalBytes > (256ull << 20))
                    return "the archive is over 256 MB";
                out.items.push_back(it);
            }
            if (!meter.stage("space"))
                return kCancelled;
            if (const uint64_t freeNow = freeBytesAt(spaceAt); !enoughSpace(totalBytes, freeNow))
                return noSpace(totalBytes, freeNow);
            for (const Packed &it : out.items)
                if (plan.isGame)
                    ++out.leftIn[plan.kept.at(it.rel)];
            if (!meter.stage("unpack", totalBytes, out.leftIn.empty() ? 1 : static_cast<int>(out.leftIn.size())))
                return kCancelled;
            return {};
        }

        // What the built-in .7z / .rar reader may take: the device's memory less a part for everything else. An archive says how much its
        // dictionary needs before anything is unpacked. Not known: the system refuses what it does not have.
        sa_util::unarc::Options unpackOptions()
        {
            const platform::MemoryInfo m = platform::memoryInfo();
            const uint64_t has = m.phone ? std::max(m.availableBytes, m.totalBytes / 2) : m.totalBytes; // a phone ends an app long before
            sa_util::unarc::Options o;
            o.maxMemory = has ? std::max<uint64_t>(has / 4 * 3, 512ull << 20) : kNoLimit;
            return o;
        }
        bool isTar(const std::string &e) { return isOneOf(e, {".tar", ".gz", ".tgz", ".xz", ".bz2"}); }

        // Programs that do not say so by their name (an ELF called data.dat): out of the unpacked tree, counted; the rest of the mod goes on
        void leaveOutPrograms(const fs::path &staging, Skips &skips)
        {
            std::error_code ec;
            std::vector<fs::path> gone;
            for (fs::recursive_directory_iterator it(staging, ec), end; !ec && it != end; it.increment(ec))
            {
                if (!it->is_regular_file(ec))
                    continue;
                std::ifstream in(it->path(), std::ios::binary);
                uint8_t head[4] = {};
                in.read(reinterpret_cast<char *>(head), sizeof(head));
                if (looksNative(head, static_cast<size_t>(in.gcount())))
                    gone.push_back(it->path());
            }
            for (const fs::path &p : gone)
            {
                fs::remove(p, ec);
                skips.add("phone / computer program");
            }
        }

        // Extracts a .zip into the empty folder `dest`. Returns "" or an error (then nothing below `dest` may be used).
        std::string extractZip(const fs::path &zip, const fs::path &dest, const Options &o, Skips &skips, std::vector<LeftOut> &left, const fs::path &spaceAt, Meter &meter, bool raw = false)
        {
            meter.stage("check");
            std::ifstream in(zip, std::ios::binary);
            if (!in)
                return "cannot read the zip file";
            uint64_t fileSize = 0;
            sa_util::zip::End end;
            std::vector<uint8_t> cd;
            if (std::string err = sa_util::zip::openArchive(in, fileSize, end, cd, kNoLimit, kNoLimit, nullptr);
                !err.empty())
                return err;
            const uint64_t total = end.entries;

            std::vector<Packed> all;
            size_t pos = 0;
            for (uint64_t n = 0; n < total; ++n)
            {
                sa_util::zip::DirEntry e;
                if (const sa_util::zip::DirRead dr = sa_util::zip::readDirEntry(cd, pos, e); dr != sa_util::zip::DirRead::Ok)
                    return sa_util::zip::dirReadText(dr);
                const std::string &name = e.name;
                std::string rel;
                if (name.find('\0') != std::string::npos || !safeRelativePath(name, rel))
                {
                    if (name == "./" || name == "/" || name == ".\\")
                        continue;
                    return "unsafe path in the zip (" + name.substr(0, 60) + "): refused";
                }
                if (((e.externalAttributes >> 16) & 0xF000u) == 0xA000u)
                    return "the zip holds a link (" + rel.substr(0, 60) + "): refused";
                const bool dir = name.back() == '/' || name.back() == '\\';
                if (dir || rel.empty())
                    continue; // folders are made for the files in them
                if (e.flags & 1)
                    return "the zip is password protected";
                if (e.bad64)
                    return "damaged zip (the size of " + rel + " is missing)";
                all.push_back({rel, e.method, e.crc, e.compressed, e.size, e.localOffset});
            }
            Checked todo;
            if (std::string err = checkPacked(all, "zip", o, skips, left, spaceAt, meter, todo, raw); !err.empty())
                return err;
            GamePlan &plan = todo.plan;
            std::map<std::string, int> &leftIn = todo.leftIn;
            std::set<std::string> seen;
            for (const Packed &it : todo.items)
            {
                if (!seen.insert(lower(it.rel)).second)
                    continue; // the same name twice (or differing in case only): the first one wins
                const std::string part = plan.isGame ? plan.kept.at(it.rel) : std::string(), label = partLabel(part, it.rel);
                if (std::string err = writeZipEntry(in, fileSize, it, dest / fs::u8path(it.rel), o, meter, label); !err.empty())
                    return err;
                if (part.size() && --leftIn[part] == 0)
                    ++meter.p.modsDone;
                if (!meter.add(0, label))
                    return kCancelled;
            }
            meter.p.modsDone = meter.p.modsTotal;
            meter.emit(true);
            return {};
        }

        // An unpacked PC game folder: everything that is not a mod goes, as it is never taken out of a zip
        void keepGameMods(const fs::path &dest, const Options &o, std::vector<LeftOut> &left)
        {
            std::vector<std::pair<std::string, uint64_t>> listing;
            std::error_code ec;
            for (fs::recursive_directory_iterator it(dest, ec), end; !ec && it != end; it.increment(ec))
                if (it->is_regular_file(ec))
                    listing.emplace_back(sa_util::u8Generic(it->path().lexically_relative(dest)), it->file_size(ec));
            const GamePlan plan = planGameFolder(listing, o.pack.skip);
            if (!plan.isGame)
                return;
            left = plan.left;
            for (const auto &[rel, size] : listing)
                if (!plan.kept.count(rel))
                    fs::remove(dest / fs::u8path(rel), ec);
        }

        // [sa] .rar / .7z with the built-in reader (src/util/unarc.h): the same checks on its list as a zip gets, each file written piece by
        // piece, its size and checksum checked.
        std::string extractBuiltIn(const fs::path &source, const fs::path &dest, const Options &o, Skips &skips, std::vector<LeftOut> &left,
                                   const fs::path &spaceAt, Meter &meter)
        {
            if (!meter.stage("check"))
                return kCancelled;
            namespace ua = sa_util::unarc;
            ua::Archive archive;
            if (const ua::Status st = archive.open(source, unpackOptions()); !st.ok())
                return unpackProblem(st);
            std::error_code ec;
            std::vector<Packed> all;
            for (size_t i = 0; i < archive.entries().size(); ++i)
            {
                const ua::Entry &e = archive.entries()[i];
                std::string rel;
                if (e.name.find('\0') != std::string::npos || !safeRelativePath(e.name, rel) || (rel.empty() && !e.folder))
                    return "unsafe path in the archive (" + e.name.substr(0, 60) + "): refused";
                if (e.link)
                    return "the archive holds a link (" + rel.substr(0, 60) + "): refused";
                if (e.folder)
                    continue;
                all.push_back({rel, 0, e.crc, e.size, e.size, 0, i});
            }
            Checked todo;
            if (std::string err = checkPacked(all, "archive", o, skips, left, spaceAt, meter, todo); !err.empty())
                return err;

            std::vector<const Packed *> wanted(archive.entries().size(), nullptr);
            std::set<std::string> seen;
            for (const Packed &it : todo.items)
                if (seen.insert(lower(it.rel)).second) // the same name twice (or differing in case only): the first one wins
                    wanted[it.index] = &it;
            std::string why, part, label;
            std::ofstream out;
            size_t open = ~size_t(0);
            const auto start = [&](size_t i) {
                if (open == i)
                    return true;
                open = i;
                part = todo.plan.isGame ? todo.plan.kept.at(wanted[i]->rel) : std::string();
                label = partLabel(part, wanted[i]->rel);
                const fs::path to = dest / fs::u8path(wanted[i]->rel);
                fs::create_directories(to.parent_path(), ec);
                errno = 0;
                out.open(to, std::ios::binary | std::ios::trunc);
                if (!out)
                    why = writeFailed(wanted[i]->rel, dest);
                return why.empty();
            };
            ua::Archive::Sink sink;
            sink.want = [&](size_t i) { return wanted[i] != nullptr; };
            sink.busy = [&] {
                if (!meter.add(0, label))
                    why = kCancelled;
                return why.empty();
            };
            sink.data = [&](size_t i, const uint8_t *p, size_t n) {
                if (!start(i))
                    return false;
                if (!out.write(reinterpret_cast<const char *>(p), static_cast<std::streamsize>(n)))
                    why = writeFailed(wanted[i]->rel, dest);
                else if (!meter.add(n, label))
                    why = kCancelled;
                return why.empty();
            };
            sink.done = [&](size_t i) {
                if (!start(i))
                    return false;
                out.close();
                if (!out)
                    why = writeFailed(wanted[i]->rel, dest);
                out.clear();
                if (part.size() && --todo.leftIn[part] == 0)
                    ++meter.p.modsDone;
                if (why.empty() && !meter.add(0, label))
                    why = kCancelled;
                return why.empty();
            };
            const ua::Status st = archive.extract(sink);
            out.close();
            if (!why.empty())
                return why;
            if (!st.ok())
                return unpackProblem(st);
            meter.p.modsDone = meter.p.modsTotal;
            meter.emit(true);
            return {};
        }

        // [sa] An Install Creator installer, read as an archive (nothing is run): the checks on its list and the file rules of a zip.
        std::string extractInstaller(const fs::path &exe, const fs::path &dest, const Options &o, Skips &skips, std::vector<LeftOut> &left,
                                     const fs::path &spaceAt, Meter &meter)
        {
            if (!meter.stage("check"))
                return kCancelled;
            std::vector<clickteam::File> files, wanted;
            size_t windowsFiles = 0;
            if (std::string err = clickteam::readTable(exe, files, &windowsFiles); !err.empty())
                return err;
            for (; windowsFiles; --windowsFiles)
                skips.add("PC system");
            std::vector<Packed> all;
            for (size_t i = 0; i < files.size(); ++i)
                all.push_back({files[i].rel, 0, 0, files[i].packed, files[i].size, 0, i});
            Checked todo;
            if (std::string err = checkPacked(all, "installer", o, skips, left, spaceAt, meter, todo); !err.empty())
                return err;
            for (const Packed &it : todo.items)
                wanted.push_back(files[it.index]);
            const std::string err = clickteam::unpack(exe, dest, wanted, [&](const clickteam::File &f, const uint8_t *, size_t n) -> std::string {
                const std::string part = todo.plan.isGame ? todo.plan.kept.at(f.rel) : std::string();
                if (!n && part.size() && --todo.leftIn[part] == 0)
                    ++meter.p.modsDone;
                return meter.add(n, partLabel(part, f.rel)) ? std::string() : kCancelled;
            });
            if (!err.empty())
                return err;
            meter.p.modsDone = meter.p.modsTotal;
            meter.emit(true);
            return {};
        }

        // [sa] .rar / .7z on a computer: an unpacker that is already installed does it (unar, 7zz / 7z, unrar, bsdtar, the system's tar;
        // core/mods/mod_external.h). Its listing gets the checks a zip gets before anything is written; an archive nothing here can list is
        // watched while it is unpacked. None found (always so on a phone), or none that could open it: the built-in reader.
        std::string extractOther(const fs::path &source, const fs::path &dest, const Options &o, Skips &skips,
                                 std::vector<LeftOut> &left, const fs::path &spaceAt, Meter &meter)
        {
            if (modext::findTools().empty())
                return extractBuiltIn(source, dest, o, skips, left, spaceAt, meter);
            if (!meter.stage("check"))
                return kCancelled;
            std::vector<modext::Listed> files;
            const bool listed = modinstall::packedFiles(source, files, dest.parent_path(), nullptr);
            uint64_t total = 0;
            if (listed)
            {
                for (const modext::Listed &f : files)
                {
                    std::string rel;
                    if (!safeRelativePath(f.rel, rel))
                        return "unsafe path in the archive (" + f.rel.substr(0, 60) + "): refused";
                    if (f.link)
                        return "the archive holds a link (" + rel.substr(0, 60) + "): refused";
                    if (f.bytes > (kNoLimit >> 1) - total)
                        return "damaged archive (its sizes cannot be right)";
                    total += f.bytes;
                }
                if (!meter.stage("space"))
                    return kCancelled;
                if (const uint64_t freeNow = freeBytesAt(spaceAt); !enoughSpace(total, freeNow))
                    return noSpace(total, freeNow);
            }
            const std::string label = sa_util::u8(source.filename());
            if (!meter.stage("unpack", total, 1))
                return kCancelled;
            auto last = std::chrono::steady_clock::now();
            auto cancelled = [&] { // asked ten times a second: also the place to see how much is written
                if (const auto now = std::chrono::steady_clock::now(); listed && now - last > std::chrono::milliseconds(500))
                {
                    last = now;
                    meter.p.bytesDone = std::min(total, sa_util::treeBytes(dest));
                }
                return !meter.add(0, label);
            };
            const modext::Outcome out = modext::extract(
                source, dest, listed ? total + (1u << 20) : modext::kUnlisted, [](const std::string &n, std::string &rel) { return safeRelativePath(n, rel); },
                [](const std::string &rel) { return stagingSkip(lower(rel)); }, [&](const std::string &why) { skips.add(why); }, cancelled);
            if (out.noTool || modext::isAllFailedError(out.error))
                return extractBuiltIn(source, dest, o, skips, left, spaceAt, meter);
            if (!out.error.empty())
                return out.error;
            keepGameMods(dest, o, left);
            meter.p.bytesDone = total;
            meter.p.modsDone = 1;
            meter.emit(true);
            return {};
        }

        // Copies a folder into `dest`: links are not followed, skipped types are not copied.
        // dup-ok: the installer's folder copy with options, limits and progress; the game one is the small start/drop path (sa_modmgr.cpp)
        std::string copyFolder(const fs::path &src, const fs::path &dest, const Options &o, Skips &skips, std::vector<LeftOut> &left, const fs::path &spaceAt, Meter &meter)
        {
            meter.stage("check");
            (void)spaceAt; // used where files are copied byte by byte (not APFS clones)
            std::error_code ec;
            struct Item
            {
                fs::path path;
                std::string rel;
                uint64_t bytes;
            };
            std::vector<Item> all;
            fs::recursive_directory_iterator it(src, fs::directory_options::skip_permission_denied, ec), end;
            if (ec)
                return "cannot read the folder: " + ec.message();
            for (; it != end; it.increment(ec))
            {
                if (ec)
                    return "cannot read the folder: " + ec.message();
                const fs::path p = it->path();
                const std::string rel = sa_util::u8Generic(p.lexically_relative(src));
                if (it->is_symlink(ec))
                {
                    if (it->is_directory(ec))
                        it.disable_recursion_pending();
                    skips.add("link");
                    continue;
                }
                if (it->is_directory(ec))
                {
                    const std::string l = lower(sa_util::u8(p.filename()));
                    if (l == "__macosx" || l == ".git")
                        it.disable_recursion_pending();
                    continue;
                }
                if (!it->is_regular_file(ec))
                    continue;
                all.push_back({p, rel, static_cast<uint64_t>(fs::file_size(p, ec))});
            }
            std::vector<std::pair<std::string, uint64_t>> listing;
            for (const Item &f : all)
                listing.emplace_back(f.rel, f.bytes);
            const GamePlan plan = planGameFolder(listing, o.pack.skip);
            if (plan.isGame)
                left = plan.left;
            std::vector<Item> files;
            uint64_t total = 0;
            for (const Item &f : all)
            {
                if (plan.isGame && !plan.kept.count(f.rel))
                    continue;
                if (const std::string why = stagingSkip(lower(f.rel)); !why.empty())
                {
                    skips.add(why);
                    continue;
                }
                total += f.bytes;
                files.push_back(f);
            }
            // nothing is copied until the whole folder was looked at
            if (!meter.stage("space"))
                return kCancelled;
#if !defined(__APPLE__) // APFS shares the blocks of a big file: there FolderCopy checks at the first real copy
            if (const uint64_t freeNow = freeBytesAt(spaceAt); !enoughSpace(total, freeNow))
                return noSpace(total, freeNow);
#endif
            std::map<std::string, int> leftIn;
            if (plan.isGame)
                for (const Item &f : files)
                    ++leftIn[plan.kept.at(f.rel)];
            if (!meter.stage("unpack", total, leftIn.empty() ? 1 : static_cast<int>(leftIn.size())))
                return kCancelled;
            FolderCopy copier(total);
            for (const Item &f : files)
            {
                const fs::path to = dest / fs::u8path(f.rel);
                fs::create_directories(to.parent_path(), ec);
                if (std::string err = copier.copy(f.path, to, f.bytes); !err.empty())
                    return err;
                const std::string part = plan.isGame ? plan.kept.at(f.rel) : std::string();
                if (part.size() && --leftIn[part] == 0)
                    ++meter.p.modsDone;
                if (!meter.add(f.bytes, partLabel(part, f.rel)))
                    return kCancelled;
            }
            meter.p.modsDone = meter.p.modsTotal;
            meter.emit(true);
            return {};
        }

        // dup-ok: the installer's mod folder name rule (also guards modloader / mods); the game and touch ones are other name rules
        std::string cleanName(const std::string &n)
        {
            std::string out = sa_util::nameCharsOnly(n);
            while (!out.empty() && (out.front() == '.' || out.front() == ' '))
                out.erase(out.begin());
            out = sa_util::utf8Prefix(out, 60);
            while (!out.empty() && (out.back() == '.' || out.back() == ' '))
                out.pop_back();
            const std::string l = lower(out);
            if (out.empty() || l == "modloader" || l == "mods")
                return "mod" + (out.empty() ? std::string() : "-" + out);
            return out;
        }
        // root / name, else name-2 ...: one that neither exists nor is `taken` (lower-case folder names of this install)
        fs::path freeModDir(const fs::path &root, const std::string &name, const std::set<std::string> &taken)
        {
            return sa_util::uniqueDir(root, name, [&](const fs::path &p) { return taken.count(lower(sa_util::u8(p.filename()))) != 0; });
        }

        bool isGameTreeName(const std::string &l)
        {
            if (isOneOf(l, {"models", "data", "anim", "cleo", "text", "audio", "movies", "scripts", "gta3.img", "modloader", "stream", "icons"}) || modkinds::isFolder(l))
                return true;
            // [sa] sound mods: "Bank_046/", "bank_1/" and the sound packs "GENRL/", "FEET/" ... are parts of one mod, never separate mods
            // (SA_MODS_SPLIT_BANKS=1: the old split)
            const bool bank = l.size() > 5 && l.compare(0, 5, "bank_") == 0 && std::isdigit(static_cast<unsigned char>(l[5]));
            const bool pack = isOneOf(l, {"genrl", "feet", "pain_a", "spc_ea", "spc_fa", "spc_ga", "spc_na", "spc_pa"});
            return (bank || pack) && !sa_env::is1("SA_MODS_SPLIT_BANKS");
        }
        // a mod's own .img counts: a texture pack's folder may hold nothing else (tools/mods.py ARCHIVE)
        bool usefulFile(const fs::path &p)
        {
            const std::string e = extOf(sa_util::u8(p.filename()));
            return isUseful(e) || e == ".img";
        }
        bool imageFile(const fs::path &p) { return isImage(extOf(sa_util::u8(p.filename()))); }
        // The unpacked tree in `staging` moved into `modsRoot` as one mod or several (sa_modmgr.cpp place, tools/mods.py place).
        bool writeState(const fs::path &path, const ManagerIni &st); // below, with modmanager.ini
        std::string modIniValue(const fs::path &path, const std::string &key);

        // the folders of the mods installed from the pack `id` (mod.ini pack_id=)
        std::vector<std::string> packMembers(const fs::path &modsRoot, const std::string &id)
        {
            std::vector<std::string> out;
            if (id.empty())
                return out;
            std::error_code ec;
            for (const fs::path &c : children(modsRoot))
            {
                const std::string n = sa_util::u8(c.filename());
                if (!n.empty() && n[0] != '.' && fs::is_directory(c, ec) && lower(modIniValue(c / "mod.ini", "pack_id")) == lower(id))
                    out.push_back(n);
            }
            return out;
        }

        // the installed mods this install brings again (PackOptions::replace): the text is in a new mod's name and in theirs
        std::vector<std::string> sameMods(const fs::path &modsRoot, const std::vector<std::string> &texts, const std::vector<LayoutMod> &outs)
        {
            std::vector<std::string> found;
            std::error_code ec;
            for (const std::string &t : texts)
                if (!t.empty() && std::any_of(outs.begin(), outs.end(), [&](const LayoutMod &m) { return lower(m.name).find(lower(t)) != std::string::npos; }))
                    for (const fs::path &c : children(modsRoot))
                        if (const std::string n = sa_util::u8(c.filename()); n[0] != '.' && n != "_install" && fs::is_directory(c, ec) &&
                                                                         lower(n).find(lower(t)) != std::string::npos && std::find(found.begin(), found.end(), n) == found.end())
                            found.push_back(n);
            return found;
        }

        // ---- the journal of an install (tools/mods.py: the same file, the same rules) ----
        // "made" / "old" while mods are moved: a stop is undone from it. "committed" once every new mod is in place: from there only the
        // rest is finished ("old" to mods-removed, "off" switched off), nothing is undone any more.
        constexpr const char *kJournal = ".install-journal.json";
        constexpr const char *kAside = ".replaced-"; // an older part while the new one moves in; the game and the lists skip dot folders
        std::mutex g_placeMutex;                     // one install moves mods at a time
        struct Journal
        {
            enum class State { None, Damaged, Unreadable, Good } state = State::None;
            bool committed = false;
            std::vector<std::string> made, off;
            std::vector<std::pair<std::string, std::string>> old; // name -> the hidden folder it was set aside as
        };
        bool plainName(const std::string &n) { return !n.empty() && n != "." && n != ".." && n.find_first_of("/\\:") == std::string::npos; }
        fs::path inRoot(const fs::path &root, const std::string &name) { return root / sa_util::pathOf(name); }

        bool writeInstallJournal(const fs::path &root, const Journal &j)
        {
            sa_util::JsonOut o;
            o.object().b("committed", j.committed).array("made");
            for (const std::string &n : j.made)
                o.str(n);
            o.end().array("old");
            for (const auto &[name, hidden] : j.old)
                o.array().str(name).str(hidden).end();
            o.end().array("off");
            for (const std::string &n : j.off)
                o.str(n);
            o.end().end();
            return sa_util::writeFileAtomic(root / kJournal, o.text());
        }
        // The strings of the journal by the key they stand under (only this one file, so no general JSON reader)
        Journal readInstallJournal(const fs::path &root)
        {
            Journal j;
            std::error_code ec;
            if (!fs::exists(root / kJournal, ec) && !ec)
                return j;
            std::string t;
            j.state = Journal::State::Unreadable;
            if (!sa_util::readFile(root / kJournal, t))
                return j;
            j.state = Journal::State::Damaged;
            t = trim(t);
            if (t.empty() || t.front() != '{' || t.back() != '}')
                return j;
            std::map<std::string, std::vector<std::string>> under;
            std::string key;
            for (size_t i = 0; i < t.size(); ++i)
            {
                if (t[i] != '"')
                    continue;
                std::string v;
                for (++i; i < t.size() && t[i] != '"'; ++i)
                {
                    if (t[i] == '\\' && (++i >= t.size() || (t[i] != '"' && t[i] != '\\' && t[i] != '/')))
                        return j; // an escape that no folder name here needs
                    v += t[i];
                }
                if (i >= t.size())
                    return j;
                const size_t next = t.find_first_not_of(" \t\r\n", i + 1);
                if (next == std::string::npos || t[next] != ':')
                    under[key].push_back(v);
                else if (key = v; key == "committed")
                    j.committed = trim(t.substr(next + 1, 8)).rfind("true", 0) == 0;
            }
            const std::vector<std::string> &old = under["old"];
            if (old.size() % 2)
                return j;
            for (size_t i = 0; i < old.size(); i += 2)
                j.old.emplace_back(old[i], old[i + 1]);
            j.made = under["made"];
            j.off = under["off"];
            j.state = Journal::State::Good;
            return j;
        }
        // It goes; where it cannot be deleted (a virus scanner holds it) it is emptied, so that it can never undo anything later
        void dropJournal(const fs::path &root)
        {
            Journal empty;
            empty.committed = true;
            for (int wait : {0, 100, 300, 600})
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(wait));
                std::error_code ec;
                fs::remove(root / kJournal, ec);
                if (!ec || writeInstallJournal(root, empty))
                    return;
            }
        }
        std::vector<std::string> asideFolders(const fs::path &root)
        {
            std::vector<std::string> out;
            std::error_code ec;
            for (const fs::path &p : children(root))
                if (const std::string n = sa_util::u8(p.filename()); n.rfind(kAside, 0) == 0 && fs::is_directory(p, ec))
                    out.push_back(n);
            return out;
        }

        // An install that did not get to its end. False when something is in the way: the journal stays for the next try.
        bool undoInstall(const fs::path &root, Journal j)
        {
            std::error_code ec;
            if (j.state == Journal::State::Damaged) // nothing is deleted; what was set aside comes back where its place is free
            {
                j = Journal();
                for (const std::string &n : asideFolders(root))
                    j.old.emplace_back(n.substr(std::strlen(kAside)), n);
            }
            std::map<std::string, std::string> home;
            for (const auto &[name, hidden] : j.old)
                home[lower(name)] = hidden;
            bool clear = true;
            for (const std::string &n : j.made)
            {
                if (!plainName(n) || !fs::is_directory(inRoot(root, n), ec))
                    continue;
                if (const auto h = home.find(lower(n)); h != home.end() && !fs::is_directory(inRoot(root, h->second), ec))
                    continue; // the older part itself, back in its place already (an undo that was stopped too)
                // out of the way with one rename: never a half deleted mod under its name
                const fs::path gone = sa_util::uniqueDir(root / ".staging", "undo");
                fs::create_directories(gone.parent_path(), ec);
                fs::rename(inRoot(root, n), gone, ec);
                fs::remove_all(ec ? inRoot(root, n) : gone, ec);
                clear = clear && !fs::exists(inRoot(root, n), ec);
            }
            fs::remove(root / ".staging", ec); // only when empty
            for (const auto &[name, hidden] : j.old)
                if (plainName(name) && plainName(hidden) && fs::is_directory(inRoot(root, hidden), ec) && !fs::exists(inRoot(root, name), ec))
                {
                    fs::rename(inRoot(root, hidden), inRoot(root, name), ec);
                    clear = clear && !ec;
                }
            return clear;
        }

        // The older parts an install replaced go to mods-removed. The ones that cannot stay where they are (hidden, never loaded,
        // never brought back, never deleted) and a later install tries again. True: something moved.
        bool putAsideAway(const fs::path &root, std::vector<std::string> *notes)
        {
            bool moved = false;
            std::string left, error;
            for (const std::string &n : asideFolders(root))
                if (moveToRemoved(root, inRoot(root, n), n.substr(std::strlen(kAside)) + "-" + removedStamp(), error).empty())
                    left += (left.empty() ? "" : ", ") + n;
                else
                    moved = true;
            if (!left.empty() && notes)
                notes->push_back("the older version could not be moved to mods-removed: it stays in the mods folder as " + left + ", switched off");
            return moved;
        }

        // What is left to do once the new mods are in place. The install counts as done: nothing here fails it or takes a mod away.
        void finishPlaced(const fs::path &root, const Journal &j, std::vector<std::string> *notes)
        {
            std::error_code ec;
            ManagerIni st = readManagerIni(root / "modmanager.ini");
            std::set<std::string> known;
            for (const auto &kv : st.enabled)
                known.insert(lower(kv.first));
            core::modpack::LeftOff stay = core::modpack::readLeftOff(root);
            bool any = false;
            for (const std::string &n : j.off)
                if (plainName(n) && !known.count(lower(n)) && fs::is_directory(inRoot(root, n), ec))
                {
                    st.enabled.emplace_back(n, "0");
                    stay[core::modmeta::packKey(modIniValue(inRoot(root, n) / "mod.ini", "pack"))].insert(sa_util::lowerAscii(n));
                    any = true;
                }
            if (any)
            {
                core::modpack::writeLeftOff(root, stay); // the pack's switch leaves them off too
                if (!writeState(root / "modmanager.ini", st) && notes)
                    notes->push_back("the parts to leave off could not be switched off");
            }
            putAsideAway(root, notes);
            dropJournal(root);
        }

        // recover() without the staging folder; g_placeMutex is held
        bool recoverJournal(const fs::path &root, bool &clear)
        {
            const Journal j = readInstallJournal(root);
            clear = j.state != Journal::State::Unreadable;
            if (!clear)
                return false;
            if (j.state == Journal::State::Good && j.committed)
                finishPlaced(root, j, nullptr);
            else if (j.state != Journal::State::None)
            {
                clear = undoInstall(root, j);
                if (clear)
                    dropJournal(root);
            }
            std::error_code ec;
            for (const fs::path &p : children(root)) // stopped while the journal was written
                if (sa_util::u8(p.filename()).rfind(std::string(kJournal) + ".tmp", 0) == 0)
                    fs::remove(p, ec);
            const bool moved = clear && putAsideAway(root, nullptr);
            return j.state != Journal::State::None || moved;
        }

        // dup-ok: moves the unpacked tree into the mods folder with the installer's options; the game one is sa_modmgr's start/drop path
        Result place(const fs::path &staging, const std::string &fallback, const fs::path &modsRoot, const Options &o, const std::string &sourceName, Meter &meter)
        {
            Result res;
            std::error_code ec;
            const fs::path logo = rootPreview(staging);
            std::string packNote;
            LayoutRules rules{usefulFile, imageFile, isGameTreeName};
            rules.gameFolder = true;
            if (!o.pack.leaveOut.empty())
            { // [sa] a catalogue entry's "leave_out" step: files of these names are not installed
                std::vector<fs::path> gone;
                for (fs::recursive_directory_iterator it(staging, ec), end; !ec && it != end; it.increment(ec))
                    if (it->is_regular_file(ec) && std::find(o.pack.leaveOut.begin(), o.pack.leaveOut.end(), lower(sa_util::u8(it->path().filename()))) != o.pack.leaveOut.end())
                        gone.push_back(it->path());
                for (const fs::path &p : gone)
                    fs::remove(p, ec);
            }
            std::vector<LayoutMod> outs = planLayout(staging, fallback, o.onePack, rules, packNote);
            addSoundZips(staging, fallback, outs, o);
            std::vector<fs::path> zips;
            for (fs::recursive_directory_iterator it(staging, ec), end; !ec && it != end; it.increment(ec))
                if (extOf(lower(sa_util::u8(it->path().filename()))) == ".zip" && it->is_regular_file(ec))
                    zips.push_back(it->path());
            for (const fs::path &zip : zips)
                fs::remove(zip, ec);
            if (outs.empty())
                return failedResult("no mod files found (expected models .dff .txd, data files .ide .dat .cfg, animations .ifp, collision .col, Lua or "
                               "CLEO scripts, or a game-tree folder like models/ or data/)");
            if (!meter.stage("sort", 0, static_cast<int>(outs.size())))
                return failedResult(kCancelled);
            const std::string packId = o.pack.id;
            std::set<std::string> leaveOff;
            for (const std::string &n : o.pack.leaveOff)
                leaveOff.insert(lower(n));
            // a piece of the part's name, as tools/mods.py (the full one starts with the name of the player's file)
            const auto leftOff = [&leaveOff](const std::string &name) {
                return std::any_of(leaveOff.begin(), leaveOff.end(), [&name](const std::string &k) { return !k.empty() && name.find(k) != std::string::npos; });
            };
            const auto archiveUsed = [&o](const std::string &name) {
                return o.pack.wholeArchive || std::any_of(o.pack.archiveOf.begin(), o.pack.archiveOf.end(), [&name](const std::string &k) { return !k.empty() && name.find(lower(k)) != std::string::npos; });
            };
            std::map<std::string, int> wanted;
            for (const auto &[n, v] : o.pack.priority)
                wanted[lower(n)] = v;
            const ManagerIni before = readManagerIni(modsRoot / "modmanager.ini");
            std::set<std::string> known;
            for (const auto &kv : before.enabled)
                known.insert(lower(kv.first));
            // the ini keys first, while everything is still in staging; then one rename per mod
            std::set<std::string> taken;
            std::vector<std::pair<fs::path, fs::path>> moves;
            std::vector<std::string> older = packMembers(modsRoot, packId);
            for (const std::string &n : sameMods(modsRoot, o.pack.replace, outs))
                if (std::find(older.begin(), older.end(), n) == older.end())
                    older.push_back(n);
            const std::lock_guard<std::mutex> lock(g_placeMutex);
            Journal journal;
            for (const std::string &n : older)
                journal.old.emplace_back(n, sa_util::u8(sa_util::uniqueDir(modsRoot, kAside + n).filename()));
            auto undo = [&](const std::string &why) {
                if (undoInstall(modsRoot, journal))
                    dropJournal(modsRoot);
                return failedResult(why);
            };
            if (!writeInstallJournal(modsRoot, journal))
                return undo("cannot write to the mods folder");
            for (const auto &[n, hidden] : journal.old) // set aside: the new parts take the same folder names
            {
                fs::rename(inRoot(modsRoot, n), inRoot(modsRoot, hidden), ec);
                if (ec)
                    return undo("cannot replace the older " + n + ": " + ec.message());
            }
            for (const LayoutMod &out : outs)
            {
                const std::string name = cleanName(out.name);
                const fs::path to = freeModDir(modsRoot, name, taken);
                taken.insert(lower(sa_util::u8(to.filename())));
                if (!logo.empty() && !fs::exists(out.dir / "preview.png", ec))
                    fs::copy_file(logo, out.dir / "preview.png", ec);
                std::string group = !o.pack.name.empty() ? o.pack.name : out.pack;
                if (o.pack.name.empty() && out.gameFolderPart)
                    group = fallback; // a whole PC game folder: its parts are one pack, named after the file
                if (!o.pack.name.empty() || out.gameFolderPart)
                    res.pack = group;
                int rank = out.rank;
                if (const auto w = wanted.find(lower(out.name)); w != wanted.end())
                    rank = w->second;
                else if (const auto w2 = wanted.find(lower(out.pack)); !out.pack.empty() && w2 != wanted.end())
                    rank = w2->second;
                else if (out.rank < 0) // a recipe names a part by a piece of its name ("Exterior")
                    for (const auto &[n, v] : wanted)
                        if (!n.empty() && lower(out.name).find(n) != std::string::npos)
                            rank = v;
                if (rank >= 0 && !modIniValue(out.dir / "mod.ini", "priority").empty())
                    rank = -1; // the part says its own
                appendIni(out.dir, {{"name", out.title.empty() && out.name != sa_util::u8(to.filename()) ? out.name : out.title}, {"pack", group},
                                    {"pack_id", packId}, {"pack_version", o.pack.version}, {"installed_from", sourceName},
                                    {"priority", rank >= 0 ? std::to_string(std::min(100, rank)) : std::string()},
                                    {"img_full", archiveUsed(lower(out.name)) && modIniValue(out.dir / "mod.ini", "img_full").empty() ? std::string("1") : std::string()}});
                core::modmeta::describeFolder(out.dir); // [sa] the Mod Bay's description, made once here (readme_modbay.txt + mod.ini)
                // [sa] a pack part whose folder starts with '.' is optional: PC Mod Loader ignores it, so it is installed switched off
                // [sa] not the installer's own wrapper of a game tree beside modloader/ (".beside-models", Effects Loader's models/effects/):
                // that part is on, as on the PC (it was left off by this rule, so a pack's snow effects did not fall until it was switched on)
                const bool optional = outs.size() > 1 && sa_util::startsWith(sa_util::u8(out.dir.filename()), ".") &&
                                      !sa_util::startsWith(sa_util::u8(out.dir.filename()), ".beside-");
                if ((optional || leftOff(lower(out.name)) || (!out.pack.empty() && leaveOff.count(lower(out.pack)))) && !known.count(lower(sa_util::u8(to.filename()))))
                    journal.off.push_back(sa_util::u8(to.filename()));
                journal.made.push_back(sa_util::u8(to.filename()));
                moves.emplace_back(out.dir, to);
            }
            if (!writeInstallJournal(modsRoot, journal))
                return undo("cannot write to the mods folder");
            int index = 0;
            for (const auto &[from, to] : moves)
            {
                ec.clear();
                if (fs::exists(to, ec))
                    ec = std::make_error_code(std::errc::file_exists);
                else
                    fs::rename(from, to, ec);
                bool stop = false;
                if (!ec)
                {
                    res.mods.push_back(sa_util::u8(to.filename()));
                    meter.p.modsDone = ++index;
                    meter.p.mod = sa_util::u8(to.filename());
                    stop = !meter.emit(index == static_cast<int>(moves.size()));
                }
                if (ec || stop) // undone: no half-installed pack
                    return undo(stop ? std::string(kCancelled) : "cannot move " + sa_util::u8(to.filename()) + " into the mods folder: " + ec.message());
            }
            // every new mod is in place: from this line on the install is done, whatever happens to the rest
            Journal committed = journal;
            committed.committed = true;
            committed.made.clear();
            if (!writeInstallJournal(modsRoot, committed))
                return undo("cannot write to the mods folder");
            finishPlaced(modsRoot, committed, &res.notes);
            res.leftOff = journal.off;
            for (const auto &kv : journal.old)
                res.replaced.push_back(kv.first);
            res.ok = true;
            res.message = res.mods.size() == 1 ? "Installed " + res.mods[0] : "Installed " + std::to_string(res.mods.size()) + " mods";
            if (!packNote.empty())
                res.message += " from the pack " + packNote + " (each part has its own switch)";
            return res;
        }

        std::atomic<unsigned> g_stage{0};

        // ---- modmanager.ini ----
        using State = ManagerIni;
        // dup-ok: writes this module's own state file; the same-named helpers write other files (mods list, mod manager ini)
        bool writeState(const fs::path &path, const State &st)
        {
            const fs::path tmp = path.parent_path() / ".modmanager.ini.tmp";
            {
                std::ofstream out(tmp, std::ios::trunc);
                if (!out)
                    return false;
                out << managerIniText(st.enabled, st.priority, st.allow, st.wins);
                out.close();
                if (!out)
                    return false;
            }
            std::error_code ec;
            fs::rename(tmp, path, ec);
            return !ec;
        }
        using sa_util::truthy;
        std::string modIniValue(const fs::path &path, const std::string &key)
        {
            std::ifstream in(path);
            std::string line, value;
            while (std::getline(in, line))
            {
                const size_t eq = line.find('=');
                if (eq != std::string::npos && lower(trim(line.substr(0, eq))) == key)
                    value = trim(line.substr(eq + 1));
            }
            return value;
        }

        // the mod folder of `name`: a direct child of the mods folder or of its modloader/ folder; empty when unknown or unsafe
        // dup-ok: finds a mod folder by name for this module; the launcher one searches its own list
        fs::path findMod(const fs::path &root, const std::string &name, std::string &error)
        {
            if (name.empty() || name[0] == '.' || name.find('/') != std::string::npos || name.find('\\') != std::string::npos ||
                name.find('\0') != std::string::npos || lower(name) == "modloader")
            {
                error = "not a mod name: " + name;
                return {};
            }
            std::error_code ec;
            for (const fs::path &base : {root, root / "modloader"})
            {
                const fs::path p = base / fs::u8path(name);
                if (fs::is_directory(fs::symlink_status(p, ec)))
                    return p;
            }
            error = "no mod called " + name;
            return {};
        }

        // dup-ok: KB or MB for the install messages; the launcher ones take doubles and show GB too (other wording in the tests)
        std::string sizeText(uint64_t b)
        {
            char buf[32];
            if (b >= (1u << 20))
                std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(b) / (1024.0 * 1024.0));
            else
                std::snprintf(buf, sizeof(buf), "%llu KB", static_cast<unsigned long long>((b + 1023) / 1024));
            return buf;
        }
    }

    // ---- the layout of an unpacked mod (shared with sa_modmgr.cpp) ----
    namespace
    {
        bool genericWrapper(const std::string &l)
        {
            return modkinds::isWrapper(l) || isOneOf(l, {"gta san andreas", "gta sa", "gtasa", "gta_sa", "gta-sa", "san andreas", "mods", "mod", "files", "install", "game folder",
                          "to sa folder", "modloader", "mpack", "mpack1", "mpack2", "mpack3", "mpack4", "mpack5", "mpack6", "mpack7", "mpack8", "mpack9"});
        }
        bool holdsUsefulFile(const fs::path &dir, const LayoutRules &rules)
        {
            std::error_code ec;
            for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
                if (it->is_regular_file(ec) && rules.useful(it->path()))
                    return true;
            return false;
        }
        // child folders that are mods or sub-packs of `dir`: not game-tree folders, each holding mod files; only when `dir` itself
        // has no mod files of its own and no game-tree folder (then `dir` is one mod, not a pack)
        std::vector<fs::path> subMods(const fs::path &dir, const LayoutRules &rules)
        {
            std::error_code ec;
            std::vector<fs::path> out;
            for (const fs::path &c : children(dir))
            {
                if (fs::is_directory(c, ec))
                {
                    if (rules.gameTree(lower(sa_util::u8(c.filename()))))
                        return {};
                    if (holdsUsefulFile(c, rules))
                        out.push_back(c);
                }
                else if (rules.useful(c) && !rules.image(c))
                    return {};
            }
            return out;
        }
    }

    namespace
    {
        // a folder of other versions (versionFolders below): one part, or one per sub folder when it only holds such folders (and a
        // part for its own files after them); the deepest come first, so that moving them out leaves each folder its own files
        void versionParts(const fs::path &dir, const std::string &label, const LayoutRules &rules, std::vector<std::pair<fs::path, std::string>> &out)
        {
            std::error_code ec;
            bool tree = false, own = false;
            std::vector<fs::path> subs;
            for (const fs::path &c : children(dir))
                if (fs::is_directory(c, ec))
                {
                    if (rules.gameTree(lower(sa_util::u8(c.filename()))))
                        tree = true;
                    else if (holdsUsefulFile(c, rules))
                        subs.push_back(c);
                }
                else if (rules.useful(c) && !rules.image(c))
                    own = true;
            if (tree || subs.empty())
            {
                out.push_back({dir, label});
                return;
            }
            for (const fs::path &sd : subs)
                versionParts(sd, label + " - " + sa_util::u8(sd.filename()), rules, out);
            if (own)
                out.push_back({dir, label});
        }
    }
    std::vector<std::pair<fs::path, std::string>> versionFolders(const fs::path &dir, const LayoutRules &rules)
    {
        std::error_code ec;
        std::vector<std::pair<fs::path, std::string>> out;
        std::vector<fs::path> others;
        bool tree = false;
        for (const fs::path &c : children(dir))
            if (fs::is_directory(c, ec))
            {
                if (rules.gameTree(lower(sa_util::u8(c.filename()))))
                    tree = true;
                else if (holdsUsefulFile(c, rules))
                    others.push_back(c);
            }
        if (!tree)
            return out;
        for (const fs::path &o : others)
            versionParts(o, sa_util::u8(o.filename()), rules, out);
        return out;
    }

    // dup-ok: the sorted children of a folder in this module; the launcher and RenderWare ones list other trees
    std::vector<fs::path> children(const fs::path &dir)
    {
        std::error_code ec;
        std::vector<fs::path> out;
        for (const fs::directory_entry &d : fs::directory_iterator(dir, ec))
            out.push_back(d.path());
        std::sort(out.begin(), out.end());
        return out;
    }

    void appendIni(const fs::path &modDir, const std::vector<std::pair<std::string, std::string>> &kv)
    {
        std::ofstream out(modDir / "mod.ini", std::ios::app);
        for (const auto &p : kv)
            if (!p.second.empty())
                out << p.first << "=" << p.second << "\n";
    }

    fs::path rootPreview(const fs::path &staging)
    {
        std::error_code ec;
        for (const fs::path &c : children(staging))
        {
            const std::string l = lower(sa_util::u8(c.filename()));
            if (fs::is_regular_file(c, ec) && extOf(l) == ".png" &&
                (l.find("logo") != std::string::npos || l.find("cover") != std::string::npos || l.find("preview") != std::string::npos ||
                 l.find("icon") != std::string::npos))
                return c;
        }
        return {};
    }

    bool isModFile(const std::string &rel)
    {
        const std::string e = extOf(rel);
        return (isUseful(e) || e == ".img") && !isImage(e);
    }
    bool isGameTreeFolder(const std::string &lowerName) { return isGameTreeName(lowerName); }

    bool isGameFolder(const std::vector<std::string> &relPaths)
    {
        std::vector<std::pair<std::string, uint64_t>> files;
        for (const std::string &p : relPaths)
            if (!p.empty() && p.back() != '/')
                files.emplace_back(p, 0);
        std::vector<std::string> prefix;
        return gameFolderPrefix(files, prefix);
    }

    bool packedFiles(const fs::path &archive, std::vector<modext::Listed> &files, const fs::path &scratch, std::string *why)
    {
        if (modext::listArchive(archive, files, scratch))
            return true;
        sa_util::unarc::Archive a;
        if (const sa_util::unarc::Status st = a.open(archive, unpackOptions()); !st.ok())
        {
            if (why)
                *why = unpackProblem(st);
            return false;
        }
        for (const sa_util::unarc::Entry &e : a.entries())
            if (!e.folder)
                files.push_back({e.name, e.size, e.link});
        return true;
    }

    std::vector<GamePart> gameFolderParts(const std::vector<std::pair<std::string, uint64_t>> &files)
    {
        std::vector<GamePart> out;
        std::map<std::string, uint64_t> sizes(files.begin(), files.end());
        const GamePlan plan = planGameFolder(files, {});
        std::map<std::string, GamePart> parts;
        for (const auto &[rel, part] : plan.kept)
        {
            GamePart &p = parts[part];
            p.name = leafOf(part);
            ++p.files;
            p.bytes += sizes[rel];
        }
        for (auto &[part, p] : parts)
            out.push_back(std::move(p));
        return out;
    }

    namespace
    {
        // {lower-case mod folder: priority} from `folder`/modloader.ini: the profile [Folder.Config] Profile= names (else Default), its
        // [Profiles.<name>.Priority] lines (tools/mods.py modloader_priorities)
        std::map<std::string, int> modloaderPriorities(const fs::path &folder)
        {
            const auto sections = sa_util::iniSections(folder / "modloader.ini");
            auto section = [&](const std::string &name) {
                const auto f = sections.find(name);
                return f == sections.end() ? std::vector<std::string>() : f->second;
            };
            std::string profile = "default";
            for (const std::string &line : section("folder.config"))
                if (std::string k, v; sa_util::splitLine(line, k, v) && k == "Profile")
                    profile = lower(v);
            std::map<std::string, int> out;
            for (const std::string &line : section("profiles." + profile + ".priority"))
                if (std::string k, v; sa_util::splitLine(line, k, v))
                {
                    char *endp = nullptr;
                    const long n = std::strtol(v.c_str(), &endp, 10);
                    if (endp && endp != v.c_str() && *endp == '\0')
                        out[lower(k)] = static_cast<int>(std::max(0L, std::min(100L, n)));
                }
            return out;
        }
    }

    namespace
    {
        // The script sets in the CLEO/ of a whole PC game folder that are mods of their own (tools/mods.py cleo_parts: the same rule): a
        // sub folder with its own starting scripts, when other scripts stay outside it. It stays with the rest when the two belong
        // together: a file outside has the folder's name, a script outside names a path in the folder, or one of its scripts names a
        // file that lies loose in CLEO/.
        std::vector<fs::path> cleoParts(const fs::path &side)
        {
            std::error_code ec;
            struct File
            {
                std::string top, name, stem; // lower case; top: the sub folder of CLEO/ it is in, "" loose
                bool starts = false;
                std::string text; // a script's bytes, lower case, '/' as '\\'
            };
            std::vector<File> files;
            for (fs::recursive_directory_iterator it(side, ec), end; !ec && it != end; it.increment(ec))
            {
                if (!it->is_regular_file(ec))
                    continue;
                const fs::path rel = it->path().lexically_relative(side);
                File f;
                f.top = rel.has_parent_path() ? lower(rel.begin()->string()) : std::string();
                f.name = lower(sa_util::u8(rel.filename()));
                f.stem = lower(sa_util::u8(rel.stem()));
                const std::string e = extOf(f.name);
                f.starts = isOneOf(e, {".cs", ".csa", ".cs3", ".cs4"}); // scriptExt of sa_cleo.cpp
                if (f.starts || e == ".csi" || e == ".cm")
                {
                    std::ifstream in(it->path(), std::ios::binary);
                    f.text = lower(std::string(std::istreambuf_iterator<char>(in), {}));
                    std::replace(f.text.begin(), f.text.end(), '/', '\\');
                }
                files.push_back(std::move(f));
            }
            std::vector<fs::path> out;
            for (const fs::path &c : children(side))
            {
                const std::string low = lower(sa_util::u8(c.filename()));
                if (!fs::is_directory(c, ec) || isGameTreeName(low) || isOneOf(low, {"cleo_saves", "cleo_text", "cleo_modules", "cleo_plugins", "scripts"}))
                    continue;
                bool own = false, rest = false, tied = false;
                for (const File &f : files)
                {
                    const bool inside = f.top == low;
                    (inside ? own : rest) |= f.starts;
                    if (!inside)
                        tied |= f.stem == low || f.text.find(low + "\\") != std::string::npos;
                    else
                        tied |= std::any_of(files.begin(), files.end(), [&](const File &l) { return l.top.empty() && f.text.find("cleo\\" + l.name) != std::string::npos; });
                }
                if (own && rest && !tied)
                    out.push_back(c);
            }
            return out;
        }
        // the CLEO/ of a game folder as mods (tools/mods.py split_cleo): each script set moves into a folder of its own next to it and
        // becomes "<set> - CLEO scripts" of the pack <set>; it keeps its folder inside (its scripts name CLEO\<set>\...)
        void splitCleo(const fs::path &side, const LayoutRules &rules, std::vector<LayoutMod> &outs)
        {
            std::error_code ec;
            std::vector<LayoutMod> sets;
            for (const fs::path &c : cleoParts(side))
            {
                const std::string name = sa_util::u8(c.filename());
                const fs::path own = side.parent_path() / (".cleo-part-" + std::to_string(sets.size()));
                fs::create_directories(own, ec);
                fs::rename(c, own / c.filename(), ec);
                if (ec)
                    break; // it stays in the one mod
                sets.push_back({own, name + " - CLEO scripts", name, "CLEO scripts"});
            }
            if (sets.empty() || holdsUsefulFile(side, rules))
                outs.push_back({side, "CLEO scripts", "", ""});
            outs.insert(outs.end(), sets.begin(), sets.end());
        }
    }

    namespace
    {
        // a mod's numbered saved-mission files (DYOM1.dat ...): a PC player drops them into one folder, so they belong at the root
        bool missionFile(const std::string &l)
        {
            size_t i = 4;
            while (i < l.size() && std::isdigit(static_cast<unsigned char>(l[i])))
                ++i;
            return l.rfind("dyom", 0) == 0 && i > 4 && l.compare(i, std::string::npos, ".dat") == 0;
        }

        // PC-only folder shapes in the unpacked tree, laid out as a mod folder before it is placed (pc_folders of tools/mods.py)
        void pcFolders(const fs::path &staging)
        {
            std::error_code ec;
            std::vector<fs::path> files;
            for (fs::recursive_directory_iterator it(staging, ec), end; !ec && it != end; it.increment(ec))
                if (it->is_regular_file(ec))
                    files.push_back(it->path());
            auto move = [&](const fs::path &from, const fs::path &to) {
                std::error_code e;
                if (fs::exists(to, e))
                    return;
                fs::create_directories(to.parent_path(), e);
                fs::rename(from, to, e);
            };
            for (const fs::path &f : files)
            {
                const std::string l = lower(sa_util::u8(f.filename()));
                const fs::path base = f.parent_path();
                if (l == "scr.scm") // a PC "mission pack" folder (MPACK)
                {
                    move(f, base / "data" / "script" / "main.scm");
                    for (const fs::path &o : files)
                        if (o.parent_path() == base && lower(sa_util::u8(o.filename())) == "script.img")
                            move(o, base / "data" / "script" / "script.img");
                        else if (o.parent_path() == base && lower(sa_util::u8(o.filename())) == "text.gxt")
                            move(o, base / "text" / "american.gxt");
                }
                else if (missionFile(l) && base != staging)
                {
                    bool sound = false; // beside SD/ (their sound) they are at the root already
                    for (const fs::path &c : children(base))
                        sound |= fs::is_directory(c, ec) && lower(sa_util::u8(c.filename())) == "sd";
                    if (!sound)
                        move(f, base.parent_path() / f.filename());
                }
            }
        }
    }

    std::vector<LayoutMod> planLayout(const fs::path &staging, const std::string &fallback, bool onePack, const LayoutRules &rules, std::string &packNote)
    {
        std::error_code ec;
        pcFolders(staging);
        fs::path root = staging;
        std::string candidate;
        bool viaModloader = false, intoMod = false;
        fs::path sidesML, sidesCleo;
        std::vector<fs::path> beside; // [sa] game-tree folders next to modloader/ (Effects Loader's models/effects/): one more mod each
        for (int depth = 0; depth < 5; ++depth)
        {
            // a lone folder, or a folder next to loose readme / image files only
            std::vector<fs::path> dirs;
            bool otherUseful = false;
            for (const fs::path &c : children(root))
            {
                if (fs::is_directory(c, ec))
                    dirs.push_back(c);
                else if (rules.useful(c) && !rules.image(c))
                    otherUseful = true;
            }
            if (dirs.empty() || otherUseful)
                break;
            // several top folders: take the one with mod files (others, e.g. docs, stay behind)
            std::vector<fs::path> real;
            for (const fs::path &d : dirs)
                if (holdsUsefulFile(d, rules))
                    real.push_back(d);
            if (rules.gameFolder && real.size() == 2)
            { // a game folder's mod places, side by side (tools/mods.py place: sides)
                const std::string a = lower(sa_util::u8(real[0].filename())), b = lower(sa_util::u8(real[1].filename()));
                if ((a == "modloader" && b == "cleo") || (a == "cleo" && b == "modloader"))
                {
                    sidesML = a == "modloader" ? real[0] : real[1];
                    sidesCleo = a == "modloader" ? real[1] : real[0];
                    break;
                }
            }
            if (!viaModloader && real.size() > 1)
            {
                bool ml = false, tree = true;
                for (const fs::path &d : real)
                {
                    const std::string n = lower(sa_util::u8(d.filename()));
                    ml = ml || n == "modloader";
                    tree = tree && rules.gameTree(n) && n != "cleo";
                }
                if (ml && tree)
                {
                    std::vector<fs::path> keep;
                    for (const fs::path &d : real)
                        (lower(sa_util::u8(d.filename())) == "modloader" ? keep : beside).push_back(d);
                    real = keep;
                }
            }
            if (real.size() != 1)
                break;
            const std::string l = lower(sa_util::u8(real[0].filename()));
            if (l == "modloader")
            {
                root = real[0];
                viaModloader = true;
                continue;
            }
            if (rules.gameTree(l))
                break;
            root = real[0];
            if (viaModloader)
                intoMod = true; // below modloader/ there is a single mod folder: root is that mod
            if (!genericWrapper(l))
                candidate = sa_util::u8(real[0].filename());
        }
        std::vector<LayoutMod> outs;
        auto consider = [&](const fs::path &dir, const std::string &nm) {
            const std::vector<fs::path> subs = onePack ? std::vector<fs::path>{} : subMods(dir, rules);
            if (subs.size() >= 2)
            {
                for (const fs::path &sd : subs)
                    outs.push_back({sd, nm + " - " + sa_util::u8(sd.filename()), nm, sa_util::u8(sd.filename())});
                packNote += (packNote.empty() ? "" : ", ") + nm + " (" + std::to_string(subs.size()) + " parts)";
            }
            else
            {
                outs.push_back({dir, nm, "", ""});
                // [bully] the game's kinds say so (modkinds::Kinds::versionFolders): a mod of the game's own folders (Act/, Scripts/)
                // whose other folders hold more mod files keeps those as other versions of it (a version without one change, the
                // pieces to merge by hand, difficulty settings): each a part of its own, installed switched off ('.' folder)
                if (modkinds::ofGame().versionFolders)
                    for (const auto &[from, label] : versionFolders(dir, rules))
                    {
                        const fs::path wrap = staging / (".version-" + std::to_string(outs.size()));
                        fs::rename(from, wrap, ec);
                        if (!ec)
                            outs.push_back({wrap, nm + " - " + label, nm, label});
                    }
            }
        };
        std::map<std::string, int> prios; // modloader.ini: lower-case mod folder -> priority
        if (!sidesML.empty())
        {
            prios = modloaderPriorities(sidesML);
            for (const fs::path &m : subMods(sidesML, rules))
                consider(m, sa_util::u8(m.filename()));
            splitCleo(sidesCleo, rules, outs);
            for (LayoutMod &m : outs)
                m.gameFolderPart = true;
        }
        else if (viaModloader && !intoMod)
        {
            const std::vector<fs::path> found = subMods(root, rules);
            prios = modloaderPriorities(root);
            if (found.empty() && holdsUsefulFile(root, rules))
                consider(root, candidate.empty() ? fallback : candidate);
            for (const fs::path &m : found)
                consider(m, sa_util::u8(m.filename()));
        }
        else if (holdsUsefulFile(root, rules))
            consider(root, candidate.empty() ? fallback : candidate);
        for (const fs::path &d : beside) // [sa] kept as a game tree (models/effects/...) in a folder of its own, a part of the pack (tools/mods.py place)
        {
            std::set<std::string> packsIn;
            for (const LayoutMod &m : outs)
                if (!m.pack.empty())
                    packsIn.insert(m.pack);
            const std::string pack = packsIn.size() == 1 ? *packsIn.begin() : candidate.empty() ? fallback : candidate;
            bool effects = true;
            for (fs::recursive_directory_iterator it(d, ec), end; !ec && it != end; it.increment(ec))
                if (it->is_regular_file(ec) && rules.useful(it->path()))
                    effects = effects && lower(sa_util::u8Generic(it->path().lexically_relative(d))).rfind("effects/", 0) == 0;
            const fs::path wrap = staging / (".beside-" + sa_util::u8(d.filename()));
            fs::create_directories(wrap, ec);
            fs::rename(d, wrap / d.filename(), ec);
            if (ec)
                continue;
            outs.push_back({wrap, pack + " - " + (effects ? std::string("Effects") : sa_util::u8(d.filename())), pack, effects ? std::string("Effects") : sa_util::u8(d.filename())});
        }
        for (LayoutMod &m : outs)
            if (const auto f = prios.find(lower(m.pack.empty() ? m.name : m.pack)); f != prios.end())
                m.rank = f->second;
        return outs;
    }

    void addSoundZips(const fs::path &staging, const std::string &fallback, std::vector<LayoutMod> &outs, const Options &o)
    {
        std::error_code ec;
        std::vector<fs::path> zips;
        for (fs::recursive_directory_iterator it(staging, ec), end; !ec && it != end; it.increment(ec))
            if (it->is_regular_file(ec) && extOf(lower(sa_util::u8(it->path().filename()))) == ".zip")
                zips.push_back(it->path());
        std::sort(zips.begin(), zips.end());
        for (const fs::path &zip : zips)
        {
            std::vector<std::pair<std::string, uint64_t>> files;
            if (!zipFiles(zip, files))
                continue;
            std::vector<std::pair<std::string, std::string>> sounds; // in the zip -> in the mod
            bool other = false;
            for (const auto &[rel, size] : files)
            {
                if (isOneOf(extOf(lower(rel)), {".txt", ".url", ".nfo"}) || !stagingSkip(lower(rel)).empty())
                    continue;
                const std::string to = bankSoundPath(rel);
                other = other || to.empty();
                sounds.emplace_back(rel, to);
            }
            if (other || sounds.empty())
                continue;
            // the deepest mod that holds the zip, else the only one; a zip beside a pack of several mods stays
            const std::string at = sa_util::u8Generic(zip);
            LayoutMod *owner = nullptr;
            for (LayoutMod &m : outs)
                if (at.rfind(sa_util::u8Generic(m.dir) + "/", 0) == 0 && (!owner || sa_util::u8Generic(m.dir).size() > sa_util::u8Generic(owner->dir).size()))
                    owner = &m;
            if (!owner && outs.size() == 1)
                owner = &outs[0];
            if (!owner && outs.empty())
            {
                fs::create_directories(staging / ".sounds", ec);
                outs.push_back({staging / ".sounds", fallback, "", ""});
                owner = &outs[0];
            }
            if (!owner)
                continue;
            const fs::path work = staging / ".sound-zip";
            Skips skips;
            std::vector<LeftOut> left;
            Meter meter(o);
            if (extractZip(zip, work, o, skips, left, staging, meter).empty())
            {
                for (const auto &[rel, to] : sounds)
                {
                    const fs::path target = owner->dir / fs::u8path(to);
                    if (fs::exists(target, ec)) // a loose file of the mod wins over the zip's
                        continue;
                    fs::create_directories(target.parent_path(), ec);
                    fs::rename(work / fs::u8path(rel), target, ec);
                }
                fs::remove(zip, ec);
            }
            fs::remove_all(work, ec);
        }
    }

    bool isDisc(const std::string &e) { return isOneOf(e, {".dff", ".txd", ".col", ".ifp", ".png", ".tga", ".dds", ".bmp"}); }
    bool isData(const std::string &e) { return isOneOf(e, {".ide", ".ipl", ".dat", ".cfg", ".zon", ".scm", ".fxs"}); } // [sa] .fxs: sa_fxmod.h
    bool isAudio(const std::string &e) { return isOneOf(e, {".wav", ".mp3", ".ogg", ".fxt", ".gxt", ".sf"}); }

    std::string withoutSiteId(const std::string &name)
    {
        std::string stem = name;
        if (const size_t us = stem.find('_'); us != std::string::npos && us >= 8 && us <= 10 && us + 1 < stem.size())
        {
            const std::string id = stem.substr(0, us);
            const bool digits = std::all_of(id.begin(), id.end(), [](unsigned char c) { return std::isdigit(c); });
            const bool token = std::all_of(id.begin(), id.end(), [](unsigned char c) { return std::isalnum(c); }) &&
                               std::any_of(id.begin(), id.end(), [](unsigned char c) { return std::isdigit(c); }) &&
                               std::any_of(id.begin(), id.end(), [](unsigned char c) { return std::isalpha(c); });
            if (digits || token)
                stem = stem.substr(us + 1);
        }
        // Nexus Mods puts them behind it: "NAME 288 1.12 2026-10-31T12-49Z q7Chvqf1C" (the mod's number, version, day and a token)
        static const std::regex nexus(R"((.*\S) \d+ \S+ \d{4}-\d\d-\d\dT\d\d-\d\dZ \w+)");
        if (std::smatch m; std::regex_match(stem, m, nexus))
            stem = m[1].str();
        return stem;
    }

    DropPlan planDrops(const std::vector<std::string> &paths)
    {
        DropPlan plan;
        std::error_code ec;
        for (const std::string &raw : paths)
        {
            const fs::path p = fs::u8path(raw);
            if (fs::is_directory(p, ec))
            {
                std::vector<fs::path> archives;
                bool ownFiles = false;
                for (const fs::path &c : children(p))
                {
                    const std::string e = extOf(sa_util::u8(c.filename()));
                    if (fs::is_directory(c, ec))
                        continue;
                    if (e == ".zip" || e == ".7z" || e == ".rar")
                        archives.push_back(c);
                    else if (isDisc(e) || isData(e) || isAudio(e) || e == ".lua" || e == ".cs" || e == ".cs3" || e == ".cs4" || e == ".csi")
                        ownFiles = true;
                }
                if (archives.size() >= 2 && !ownFiles)
                {
                    plan.items.insert(plan.items.end(), archives.begin(), archives.end());
                    if (plan.hint.empty())
                        plan.hint = sa_util::u8(p.filename());
                    continue;
                }
            }
            plan.items.push_back(p);
        }
        if (plan.items.size() < 2) // one item: its folder's name has no say
            plan.hint.clear();
        return plan;
    }

    std::string suggestPackName(const std::vector<fs::path> &items, const std::string &hint)
    {
        if (!sa_util::trim(hint).empty())
            return sa_util::trim(hint);
        std::vector<std::string> names;
        for (const fs::path &p : items)
            names.push_back(lower(withoutSiteId(sa_util::u8(p.stem()))));
        if (names.empty())
            return "Mod pack";
        std::string prefix = names[0];
        for (const std::string &n : names)
        {
            size_t k = 0;
            while (k < prefix.size() && k < n.size() && prefix[k] == n[k])
                ++k;
            prefix.resize(k);
        }
        // whole words only: cut back to the last separator when the names go on in the middle of a word
        const bool wordEnd = std::all_of(names.begin(), names.end(), [&](const std::string &n) { return n.size() == prefix.size() || !std::isalnum(static_cast<unsigned char>(n[prefix.size()])); });
        if (!wordEnd)
        {
            if (const size_t cut = prefix.find_last_of(" _-."); cut != std::string::npos)
                prefix.resize(cut);
            else
                prefix.clear();
        }
        while (!prefix.empty() && !std::isalpha(static_cast<unsigned char>(prefix.back())))
            prefix.pop_back();
        const size_t letters = static_cast<size_t>(std::count_if(prefix.begin(), prefix.end(), [](unsigned char c) { return std::isalpha(c); }));
        if (letters < 3)
            return "Mod pack";
        std::string out;
        bool up = true;
        for (char c : prefix) // "my_car_pack" -> "My car pack"
        {
            const char ch = (c == '_' || c == '-') ? ' ' : c;
            out += up ? static_cast<char>(std::toupper(static_cast<unsigned char>(ch))) : ch;
            up = false;
        }
        return out;
    }

    ManagerIni readManagerIni(const fs::path &path)
    {
        ManagerIni st;
        auto sec = sa_util::iniSections(path);
        std::string k, v;
        for (const std::string &l : sec["enabled"])
            if (sa_util::splitLine(l, k, v))
                st.enabled.emplace_back(k, v);
        for (const std::string &l : sec["priority"])
            if (sa_util::splitLine(l, k, v))
                st.priority.emplace_back(k, v);
        for (const std::string &l : sec["allow"])
            if (sa_util::splitLine(l, k, v))
                st.allow.emplace_back(k, v);
        for (const std::string &l : sec["wins"])
            if (sa_util::splitLine(l, k, v))
                st.wins.emplace_back(k, v);
        return st;
    }

    bool scriptsRevoked(const fs::path &modDir)
    {
        fs::path root = modDir.parent_path();
        if (lower(sa_util::u8(root.filename())) == "modloader")
            root = root.parent_path();
        const std::string folder = lower(sa_util::u8(modDir.filename()));
        for (const auto &[name, line] : readManagerIni(root / "modmanager.ini").allow)
            if (lower(name) == folder)
                return modstatus::accessRevoked(line);
        return false;
    }

    bool safeRelativePath(const std::string &name, std::string &out)
    {
        out.clear();
        std::string n = name;
        for (char &c : n)
        {
            if (c == '\\')
                c = '/';
            if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f)
                return false;
        }
        if (n.empty() || n[0] == '/' || (n.size() > 1 && n[1] == ':'))
            return false;
        for (const std::string &part : sa_util::splitParts(n, '/')) // no trailing empty part: empty parts are skipped anyway
        {
            if (part == "..")
                return false;
            if (!part.empty() && part != ".")
                out += (out.empty() ? "" : "/") + part;
        }
        return true;
    }

    bool looksNative(const uint8_t *h, size_t n)
    {
        if (n < 4)
            return false;
        const uint32_t be = (static_cast<uint32_t>(h[0]) << 24) | (static_cast<uint32_t>(h[1]) << 16) | (static_cast<uint32_t>(h[2]) << 8) | h[3];
        if (be == 0x7F454C46u) // ELF: Android / Linux libraries and programs
            return true;
        if (be == 0xFEEDFACEu || be == 0xFEEDFACFu || be == 0xCEFAEDFEu || be == 0xCFFAEDFEu || be == 0xCAFEBABEu || be == 0xBEBAFECAu)
            return true; // Mach-O (iOS / macOS), fat binaries, Java classes
        if (std::memcmp(h, "dex\n", 4) == 0)
            return true;
        return false;
    }

    std::string skipReason(const std::string &rel)
    {
        size_t p = 0;
        while (p < rel.size())
        {
            size_t q = rel.find('/', p);
            if (q == std::string::npos)
                break;
            const std::string part = rel.substr(p, q - p);
            if (part == "__macosx" || part == ".git")
                return "system";
            if (part == "necessary plugins" || part == "plugins required" || part == "required plugins")
                return "PC plugin";
            p = q + 1;
        }
        const std::string leaf = leafOf(rel);
        if (leaf == "thumbs.db" || leaf == ".ds_store" || leaf == "desktop.ini" || leaf.rfind("._", 0) == 0)
            return "system";
        const std::string e = extOf(leaf);
        if (isOneOf(e, {".so", ".dex", ".apk", ".apks", ".xapk", ".aab", ".jar", ".dylib", ".odex", ".oat", ".vdex", ".art", ".ipa", ".elf"}))
            return "phone / computer program";
        if (isOneOf(e, {".asi", ".dll", ".exe", ".cleo", ".bat", ".cmd", ".msi", ".lnk", ".ps1", ".vbs", ".sh", ".com", ".scr", ".reg"}))
            return "PC plugin / program";
        if (isKept(e))
            return {};
        return "other";
    }

    std::string stageZip(const fs::path &source, const fs::path &dest, const Options &options)
    {
        std::error_code ec;
        if (!fs::create_directory(dest, ec))
            return "cannot create a new staging folder";
        std::string error;
        try
        {
            Skips skips;
            std::vector<LeftOut> left;
            Meter meter(options);
            error = extractZip(source, dest, options, skips, left, dest, meter, true);
        }
        catch (const std::exception &e)
        {
            error = e.what();
        }
        if (!error.empty())
            fs::remove_all(dest, ec);
        return error;
    }

    static Result installSteps(const fs::path &source, const fs::path &modsRoot, const Options &options);
    Result install(const fs::path &source, const fs::path &modsRoot, const Options &options)
    {
        try
        {
            return installSteps(source, modsRoot, options);
        }
        catch (const std::exception &e) // a file name that is no text on this system, no memory: an answer, never a crash
        {
            const std::lock_guard<std::mutex> lock(g_placeMutex);
            bool clear = true;
            recoverJournal(modsRoot, clear);
            return failedResult(std::string("cannot install it: ") + e.what());
        }
    }

    static Result installSteps(const fs::path &source, const fs::path &modsRoot, const Options &options)
    {
        std::error_code ec;
        if (modsRoot.empty())
            return failedResult("no mods folder");
        const fs::file_status st = fs::status(source, ec);
        if (!fs::exists(st))
            return failedResult("not found: " + sa_util::u8(source.filename()));
        fs::create_directories(modsRoot, ec);
        if (!fs::is_directory(modsRoot, ec))
            return failedResult("cannot make the mods folder: " + sa_util::u8(modsRoot));
        const fs::path rootC = fs::weakly_canonical(modsRoot, ec), srcC = fs::weakly_canonical(source, ec);
        {
            const std::string a = sa_util::u8Generic(srcC), b = sa_util::u8Generic(rootC);
            // an inbox item: in mods/_install, or an archive lying in the mods folder itself
            const bool inbox = options.fromInbox && (a.rfind(b + "/_install/", 0) == 0 || (!fs::is_directory(st) && srcC.parent_path() == rootC));
            if (!inbox && (a == b || a.rfind(b + "/", 0) == 0))
                return failedResult("that is already in the mods folder");
            if (fs::is_directory(st) && b.rfind(a + "/", 0) == 0)
                return failedResult("that folder holds the mods folder itself");
        }
        const fs::path src = source.filename().empty() ? source.parent_path() : source; // "folder/"
        const std::string sourceName = options.sourceName.empty() ? sa_util::u8(src.filename()) : options.sourceName;
        std::string stem = sa_util::u8(fs::u8path(sourceName).stem());
        if (fs::is_directory(st))
            stem = sourceName;
        // download sites put an id in front of the file name: "1294601349_tvr_sagaris"
        stem = withoutSiteId(stem);

        {
            const std::lock_guard<std::mutex> lock(g_placeMutex);
            bool clear = true;
            recoverJournal(modsRoot, clear); // what an install that was stopped left behind
            if (!clear)
                return failedResult("an earlier install was stopped and cannot be undone yet: a file in the mods folder is in use. Close the game "
                                    "and other programs that use the folder, then press Try again.");
        }
        const fs::path stagingRoot = modsRoot / ".staging";
        const fs::path staging = stagingRoot / (std::to_string(g_stage.fetch_add(1)) + "-" +
                                                std::to_string(static_cast<unsigned long long>(std::chrono::steady_clock::now().time_since_epoch().count() & 0xFFFFFF)));
        fs::create_directories(staging, ec);
        if (ec)
            return failedResult("cannot write to the mods folder: " + ec.message());
        struct Cleanup
        {
            fs::path staging, root;
            ~Cleanup()
            {
                std::error_code e;
                fs::remove_all(staging, e);
                fs::remove(root, e); // only when empty
            }
        } cleanup{staging, stagingRoot};

        Skips skips;
        std::string err;
        std::vector<LeftOut> left;
        Meter meter(options);
        if (fs::is_directory(st))
            err = copyFolder(src, staging / fs::u8path(cleanName(stem)), options, skips, left, modsRoot, meter);
        else
        {
            std::string kind = extOf(sourceName);
            {
                std::ifstream in(source, std::ios::binary);
                char m[8] = {};
                in.read(m, 8);
                if (std::memcmp(m, "PK\x03\x04", 4) == 0 || std::memcmp(m, "PK\x05\x06", 4) == 0)
                    kind = ".zip";
                else if (std::memcmp(m, "Rar!", 4) == 0)
                    kind = ".rar";
                else if (std::memcmp(m, "7z\xBC\xAF", 4) == 0)
                    kind = ".7z";
                else if (looksNative(reinterpret_cast<const uint8_t *>(m), static_cast<size_t>(in.gcount())))
                    kind = "program";
                else if (m[0] == 'M' && m[1] == 'Z' && clickteam::isInstaller(source))
                    kind = "installer";
            }
            if (kind == "installer")
                err = extractInstaller(source, staging, options, skips, left, modsRoot, meter);
            else if (kind == ".zip")
                err = extractZip(source, staging, options, skips, left, modsRoot, meter);
            else if (isOneOf(kind, {".rar", ".7z"}) || (isTar(kind) && !modext::findTools().empty()))
                err = extractOther(source, staging, options, skips, left, modsRoot, meter);
            else if (isTar(kind))
                err = kind.substr(1) + " archives are not opened here: unpack it first (or repack it as a .zip) and install the folder or the zip";
            else
            {
                if (kind == "program" || skipReason(lower(sourceName)) == "phone / computer program")
                    err = sourceName + " is a program for a phone or computer, not a mod";
                else if (kind.size() == 4 && kind.find_first_not_of("0123456789", 1) == std::string::npos) // name.7z.002
                    err = unpackProblem({sa_util::unarc::Code::Parts, "this is one part of an archive that was split into several files"});
                else if (!isUseful(kind))
                    err = sourceName + " is not a mod file: choose a .zip, a folder, or a model / data file / Lua or CLEO script";
                else
                {
                    const uint64_t sz = fs::file_size(source, ec);
                    if (const uint64_t freeNow = freeBytesAt(modsRoot); !enoughSpace(sz, freeNow))
                        err = noSpace(sz, freeNow);
                    else
                    {
                        meter.stage("unpack", sz, 1);
                        const fs::path mod = staging / fs::u8path(cleanName(stem));
                        fs::path to = mod / fs::u8path(cleanName(sourceName));
                        if (kind == ".lua")
                            to = mod / "scripts" / "main.lua";
                        else if (isCleo(kind))
                            to = mod / "cleo" / fs::u8path(cleanName(sourceName));
                        fs::create_directories(to.parent_path(), ec);
                        fs::copy_file(source, to, fs::copy_options::overwrite_existing, ec);
                        if (ec)
                            err = "cannot copy the file: " + ec.message();
                    }
                }
            }
        }
        if (!err.empty())
        {
            say("not installed: " + err);
            Result r;
            r.message = err;
            r.notes = skips.notes();
            return r;
        }
        leaveOutPrograms(staging, skips);
        const uint64_t written = meter.p.bytesTotal;
        Result res = place(staging, cleanName(stem), modsRoot, options, sourceName, meter);
        res.left = left;
        for (const std::string &n : skips.notes())
            res.notes.push_back(n);
        if (res.ok)
            meter.stage("finish");
        if (res.ok && written >= kBig * 4)
            res.message += ", " + gbText(written);
        const bool nothing = !res.ok && res.message.rfind("no mod files found", 0) == 0;
        if (nothing && !res.notes.empty()) // an archive of plug-ins and programs only
            res.message = "no mod files found";
        if ((res.ok || nothing) && !res.notes.empty())
        {
            std::string all;
            for (const std::string &n : res.notes)
                all += (all.empty() ? "" : "; ") + n;
            res.message += " (" + all + ")";
        }
        say(res.message);
        return res;
    }

    bool recover(const fs::path &root, bool &clear)
    {
        const std::lock_guard<std::mutex> lock(g_placeMutex);
        std::error_code ec;
        const bool did = recoverJournal(root, clear);
        return (fs::exists(root / ".staging", ec) && fs::remove_all(root / ".staging", ec) > 0) || did;
    }

    std::string removedStamp()
    {
        char stamp[32];
        const std::time_t now = std::time(nullptr);
        std::tm tmv{};
#ifdef _WIN32
        localtime_s(&tmv, &now);
#else
        localtime_r(&now, &tmv);
#endif
        std::strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &tmv);
        return stamp;
    }

    fs::path moveToRemoved(const fs::path &root, const fs::path &from, const std::string &name, std::string &error)
    {
        std::error_code ec;
        const fs::path bin = fs::absolute(root, ec).parent_path() / "mods-removed";
        fs::create_directories(bin, ec);
        const fs::path target = sa_util::uniqueDir(bin, name);
        ec.clear();
        fs::rename(from, target, ec);
        if (ec) // another volume
        {
            ec.clear();
            fs::copy(from, target, fs::copy_options::recursive, ec);
            std::error_code e2;
            if (ec)
                fs::remove_all(target, e2); // half a copy; `from` is whole
            else
                fs::remove_all(from, ec);
        }
        if (!ec)
            return target;
        error = ec.message();
        return {};
    }

    // dup-ok: lists the installed mods; the other list() functions list logs and profiles
    std::vector<ModEntry> list(const fs::path &root)
    {
        std::vector<ModEntry> out;
        std::error_code ec;
        const State st = readManagerIni(root / "modmanager.ini");
        auto add = [&](const fs::path &dir) {
            ModEntry m;
            m.name = sa_util::u8(dir.filename());
            const std::string title = modIniValue(dir / "mod.ini", "name");
            m.title = title.empty() ? m.name : title;
            const std::string own = modIniValue(dir / "mod.ini", "enabled");
            m.enabled = own.empty() || truthy(own);
            for (const auto &kv : st.enabled)
                if (lower(kv.first) == lower(m.name))
                    m.enabled = truthy(kv.second);
            std::set<std::string> kinds;
            for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
            {
                if (!it->is_regular_file(ec))
                    continue;
                const std::string e = extOf(sa_util::u8(it->path().filename()));
                if (it->path().filename() == "mod.ini")
                    continue;
                ++m.files;
                m.bytes += fs::file_size(it->path(), ec);
                if (isOneOf(e, {".dff", ".txd", ".col"}))
                    kinds.insert("models");
                else if (isData(e))
                    kinds.insert("data");
                else if (e == ".ifp")
                    kinds.insert("animations");
                else if (e == ".lua")
                    kinds.insert("Lua");
                else if (isCleo(e))
                    kinds.insert("CLEO");
                else if (isAudio(e))
                    kinds.insert("sounds");
                else if (e == ".img")
                    kinds.insert("archive");
                else if (modkinds::isOfGame(e))
                    kinds.insert("game files");
            }
            ec.clear();
            for (const std::string &k : kinds)
                m.kinds += (m.kinds.empty() ? "" : ", ") + k;
            m.summary = (m.kinds.empty() ? std::string("no known files") : m.kinds) + " · " + std::to_string(m.files) +
                        (m.files == 1 ? " file · " : " files · ") + sizeText(m.bytes);
            out.push_back(std::move(m));
        };
        for (const fs::path &base : {root, root / "modloader"})
            for (const fs::path &c : children(base))
            {
                const std::string n = sa_util::u8(c.filename());
                if (n.empty() || n[0] == '.' || n == "_install" || lower(n) == "modloader" || !fs::is_directory(fs::symlink_status(c, ec)))
                    continue;
                add(c);
            }
        std::sort(out.begin(), out.end(), [](const ModEntry &a, const ModEntry &b) { return lower(a.name) < lower(b.name); });
        return out;
    }

    std::string listText(const fs::path &root)
    {
        std::string out;
        auto clean = [](std::string s) {
            for (char &c : s)
                if (c == '\t' || c == '\n' || c == '\r')
                    c = ' ';
            return s;
        };
        for (const ModEntry &m : list(root))
            out += clean(m.name) + "\t" + (m.enabled ? "1" : "0") + "\t" + clean(m.title) + "\t" + clean(m.summary) + "\n";
        return out;
    }

    // dup-ok: enables or disables an installed mod; the others toggle debug and touch state
    bool setEnabled(const fs::path &root, const std::string &name, bool on, std::string &error)
    {
        if (findMod(root, name, error).empty())
            return false;
        const fs::path path = root / "modmanager.ini";
        State st = readManagerIni(path);
        bool found = false;
        for (auto &kv : st.enabled)
            if (lower(kv.first) == lower(name))
            {
                kv.second = on ? "1" : "0";
                found = true;
            }
        if (!found)
            st.enabled.emplace_back(name, on ? "1" : "0");
        if (!writeState(path, st))
        {
            error = "cannot write modmanager.ini";
            return false;
        }
        return true;
    }

    // ---- the inbox ----
    namespace
    {
        // dup-ok: the installer's file hash; the game ones hash other data (mod draw / sfx ids)
        uint64_t fnv(uint64_t h, const void *data, size_t n)
        {
            const uint8_t *p = static_cast<const uint8_t *>(data);
            for (size_t i = 0; i < n; ++i)
                h = (h ^ p[i]) * 1099511628211ull;
            return h;
        }
        // size + first and last MB of a file; for a folder: names and sizes. Cached by (path, size, mtime).
        std::string itemHash(const fs::path &p, bool folder)
        {
            uint64_t h = 1469598103934665603ull;
            std::error_code ec;
            if (folder)
            {
                std::vector<std::string> names;
                for (fs::recursive_directory_iterator it(p, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
                    if (it->is_regular_file(ec))
                        names.push_back(sa_util::u8Generic(fs::relative(it->path(), p, ec)) + ":" + std::to_string(fs::file_size(it->path(), ec)));
                std::sort(names.begin(), names.end());
                for (const std::string &n : names)
                    h = fnv(h, n.data(), n.size());
            }
            else
            {
                const uint64_t size = fs::file_size(p, ec);
                h = fnv(h, &size, sizeof size);
                std::ifstream in(p, std::ios::binary);
                std::vector<char> buf(1 << 20);
                in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
                h = fnv(h, buf.data(), static_cast<size_t>(in.gcount()));
                if (size > buf.size() * 2)
                {
                    in.clear();
                    in.seekg(static_cast<std::streamoff>(size - buf.size()));
                    in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
                    h = fnv(h, buf.data(), static_cast<size_t>(in.gcount()));
                }
            }
            char hex[20];
            std::snprintf(hex, sizeof hex, "%016llx", static_cast<unsigned long long>(h));
            return hex;
        }
        std::set<std::string> knownHashes(const fs::path &root)
        {
            std::set<std::string> out;
            std::ifstream in(root / ".installed" / "hashes.txt");
            std::string line;
            while (std::getline(in, line))
            {
                const size_t sp = line.find(' ');
                out.insert(sp == std::string::npos ? line : line.substr(0, sp));
            }
            return out;
        }
        // newest change time inside an item (a folder: any file), as seconds before now
        long long quietSeconds(const fs::path &p, bool folder)
        {
            std::error_code ec;
            auto newest = fs::last_write_time(p, ec);
            if (folder)
                for (fs::recursive_directory_iterator it(p, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
                {
                    const auto t = fs::last_write_time(it->path(), ec);
                    if (!ec && t > newest)
                        newest = t;
                }
            const auto age = fs::file_time_type::clock::now() - newest;
            return std::chrono::duration_cast<std::chrono::seconds>(age).count();
        }
        std::map<std::string, std::string> g_hashCache; // "path|size|mtime" -> hash
        std::mutex g_hashMutex;
    }

    fs::path inboxFolder(const fs::path &root)
    {
        const fs::path dir = root / "_install";
        std::error_code ec;
        if (!fs::is_directory(dir, ec))
        {
            fs::create_directories(dir, ec);
            std::ofstream(dir / "README.txt")
                << "Mods inbox. Put a mod here (a .zip / .7z / .rar, an Install Creator .exe, or a folder), then open the game and press Install all.\n"
                   "Archives can also go straight into the mods folder one level up.\n";
        }
        return dir;
    }

    std::vector<InboxItem> inboxScan(const fs::path &root, int settleSeconds)
    {
        std::vector<InboxItem> out;
        std::error_code ec;
        if (!fs::is_directory(root, ec))
            return out;
        const std::set<std::string> known = knownHashes(root);
        auto consider = [&](const fs::directory_entry &d, bool anyKind) {
            const std::string n = sa_util::u8(d.path().filename());
            if (n.empty() || n[0] == '.' || n == "README.txt" || n == "modmanager.ini" || n == "mods.ini" || n == "modloader.ini")
                return;
            const bool folder = d.is_directory(ec);
            if (!folder && !d.is_regular_file(ec))
                return;
            const std::string e = extOf(n);
            const bool archive = e == ".zip" || e == ".7z" || e == ".rar" || (!folder && e == ".exe" && clickteam::isInstaller(d.path()));
            if (!anyKind && !archive)
                return;
            if (!folder && !archive && skipReason(lower(n)) == "other file type")
                return;
            if (quietSeconds(d.path(), folder) < settleSeconds)
                return; // still being copied
            InboxItem it;
            it.path = d.path();
            it.name = n;
            it.folder = folder;
            if (folder)
                for (fs::recursive_directory_iterator r(d.path(), fs::directory_options::skip_permission_denied, ec), end; !ec && r != end; r.increment(ec))
                    it.bytes += r->is_regular_file(ec) ? fs::file_size(r->path(), ec) : 0;
            else
                it.bytes = fs::file_size(d.path(), ec);
            const std::string key = sa_util::u8(d.path()) + "|" + std::to_string(it.bytes) + "|" + std::to_string(static_cast<long long>(d.last_write_time(ec).time_since_epoch().count()));
            std::string h;
            {
                std::lock_guard<std::mutex> lock(g_hashMutex);
                auto c = g_hashCache.find(key);
                if (c != g_hashCache.end())
                    h = c->second;
            }
            if (h.empty())
            {
                h = itemHash(d.path(), folder);
                std::lock_guard<std::mutex> lock(g_hashMutex);
                g_hashCache[key] = h;
            }
            it.duplicate = known.count(h) != 0;
            out.push_back(std::move(it));
        };
        for (const fs::directory_entry &d : fs::directory_iterator(root, ec))
            consider(d, false);
        const fs::path inbox = root / "_install";
        if (fs::is_directory(inbox, ec))
            for (const fs::directory_entry &d : fs::directory_iterator(inbox, ec))
                consider(d, true);
        std::sort(out.begin(), out.end(), [](const InboxItem &a, const InboxItem &b) { return lower(a.name) < lower(b.name); });
        return out;
    }

    namespace
    {
        fs::path failedList(const fs::path &root) { return root / ".installed" / "failed.txt"; }
        // "hash<TAB>name<TAB>reason" per line
        std::vector<std::array<std::string, 3>> readFailed(const fs::path &root)
        {
            std::vector<std::array<std::string, 3>> out;
            std::ifstream in(failedList(root));
            std::string line;
            while (std::getline(in, line))
            {
                const size_t a = line.find('\t'), b = a == std::string::npos ? a : line.find('\t', a + 1);
                if (b != std::string::npos)
                    out.push_back({line.substr(0, a), line.substr(a + 1, b - a - 1), line.substr(b + 1)});
            }
            return out;
        }
        void writeFailed(const fs::path &root, const std::vector<std::array<std::string, 3>> &rows)
        {
            std::error_code ec;
            if (rows.empty())
            {
                fs::remove(failedList(root), ec);
                return;
            }
            fs::create_directories(failedList(root).parent_path(), ec);
            std::ofstream out(failedList(root), std::ios::trunc);
            for (const auto &r : rows)
                out << r[0] << '\t' << r[1] << '\t' << r[2] << '\n';
        }
        // at most `max` bytes, whole UTF-8 characters, "..." where it was cut
        std::string cutText(const std::string &s, size_t max)
        {
            if (s.size() <= max)
                return s;
            size_t cut = max - 3;
            while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80)
                --cut;
            return s.substr(0, cut) + "...";
        }
    }

    void inboxForget(const fs::path &root, const std::string &name)
    {
        std::vector<std::array<std::string, 3>> rows = readFailed(root);
        const size_t before = rows.size();
        rows.erase(std::remove_if(rows.begin(), rows.end(), [&](const auto &r) { return r[1] == name; }), rows.end());
        if (rows.size() != before)
            writeFailed(root, rows);
    }

    void inboxMarkFailed(const fs::path &root, const fs::path &item, const std::string &reason)
    {
        const std::string name = sa_util::u8(item.filename());
        inboxForget(root, name);
        std::string line = reason;
        for (char &c : line)
            if (c == '\n' || c == '\r' || c == '\t')
                c = ' ';
        std::error_code ec;
        std::vector<std::array<std::string, 3>> rows = readFailed(root);
        rows.push_back({itemHash(item, fs::is_directory(item, ec)), name, line});
        writeFailed(root, rows);
    }

    std::string inboxFailure(const fs::path &root, const fs::path &item)
    {
        const std::string name = sa_util::u8(item.filename());
        std::error_code ec;
        for (const auto &r : readFailed(root))
            if (r[1] == name && r[0] == itemHash(item, fs::is_directory(item, ec))) // another file under that name: no record
            {
                // [sa] an app before 0.1.2 had no reader for .7z / .rar: what it gave up on gets another try
                const bool old = r[2].find("uses a compression filter the built-in unpacker cannot read") != std::string::npos || r[2].find("archives need libarchive") != std::string::npos;
                return old ? std::string() : r[2];
            }
        return {};
    }

    std::string unpackProblem(const sa_util::unarc::Status &st)
    {
        using sa_util::unarc::Code;
        const std::string where = SA_MODEXT_RUNS ? "" : " on a computer";
        switch (st.code)
        {
        case Code::Password: return st.text + ". Repack it as a .zip without a password" + where;
        case Code::Parts: return st.text + ". Unpack all the parts together and repack them as one .zip" + where;
        case Code::Unsupported:
        case Code::Memory: return st.text + ". Repack it as a .zip" + where;
        case Code::Damaged: return st.text + ". Download it again";
        default: return st.text;
        }
    }

    bool cannotUnpackHere(const std::string &message)
    {
        return message.find("epack it as a .zip") != std::string::npos || message.find("epack them as one .zip") != std::string::npos;
    }

    std::string failureToast(const std::string &name, const std::string &message)
    {
        const std::string n = cutText(name, 40); // a long file name is cut, never the advice
        const char *where = SA_MODEXT_RUNS ? "." : " on a computer.";
        if (cannotUnpackHere(message) && message.find("with a password") != std::string::npos)
            return n + " has a password. Repack it as a .zip without one" + where;
        if (cannotUnpackHere(message) && message.find("one part of an archive") != std::string::npos)
            return n + " is only one of several parts. Repack them as one .zip" + where;
        if (cannotUnpackHere(message))
            return "Can't unpack " + n + " here. Repack it as a .zip" + where;
        return cutText(n + " was not installed: " + message, 120);
    }

    bool inboxFinish(const fs::path &root, const InboxItem &item, bool record, std::string &error)
    {
        std::error_code ec;
        inboxForget(root, item.name);
        const fs::path done = root / ".installed";
        fs::create_directories(done, ec);
        fs::path to = done / sa_util::pathOf(item.name);
        for (int i = 2; fs::exists(to, ec); ++i)
            to = done / sa_util::pathOf(sa_util::u8(sa_util::pathOf(item.name).stem()) + "-" + std::to_string(i) + sa_util::u8(sa_util::pathOf(item.name).extension()));
        if (record)
        {
            const std::string h = itemHash(item.path, item.folder);
            std::ofstream out(done / "hashes.txt", std::ios::app);
            out << h << " " << item.name << "\n";
        }
        fs::rename(item.path, to, ec);
        if (ec) // another volume: copy then remove
        {
            ec.clear();
            fs::copy(item.path, to, fs::copy_options::recursive, ec);
            if (!ec)
                fs::remove_all(item.path, ec);
        }
        if (ec)
        {
            error = "cannot move " + item.name + " to .installed: " + ec.message();
            return false;
        }
        return true;
    }

    // dup-ok: removes an installed mod; the others remove media, CLEO audio and profiles
    bool remove(const fs::path &root, const std::string &name, std::string &error)
    {
        const fs::path dir = findMod(root, name, error);
        if (dir.empty())
            return false;
        std::error_code ec;
        fs::path gone = root / (".removing-" + std::to_string(g_stage.fetch_add(1)));
        fs::rename(dir, gone, ec);
        if (ec)
        {
            error = "cannot remove " + name + ": " + ec.message();
            return false;
        }
        fs::remove_all(gone, ec);
        const fs::path path = root / "modmanager.ini";
        if (fs::is_regular_file(path, ec))
        {
            State st = readManagerIni(path);
            auto drop = [&](std::vector<std::pair<std::string, std::string>> &v) {
                v.erase(std::remove_if(v.begin(), v.end(), [&](const auto &kv) { return lower(kv.first) == lower(name); }), v.end());
            };
            drop(st.enabled);
            drop(st.priority);
            drop(st.allow);
            modrank::dropMod(st.wins, name);
            writeState(path, st);
        }
        return true;
    }
}
