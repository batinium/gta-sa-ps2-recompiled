// [sa] See sa_modmgr_catalog.h.
#include "game/sa_modmgr_catalog.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "game/sa_mod_formats.h"
#include "game/sa_modmgr_meta.h"
#include "game/sa_modsettings_host.h"
#include "game/sa_trainer_lists.h"
#include "platform/platform.h"
#include "util/bytes.h" // be32: the shared byte-buffer reads
#include "util/png.h"   // the scanline unfilter: shared with the launcher's readPng
#include "util/str.h"   // lower: the shared string helpers

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <set>

namespace fs = std::filesystem;

namespace gtasa::modmgr
{
    namespace
    {
        using Disc = mods::ModDisc;
        using FS = Disc::FileStatus;

        using sa_util::lower;
        std::string squash(const std::string &s) // lower case letters and digits only
        {
            std::string out;
            for (unsigned char c : s)
                if (std::isalnum(c))
                    out += static_cast<char>(std::tolower(c));
            return out;
        }
        std::string stemOf(const std::string &leaf)
        {
            const size_t dot = leaf.rfind('.');
            return lower(dot == std::string::npos ? leaf : leaf.substr(0, dot));
        }

        struct Tables
        {
            std::vector<std::pair<std::string, Thing>> vehicles; // squashed name -> thing
            std::map<std::string, int> weaponByFile;             // model file stem -> weapon type
            std::map<int, std::string> weaponName;
            Tables()
            {
                for (const trainer::lists::Item &it : trainer::lists::vehicles())
                    vehicles.push_back({squash(it.name), {"vehicle", it.name, it.id}});
                for (const trainer::lists::Item &it : trainer::lists::weapons())
                    weaponName[it.id] = it.name;
                const std::pair<const char *, int> w[] = {
                    {"brassknuckle", 1}, {"golfclub", 2}, {"nitestick", 3}, {"knifecur", 4}, {"bat", 5}, {"shovel", 6}, {"poolcue", 7}, {"katana", 8},
                    {"chnsaw", 9}, {"gun_dildo1", 10}, {"gun_dildo2", 11}, {"gun_vibe1", 12}, {"flowera", 14}, {"cane", 15}, {"grenade", 16},
                    {"teargas", 17}, {"molotov", 18}, {"colt45", 22}, {"silenced", 23}, {"desert_eagle", 24}, {"chromegun", 25}, {"sawnoff", 26},
                    {"shotgspa", 27}, {"micro_uzi", 28}, {"mp5lng", 29}, {"ak47", 30}, {"m4", 31}, {"tec9", 32}, {"cuntgun", 33}, {"sniper", 34},
                    {"rocketla", 35}, {"heatseek", 36}, {"flame", 37}, {"minigun", 38}, {"satchel", 39}, {"spraycan", 41}, {"fire_ex", 42},
                    {"camera", 43}, {"nvgoggles", 44}, {"irgoggles", 45}, {"parachute", 46}};
                for (const auto &p : w)
                    weaponByFile[p.first] = p.second;
            }
        };
        const Tables &tables()
        {
            static const Tables t;
            return t;
        }

        bool resolveVehicleName(const std::string &squashed, Thing &out)
        {
            if (squashed.size() < 3)
                return false;
            for (const auto &v : tables().vehicles)
                if (v.first == squashed)
                {
                    out = v.second;
                    return true;
                }
            if (squashed.size() >= 5)
                for (const auto &v : tables().vehicles)
                    if (v.first.rfind(squashed, 0) == 0)
                    {
                        out = v.second;
                        return true;
                    }
            return false;
        }

