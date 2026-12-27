// [sa] See sa_mod_formats.h.
#include "game/sa_mod_formats.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "game/sa_modconv.h"
#include "core/rw/rwpc.h" // clumpStart

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>

namespace gtasa::mods::formats
{
    namespace
    {
        std::mutex g_mutex;
        std::map<std::string, Handler> &table()
        {
            static std::map<std::string, Handler> t;
            return t;
        }

        // Is this archive entry a PC-format RenderWare file? The PS2 engine reads native console data: a PC clump (vertex
        // arrays, no native flag) or a D3D texture dictionary loads as garbage and crashes the game.
        Probe probeDff(const std::vector<uint8_t> &d)
        {
            auto u32 = [&](size_t o) { uint32_t v = 0; if (o + 4 <= d.size()) std::memcpy(&v, d.data() + o, 4); return v; };
            Probe p;
            if (d.size() < 24)
                return p;
            // (a UV animation dictionary may come first; the console's own files with one are played by the game)
            const size_t clump = core::rw::pc::clumpStart(d.data(), d.size());
            if (clump >= d.size())
                return {Format::Invalid, u32(0) == 0x2B ? "a UV animation dictionary without a RenderWare clump behind it" : "not a RenderWare clump"};
            const size_t body = clump + 12;
            // clump -> geometry list (0x1A) -> geometry (0xF) -> struct: format flags, rpGEOMETRYNATIVE = 0x01000000
            std::vector<std::pair<size_t, size_t>> stack{{body, std::min<size_t>(d.size(), body + static_cast<size_t>(u32(clump + 4)))}};
            int geoms = 0;
            while (!stack.empty())
            {
                auto [o, end] = stack.back();
                stack.pop_back();
                while (o + 12 <= end)
                {
                    const uint32_t type = u32(o);
                    uint32_t size = u32(o + 4);
                    if (o == body && type == 0x1 && o + 12ull + size > end) // [sa] a "protected" clump struct size (0x0100000C)
                        size &= 0xFFFFu;
                    if (type == 0x1A)
                        stack.push_back({o + 12, std::min<size_t>(end, o + 12 + size)});
                    else if (type == 0xF)
                    {
                        ++geoms;
                        if (!(u32(o + 24) & 0x01000000u))
                            return {Format::Pc, "PC-format model (vertex arrays, not PS2 native geometry)"};
                    }
                    o += 12ull + size;
                }
            }
            return geoms ? Probe{Format::Ps2, ""} : Probe{};
        }
        // [sa] animations / collision: the same formats on both platforms (ANP3, COL2..4); anything else (a GTA III / VC file,
        // a damaged download) is refused instead of being handed to the game. The whole file is walked (sa_modconv.h):
        // SA_MODS_IFP=0 / SA_MODS_COL=0 = only the header is looked at (the old check)
        Probe probeIfp(const std::vector<uint8_t> &d)
        {
            if (!sa_env::off("SA_MODS_IFP"))
            {
                conv::Ifp info;
                std::string err;
                if (!conv::parseIfp(d.data(), d.size(), info, err))
                    return {Format::Invalid, "malformed animation file: " + err};
                return {Format::Ps2, ""};
            }
            if (d.size() < 8)
                return {Format::Invalid, "too short for an animation file"};
            if (std::memcmp(d.data(), "ANP3", 4) == 0)
                return {Format::Ps2, ""};
            if (std::memcmp(d.data(), "ANPK", 4) == 0)
                return {Format::Invalid, "GTA III / Vice City animation file (ANPK), not San Andreas (ANP3)"};
            return {Format::Invalid, "not an animation file (no ANP3 header)"};
        }
        Probe probeCol(const std::vector<uint8_t> &d)
        {
            if (!sa_env::off("SA_MODS_COL"))
            {
                conv::ColScan scan;
                std::string err;
                if (!conv::scanCol(d.data(), d.size(), scan, err))
                    return {Format::Invalid, "malformed collision file: " + err};
                return {Format::Ps2, ""};
            }
            if (d.size() < 8)
                return {Format::Invalid, "too short for a collision file"};
            for (const char *m : {"COLL", "COL2", "COL3", "COL4"})
                if (std::memcmp(d.data(), m, 4) == 0)
                    return {Format::Ps2, ""};
            return {Format::Invalid, "not a collision file (no COLL / COL2-4 header)"};
        }
        Probe probeTxd(const std::vector<uint8_t> &d)
        {
            auto u32 = [&](size_t o) { uint32_t v = 0; if (o + 4 <= d.size()) std::memcpy(&v, d.data() + o, 4); return v; };
            if (d.size() < 24)
                return {};
            if (u32(0) != 0x16)
                return {Format::Invalid, "not a RenderWare texture dictionary"};
            size_t o = 12;
            const size_t end = std::min<size_t>(d.size(), 12ull + u32(4));
            while (o + 12 <= end)
            {
                const uint32_t type = u32(o), size = u32(o + 4);
                if (type == 0x15)
                {
                    const uint32_t platform = u32(o + 24);
                    if (platform != 0x00325350u) // 'PS2\0'
                        return {Format::Pc, "PC-format texture dictionary (platform " + std::to_string(platform) + ", not PS2)"};
                    return {Format::Ps2, ""};
                }
                o += 12ull + size;
            }
            return {};
        }

