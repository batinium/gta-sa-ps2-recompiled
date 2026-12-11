// [sa] See sa_mod_install.h and docs/MODS.md "On Android and iPad".
#include "game/sa_mod_install.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "util/file_io.h" // writeFile: the shared whole-file write
#include "game/sa_mod_external.h"
#include "game/sa_modmgr_meta.h"
#include "util/bytes.h" // le16 / le32: the shared byte-buffer reads
#include "util/kv.h"    // truthy / ini sections: the shared key=value helpers
#include "util/str.h"   // lower / trim: the shared string helpers
#include "util/zip.h"   // the zip central directory: the shared reader

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstdlib>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <set>

namespace fs = std::filesystem;

namespace gtasa::modinstall
{
    namespace
    {
        constexpr uint64_t kMaxCentralDir = 64ull * 1024 * 1024;

        using sa_util::lower;
        using sa_util::trim;
        std::string extOf(const std::string &leaf)
        {
            const size_t dot = leaf.rfind('.');
            return dot == std::string::npos || dot == 0 ? std::string() : lower(leaf.substr(dot));
        }
        std::string leafOf(const std::string &rel)
        {
            const size_t s = rel.rfind('/');
            return s == std::string::npos ? rel : rel.substr(s + 1);
        }
        using sa_util::isOneOf; // e is one of the names (src/util/str.h)

        // ---- file types (the loader's table, sa_mod_formats.cpp defaults) ----
        bool isCleo(const std::string &e) { return isOneOf(e, {".cs", ".csa", ".csi", ".cs3", ".cs4", ".cm"}); }
        bool isImage(const std::string &e) { return isOneOf(e, {".png", ".jpg", ".jpeg", ".tga", ".dds", ".bmp"}); }
        bool isUseful(const std::string &e) { return isDisc(e) || isData(e) || e == ".lua" || isCleo(e) || isAudio(e); }
        bool isKept(const std::string &e) { return isUseful(e) || isImage(e) || isOneOf(e, {".img", ".txt", ".ini"}); }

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

        std::string refuseNative(const std::string &rel) { return rel + " is a program for a phone or computer (native code): the mod was not installed"; }

        using sa_util::writeFile; // n bytes as the whole file, parent folders made (util/file_io.h)

        // Extracts a .zip into the empty folder `dest`. Returns "" or an error (then nothing below `dest` may be used).
        std::string extractZip(const fs::path &zip, const fs::path &dest, const Options &o, Skips &skips)
        {
            std::ifstream in(zip, std::ios::binary);
            if (!in)
                return "cannot read the zip file";
            uint64_t fileSize = 0;
            sa_util::zip::End end;
            std::vector<uint8_t> cd;
            if (std::string err = sa_util::zip::openArchive(in, fileSize, end, cd, o.limits.maxEntries, kMaxCentralDir,
                                                            "zip64 archives are not supported: repack the mod as a normal zip");
                !err.empty())
                return err;
            const uint32_t total = end.entries;

            struct Item { std::string rel; uint16_t method; uint32_t crc, csize, usize, local; };
            std::vector<Item> items;
            uint64_t totalBytes = 0;
            size_t pos = 0;
            for (uint32_t n = 0; n < total; ++n)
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
                if (e.compressed == 0xFFFFFFFFu || e.size == 0xFFFFFFFFu || e.localOffset == 0xFFFFFFFFu)
                    return "zip64 entry: not supported";
                const std::string why = skipReason(lower(rel));
                if (why == "native code")
                    return refuseNative(rel);
                if (!why.empty())
                {
                    skips.add(why);
                    continue;
                }
                if (e.method != 0 && e.method != 8)
                    return "unsupported compression method " + std::to_string(e.method) + " in " + rel;
                if (const uint64_t most = extOf(rel) == ".img" ? std::max(o.limits.maxFileBytes, o.limits.maxImgArchived) : o.limits.maxFileBytes; e.size > most)
                    return rel + " is larger than " + std::to_string(most >> 20) + " MB" + (most < o.limits.maxImgFolder && extOf(rel) == ".img" ? " (unpack it and install the folder)" : "");
                totalBytes += e.size;
                if (totalBytes > o.limits.maxTotalBytes)
                    return "the zip unpacks to more than " + std::to_string(o.limits.maxTotalBytes >> 20) + " MB";
                if (e.compressed > 0 && e.size / e.compressed > 500 && e.size > (16u << 20)) // far beyond real files: a zip bomb
                    return "suspicious compression ratio in " + rel;
                items.push_back({rel, e.method, e.crc, e.compressed, e.size, e.localOffset});
            }
            std::set<std::string> seen;
            for (const Item &it : items)
            {
                if (!seen.insert(lower(it.rel)).second)
                    continue; // the same name twice (or differing in case only): the first one wins
                std::vector<uint8_t> data;
                if (std::string err = sa_util::zip::readEntry(in, fileSize, it.rel, it.local, it.method, it.csize, it.usize, it.crc, o.inflate, data);
                    !err.empty())
                    return err;
                if (looksNative(data.data(), data.size()))
                    return refuseNative(it.rel);
                if (!writeFile(dest / fs::u8path(it.rel), data.data(), data.size()))
                    return "cannot write " + it.rel + " (is the storage full?)";
            }
            return {};
        }