        // vehicle / weapon names a data file mentions
        std::vector<std::string> dataThings(const fs::path &file, const std::string &leaf)
        {
            std::vector<std::string> out;
            std::error_code ec;
            if (!fs::is_regular_file(file, ec) || fs::file_size(file, ec) > (2u << 20))
                return out;
            std::ifstream in(file);
            std::string line;
            std::set<std::string> seen;
            const std::string l = lower(leaf);
            while (std::getline(in, line))
            {
                std::vector<std::string> f;
                std::string cur;
                for (char c : line)
                {
                    if (c == '#' || c == ';')
                        break;
                    if (c == ' ' || c == '\t' || c == ',' || c == '\r')
                    {
                        if (!cur.empty())
                            f.push_back(cur), cur.clear();
                    }
                    else
                        cur += c;
                }
                if (!cur.empty())
                    f.push_back(cur);
                if (f.empty())
                    continue;
                std::string name;
                if (l == "handling.cfg")
                    name = (f[0].size() <= 2 && f.size() > 1) ? f[1] : f[0];
                else if (l == "weapon.dat")
                    name = f[0] == "$" && f.size() > 1 ? f[1] : "";
                else if (l.size() > 4 && l.compare(l.size() - 4, 4, ".ide") == 0)
                    name = f.size() > 1 && std::isdigit(static_cast<unsigned char>(f[0][0])) ? f[1] : "";
                else if (l == "carcols.dat" || l == "carmods.dat")
                    name = f[0];
                Thing t;
                if (!name.empty() && resolveVehicleName(squash(name), t))
                    seen.insert(t.name);
                else if (!name.empty())
                    for (const auto &kv : tables().weaponName)
                        if (squash(kv.second) == squash(name))
                            seen.insert(kv.second);
            }
            out.assign(seen.begin(), seen.end());
            return out;
        }
    }

    const char *categoryName(Category c)
    {
        switch (c)
        {
        case Category::Vehicle: return "Vehicle";
        case Category::Weapon: return "Weapon";
        case Category::Script: return "Script";
        case Category::Data: return "Data";
        case Category::Texture: return "Texture";
        case Category::Animation: return "Animation";
        case Category::Other: return "Other";
        }
        return "";
    }
    bool categoryPlanned(Category c) { return c == Category::Animation; } // [sa] textures: sa_texmod.h

    bool resolveModelFile(const std::string &leaf, Thing &out)
    {
        const std::string stem = stemOf(leaf);
        if (auto w = tables().weaponByFile.find(stem); w != tables().weaponByFile.end())
        {
            out = {"weapon", tables().weaponName.count(w->second) ? tables().weaponName.at(w->second) : stem, w->second};
            return true;
        }
        return resolveVehicleName(squash(stem), out);
    }