        void add(const char *ext, const char *what, Kind kind, std::function<Probe(const std::vector<uint8_t> &)> probe = nullptr,
                 const char *unsupported = "")
        {
            Handler h;
            h.ext = ext;
            h.what = what;
            h.kind = kind;
            h.probe = std::move(probe);
            h.unsupported = unsupported;
            table()[h.ext] = std::move(h);
        }
        void defaults()
        {
            static const char *kCleo =
                "CLEO script: compiled for the PC game's script engine and CLEO's extra commands, which the console game does not "
                "have. Not run here (CLEO layer off with SA_CLEO=0, or a CLEO file kind that is not supported: .cs3 / .cs4 / .cm)";
            static const char *kAsi = "PC plug-in (native code for the PC game): not used here. Game files beside it are used without it";
            add(".dff", "model", Kind::Disc, probeDff);
            add(".txd", "texture dictionary", Kind::Disc, probeTxd);
            add(".col", "collision", Kind::Disc, probeCol);
            add(".ifp", "animations", Kind::Disc, probeIfp);
            table()[".ifp"].planned = "an .ifp with the name of a disc animation file replaces it; one with a new name (up to 15 letters) is added, for scripts that ask for it";
            if (!sa_env::off("SA_MODS_IFP"))
                table()[".ifp"].converts = sa_env::off("SA_MODS_IFP_MERGE")
                    ? "whole file checked (ANP3 structure, frame types and sizes, bone ids)"
                    : "whole file checked (ANP3 structure, frame types and sizes, bone ids); merged by animation name into the disc file "
                      "of that name (the disc's list and order; missing ones kept from the disc, extra ones dropped)";
            if (!sa_env::off("SA_MODS_COL"))
                table()[".col"].converts = "every entry checked; COL3 / COL4 entries converted to COL2 (shadow mesh dropped), COLL / COL2 as they are";
            for (const char *e : {".png", ".tga", ".dds", ".bmp"})
            {
                add(e, "texture image", Kind::Disc);
                table()[e].planned = "loose texture (replaces a named texture of a dictionary): planned, not loaded yet";
            }
            add(".ide", "object definitions", Kind::Data);
            add(".ipl", "map placements", Kind::Data);
            add(".dat", "data file", Kind::Data);
            add(".cfg", "data file", Kind::Data);
            add(".zon", "zones", Kind::Data);
            add(".fxs", "effect (Effects Loader layout, sa_fxmod.h)", Kind::Data); // [sa] put into MODELS/EFFECTS.FXP
            add(".txt", "text / readme", Kind::Doc);
            add(".lua", "Lua script", Kind::Script);
            add(".cs", "CLEO script", Kind::Program, nullptr, kCleo);
            add(".cs3", "CLEO script", Kind::Program, nullptr, kCleo);
            add(".cs4", "CLEO script", Kind::Program, nullptr, kCleo);
            add(".csa", "CLEO script", Kind::Program, nullptr, kCleo); // [sa] CLEO: started with the game (San Andreas / console CLEO)
            add(".csi", "CLEO script", Kind::Program, nullptr, kCleo); // [sa] CLEO: started on request
            add(".cm", "CLEO mission script", Kind::Program, nullptr, kCleo);
            add(".cleo", "CLEO plug-in", Kind::Program, nullptr, kAsi);
            add(".asi", "ASI plug-in", Kind::Program, nullptr, kAsi);
            add(".dll", "PC library", Kind::Program, nullptr, kAsi);
            add(".exe", "PC program", Kind::Program, nullptr, kAsi);
            static const char *kAudio = "audio / sound bank / text table replacement: not supported yet (the console game's audio and text formats differ from the PC's)";
            for (const char *e : {".wav", ".mp3", ".ogg", ".fxt", ".gxt", ".sf"})
                add(e, e == std::string(".fxt") || e == std::string(".gxt") ? "text table" : "audio", Kind::Audio, nullptr, kAudio);
            add(".img", "archive", Kind::Archive, nullptr,
                "a whole IMG archive: not unpacked by the loader (the PC archive layout is not the console's); extract the files and put them in the mod folder");
            add(".zip", "archive", Kind::Archive, nullptr, "an archive inside a mod: unpack it first");
            add(".rar", "archive", Kind::Archive, nullptr, "an archive inside a mod: unpack it first");
            add(".7z", "archive", Kind::Archive, nullptr, "an archive inside a mod: unpack it first");
        }
        void init()
        {
            static bool done = false;
            if (!done)
            {
                done = true;
                defaults();
            }
        }
    }

    void registerHandler(Handler handler)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        init();
        const std::string key = handler.ext;
        table()[key] = std::move(handler);
    }
    const Handler *find(const std::string &lowerExt)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        init();
        auto it = table().find(lowerExt);
        return it == table().end() ? nullptr : &it->second;
    }
    std::string extensionOf(const std::string &fileName)
    {
        const size_t dot = fileName.rfind('.');
        if (dot == std::string::npos || dot + 1 >= fileName.size())
            return {};
        std::string e = fileName.substr(dot);
        for (char &c : e)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return e;
    }
    std::vector<Handler> all()
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        init();
        std::vector<Handler> out;
        for (const auto &kv : table())
            out.push_back(kv.second);
        return out;
    }
    std::string pcMessage(const Handler &h)
    {
        return std::string("PC-format ") + h.what + (h.hostDrawable ? ": drawn by the host" : ": needs the host drawer");
    }
}