        // Copies a folder into `dest`: links are not followed, skipped types are not copied.
        std::string copyFolder(const fs::path &src, const fs::path &dest, const Options &o, Skips &skips, bool &askBig)
        {
            std::error_code ec;
            uint64_t total = 0;
            struct Item
            {
                fs::path path;
                std::string rel;
                uint64_t bytes;
            };
            std::vector<Item> files;
            fs::recursive_directory_iterator it(src, fs::directory_options::skip_permission_denied, ec), end;
            if (ec)
                return "cannot read the folder: " + ec.message();
            for (; it != end; it.increment(ec))
            {
                if (ec)
                    return "cannot read the folder: " + ec.message();
                const fs::path p = it->path();
                const std::string rel = p.lexically_relative(src).generic_string();
                if (it->is_symlink(ec))
                {
                    if (it->is_directory(ec))
                        it.disable_recursion_pending();
                    skips.add("link");
                    continue;
                }
                if (it->is_directory(ec))
                {
                    const std::string l = lower(p.filename().string());
                    if (l == "__macosx" || l == ".git")
                        it.disable_recursion_pending();
                    continue;
                }
                if (!it->is_regular_file(ec))
                    continue;
                const std::string why = skipReason(lower(rel));
                if (why == "native code")
                    return refuseNative(rel);
                if (!why.empty())
                {
                    skips.add(why);
                    continue;
                }
                const uint64_t sz = fs::file_size(p, ec);
                if (const uint64_t most = extOf(rel) == ".img" ? std::max(o.limits.maxFileBytes, o.limits.maxImgFolder) : o.limits.maxFileBytes; sz > most)
                    return rel + " is larger than " + std::to_string(most >> 20) + " MB";
                total += sz;
                if (files.size() >= o.limits.maxEntries)
                    return "the folder has more than " + std::to_string(o.limits.maxEntries) + " files";
                {
                    std::ifstream f(p, std::ios::binary);
                    uint8_t head[8] = {};
                    f.read(reinterpret_cast<char *>(head), sizeof(head));
                    if (looksNative(head, static_cast<size_t>(f.gcount())))
                        return refuseNative(rel);
                }
                files.push_back({p, rel, sz});
            }
            // nothing is copied until the whole folder was looked at
            if (total > o.limits.maxTotalBytes && !o.allowBig)
            {
                if (!SA_MODEXT_RUNS) // a phone: no question, too much for it
                    return "the folder is too big (over " + std::to_string(o.limits.maxTotalBytes >> 20) + " MB)";
                askBig = true;
                return bigQuestion(src.filename().string(), total);
            }
            FolderCopy copier(total);
            for (const Item &f : files)
            {
                const fs::path to = dest / fs::u8path(f.rel);
                fs::create_directories(to.parent_path(), ec);
                if (std::string err = copier.copy(f.path, to, f.bytes); !err.empty())
                    return err;
            }
            return {};
        }