    Card makeCard(const Disc::ModReport &m)
    {
        Card c;
        c.folder = m.name;
        c.name = m.title.empty() ? m.name : m.title;
        c.author = m.author;
        c.version = m.version;
        c.description = m.description;
        c.pack = m.pack;
        c.preview = m.preview;
        c.priority = m.priority;
        c.enabled = m.enabled;
        c.activeFiles = m.files;
        c.totalFiles = m.entries.size();

        // things per entry
        std::map<std::string, std::pair<Thing, std::set<std::string>>> byThing; // key -> thing, file kinds
        std::map<std::string, FS> thingStatus;
        std::vector<Replace> dataLines;
        int nVehicle = 0, nWeapon = 0, nAnim = 0, nTexture = 0, nScript = 0, nData = 0;
        int active = 0, drawer = 0, planned = 0, unsupported = 0, overridden = 0, unmatched = 0, skipped = 0, loadedByHost = 0, misfit = 0, pcOnly = 0, refused = 0, refusedHard = 0, duplicates = 0, mapLeftOut = 0;
        for (const Disc::FileReport &f : m.entries)
        {
            c.bytes += f.bytes;
            switch (f.status)
            {
            case FS::Loaded:
            case FS::Merged: ++active; break;
            case FS::Script: ++active; break;
            case FS::PcFormat:
                if (f.detail.find("loaded by") != std::string::npos)
                    ++loadedByHost, ++active;
                else
                    ++drawer;
                break;
            case FS::Planned: ++planned; break;
            case FS::Unsupported:
                // [sa] native PC code (.asi .dll .exe .cleo) and PC CLEO's own data are not a defect: the mod works without them
                if (f.ext == ".asi" || f.ext == ".dll" || f.ext == ".exe" || f.ext == ".cleo" || lower(f.rel).rfind("cleo/", 0) == 0 || f.detail.find("CLEO folder") != std::string::npos)
                    ++pcOnly;
                else
                    ++unsupported;
                break;
            case FS::Overridden: ++overridden; break;
            case FS::Duplicate: ++duplicates; break; // [sa] a second copy inside the same mod: a note, never a badge
            case FS::Unmatched: ++unmatched; break;
            case FS::Skipped:
                // [sa] a binary IPL of a map mod is left out on purpose (the ids are remapped by model name in the text files): a note, not a skip
                if (f.detail.rfind("binary IPL with PC model ids", 0) == 0)
                {
                    ++mapLeftOut;
                    break;
                }
                ++skipped;
                if (!f.target.empty()) // refused by the loader (a script set over the PS2 limits, a file too big, a file that is not what its name says): it does NOT apply
                    ++refused, refusedHard += f.detail.rfind("not applied", 0) == 0 ? 1 : 0;
                break;
            case FS::Disabled: break;
            }
            if (f.detail.find("misfit") != std::string::npos)
                ++misfit;
            const std::string leaf = fs::path(f.rel).filename().string();
            const std::string ext = f.ext;
            if (ext == ".dff" || ext == ".txd" || ext == ".col")
            {
                Thing t;
                if (resolveModelFile(leaf, t))
                {
                    auto &slot = byThing[t.kind + ":" + t.name];
                    slot.first = t;
                    slot.second.insert(ext == ".dff" ? "model" : ext == ".txd" ? "textures" : "collision");
                    auto st = thingStatus.find(t.kind + ":" + t.name);
                    if (st == thingStatus.end() || f.status == FS::Loaded || f.status == FS::Merged)
                        thingStatus[t.kind + ":" + t.name] = f.status;
                    (t.kind == "vehicle" ? nVehicle : nWeapon)++;
                }
                else if (ext == ".txd")
                    ++nTexture;
            }
            else if (ext == ".ifp")
                ++nAnim;
            else if (ext == ".png" || ext == ".dds" || ext == ".tga" || ext == ".bmp")
                ++nTexture;
            else if (f.status == FS::Script)
                ++nScript;
            else if (!f.target.empty() && (f.status == FS::Merged || f.status == FS::Loaded || f.status == FS::Overridden))
            {
                ++nData;
                const std::vector<std::string> things = dataThings(m.dir / fs::u8path(f.rel), leaf);
                std::string text = f.target.substr(f.target.rfind('/') == std::string::npos ? 0 : f.target.rfind('/') + 1);
                if (!things.empty())
                {
                    text += ": ";
                    for (size_t i = 0; i < things.size() && i < 8; ++i)
                        text += (i ? ", " : "") + things[i];
                    if (things.size() > 8)
                        text += " +" + std::to_string(things.size() - 8);
                }
                dataLines.push_back({text, f.status});
            }
        }
        for (const auto &kv : byThing)
        {
            std::string kinds;
            for (const std::string &k : kv.second.second)
                kinds += (kinds.empty() ? "" : ", ") + k;
            const Thing &t = kv.second.first;
            c.replaces.push_back({t.name + " (" + t.kind + " " + std::to_string(t.id) + "): " + kinds, thingStatus[kv.first]});
        }
        c.pcOnly = pcOnly;
        if (duplicates)
            c.replaces.push_back({std::to_string(duplicates) + " file(s) twice in this mod, the last one is used (not a conflict)", FS::Duplicate});
        if (mapLeftOut)
            c.replaces.push_back({"map mod: ids remapped by model name; " + std::to_string(mapLeftOut) + " binary IPL stream(s) can't be remapped, the disc's streams stay", FS::Duplicate});
        for (const Replace &r : dataLines)
            c.replaces.push_back(r);
        if (nScript)
            c.replaces.push_back({std::to_string(nScript) + " script file(s) (CLEO / Lua): run inside the game", FS::Script});

        // category
        if (!m.category.empty())
        {
            const std::string k = lower(m.category);
            c.category = k == "vehicle" || k == "car" ? Category::Vehicle : k == "weapon" ? Category::Weapon : k == "script" ? Category::Script
                         : k == "data" ? Category::Data : k == "texture" ? Category::Texture : k == "animation" ? Category::Animation : Category::Other;
        }
        else if (nVehicle)
            c.category = Category::Vehicle;
        else if (nWeapon)
            c.category = Category::Weapon;
        else if (nAnim)
            c.category = Category::Animation;
        else if (nTexture)
            c.category = Category::Texture;
        else if (nScript)
            c.category = Category::Script;
        else if (nData)
            c.category = Category::Data;
        c.planned = categoryPlanned(c.category) && active == 0;
        if (nVehicle + nWeapon > 0 && !byThing.empty())
        {
            const Thing &t = byThing.begin()->second.first;
            c.subtitle = std::string(categoryName(c.category)) + ": " + t.name + (byThing.size() > 1 ? " +" + std::to_string(byThing.size() - 1) : "");
        }
        else
            c.subtitle = categoryName(c.category);

        // badge
        const int notApplied = drawer + unsupported + planned + misfit + refused;
        if (!m.enabled)
            c.badge = Badge::Off, c.badgeText = "OFF";
        else if (active == 0 && drawer > 0)
            c.badge = Badge::NeedsDrawer, c.badgeText = "NEEDS DRAWER";
        else if (active == 0 && planned > 0)
            c.badge = Badge::Planned, c.badgeText = "PLANNED";
        else if (active == 0 && unsupported > 0)
            c.badge = Badge::Unsupported, c.badgeText = "UNSUPPORTED";
        else if (active == 0 && refusedHard > 0)
            c.badge = Badge::Unsupported, c.badgeText = "REFUSED";
        else if (active == 0 && pcOnly > 0 && overridden == 0)
            c.badge = Badge::Unsupported, c.badgeText = "PC PLUG-IN ONLY";
        else if (active == 0 && overridden > 0)
            c.badge = Badge::Overridden, c.badgeText = "OVERRIDDEN";
        else if (active == 0)
            c.badge = Badge::Nothing, c.badgeText = "NOTHING LOADS";
        else if (overridden > 0)
            c.badge = Badge::LoadedWithSkips, c.badgeText = "PART OVERRIDDEN";
        else if (notApplied > 0)
            c.badge = Badge::LoadedWithSkips, c.badgeText = "LOADED, " + std::to_string(notApplied) + " SKIPPED";
        else
            c.badge = Badge::Loaded, c.badgeText = "LOADED"; // PC plug-ins that are not used do not count: the mod works without them
        // [sa] verdict chip (sa_modmgr_verdict.h): one plain answer per mod from the loader's own facts, in place of the file-status
        // badge above. SA_MODBAY_VERDICT=0: the old badges.
        Extras settingsExtra; // [sa] a mod that is only a settings page (an ini mod's options) works without game files
        if (!m.dir.empty())
            settingsExtra.settings = static_cast<int>(modsettings::host::of(m.name, m.dir).items.size());
        c.verdict = judgeMod(m, settingsExtra);
        if (sa_env::defaultOn("SA_MODBAY_VERDICT"))
        {
            c.badgeText = c.verdict.chip;
            switch (c.verdict.kind)
            {
            case VerdictKind::Works: c.badge = Badge::Loaded; break;
            case VerdictKind::Partly: c.badge = Badge::LoadedWithSkips; break;
            case VerdictKind::NotSupported: c.badge = Badge::Unsupported; break;
            case VerdictKind::NeedsPermission: c.badge = Badge::Permission; break;
            case VerdictKind::Check: c.badge = Badge::Check; break;
            case VerdictKind::Off: c.badge = Badge::Off; break;
            }
        }
        // [sa] what the player reads about the mod: mod.ini / mod.json (the description the installer wrote from the mod's readme, or the
        // player's own), the summary and the readme kept next to it in readme_modbay.txt. Nothing is scanned here; a mod installed
        // before this existed is described once, on first view, by the same code the installers use (meta::describeFolder).
        if (!m.dir.empty())
        {
            meta::About ab;
            if (!meta::readAbout(m.dir, ab))
            {
                meta::describeFolder(m.dir);
                meta::readAbout(m.dir, ab);
            }
            c.summary = ab.summary;
            c.readmeName = ab.source == "none" ? std::string() : ab.source;
            c.readme = ab.readme;
            const std::string src = meta::iniGet(m.dir / "mod.ini", "description_source");
            c.edited = meta::iniGet(m.dir / "mod.ini", "edited");
            if (m.description.empty())
                c.description = c.summary, c.descSource = "summary";
            else
                c.descSource = !src.empty() ? src : c.edited.find("description") != std::string::npos ? "edited" : "mod.ini";
        }
        if (const std::string note = cardNote(m.name); !note.empty()) // [sa] texture memory (sa_texmod.cpp)
        {
            c.summary += (c.summary.empty() ? "" : " ") + note;
            if (c.descSource == "summary")
                c.description = c.summary;
        }
        (void)unmatched;
        (void)skipped;
        (void)loadedByHost;
        {
            // [sa] the shared categories from the file names the loader listed (no disk walk), then mod.ini's category= (key or label)
            std::vector<std::string> rels;
            rels.reserve(m.entries.size());
            for (const Disc::FileReport &f : m.entries)
                rels.push_back(f.rel);
            c.cats = meta::classifyFiles(rels);
            meta::Category over;
            if (meta::parseCategory(m.category, over))
                c.cats.primary = over, c.cats.overridden = true;
        }
        c.searchText = lower(c.name + " " + c.folder + " " + c.author + " " + categoryName(c.category) + " " + c.pack + " " + c.subtitle);
        for (meta::Category k : c.cats.all())
            c.searchText += " " + lower(meta::categoryLabel(k));
        for (const Replace &r : c.replaces)
            c.searchText += " " + lower(r.text);
        return c;
    }

