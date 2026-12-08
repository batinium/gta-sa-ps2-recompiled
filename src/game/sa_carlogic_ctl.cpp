// [sa] CARLOGIC S2: see sa_carlogic_ctl.h
#include "game/sa_carlogic_ctl.h"
#include "game/sa_keygen.h" // the game's model key (CKeyGen)
#include "util/strfmt.h" // sa_str::fmt
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "game/sa_rwpc.h"
#include "game/sa_trainer.h"
#include "game/sa_guest.h" // guest RAM view (inRam / rd32 / rd16 / rd8 / rdf)
#include "game/sa_wideids.h"
#include "runtime/ps2_control.h"
#include "runtime/ps2_memory.h"

#include <array>
#include <atomic>
#include <cctype>
#include <cstdarg>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <unordered_map>

namespace sa::carlogic
{
    namespace
    {
        std::mutex g_mu;
        std::vector<Served> g_list;
        std::atomic<int> g_built{0}, g_cacheHits{0}, g_refused{0};
        struct CacheEntry
        {
            uint64_t size = 0;
            int64_t stamp = 0;
            Built b;
        };
        std::unordered_map<std::string, CacheEntry> g_cache;

        using sa_str::fmt; // printf into a std::string (util/strfmt.h); fmt<512>: this file's old buffer, longer text is cut as before

        const char *kNamed[] = {"wheel_lf_dummy", "wheel_rf_dummy", "wheel_lb_dummy", "wheel_rb_dummy", "ped_frontseat", "exhaust",
                                "engine", "headlights", "taillights", "petrolcap", "ped_arm", "hookup"};

        void describe(const std::vector<uint8_t> &standIn, Served &s)
        {
            sa::rwpc::Clump c;
            std::string err;
            if (!sa::rwpc::parseDff(standIn.data(), standIn.size(), c, err))
                return;
            for (const char *n : kNamed)
            {
                const int i = c.findFrame(n);
                if (i >= 0)
                    s.frames.push_back({n, {c.frames[size_t(i)].ltm.pos[0], c.frames[size_t(i)].ltm.pos[1], c.frames[size_t(i)].ltm.pos[2]}});
            }
        }

        bool readFile(const std::string &path, std::vector<uint8_t> &out)
        {
            std::ifstream in(path, std::ios::binary | std::ios::ate);
            if (!in)
                return false;
            const std::streamsize n = in.tellg();
            if (n <= 0)
                return false;
            out.resize(size_t(n));
            in.seekg(0);
            return bool(in.read(reinterpret_cast<char *>(out.data()), n));
        }
    }

    bool enabled()
    {
        static const bool on = sa_env::defaultOn("SA_CARLOGIC");
        return on;
    }

    Built standInFor(const std::string &path, uint64_t size, int64_t stamp, const std::string &name, const std::string &mod,
                     const std::function<bool(std::vector<uint8_t> &)> &discEntry)
    {
        {
            std::lock_guard<std::mutex> lk(g_mu);
            auto it = g_cache.find(path);
            if (it != g_cache.end() && it->second.size == size && it->second.stamp == stamp)
            {
                ++g_cacheHits;
                return it->second.b;
            }
        }
        Built r;
        r.info.name = name;
        r.info.mod = mod;
        std::vector<uint8_t> pc, disc, out;
        std::string why;
        Report rep;
        if (!readFile(path, pc))
            r.info.note = name + ": the mod file is not readable";
        else if (!discEntry(disc))
            r.info.note = name + ": no disc entry";
        else if (!buildStandIn(pc, disc, name, out, &rep, why))
            r.info.note = why;
        else
        {
            r.ok = true;
            r.info.ok = true;
            r.info.note = rep.summary();
            r.info.bytes = out.size();
            r.info.moved = rep.moved;
            r.info.matched = rep.matched;
            r.info.colReplaced = rep.colReplaced;
            r.info.discCol = rep.discCol;
            r.info.outCol = rep.outCol;
            describe(out, r.info);
            r.bytes = std::make_shared<const std::vector<uint8_t>>(std::move(out));
            ++g_built;
        }
        if (!r.ok)
            ++g_refused;
        if (r.ok || r.info.note.find("no embedded collision chunk") == std::string::npos) // parts without collision are not worth a line
            std::fprintf(stderr, "[sa-carlogic] %s (%s): %s\n", name.c_str(), mod.c_str(), r.ok ? r.info.note.c_str() : ("disc entry kept: " + r.info.note).c_str());
        std::lock_guard<std::mutex> lk(g_mu);
        g_cache[path] = CacheEntry{size, stamp, r};
        return r;
    }