        std::string cleanName(const std::string &n)
        {
            std::string out;
            for (unsigned char c : n)
                out += (std::isalnum(c) || c == ' ' || c == '.' || c == '_' || c == '-' || c == '(' || c == ')' || c == '+') ? static_cast<char>(c) : '_';
            while (!out.empty() && (out.front() == '.' || out.front() == ' '))
                out.erase(out.begin());
            if (out.size() > 60)
                out.resize(60);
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
            return sa_util::uniqueDir(root, name, [&](const fs::path &p) { return taken.count(lower(p.filename().string())) != 0; });
        }

        bool isGameTreeName(const std::string &l)
        {
            if (isOneOf(l, {"models", "data", "anim", "cleo", "text", "audio", "movies", "scripts", "gta3.img", "modloader", "stream", "icons"}))
                return true;
            // [sa] sound mods: "Bank_046/", "bank_1/" and the sound packs "GENRL/", "FEET/" ... are parts of one mod, never separate mods
            // (SA_MODS_SPLIT_BANKS=1: the old split)
            const bool bank = l.size() > 5 && l.compare(0, 5, "bank_") == 0 && std::isdigit(static_cast<unsigned char>(l[5]));
            const bool pack = isOneOf(l, {"genrl", "feet", "pain_a", "spc_ea", "spc_fa", "spc_ga", "spc_na", "spc_pa"});
            return (bank || pack) && !sa_env::is1("SA_MODS_SPLIT_BANKS");
        }
        bool usefulFile(const fs::path &p) { return isUseful(extOf(p.filename().string())); }
        bool imageFile(const fs::path &p) { return isImage(extOf(p.filename().string())); }
        // The unpacked tree in `staging` moved into `modsRoot` as one mod or several (sa_modmgr.cpp place, tools/mods.py place).
        Result place(const fs::path &staging, const std::string &fallback, const fs::path &modsRoot, const Options &o, const std::string &sourceName)
        {
            Result res;
            std::error_code ec;
            const fs::path logo = rootPreview(staging);
            std::string packNote;
            const std::vector<LayoutMod> outs = planLayout(staging, fallback, o.onePack, {usefulFile, imageFile, isGameTreeName}, packNote);
            if (outs.empty())
                return {false, "no mod files found (expected models .dff .txd, data files .ide .dat .cfg, animations .ifp, collision .col, Lua or "
                               "CLEO scripts, or a game-tree folder like models/ or data/)", {}, {}};
            // the ini keys first, while everything is still in staging; then one rename per mod
            std::set<std::string> taken;
            std::vector<std::pair<fs::path, fs::path>> moves;
            for (const LayoutMod &out : outs)
            {
                const std::string name = cleanName(out.name);
                const fs::path to = freeModDir(modsRoot, name, taken);
                taken.insert(lower(to.filename().string()));
                if (!logo.empty() && !fs::exists(out.dir / "preview.png", ec))
                    fs::copy_file(logo, out.dir / "preview.png", ec);
                appendIni(out.dir, {{"name", out.title.empty() && out.name != to.filename().string() ? out.name : out.title}, {"pack", out.pack},
                                    {"installed_from", sourceName}});
                gtasa::modmgr::meta::describeFolder(out.dir); // [sa] the Mod Bay's description, made once here (readme_modbay.txt + mod.ini)
                moves.emplace_back(out.dir, to);
            }
            std::vector<fs::path> done;
            for (const auto &[from, to] : moves)
            {
                ec.clear();
                if (fs::exists(to, ec))
                    ec = std::make_error_code(std::errc::file_exists);
                else
                    fs::rename(from, to, ec);
                if (ec)
                {
                    for (const fs::path &d : done) // undo: no half-installed pack
                    {
                        std::error_code e2;
                        fs::remove_all(d, e2);
                    }
                    return {false, "cannot move " + to.filename().string() + " into the mods folder: " + ec.message(), {}, {}};
                }
                done.push_back(to);
                res.mods.push_back(to.filename().string());
            }
            res.ok = true;
            res.message = res.mods.size() == 1 ? "Installed " + res.mods[0] : "Installed " + std::to_string(res.mods.size()) + " mods";
            if (!packNote.empty())
                res.message += " from the pack " + packNote + " (each part has its own switch)";
            return res;
        }