    // ---- thumbnails ----
    namespace
    {
        std::mutex g_thumbMutex;
        ThumbnailProvider g_provider;
        std::map<std::string, unsigned> g_generation;

        bool readAll(const std::string &path, std::vector<uint8_t> &out, uint64_t limit)
        {
            std::ifstream in(path, std::ios::binary);
            if (!in)
                return false;
            in.seekg(0, std::ios::end);
            const uint64_t n = static_cast<uint64_t>(in.tellg());
            if (n > limit)
                return false;
            in.seekg(0);
            out.resize(static_cast<size_t>(n));
            in.read(reinterpret_cast<char *>(out.data()), static_cast<std::streamsize>(n));
            return static_cast<bool>(in);
        }
        using sa_util::be32;
    }

    bool decodePng(const std::string &path, Thumbnail &out, std::string &why)
    {
        std::vector<uint8_t> f;
        if (!readAll(path, f, 24u << 20))
        {
            why = "unreadable or over 24 MB";
            return false;
        }
        static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
        if (f.size() < 33 || std::memcmp(f.data(), sig, 8) != 0)
        {
            why = "not a PNG (JPEG previews are not supported)";
            return false;
        }
        uint32_t w = 0, h = 0;
        int depth = 0, ctype = 0, interlace = 0;
        std::vector<uint8_t> idat, plte, trns;
        size_t o = 8;
        while (o + 12 <= f.size())
        {
            const uint32_t len = be32(&f[o]);
            const std::string type(reinterpret_cast<const char *>(&f[o + 4]), 4);
            if (o + 12ull + len > f.size())
                break;
            const uint8_t *d = &f[o + 8];
            if (type == "IHDR" && len >= 13)
            {
                w = be32(d);
                h = be32(d + 4);
                depth = d[8];
                ctype = d[9];
                interlace = d[12];
            }
            else if (type == "PLTE")
                plte.assign(d, d + len);
            else if (type == "tRNS")
                trns.assign(d, d + len);
            else if (type == "IDAT")
                idat.insert(idat.end(), d, d + len);
            else if (type == "IEND")
                break;
            o += 12ull + len;
        }
        if (!w || !h || w > 8192 || h > 8192)
        {
            why = "bad or huge size";
            return false;
        }
        if (interlace || (depth != 8 && depth != 16))
        {
            why = "interlaced or low bit depth PNG not supported";
            return false;
        }
        const int channels = ctype == 0 ? 1 : ctype == 2 ? 3 : ctype == 3 ? 1 : ctype == 4 ? 2 : ctype == 6 ? 4 : 0;
        if (!channels || (ctype == 3 && (depth != 8 || plte.empty())))
        {
            why = "unsupported PNG colour type";
            return false;
        }
        const int bps = depth / 8, bpp = channels * bps;
        const size_t stride = static_cast<size_t>(w) * bpp;
        std::vector<uint8_t> raw;
        if (!platform::inflate(idat.data(), idat.size(), false, (stride + 1) * h + 16, raw) || raw.size() < (stride + 1) * h)
        {
            why = "damaged PNG data";
            return false;
        }
        std::vector<uint8_t> img(stride * h);
        for (uint32_t y = 0; y < h; ++y)
        {
            const uint8_t ft = raw[y * (stride + 1)];
            const uint8_t *src = &raw[y * (stride + 1) + 1];
            uint8_t *dst = &img[y * stride];
            const uint8_t *up = y ? &img[(y - 1) * stride] : nullptr;
            sa_util::pngUnfilterRow(ft, src, dst, up, stride, static_cast<size_t>(bpp));
        }
        // RGBA, downscaled by box averaging to at most 256 px
        const uint32_t step = std::max<uint32_t>(1, (std::max(w, h) + 255) / 256);
        out.width = static_cast<int>(w / step);
        out.height = static_cast<int>(h / step);
        out.rgba.assign(static_cast<size_t>(out.width) * out.height * 4, 255);
        for (int y = 0; y < out.height; ++y)
            for (int x = 0; x < out.width; ++x)
            {
                unsigned acc[4] = {0, 0, 0, 0};
                for (uint32_t dy = 0; dy < step; ++dy)
                    for (uint32_t dx = 0; dx < step; ++dx)
                    {
                        const uint8_t *p = &img[(static_cast<size_t>(y) * step + dy) * stride + (static_cast<size_t>(x) * step + dx) * bpp];
                        unsigned px[4] = {0, 0, 0, 255};
                        if (ctype == 0)
                            px[0] = px[1] = px[2] = p[0];
                        else if (ctype == 2)
                            px[0] = p[0], px[1] = p[bps], px[2] = p[2 * bps];
                        else if (ctype == 3)
                        {
                            const size_t i = p[0] * 3ull;
                            if (i + 2 < plte.size())
                                px[0] = plte[i], px[1] = plte[i + 1], px[2] = plte[i + 2];
                            if (p[0] < trns.size())
                                px[3] = trns[p[0]];
                        }
                        else if (ctype == 4)
                            px[0] = px[1] = px[2] = p[0], px[3] = p[bps];
                        else
                            px[0] = p[0], px[1] = p[bps], px[2] = p[2 * bps], px[3] = p[3 * bps];
                        for (int k = 0; k < 4; ++k)
                            acc[k] += px[k];
                    }
                uint8_t *q = &out.rgba[(static_cast<size_t>(y) * out.width + x) * 4];
                for (int k = 0; k < 4; ++k)
                    q[k] = static_cast<uint8_t>(acc[k] / (step * step));
            }
        return true;
    }