    void publish(std::vector<Served> list)
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_list = std::move(list);
    }

    // ---------------------------------------------------------------------------------------------------- guest readback
    namespace
    {
        // the live RAM (guestRam()) through src/game/sa_guest.h: the same bound, alignment and null rules as the old copies
        using sa_guest::inRam;
        uint32_t u32(uint32_t a) { return sa_guest::rd32(a); }
        uint32_t u16(uint32_t a) { return sa_guest::rd16(a); }
        uint32_t u8(uint32_t a) { return static_cast<uint32_t>(sa_guest::rd8(a)); }
        float fl(uint32_t a) { return sa_guest::rdf(a); }
        int idOfName(const std::string &name)
        {
            const uint32_t key = ::gtasa::keygen::uppercaseKey(name); // CBaseModelInfo +4
            for (uint32_t id = 0; id < ::gtasa::wideids::kModelSlots; ++id)
            {
                const uint32_t mi = u32(::gtasa::wideids::kModelInfoPtrs + 4u * id);
                if (inRam(mi, 0xB8) && u32(mi + 4) == key)
                    return int(id);
            }
            return -1;
        }

        std::string guestDump(int id)
        {
            const uint32_t mi = id >= 0 ? u32(::gtasa::wideids::kModelInfoPtrs + 4u * uint32_t(id)) : 0;
            if (!inRam(mi, 0xB8))
                return " ;; guest: no model info";
            const uint32_t si = ::gtasa::wideids::kStreamingInfo + 12u * uint32_t(id);
            std::string o = fmt<512>(" ;; guest: id %d mi %08x flags %04x type %u stream %08x %08x %08x", id, mi, u16(mi + 0x12), u32(mi + 0x3C), u32(si), u32(si + 4), u32(si + 8));
            const uint32_t col = u32(mi + 0x14);
            if (!inRam(col, 0x30))
                return o + " col (none: the model is not loaded)";
            o += fmt<512>(" col %08x bbox [%.3f %.3f %.3f .. %.3f %.3f %.3f] sphere c %.3f %.3f %.3f r %.3f", col, fl(col), fl(col + 4), fl(col + 8), fl(col + 12),
                   fl(col + 16), fl(col + 20), fl(col + 0x18), fl(col + 0x1C), fl(col + 0x20), fl(col + 0x24));
            const uint32_t cd = u32(col + 0x2C);
            if (inRam(cd, 0x20))
            {
                o += fmt<512>(" colData %08x spheres %u boxes %u tris %u lines %u", cd, u16(cd), u16(cd + 2), u16(cd + 4), u8(cd + 6));
                o += fmt<512>(" cdw[%08x %08x %08x %08x %08x %08x %08x %08x]", u32(cd), u32(cd + 4), u32(cd + 8), u32(cd + 12), u32(cd + 16), u32(cd + 20), u32(cd + 24), u32(cd + 28));
                const uint32_t lines = u32(cd + 0x10); // PS2 order: spheres +8, boxes +0xC, lines +0x10, vertices +0x14, faces +0x18
                for (uint32_t k = 0; k < u8(cd + 6) && k < 4 && inRam(lines, 0x80); ++k)
                    o += fmt<512>(" | susp%u start %.3f %.3f %.3f end %.3f %.3f %.3f", k, fl(lines + 0x20 * k), fl(lines + 0x20 * k + 4), fl(lines + 0x20 * k + 8),
                           fl(lines + 0x20 * k + 16), fl(lines + 0x20 * k + 20), fl(lines + 0x20 * k + 24));
            }
            const uint32_t vs = u32(mi + 0x5C);
            if (!inRam(vs, 0xC0))
                return o + " struct (none)";
            o += fmt<512>(" struct %08x", vs);
            for (uint32_t k = 0; k < 16; ++k)
                o += fmt<512>(" | d%u %.3f %.3f %.3f", k, fl(vs + 12 * k), fl(vs + 12 * k + 4), fl(vs + 12 * k + 8));
            return o;
        }
    }

    void install()
    {
        if (!::gtasa::trainer::guestAvailable())
            return;
        ps2control::addCommand("carlogic", [](const std::string &args, ps2control::Reply reply) {
            std::lock_guard<std::mutex> lk(g_mu);
            if (args.empty() || args == "status")
            {
                int ok = 0, no = 0;
                for (const Served &s : g_list)
                    (s.ok ? ok : no)++;
                return reply(fmt<512>("ok on=%d served=%d refused=%d built=%d cache_hits=%d refused_total=%d models=%zu", enabled() ? 1 : 0, ok, no, g_built.load(),
                               g_cacheHits.load(), g_refused.load(), g_list.size()));
            }
            if (args == "list")
            {
                std::string o = "ok";
                for (const Served &s : g_list)
                    o += " ;; " + s.name + (s.ok ? " served: " : " DISC: ") + s.note;
                return reply(o);
            }
            if (args.rfind("dump ", 0) == 0)
            {
                std::string want = args.substr(5);
                for (char &c : want)
                    c = char(std::tolower(uint8_t(c)));
                int id = -1;
                std::string name = want;
                if (!want.empty() && std::isdigit(uint8_t(want[0])))
                    id = std::atoi(want.c_str());
                else
                    id = idOfName(want);
                const Served *sv = nullptr;
                for (const Served &s : g_list)
                    if (s.name == name)
                        sv = &s;
                std::string o = "ok";
                if (!sv)
                    o += " ;; host: no record (not a PC vehicle model of the mods, or SA_CARLOGIC=0)";
                else
                {
                    const ColInfo &d = sv->discCol, &c = sv->outCol;
                    o += fmt<512>(" ;; host: %s mod '%s' %s | %zu bytes | frames moved %d of %d matched", sv->name.c_str(), sv->mod.c_str(), sv->ok ? "SERVED" : "DISC ENTRY KEPT",
                           sv->bytes, sv->moved, sv->matched);
                    o += " | " + sv->note;
                    if (sv->ok)
                    {
                        o += fmt<512>(" ;; host disc col: bbox [%.3f %.3f %.3f .. %.3f %.3f %.3f] sphere c %.3f %.3f %.3f r %.3f", d.min[0], d.min[1], d.min[2], d.max[0], d.max[1],
                               d.max[2], d.centre[0], d.centre[1], d.centre[2], d.radius);
                        o += fmt<512>(" ;; host served col: bbox [%.3f %.3f %.3f .. %.3f %.3f %.3f] sphere c %.3f %.3f %.3f r %.3f (%u spheres %u boxes %u faces)", c.min[0], c.min[1],
                               c.min[2], c.max[0], c.max[1], c.max[2], c.centre[0], c.centre[1], c.centre[2], c.radius, c.spheres, c.boxes, c.faces);
                        for (const auto &fr : sv->frames)
                            o += fmt<512>(" ;; host frame %s %.3f %.3f %.3f", fr.first.c_str(), fr.second[0], fr.second[1], fr.second[2]);
                    }
                }
                if (id < 0)
                    return reply(o + " ;; guest: model not found");
                std::string g = guestDump(id);
                // which guest dummy slot holds which host frame (match within 2 mm)
                if (sv && sv->ok)
                {
                    const uint32_t mi = u32(::gtasa::wideids::kModelInfoPtrs + 4u * uint32_t(id));
                    const uint32_t vs = inRam(mi, 0xB8) ? u32(mi + 0x5C) : 0u;
                    if (inRam(vs, 0xC0))
                        for (const auto &fr : sv->frames)
                            for (uint32_t k = 0; k < 16; ++k)
                                if (std::fabs(fl(vs + 12 * k) - fr.second[0]) < 0.002f && std::fabs(fl(vs + 12 * k + 4) - fr.second[1]) < 0.002f &&
                                    std::fabs(fl(vs + 12 * k + 8) - fr.second[2]) < 0.002f)
                                    g += fmt<512>(" ;; dummy slot %u == host frame %s", k, fr.first.c_str());
                }
                return reply(o + g);
            }
            return reply("error usage: carlogic [status|list|dump NAME|ID]");
        });
    }
}
