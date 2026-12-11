// [sa] See sa_modmgr.h and docs/MODS.md.
#include "game/sa_modmgr.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "game/sa_cleo.h"

#include "game/sa_mod_formats.h"
#include "game/sa_mod_install.h"
#include "game/sa_mods.h"
#include "game/sa_modmgr_archive.h"
#include "game/sa_mod_external.h"
#include "game/sa_modmgr_meta.h"
#include "game/sa_modmgr_view.h" // noteRestart
#include "util/u8path.h" // u8 / pathOf
#include "util/str.h"   // lower / trim: the shared string helpers
#include "util/file_io.h" // uniqueDir
#include "util/zip.h"   // the zip central directory: the shared reader
#include "game/sa_trainer.h"
#include "ui/prompts.h"
#include "ui/prompts_menus.h"
#include "ui/text_form.h"
#include "platform/platform.h"
#include "runtime/ps2_control.h"

#include <algorithm>
#include <chrono>
#include <atomic>
#include <cctype>
#include <cstdlib>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <fstream>
#include <future>
#include <map>
#include <mutex>
#include <set>
#include <thread>

namespace fs = std::filesystem;
namespace formats = gtasa::mods::formats;

namespace gtasa::modmgr
{
    namespace
    {
        // ---- limits of the extractor / copier ----
        constexpr size_t kMaxEntries = 20000;
        using modinstall::kMaxFileBytes; // one file, one mod (sa_mod_limits.h)
        using modinstall::kMaxTotalBytes;
        constexpr uint64_t kMaxCentralDir = 64ull * 1024 * 1024;

        using sa_util::lower;
        using sa_util::trim;
        void say(const std::string &s) { std::fprintf(stderr, "[sa-modmgr] %s\n", s.c_str()); }