    void registerThumbnailProvider(ThumbnailProvider p)
    {
        std::lock_guard<std::mutex> lock(g_thumbMutex);
        g_provider = std::move(p);
    }
    bool askThumbnailProvider(const Card &card, const Disc::ModReport &mod, Thumbnail &out)
    {
        ThumbnailProvider p;
        {
            std::lock_guard<std::mutex> lock(g_thumbMutex);
            p = g_provider;
        }
        return p && p(card, mod, out) && out.width > 0 && out.height > 0 && out.rgba.size() >= static_cast<size_t>(out.width) * out.height * 4;
    }
    void invalidateThumbnail(const std::string &folder)
    {
        std::lock_guard<std::mutex> lock(g_thumbMutex);
        ++g_generation[folder];
    }
    unsigned thumbnailGeneration(const std::string &folder)
    {
        std::lock_guard<std::mutex> lock(g_thumbMutex);
        return g_generation[folder];
    }

    // ---- plugin notes on cards ----
    namespace
    {
        std::mutex g_noteMutex;
        std::vector<CardNoteProvider> g_noteProviders;
    }
    void registerCardNote(CardNoteProvider p)
    {
        std::lock_guard<std::mutex> lock(g_noteMutex);
        g_noteProviders.push_back(std::move(p));
    }
    std::string cardNote(const std::string &modName)
    {
        std::vector<CardNoteProvider> list;
        {
            std::lock_guard<std::mutex> lock(g_noteMutex);
            list = g_noteProviders;
        }
        std::string out;
        for (const CardNoteProvider &p : list)
            if (std::string n = p(modName); !n.empty())
                out += (out.empty() ? "" : " ") + n;
        return out;
    }
}