        std::atomic<unsigned> g_stage{0};

        // ---- modmanager.ini ----
        using State = ManagerIni;
        bool writeState(const fs::path &path, const State &st)
        {
            const fs::path tmp = path.parent_path() / ".modmanager.ini.tmp";
            {
                std::ofstream out(tmp, std::ios::trunc);
                if (!out)
                    return false;
                out << managerIniText(st.enabled, st.priority, st.allow);
                out.close();
                if (!out)
                    return false;
            }
            std::error_code ec;
            fs::rename(tmp, path, ec);
            return !ec;
        }
        using sa_util::truthy;
        std::string iniValue(const fs::path &path, const std::string &key)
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
            return isOneOf(l, {"gta san andreas", "gta sa", "gtasa", "gta_sa", "gta-sa", "san andreas", "mods", "mod", "files", "install", "game folder",
                          "to sa folder", "modloader"});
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
                    if (rules.gameTree(lower(c.filename().string())))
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
            const std::string l = lower(c.filename().string());
            if (fs::is_regular_file(c, ec) && extOf(l) == ".png" &&
                (l.find("logo") != std::string::npos || l.find("cover") != std::string::npos || l.find("preview") != std::string::npos ||
                 l.find("icon") != std::string::npos))
                return c;
        }
        return {};
    }

    std::vector<LayoutMod> planLayout(const fs::path &staging, const std::string &fallback, bool onePack, const LayoutRules &rules, std::string &packNote)
    {
        std::error_code ec;
        fs::path root = staging;
        std::string candidate;
        bool viaModloader = false, intoMod = false;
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
            if (real.size() != 1)
                break;
            const std::string l = lower(real[0].filename().string());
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
                candidate = real[0].filename().string();
        }
        std::vector<LayoutMod> outs;
        auto consider = [&](const fs::path &dir, const std::string &nm) {
            const std::vector<fs::path> subs = onePack ? std::vector<fs::path>{} : subMods(dir, rules);
            if (subs.size() >= 2)
            {
                for (const fs::path &sd : subs)
                    outs.push_back({sd, nm + " - " + sd.filename().string(), nm, sd.filename().string()});
                packNote += (packNote.empty() ? "" : ", ") + nm + " (" + std::to_string(subs.size()) + " parts)";
            }
            else
                outs.push_back({dir, nm, "", ""});
        };
        if (viaModloader && !intoMod)
        {
            const std::vector<fs::path> found = subMods(root, rules);
            if (found.empty() && holdsUsefulFile(root, rules))
                consider(root, candidate.empty() ? fallback : candidate);
            for (const fs::path &m : found)
                consider(m, m.filename().string());
        }
        else if (holdsUsefulFile(root, rules))
            consider(root, candidate.empty() ? fallback : candidate);
        return outs;
    }

    bool isDisc(const std::string &e) { return isOneOf(e, {".dff", ".txd", ".col", ".ifp", ".png", ".tga", ".dds", ".bmp"}); }
    bool isData(const std::string &e) { return isOneOf(e, {".ide", ".ipl", ".dat", ".cfg", ".zon"}); }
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
                    const std::string e = extOf(c.filename().string());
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
                        plan.hint = p.filename().string();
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
            names.push_back(lower(withoutSiteId(p.stem().string())));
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
        return st;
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
            return "native code";
        if (isOneOf(e, {".asi", ".dll", ".exe", ".cleo", ".bat", ".cmd", ".msi", ".lnk", ".ps1", ".vbs", ".sh", ".com", ".scr", ".reg"}))
            return "PC plugin / program";
        if (isKept(e))
            return {};
        return "other";
    }

    Result install(const fs::path &source, const fs::path &modsRoot, const Options &options)
    {
        std::error_code ec;
        if (modsRoot.empty())
            return {false, "no mods folder", {}, {}};
        const fs::file_status st = fs::status(source, ec);
        if (!fs::exists(st))
            return {false, "not found: " + source.filename().string(), {}, {}};
        fs::create_directories(modsRoot, ec);
        if (!fs::is_directory(modsRoot, ec))
            return {false, "cannot make the mods folder: " + modsRoot.string(), {}, {}};
        const fs::path rootC = fs::weakly_canonical(modsRoot, ec), srcC = fs::weakly_canonical(source, ec);
        {
            const std::string a = srcC.generic_string(), b = rootC.generic_string();
            const bool inbox = options.fromInbox && a.rfind(b + "/_install/", 0) == 0;
            if (!inbox && (a == b || a.rfind(b + "/", 0) == 0))
                return {false, "that is already in the mods folder", {}, {}};
            if (fs::is_directory(st) && b.rfind(a + "/", 0) == 0)
                return {false, "that folder holds the mods folder itself", {}, {}};
        }
        const fs::path src = source.filename().empty() ? source.parent_path() : source; // "folder/"
        const std::string sourceName = options.sourceName.empty() ? src.filename().string() : options.sourceName;
        std::string stem = fs::u8path(sourceName).stem().string();
        if (fs::is_directory(st))
            stem = sourceName;
        // download sites put an id in front of the file name: "1294601349_tvr_sagaris"
        stem = withoutSiteId(stem);

        const fs::path stagingRoot = modsRoot / ".staging";
        const fs::path staging = stagingRoot / (std::to_string(g_stage.fetch_add(1)) + "-" +
                                                std::to_string(static_cast<unsigned long long>(std::chrono::steady_clock::now().time_since_epoch().count() & 0xFFFFFF)));
        fs::create_directories(staging, ec);
        if (ec)
            return {false, "cannot write to the mods folder: " + ec.message(), {}, {}};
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
        bool askBig = false;
        if (fs::is_directory(st))
            err = copyFolder(src, staging / fs::u8path(cleanName(stem)), options, skips, askBig);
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
                    return {false, refuseNative(sourceName), {}, {}};
            }
            if (kind == ".zip")
                err = extractZip(source, staging, options, skips);
            else if (isOneOf(kind, {".rar", ".7z"}))
            {
                // [sa] .rar / .7z: no archive library here, so an unpacker that is already installed does it (unar, 7zz / 7z, unrar,
                // bsdtar; sa_mod_external.h; same checks as a zip); none found (always the case on a phone): the message says what to do
                modext::Limits lim;
                lim.maxEntries = options.limits.maxEntries;
                lim.maxFileBytes = options.limits.maxFileBytes;
                lim.maxTotalBytes = options.limits.maxTotalBytes;
                const modext::Outcome o = modext::extract(
                    source, staging, lim, [](const std::string &n, std::string &out) { return safeRelativePath(n, out); },
                    [&](const std::string &rel) {
                        modext::Decision d;
                        const std::string why = skipReason(lower(rel));
                        if (why == "native code")
                        {
                            d.refuse = true;
                            d.reason = refuseNative(rel);
                        }
                        else
                            d.reason = why;
                        return d;
                    },
                    [&](const std::string &why) { skips.add(why); });
                if (o.noTool)
                    err = modext::noToolMessage(kind.substr(1) + " archives are not opened by the built-in unpacker");
                else
                    err = o.error;
            }
            else if (isOneOf(kind, {".tar", ".gz", ".tgz", ".xz", ".bz2"}))
                err = kind.substr(1) + " archives are not opened here: unpack it first (or repack it as a .zip) and install the folder or the zip";
            else
            {
                const std::string why = skipReason(lower(sourceName));
                if (why == "native code")
                    err = refuseNative(sourceName);
                else if (!isUseful(kind))
                    err = sourceName + " is not a mod file: choose a .zip, a folder, or a model / data file / Lua or CLEO script";
                else
                {
                    const uint64_t sz = fs::file_size(source, ec);
                    if (sz > options.limits.maxFileBytes)
                        err = sourceName + " is larger than " + std::to_string(options.limits.maxFileBytes >> 20) + " MB";
                    else
                    {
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
            return {false, err, {}, skips.notes(), askBig};
        }
        Result res = place(staging, cleanName(stem), modsRoot, options, sourceName);
        res.notes = skips.notes();
        if (res.ok && !res.notes.empty())
        {
            std::string all;
            for (const std::string &n : res.notes)
                all += (all.empty() ? "" : "; ") + n;
            res.message += " (" + all + ")";
        }
        say(res.message);
        return res;
    }

    std::vector<ModEntry> list(const fs::path &root)
    {
        std::vector<ModEntry> out;
        std::error_code ec;
        const State st = readManagerIni(root / "modmanager.ini");
        auto add = [&](const fs::path &dir) {
            ModEntry m;
            m.name = dir.filename().string();
            const std::string title = iniValue(dir / "mod.ini", "name");
            m.title = title.empty() ? m.name : title;
            const std::string own = iniValue(dir / "mod.ini", "enabled");
            m.enabled = own.empty() || truthy(own);
            for (const auto &kv : st.enabled)
                if (lower(kv.first) == lower(m.name))
                    m.enabled = truthy(kv.second);
            std::set<std::string> kinds;
            for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
            {
                if (!it->is_regular_file(ec))
                    continue;
                const std::string e = extOf(it->path().filename().string());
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
                const std::string n = c.filename().string();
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
                        names.push_back(fs::relative(it->path(), p, ec).generic_string() + ":" + std::to_string(fs::file_size(it->path(), ec)));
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
                << "Mods inbox. Put a mod here (a .zip / .7z / .rar, or a folder), then open the game and press Install all.\n"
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
            const std::string n = d.path().filename().string();
            if (n.empty() || n[0] == '.' || n == "README.txt" || n == "modmanager.ini" || n == "mods.ini" || n == "modloader.ini")
                return;
            const bool folder = d.is_directory(ec);
            if (!folder && !d.is_regular_file(ec))
                return;
            const std::string e = extOf(n);
            const bool archive = e == ".zip" || e == ".7z" || e == ".rar";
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
            const std::string key = d.path().string() + "|" + std::to_string(it.bytes) + "|" + std::to_string(static_cast<long long>(d.last_write_time(ec).time_since_epoch().count()));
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
        const std::string name = item.filename().string();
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
        const std::string name = item.filename().string();
        std::error_code ec;
        for (const auto &r : readFailed(root))
            if (r[1] == name && r[0] == itemHash(item, fs::is_directory(item, ec))) // another file under that name: no record
                return r[2];
        return {};
    }

    bool cannotUnpackHere(const std::string &message)
    {
        return modext::isFilterError(message) || message.find("archives need libarchive") != std::string::npos ||
               message.find("not opened by the built-in unpacker") != std::string::npos;
    }

    std::string failureToast(const std::string &name, const std::string &message)
    {
        const std::string n = cutText(name, 40); // a long file name is cut, never the advice
        if (cannotUnpackHere(message))
            return "Can't unpack " + n + " here. Repack it as a .zip on a computer.";
        return cutText(n + " was not installed: " + message, 120);
    }

    bool inboxFinish(const fs::path &root, const InboxItem &item, bool record, std::string &error)
    {
        std::error_code ec;
        inboxForget(root, item.name);
        const fs::path done = root / ".installed";
        fs::create_directories(done, ec);
        fs::path to = done / item.name;
        for (int i = 2; fs::exists(to, ec); ++i)
            to = done / (fs::path(item.name).stem().string() + "-" + std::to_string(i) + fs::path(item.name).extension().string());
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
            writeState(path, st);
        }
        return true;
    }
}