        // Extracts a .zip into `dest` (an empty, new folder). Returns "" or an error.
        std::string extractZip(const fs::path &zip, const fs::path &dest)
        {
            std::ifstream in(zip, std::ios::binary);
            if (!in)
                return "cannot read the zip file";
            uint64_t fileSize = 0;
            sa_util::zip::End end;
            std::vector<uint8_t> cd;
            if (std::string err = sa_util::zip::openArchive(in, fileSize, end, cd, kMaxEntries, kMaxCentralDir,
                                                            "zip64 archives are not supported; repack the mod as a normal zip or drop its folder");
                !err.empty())
                return err;
            const uint32_t total = end.entries;

            struct Item { std::string rel; uint16_t method; uint32_t crc, csize, usize, local; bool dir; };
            std::vector<Item> items;
            uint64_t totalBytes = 0;
            size_t pos = 0;
            for (uint32_t n = 0; n < total; ++n)
            {
                sa_util::zip::DirEntry e;
                if (const sa_util::zip::DirRead dr = sa_util::zip::readDirEntry(cd, pos, e); dr != sa_util::zip::DirRead::Ok)
                    return sa_util::zip::dirReadText(dr);
                const std::string &name = e.name;
                if (e.flags & 1)
                    return "the zip is password protected";
                if (e.compressed == 0xFFFFFFFFu || e.size == 0xFFFFFFFFu || e.localOffset == 0xFFFFFFFFu)
                    return "zip64 entry: not supported";
                std::string rel;
                if (name.find('\0') != std::string::npos || !safeRelativePath(name, rel))
                {
                    // directory entries like "./" are harmless
                    std::string probe = name;
                    for (char &c : probe)
                        if (c == '\\')
                            c = '/';
                    if (probe == "./" || probe == "/")
                        continue;
                    return "unsafe path in the zip (" + name.substr(0, 60) + "): refused";
                }
                const bool dir = !name.empty() && (name.back() == '/' || name.back() == '\\');
                if (!dir && !junkCategory(rel).empty())
                    continue;
                if (((e.externalAttributes >> 16) & 0xF000u) == 0xA000u) // a symbolic link
                    continue;
                if (!dir)
                {
                    if (e.method != 0 && e.method != 8)
                        return "unsupported compression method " + std::to_string(e.method) + " in " + rel;
                    const bool img = lower(fs::path(rel).extension().string()) == ".img";
                    if (const uint64_t most = img ? modinstall::kMaxImgArchived : kMaxFileBytes; e.size > most)
                        return rel + " is larger than " + std::to_string(most >> 20) + " MB" + (img ? " (unpack it and install the folder)" : "");
                    totalBytes += e.size;
                    if (totalBytes > kMaxTotalBytes)
                        return "the zip unpacks to more than " + std::to_string(kMaxTotalBytes >> 20) + " MB";
                    // a compression ratio far beyond what real files reach is a zip bomb
                    if (e.compressed > 0 && e.size / e.compressed > 2000 && e.size > (16u << 20))
                        return "suspicious compression ratio in " + rel;
                }
                items.push_back({rel, e.method, e.crc, e.compressed, e.size, e.localOffset, dir});
            }
            std::error_code ec;
            const fs::path base = fs::weakly_canonical(dest, ec);
            for (const Item &it : items)
            {
                const fs::path target = dest / fs::u8path(it.rel);
                // belt and braces: the resolved target must stay below the destination
                const fs::path norm = target.lexically_normal();
                if (norm.generic_string().rfind(base.lexically_normal().generic_string(), 0) != 0 && norm.generic_string().rfind(dest.lexically_normal().generic_string(), 0) != 0)
                    return "unsafe path in the zip: " + it.rel;
                if (it.dir)
                {
                    fs::create_directories(target, ec);
                    continue;
                }
                std::vector<uint8_t> data;
                const auto inflateRaw = [](const uint8_t *p, size_t n, size_t limit, std::vector<uint8_t> &out) { return platform::inflate(p, n, true, limit, out); };
                if (std::string err = sa_util::zip::readEntry(in, fileSize, it.rel, it.local, it.method, it.csize, it.usize, it.crc, inflateRaw, data);
                    !err.empty())
                    return err;
                fs::create_directories(target.parent_path(), ec);
                std::ofstream out(target, std::ios::binary);
                if (!out || (!data.empty() && !out.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()))))
                    return "cannot write " + it.rel;
            }
            return {};
        }

        // Copies a folder (no links followed) into `dest`.
        std::string copyFolder(const fs::path &src, const fs::path &dest)
        {
            std::error_code ec;
            uint64_t total = 0;
            std::vector<std::pair<fs::path, uint64_t>> files;
            for (fs::recursive_directory_iterator it(src, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
            {
                const fs::path p = it->path();
                if (it->is_symlink(ec))
                    continue;
                const fs::path rel = p.lexically_relative(src);
                if (it->is_directory(ec))
                {
                    fs::create_directories(dest / rel, ec);
                    continue;
                }
                if (!it->is_regular_file(ec))
                    continue;
                const uint64_t sz = fs::file_size(p, ec);
                if (const uint64_t most = lower(p.extension().string()) == ".img" ? modinstall::kMaxImgFolder : kMaxFileBytes; sz > most)
                    return p.filename().string() + " is larger than " + std::to_string(most >> 20) + " MB";
                total += sz;
                if (files.size() >= kMaxEntries)
                    return "the folder has more than " + std::to_string(kMaxEntries) + " files";
                files.emplace_back(rel, sz);
            }
            if (total > kMaxTotalBytes) // nobody is asked here (a start, a drop): the launcher's Mods page does that
                return src.filename().string() + " is " + modinstall::gbText(total) +
                       (SA_MODEXT_RUNS ? ": mods this big are installed from the launcher (Mods > Install all), which asks first" : ": too big for this device");
            modinstall::FolderCopy copier(total);
            for (const auto &[rel, sz] : files)
            {
                fs::create_directories((dest / rel).parent_path(), ec);
                if (std::string err = copier.copy(src / rel, dest / rel, sz); !err.empty())
                    return err;
            }
            return {};
        }

        std::string cleanName(std::string n)
        {
            std::string out;
            for (unsigned char c : n)
                out += (std::isalnum(c) || c == ' ' || c == '.' || c == '_' || c == '-' || c == '(' || c == ')' || c == '+') ? static_cast<char>(c) : '_';
            while (!out.empty() && (out.front() == '.' || out.front() == ' '))
                out.erase(out.begin());
            while (!out.empty() && (out.back() == '.' || out.back() == ' '))
                out.pop_back();
            if (out.size() > 60)
                out.resize(60);
            return out.empty() ? "mod" : out;
        }
        using sa_util::uniqueDir; // root / name, else name-2, name-3 ... (src/util/file_io.h)

        bool isGameTreeName(const std::string &l)
        {
            static const char *names[] = {"models", "data", "anim", "cleo", "text", "audio", "movies", "scripts", "gta3.img", "modloader", "stream", "icons"};
            if (std::any_of(std::begin(names), std::end(names), [&](const char *n) { return l == n; }))
                return true;
            // [sa] sound mods: "Bank_046/", "bank_1/" and the sound packs "GENRL/", "FEET/" ... are parts of one mod (the folder name says which
            // sound it replaces), never separate mods. SA_MODS_SPLIT_BANKS=1: the old split.
            static const char *packs[] = {"genrl", "feet", "pain_a", "spc_ea", "spc_fa", "spc_ga", "spc_na", "spc_pa"};
            const bool bank = l.size() > 5 && l.compare(0, 5, "bank_") == 0 && std::isdigit((unsigned char)l[5]);
            const bool pack = std::any_of(std::begin(packs), std::end(packs), [&](const char *n) { return l == n; });
            if ((bank || pack) && !sa_env::is1("SA_MODS_SPLIT_BANKS"))
                return true;
            // [sa] "gtaroot", "Paste in san root folder", "copy to gta folder": instructions, not a name (the archive's name is used)
            return l.find("root") != std::string::npos || l.rfind("paste", 0) == 0 || l.rfind("copy ", 0) == 0 || l.find("gta folder") != std::string::npos ||
                   l.find("game directory") != std::string::npos;
        }
        bool usefulFile(const fs::path &p)
        {
            const formats::Handler *h = formats::find(formats::extensionOf(lower(p.filename().string())));
            return h && (h->kind == formats::Kind::Disc || h->kind == formats::Kind::Data || h->kind == formats::Kind::Script || h->kind == formats::Kind::Program || h->kind == formats::Kind::Audio);
        }
        bool isImage(const fs::path &p)
        {
            const std::string e = lower(p.extension().string());
            return e == ".png" || e == ".jpg" || e == ".jpeg" || e == ".tga" || e == ".dds" || e == ".bmp";
        }
        void removeJunk(const fs::path &dir)
        {
            std::error_code ec;
            std::vector<fs::path> junk;
            for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
            {
                const std::string l = lower(it->path().filename().string());
                if (l == "__macosx" || l == ".ds_store" || l == "thumbs.db" || l == "desktop.ini")
                    junk.push_back(it->path());
            }
            for (const fs::path &j : junk)
                fs::remove_all(j, ec);
        }

        // Looks at the unpacked tree in `staging` and moves it into the mods folder as one mod, or several:
        // - wrapper folders (a single top folder, "GTA San Andreas/", "modloader/") are stripped
        // - a "modloader/" folder holds one mod per sub folder; a folder whose sub folders each hold mod files is a pack and is split
        //   into one mod per sub folder ("<pack> - <sub>", mod.ini pack=<pack>) unless `onePack`
        // - game-tree folders (models/ data/ ...) or loose files make one mod named after the wrapper folder or the archive
        InstallResult place(const fs::path &staging, const std::string &fallback, const fs::path &modsRoot, bool onePack, const std::string &sourceName,
                            const std::string &packName)
        {
            InstallResult res;
            std::error_code ec;
            removeJunk(staging);
            const fs::path logo = modinstall::rootPreview(staging);
            std::string packNote;
            const std::vector<modinstall::LayoutMod> outs = modinstall::planLayout(staging, fallback, onePack, {usefulFile, isImage, isGameTreeName}, packNote);
            if (outs.empty())
            {
                // [sa] only PC plug-ins inside: say that, not "nothing found"
                bool plugin = false;
                for (fs::recursive_directory_iterator it(staging, ec), end; !ec && it != end; it.increment(ec))
                {
                    const std::string e = lower(it->path().extension().string());
                    plugin = plugin || e == ".asi" || e == ".dll" || e == ".exe" || e == ".cleo";
                }
                if (plugin)
                    return {false, "this is a PC plug-in (.asi / .dll / .exe). PC programs can't run here, so there is nothing to install", {}};
                return {false, "no mod files found (looked for .dff .txd .ide .dat .cfg .ifp .col .lua, or a models/ or data/ folder)", {}};
            }
            for (const modinstall::LayoutMod &o : outs)
            {
                const std::string name = cleanName(o.name);
                const fs::path to = uniqueDir(modsRoot, name);
                fs::rename(o.dir, to, ec);
                if (ec)
                    return {false, "cannot move " + name + " into the mods folder: " + ec.message(), res.mods};
                if (!logo.empty() && !fs::exists(to / "preview.png", ec))
                    fs::copy_file(logo, to / "preview.png", ec);
                modinstall::appendIni(to, {{"name", o.title.empty() && o.name != to.filename().string() ? o.name : o.title}, {"pack", packName.empty() ? o.pack : packName}, {"installed_from", sourceName}});
                meta::describeFolder(to); // [sa] the description, made once at install (readme_modbay.txt + mod.ini); also `mods describe`
                res.mods.push_back(to.filename().string());
            }
            res.ok = true;
            res.message = res.mods.size() == 1 ? "Installed " + res.mods[0] : "Installed " + std::to_string(res.mods.size()) + " mods";
            if (!packNote.empty())
                res.message += " from the pack " + packNote + " (one switch per part; 'install as one pack' keeps them together)";
            return res;
        }

        std::atomic<unsigned> g_stage{0};
    }

    InstallResult install(const fs::path &source, const fs::path &modsRoot, bool onePack, const std::string &packName)
    {
        InstallResult res;
        std::error_code ec;
        Progress &pg = progress();
        if (modsRoot.empty())
            return {false, "the mods folder is off", {}};
        if (!fs::exists(source, ec))
            return {false, "not found: " + source.string(), {}};
        fs::create_directories(modsRoot, ec);
        // already inside the mods folder: nothing to do
        {
            const fs::path a = fs::weakly_canonical(source, ec), b = fs::weakly_canonical(modsRoot, ec);
            // [sa] a folder already installed there; an archive or an item of the inbox (mods/_install) is installed
            const bool inbox = a.generic_string().rfind((b / "_install").generic_string() + "/", 0) == 0;
            if (a.generic_string().rfind(b.generic_string() + "/", 0) == 0 && fs::is_directory(source, ec) && !inbox)
                return {true, source.filename().string() + " is already in the mods folder", {}};
        }
        const fs::path stagingRoot = modsRoot / ".staging";
        const fs::path staging = stagingRoot / (std::to_string(g_stage.fetch_add(1)) + "-" + std::to_string(static_cast<unsigned long long>(
                                                       std::chrono::steady_clock::now().time_since_epoch().count() & 0xFFFFFF)));
        fs::create_directories(staging, ec);
        if (ec)
            return {false, "cannot write to the mods folder: " + ec.message(), {}};
        auto cleanup = [&] {
            std::error_code e2;
            fs::remove_all(staging, e2);
            fs::remove(stagingRoot, e2); // only when empty
        };
        // download sites put an id in front of the file name: "1294601349_tvr_sagaris", "nJ9zJv3m_Tofas_2007"
        std::string stem = source.stem().string();
        stem = modinstall::withoutSiteId(stem);
        const std::string ext = lower(source.extension().string());
        std::string err;
        std::string fallback = stem;
        std::vector<std::string> notes;
        // archive formats by extension or by the first bytes
        auto magic = [&]() -> std::string {
            std::ifstream in(source, std::ios::binary);
            char m[8] = {};
            in.read(m, 8);
            if (std::memcmp(m, "PK", 2) == 0)
                return ".zip";
            if (std::memcmp(m, "Rar!", 4) == 0)
                return ".rar";
            if (std::memcmp(m, "7z\xBC\xAF", 4) == 0)
                return ".7z";
            return "";
        };
        std::string kind = ext;
        if (fs::is_regular_file(source, ec) && kind != ".zip" && kind != ".rar" && kind != ".7z")
            if (const std::string mg = magic(); !mg.empty())
                kind = mg;
        const bool isArchiveExt = kind == ".zip" || kind == ".rar" || kind == ".7z" || kind == ".tar" || kind == ".gz" || kind == ".tgz" || kind == ".xz" || kind == ".bz2";
        pg.set("Starting", source.filename().string());
        if (fs::is_directory(source, ec))
        {
            pg.set("Copying", source.filename().string());
            err = copyFolder(source, staging);
            fallback = source.filename().string();
        }
        else if (isArchiveExt)
        {
            std::string why;
            const bool lib = archive::available(why);
            if (lib)
            {
                err = archive::extract(source, staging, archive::Limits{}, notes);
                if (!err.empty() && kind == ".zip" && err.rfind("damaged archive", 0) == 0) // e.g. a macOS libarchive quirk with __MACOSX entries
                {
                    std::error_code e3;
                    fs::remove_all(staging, e3);
                    fs::create_directories(staging, e3);
                    notes.clear();
                    err = extractZip(source, staging);
                }
            }
            else if (kind == ".zip")
                err = extractZip(source, staging);
            else
                err = kind.substr(1) + " archives need libarchive (" + why + ")";
            // [sa] RAR with a filter libarchive cannot read, or no libarchive at all: an unpacker that is already installed
            // (unar, 7zz / 7z, unrar, bsdtar; sa_mod_external.h), else a message with the one-line fix. SA_MODS_EXTERNAL=0: off.
            if (!err.empty() && kind != ".zip" && (modext::isFilterError(err) || !lib))
            {
                const std::string first = err;
                std::error_code e3;
                fs::remove_all(staging, e3);
                fs::create_directories(staging, e3);
                notes.clear();
                modext::Limits lim;
                const archive::Limits al;
                lim.maxEntries = al.maxEntries;
                lim.maxFileBytes = al.maxFileBytes;
                lim.maxTotalBytes = al.maxTotalBytes;
                std::map<std::string, int> junk;
                const modext::Outcome o = modext::extract(
                    source, staging, lim, [](const std::string &n, std::string &o2) { return safeRelativePath(n, o2); },
                    [](const std::string &rel) {
                        modext::Decision d;
                        d.reason = junkCategory(rel);
                        return d;
                    },
                    [&](const std::string &why2) { ++junk[why2]; pg.skipped++; }, [&] { return pg.cancel.load(); },
                    [&](const std::string &tool) { pg.set("Unpacking with " + tool, source.filename().string()); });
                if (o.noTool)
                    err = modext::noToolMessage(modext::isFilterError(first) ? "this RAR uses a compression filter the built-in unpacker cannot read"
                                                                              : first);
                else if (!o.error.empty())
                    err = o.error;
                else
                {
                    err.clear();
                    notes.push_back("unpacked with " + o.tool + " (the built-in unpacker cannot read this archive)");
                    for (const auto &kv : junk)
                        notes.push_back("skipped " + std::to_string(kv.second) + " x " + kv.first + " (never used here)");
                }
            }
        }
        else
        {
            // a single file: a model, texture, data file or script becomes a mod of its own
            const formats::Handler *h = formats::find(ext);
            if (!h || h->kind == formats::Kind::Archive || h->kind == formats::Kind::Doc)
            {
                cleanup();
                return {false, "not a mod. Drop a folder, an archive (.zip .7z .rar), or a model, texture, data file or .lua script", {}};
            }
            const fs::path mod = staging / fs::u8path(cleanName(stem));
            fs::create_directories(mod, ec);
            const bool script = h->kind == formats::Kind::Script;
            const fs::path to = script ? mod / "scripts" / "main.lua" : mod / source.filename();
            if (script)
                fs::create_directories(to.parent_path(), ec);
            fs::copy_file(source, to, fs::copy_options::overwrite_existing, ec);
            if (ec)
                err = "cannot copy the file: " + ec.message();
        }
        if (!err.empty())
        {
            cleanup();
            return {false, err, {}};
        }
        pg.set("Placing", "");
        res = place(staging, fallback, modsRoot, onePack, source.filename().string(), packName);
        cleanup();
        res.notes = notes;
        return res;
    }

    // ---------------------------------------------------------------------------------------------------------------------------
    // the main-thread side: drops, background installs, results
    namespace
    {
        struct Job
        {
            std::string path;
            std::future<InstallResult> result;
        };
        std::vector<Job> g_jobs;
        std::mutex g_msgMutex;
        std::vector<std::string> g_messages; // newest last, shown in the manager page
    }
    void pushMessage(const std::string &m)
    {
        std::lock_guard<std::mutex> lock(g_msgMutex);
        g_messages.push_back(m);
        if (g_messages.size() > 40)
            g_messages.erase(g_messages.begin());
        say(m);
    }
    std::vector<std::string> recentMessages()
    {
        std::lock_guard<std::mutex> lock(g_msgMutex);
        return g_messages;
    }

    // the result of an install: rescan, describe what the loader did with it
    std::string finishInstall(const InstallResult &r)
    {
        if (!r.ok)
            return "Not installed: " + r.message;
        std::string text = r.message;
        std::string skipNote;
        for (const std::string &n : r.notes)
            skipNote += (skipNote.empty() ? "" : "; ") + n;
        if (mods::ModDisc *m = mods::current())
        {
            m->reload();
            for (const std::string &name : r.mods)
                for (const mods::ModDisc::ModReport &mr : m->reports())
                    if (mr.name == name)
                    {
                        int unsupported = 0, pc = 0, unmatched = 0, over = 0;
                        for (const mods::ModDisc::FileReport &f : mr.entries)
                        {
                            using FS = mods::ModDisc::FileStatus;
                            unsupported += f.status == FS::Unsupported;
                            pc += f.status == FS::PcFormat && f.detail.find("loaded by") == std::string::npos;
                            unmatched += f.status == FS::Unmatched;
                            over += f.status == FS::Overridden;
                        }
                        text += (r.mods.size() > 1 ? "; " + name : std::string()) + ": " + std::to_string(mr.files) + " files active";
                        if (pc)
                            text += ", " + std::to_string(pc) + " PC-format (needs the host drawer)";
                        if (unsupported)
                            text += ", " + std::to_string(unsupported) + " unsupported";
                        if (unmatched)
                            text += ", " + std::to_string(unmatched) + " unmatched";
                        if (over)
                            text += ", " + std::to_string(over) + " overridden";
                        // [sa] the result card's other lines: what it needs and who it fights with (SA_MODS_CARD=0: as before)
                        static const bool card = sa_env::defaultOn("SA_MODS_CARD");
                        if (card)
                        {
                            if (!mr.missing.empty())
                            {
                                text += ". NEEDS";
                                for (const std::string &need : mr.missing)
                                    text += " \"" + need + "\"";
                                text += " (not installed or off)";
                            }
                            int wins = 0, loses = 0;
                            for (const mods::ModDisc::Conflict &cf : m->conflicts())
                            {
                                const bool lose = std::find(cf.losers.begin(), cf.losers.end(), name) != cf.losers.end();
                                loses += lose;
                                wins += cf.winner == name && !cf.merged;
                            }
                            if (wins || loses)
                                text += ". Conflicts: wins " + std::to_string(wins) + ", loses " + std::to_string(loses) + ui::prompts::keyOrWord(ui::prompts::device(), " (" + ui::prompts::modsKeyName() + ": details)", "", " (details: the Conflicts tab of the Mod Bay)");
                            for (const std::string &w : mr.wants)
                                if (std::find(mr.allowed.begin(), mr.allowed.end(), w) == mr.allowed.end())
                                    text += ". Its scripts want the game's script variables (big script packs do): " +
                                            ui::prompts::keyOrWord(ui::prompts::device(), "press A in the Mod Bay (" + ui::prompts::modsKeyName() + ") to allow it", "tap Allow script access on the mod in the Mod Bay",
                                                                   "open the Mod Bay (Mods tab), select it, press R3 and choose Allow script access");
                            if (!mr.enabled)
                                text += ". It is OFF" + (mr.reason.empty() ? std::string() : " (" + mr.reason + ")");
                        }
                    }
            bool restart = false; // [sa] only when one of the installed mods ships a file read once at start
            for (const std::string &name : r.mods)
                restart = restart || m->modNeedsRestart(name);
            if (restart)
                text += ". Restart the game to apply its data files";
            else if (!r.mods.empty())
                text += ". Applied now";
        }
        if (!skipNote.empty())
            text += ". (" + skipNote + ")";
        return text;
    }

    namespace
    {
        struct Pending
        {
            std::string path;
            bool onePack;
            std::string packName; // "": none
        };
        std::vector<Pending> g_pending;
    }
    void queueDrop(const std::string &path, bool onePack, const std::string &packName)
    {
        mods::ModDisc *m = mods::current();
        if (!m)
        {
            pushMessage("Mods are off: drop ignored");
            return;
        }
        pushMessage("Queued " + fs::path(path).filename().string());
        g_pending.push_back({path, onePack, packName});
    }

    // ---- boot-time install and the restart counter ----
    namespace
    {
        std::vector<std::string> g_bootReport; // one result card per installed item, shown once the game is up
        std::vector<std::string> g_bootFailed; // [sa] phones: one short line per item that could not be installed
        bool g_bootReportShown = false;
        // [sa] phones and tablets run no external unpacker, so a failed item stays failed: remember it (sa_mod_install.h)
        constexpr bool kRememberFailures = SA_MODEXT_RUNS == 0;
        std::atomic<int> g_restartChanges{0};
    }
    int restartChanges() { return g_restartChanges.load(); }
    namespace
    {
        // the mods of `folders` whose data files need a restart (asked BEFORE the switch: a data mod switched off needs it too)
        std::vector<std::string> dataMods(mods::ModDisc &m, const std::vector<std::string> &folders)
        {
            std::vector<std::string> out;
            for (const std::string &f : folders)
                if (m.modNeedsRestart(f))
                    out.push_back(f);
            return out;
        }
        // after the rescan: notes the restart for each of them (and for a mod whose data files are there now); how many
        int noteRestarts(mods::ModDisc &m, const std::vector<std::string> &folders, const std::vector<std::string> &hadData)
        {
            int n = 0;
            for (const std::string &f : folders)
                if (m.restartNeeded() && (std::find(hadData.begin(), hadData.end(), f) != hadData.end() || m.modNeedsRestart(f)))
                {
                    noteRestartChange();
                    view::noteRestart(f);
                    ++n;
                }
            return n;
        }
    }
    std::string setManyEnabled(const std::vector<std::string> &folders, bool on)
    {
        mods::ModDisc *m = mods::current();
        if (!m)
            return "Mods are off";
        const std::vector<std::string> hadData = dataMods(*m, folders);
        std::vector<std::string> changed;
        for (const std::string &f : folders)
            if (m->setEnabled(f, on))
                changed.push_back(f);
        if (changed.empty())
            return "Nothing to switch";
        m->reload();
        const int restarts = noteRestarts(*m, changed, hadData);
        return std::to_string(changed.size()) + (changed.size() == 1 ? " mod switched " : " mods switched ") + (on ? "on" : "off") +
               (restarts ? ": data files apply at the next start" : "");
    }
    int rescanAfterWrite(const std::vector<std::string> &folders, const std::function<void()> &write)
    {
        mods::ModDisc *m = mods::current();
        if (!m)
            return 0;
        const std::vector<std::string> hadData = dataMods(*m, folders);
        write();
        m->reload();
        return noteRestarts(*m, folders, hadData);
    }
    void noteRestartChange() { ++g_restartChanges; }
    void bootInstall(const fs::path &root)
    {
        if (sa_env::off("SA_MODS_BOOTINSTALL") || root.empty())
            return;
        std::error_code ec;
        fs::create_directories(root, ec);
        modinstall::inboxFolder(root);
        // [sa] files copied just before the start are still "being copied" (unchanged for under 2 s): wait for them, up to ~12 s,
        // instead of leaving them for the in-game inbox
        std::set<std::string> failedHere; // a refused archive is not tried again in this start
        for (int round = 0; round < 7; ++round)
        {
        std::vector<modinstall::InboxItem> items = modinstall::inboxScan(root, 2);
        items.erase(std::remove_if(items.begin(), items.end(), [&](const modinstall::InboxItem &i) {
            return failedHere.count(i.path.string()) != 0 || (kRememberFailures && !modinstall::inboxFailure(root, i.path).empty());
        }), items.end());
        const size_t young = modinstall::inboxScan(root, 0).size() - modinstall::inboxScan(root, 2).size();
        if (items.empty() && young && round < 6)
        {
            std::this_thread::sleep_for(std::chrono::seconds(2));
            continue;
        }
        for (const modinstall::InboxItem &it : items)
        {
            std::string err;
            if (it.duplicate)
            {
                modinstall::inboxFinish(root, it, false, err);
                std::fprintf(stderr, "[sa-modmgr] inbox: %s was installed before, moved to .installed\n", it.name.c_str());
                continue;
            }
            const auto t0 = std::chrono::steady_clock::now();
            const InstallResult r = install(it.path, root, false);
            const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            std::fprintf(stderr, "[sa-modmgr] inbox: %s %s (%.1f s): %s\n", it.name.c_str(), r.ok ? "installed" : "NOT installed", secs, r.message.c_str());
            if (r.ok)
            {
                if (!modinstall::inboxFinish(root, it, true, err))
                    std::fprintf(stderr, "[sa-modmgr] inbox: %s\n", err.c_str());
                g_bootReport.push_back(r.message.empty() ? it.name + " installed" : r.message);
            }
            else
            {
                if (kRememberFailures)
                {
                    modinstall::inboxMarkFailed(root, it.path, r.message);
                    g_bootFailed.push_back(modinstall::failureToast(it.name, r.message));
                }
                else
                    g_bootReport.push_back(it.name + " was not installed: " + r.message);
                failedHere.insert(it.path.string());
            }
        }
        if (!young)
            break;
        std::this_thread::sleep_for(std::chrono::seconds(2));
        }
    }

    // ---- the inbox (main thread) ----
    namespace
    {
        std::vector<modinstall::InboxItem> g_inbox;
        std::map<std::string, modinstall::InboxItem> g_inboxQueued; // path -> item, installs in flight
        std::set<std::string> g_inboxAnnounced, g_inboxFailed;
        std::chrono::steady_clock::time_point g_inboxNext{};
        bool inboxOn()
        {
            static const bool on = sa_env::defaultOn("SA_MODS_INBOX");
            return on;
        }
        void pollInbox()
        {
            if (!inboxOn())
                return;
            const auto now = std::chrono::steady_clock::now();
            if (now < g_inboxNext)
                return;
            g_inboxNext = now + std::chrono::seconds(2);
            mods::ModDisc *m = mods::current();
            if (!m)
                return;
            std::vector<modinstall::InboxItem> all = modinstall::inboxScan(m->root());
            std::vector<modinstall::InboxItem> next;
            std::string names;
            int fresh = 0;
            for (modinstall::InboxItem &it : all)
            {
                const std::string key = it.path.string();
                if (g_inboxQueued.count(key))
                    continue; // being installed
                if (it.duplicate)
                {
                    std::string err;
                    modinstall::inboxFinish(m->root(), it, false, err); // installed before: only moved away
                    pushMessage(it.name + " was installed before: moved to .installed");
                    continue;
                }
                if (kRememberFailures && !modinstall::inboxFailure(m->root(), it.path).empty())
                    g_inboxFailed.insert(key); // it failed before: listed, never announced as new
                else if (kRememberFailures)
                    g_inboxFailed.erase(key); // no record: the file was replaced
                if (!g_inboxAnnounced.count(key) && !g_inboxFailed.count(key))
                {
                    g_inboxAnnounced.insert(key);
                    names += (fresh ? ", " : "") + it.name;
                    ++fresh;
                }
                next.push_back(std::move(it));
            }
            g_inbox = std::move(next);
            if (fresh)
            {
                const std::string t = "Found " + std::to_string(fresh) + " new mod" + (fresh > 1 ? "s" : "") + " in the mods folder: " + names + ". " + ui::prompts::keyOrWord(ui::prompts::device(), "Open " + ui::prompts::modsKeyName() + " (Mod Bay) and press I to install.", "Open the Mod Bay and tap Install.", "Open the Mod Bay, press R3 and choose Install all.");
                pushMessage(t);
                gtasa::trainer::showToast(t.size() > 120 ? t.substr(0, 117) + "..." : t);
            }
        }
    }
    std::vector<InboxEntry> inboxItems()
    {
        std::vector<InboxEntry> out;
        for (const modinstall::InboxItem &it : g_inbox)
        {
            const bool failed = g_inboxFailed.count(it.path.string()) != 0;
            out.push_back({it.name, it.bytes, it.folder, failed, failed && kRememberFailures});
        }
        return out;
    }
    std::string inboxPath()
    {
        mods::ModDisc *m = mods::current();
        return m ? modinstall::inboxFolder(m->root()).string() : std::string();
    }
    void installInbox(bool askPack)
    {
        std::vector<std::string> keys;
        for (const modinstall::InboxItem &it : g_inbox)
        {
            const std::string key = it.path.string();
            if (g_inboxQueued.count(key) || g_inboxFailed.count(key))
                continue;
            g_inboxQueued[key] = it;
            keys.push_back(key);
        }
        if (kRememberFailures && keys.empty() && !g_inbox.empty())
        {
            const std::string t = "Nothing new to install. Repack failed files as .zip on a computer.";
            pushMessage(t);
            gtasa::trainer::showToast(t);
        }
        offerPack(keys, std::string(), askPack);
        g_inbox.erase(std::remove_if(g_inbox.begin(), g_inbox.end(), [](const modinstall::InboxItem &i) { return g_inboxQueued.count(i.path.string()) != 0; }), g_inbox.end());
    }

    namespace
    {
        struct PackAsk
        {
            std::vector<std::string> paths;
            std::string name;
        };
        std::deque<PackAsk> g_packAsks;
        bool g_packAskShown = false;
    }
    void offerPack(const std::vector<std::string> &paths, const std::string &hint, bool ask)
    {
        if (paths.empty())
            return;
        if (!ask || paths.size() < 2)
        {
            for (const std::string &p : paths)
                queueDrop(p, false, std::string());
            return;
        }
        std::vector<fs::path> items;
        for (const std::string &p : paths)
            items.push_back(fs::u8path(p));
        g_packAsks.push_back({paths, modinstall::suggestPackName(items, hint)});
    }
    // main thread: the next waiting question, once no other text form is up
    void showPackAsk()
    {
        if (g_packAskShown || g_packAsks.empty() || ui::textform::formOpen())
            return;
        const PackAsk ask = g_packAsks.front();
        g_packAsks.pop_front();
        g_packAskShown = true;
        ui::textform::Form f;
        f.title = "KEEP THESE " + std::to_string(ask.paths.size()) + " MODS TOGETHER?";
        f.note = "They install as separate mods, but show as ONE pack in F5 > Mods: one row, one switch for all of them, and each part keeps its own switch. Name the pack. Cancel installs them without a pack.";
        f.fields.push_back({"Pack name", ask.name, 60, false});
        f.saveLabel = "Keep together";
        auto saved = std::make_shared<bool>(false);
        f.onSave = [ask, saved](const std::vector<std::string> &v) {
            *saved = true;
            const std::string name = trim(v.empty() ? std::string() : v[0]);
            for (const std::string &p : ask.paths)
                queueDrop(p, false, name);
        };
        f.onClose = [ask, saved] {
            g_packAskShown = false;
            if (!*saved)
                for (const std::string &p : ask.paths)
                    queueDrop(p, false, std::string());
        };
        ui::textform::openForm(std::move(f));
    }

    void pumpDrops()
    {
        if (!g_bootReportShown && (!g_bootReport.empty() || !g_bootFailed.empty()))
        {
            g_bootReportShown = true;
            for (const std::string &t : g_bootReport)
                pushMessage(t);
            const std::string head = g_bootReport.empty() ? std::string() : g_bootReport.size() == 1 ? g_bootReport[0] : "Installed " + std::to_string(g_bootReport.size()) + " mods from the inbox at start (details in the Mod Bay" + ui::prompts::keyOrWord(ui::prompts::device(), ", " + ui::prompts::modsKeyName(), "", "") + ").";
            for (const std::string &t : g_bootFailed)
                pushMessage(t);
            if (g_bootFailed.empty())
                gtasa::trainer::showToast(head.size() > 120 ? head.substr(0, 117) + "..." : head);
            else // a failure is what the player has to act on
                gtasa::trainer::showToast(g_bootFailed.size() == 1 ? g_bootFailed[0]
                                                                   : std::to_string(g_bootFailed.size()) + " mods could not be installed. See the launcher's Mods page.");
        }
        if (const std::vector<std::string> dropped = platform::takeDroppedPaths(); !dropped.empty())
        {
            const modinstall::DropPlan plan = modinstall::planDrops(dropped); // a folder of archives is its archives
            std::vector<std::string> items;
            for (const fs::path &p : plan.items)
                items.push_back(sa_util::u8(p));
            offerPack(items, plan.hint, true);
        }
        showPackAsk();
        pollInbox();
        Progress &pg = progress();
        if (!g_jobs.empty() && g_jobs[0].result.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        {
            const InstallResult r = g_jobs[0].result.get();
            std::string shortFailure; // [sa] phones: the toast's line for an inbox item that failed
            if (auto q = g_inboxQueued.find(g_jobs[0].path); q != g_inboxQueued.end())
            {
                std::string err;
                mods::ModDisc *mm = mods::current();
                if (r.ok && mm)
                {
                    if (!modinstall::inboxFinish(mm->root(), q->second, true, err))
                        pushMessage(err);
                }
                else
                {
                    g_inboxFailed.insert(q->first); // stays in the folder; not tried again until the game restarts
                    if (kRememberFailures && mm)
                    {
                        modinstall::inboxMarkFailed(mm->root(), q->second.path, r.message);
                        shortFailure = modinstall::failureToast(q->second.name, r.message);
                    }
                }
                g_inboxQueued.erase(q);
            }
            g_jobs.clear();
            pg.running = false;
            const std::string text = finishInstall(r);
            if (mods::ModDisc *mm = mods::current(); mm && mm->restartNeeded())
                noteRestartChange();
            pushMessage(text);
            gtasa::trainer::showToast(!shortFailure.empty() ? shortFailure : text.size() > 110 ? text.substr(0, 107) + "..." : text);
        }
        if (g_jobs.empty() && !g_pending.empty())
        {
            const Pending p = g_pending.front();
            g_pending.erase(g_pending.begin());
            mods::ModDisc *m = mods::current();
            if (!m)
                return;
            const fs::path root = m->root();
            pg.running = true;
            pg.cancel = false;
            pg.done = pg.total = 0;
            pg.files = pg.skipped = 0;
            {
                std::lock_guard<std::mutex> lock(pg.mutex);
                pg.source = fs::path(p.path).filename().string();
            }
            pushMessage("Installing " + pg.source + " ...");
            Job j;
            j.path = p.path;
            const bool one = p.onePack;
            j.result = std::async(std::launch::async, [path = p.path, root, one, pack = p.packName] { return install(fs::u8path(path), root, one, pack); });
            g_jobs.push_back(std::move(j));
        }
    }
    bool installsRunning() { return !g_jobs.empty() || !g_pending.empty(); }

    // ---------------------------------------------------------------------------------------------------------------------------
    // control commands: mods report|conflicts|enable|disable|up|down|install|drop|formats|ui
    namespace
    {
        const char *statusName(mods::ModDisc::FileStatus s)
        {
            switch (s)
            {
            case mods::ModDisc::FileStatus::Loaded: return "loaded";
            case mods::ModDisc::FileStatus::Merged: return "merged";
            case mods::ModDisc::FileStatus::Overridden: return "overridden";
            case mods::ModDisc::FileStatus::Duplicate: return "duplicate";
            case mods::ModDisc::FileStatus::Script: return "script";
            case mods::ModDisc::FileStatus::PcFormat: return "pc-format";
            case mods::ModDisc::FileStatus::Unsupported: return "unsupported";
            case mods::ModDisc::FileStatus::Unmatched: return "unmatched";
            case mods::ModDisc::FileStatus::Skipped: return "skipped";
            case mods::ModDisc::FileStatus::Disabled: return "disabled";
            case mods::ModDisc::FileStatus::Planned: return "planned";
            }
            return "?";
        }
    }

    bool command(const std::string &verb, const std::string &rest, std::string &reply)
    {
        mods::ModDisc *m = mods::current();
        if (!m)
            return false;
        const std::string arg = trim(rest);
        if (verb == "report")
        {
            std::string out = "ok";
            for (const mods::ModDisc::ModReport &mr : m->reports())
            {
                if (!arg.empty() && lower(mr.name) != lower(arg))
                    continue;
                out += " ;; mod " + mr.name + " " + (mr.enabled ? "on" : "off") + " priority=" + std::to_string(mr.priority) + " active=" +
                       std::to_string(mr.files) + (mr.reason.empty() ? "" : " reason=\"" + mr.reason + "\"") +
                       (mr.layout.empty() ? "" : " layout=\"" + mr.layout + "\"") + (mr.id.empty() ? "" : " id=" + mr.id) +
                       (mr.updateUrl.empty() ? "" : " update_url=" + mr.updateUrl);
                for (const std::string &need : mr.missing)
                    out += " ;;   NEEDS mod \"" + need + "\" (not installed or off)";
                for (const std::string &w : mr.wants)
                    out += " ;;   WANTS " + w + " (" + (std::find(mr.allowed.begin(), mr.allowed.end(), w) != mr.allowed.end() ? "allowed" : "not allowed: mods allow NAME") + ")";
                for (const mods::ModDisc::FileReport &f : mr.entries)
                    out += " ;;   " + std::string(statusName(f.status)) + " " + f.rel + (f.target.empty() ? "" : " -> " + f.target) + " | " + f.detail;
            }
            reply = out + (m->restartNeeded() ? " ;; restart needed" : "");
            return true;
        }
        if (verb == "conflicts")
        {
            std::string out = "ok";
            for (const mods::ModDisc::Conflict &c : m->conflicts())
            {
                out += " ;; " + c.target + ": " + c.winner + " wins over";
                for (const std::string &l : c.losers)
                    out += " " + l;
                if (!c.note.empty())
                    out += " (" + c.note + ")";
            }
            reply = out;
            return true;
        }
        if (verb == "enable" || verb == "disable")
        {
            if (!m->setEnabled(arg, verb == "enable"))
                reply = "error no such mod: " + arg;
            else
                reply = m->reload();
            return true;
        }
        if (verb == "allow" || verb == "deny") // [sa] mods allow NAME [perm]: grants / revokes (default cleo_globals)
        {
            std::string name = arg, perm = "cleo_globals";
            if (const size_t sp = arg.rfind(' '); sp != std::string::npos && arg.compare(sp + 1, 6, "cleo_") == 0)
                name = arg.substr(0, sp), perm = arg.substr(sp + 1);
            if (!m->setPermission(name, perm, verb == "allow"))
                reply = "error no such mod: " + name;
            else
            {
                reply = m->reload();
                cleo::requestReload();
            }
            return true;
        }
        if (verb == "up" || verb == "down")
        {
            if (!m->movePriority(arg, verb == "up" ? 1 : -1))
                reply = "error cannot move " + arg + " (unknown, already at the end, or priority 0)";
            else
                reply = m->reload();
            return true;
        }
        if (verb == "install")
        {
            bool one = false;
            std::string path = arg;
            if (path.size() > 4 && path.compare(path.size() - 4, 4, " one") == 0)
                one = true, path = trim(path.substr(0, path.size() - 4));
            const auto t0 = std::chrono::steady_clock::now();
            progress().running = true;
            const InstallResult r = install(fs::u8path(path), m->root(), one);
            progress().running = false;
            const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            const std::string text = finishInstall(r);
            reply = (r.ok ? "ok " : "error ") + text + " [" + std::to_string(static_cast<int>(secs * 10) / 10.0).substr(0, 5) + " s]";
            pushMessage(text);
            return true;
        }
        if (verb == "restart") // [sa] "Restart now" from the control channel (tests): starts the game again, quits this one
        {
            reply = platform::relaunchSelf() ? "ok restarting: a new process starts when this one has exited" : "error cannot restart here (phone, Windows or SA_RELAUNCH=0)";
            return true;
        }
        if (verb == "inbox") // [sa] mods inbox [install]: what waits in the mods folder / _install; install = "Install all"
        {
            g_inboxNext = {};
            pollInbox();
            if (arg == "install")
            {
                const size_t n = g_inbox.size();
                installInbox(false); // the control channel has nobody to ask
                reply = "ok queued " + std::to_string(n) + " inbox item(s); installed in the background (mods status)";
                return true;
            }
            std::string out = "ok folder=" + inboxPath() + " waiting=" + std::to_string(g_inbox.size());
            for (const modinstall::InboxItem &it : g_inbox)
                out += " ;; " + it.name + " " + std::to_string(it.bytes >> 10) + " KB" + (it.folder ? " folder" : "");
            reply = out;
            return true;
        }
        if (verb == "drop") // the path goes through the same queue as a drop on the window; `A|B` is several files dropped at once
        {
            size_t at = 0;
            while (at <= arg.size())
            {
                const size_t bar = arg.find('|', at);
                const std::string one = trim(arg.substr(at, bar == std::string::npos ? std::string::npos : bar - at));
                if (!one.empty())
                    platform::injectDroppedPath(one);
                if (bar == std::string::npos)
                    break;
                at = bar + 1;
            }
            reply = "ok queued; installed in the background (mods status)";
            return true;
        }
        if (verb == "status")
        {
            Progress &pg = progress();
            std::string phase, cur, src;
            pg.get(phase, cur, src);
            const auto msgs = recentMessages();
            reply = std::string("ok ") + (installsRunning() ? "running" : "idle") + " source=\"" + src + "\" phase=\"" + phase + "\" current=\"" + cur +
                    "\" files=" + std::to_string(pg.files.load()) + " skipped=" + std::to_string(pg.skipped.load()) + " read=" + std::to_string(pg.done.load()) +
                    "/" + std::to_string(pg.total.load()) + (msgs.empty() ? "" : " last=\"" + msgs.back() + "\"");
            return true;
        }
        if (verb == "meta") // [sa] mods meta NAME|FIELD|TEXT: FIELD = name author version description; the same save as the Mod Bay's Edit info form
        {
            const size_t a = arg.find('|'), b = a == std::string::npos ? a : arg.find('|', a + 1);
            const std::string mod = a == std::string::npos ? "" : arg.substr(0, a), field = b == std::string::npos ? "" : arg.substr(a + 1, b - a - 1);
            const std::string text = b == std::string::npos ? "" : arg.substr(b + 1);
            std::string why;
            const auto reps = m->reports();
            const auto it = std::find_if(reps.begin(), reps.end(), [&](const mods::ModDisc::ModReport &r) { return r.name == mod; });
            if (it == reps.end() || (field != "name" && field != "author" && field != "version" && field != "description"))
                reply = "error usage: mods meta NAME|name|author|version|description|TEXT (an installed mod's folder name)";
            else if (!meta::saveMeta(it->dir, {{field, text}}, why))
                reply = "error " + why;
            else
            {
                m->reload();
                reply = "ok saved " + field + " of " + mod + " to its mod.ini";
            }
            return true;
        }
        if (verb == "describe") // [sa] mods describe [NAME|all] [force]: readme_modbay.txt + description for mods installed before (idempotent)
        {
            std::string name = arg;
            bool force = false;
            if (name.size() >= 6 && name.compare(name.size() - 6, 6, " force") == 0)
                force = true, name = trim(name.substr(0, name.size() - 6));
            int n = 0;
            for (const mods::ModDisc::ModReport &r : m->reports())
                if ((name.empty() || name == "all" || r.name == name) && meta::describeFolder(r.dir, force))
                    ++n;
            reply = "ok described " + std::to_string(n) + " mod(s)";
            if (n)
                m->reload();
            return true;
        }
        if (verb == "formats")
        {
            std::string out = "ok";
            for (const formats::Handler &h : formats::all())
                out += " ;; " + h.ext + " " + h.what + " kind=" + std::to_string(static_cast<int>(h.kind)) + (h.hostDrawable ? " host-drawable" : "") +
                       (h.probe ? " probed" : "") + (h.unsupported.empty() ? "" : " | " + h.unsupported) +
                       (h.converts.empty() ? "" : " | " + h.converts) + (h.planned.empty() ? "" : " | " + h.planned); // [sa]
            reply = out;
            return true;
        }
        if (verb == "ui")
        {
            if (arg == "open")
                setOpen(true);
            else if (arg == "close")
                setOpen(false);
            reply = std::string("ok ") + (isOpen() ? "open" : "closed") + " installing=" + std::to_string(g_jobs.size());
            return true;
        }
        return false;
    }
}
