// [sa] See sa_modplaces.h.
#include "game/sa_modplaces.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "game/sa_mods.h"
#include "game/sa_script.h"
#include "game/sa_trainer_lists.h"
#include "util/str.h" // lower: the shared string helpers
#include "util/strfmt.h" // sa_str::fmt
#include "runtime/ps2_control.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <tuple>

namespace gtasa::modplaces
{
    namespace
    {
        using Reply = std::function<void(const std::string &)>;
        using trainer::world::Row;

        constexpr float kJoin = 150.0f;       // metres: a placement this close (2D) to an area's first placement joins it
        constexpr size_t kMaxAreas = 12;      // listed per mod
        constexpr float kMargin = 3.0f;       // metres above the placement the teleport asks for; it settles on the ground below
        constexpr size_t kSpawnCap = 200;
        constexpr float kSpawnNear = 8.0f;    // metres: the same script creating the same model this close counts once

        using sa_str::fmt; // printf into a std::string (util/strfmt.h); fmt<320>: this file's old buffer, longer text is cut as before

        Hooks g_hooks;
        const bool g_off = sa_env::off("SA_MODPLACES");
        // [sa] SA_MODPLACES_GROUPS=0: the old flat page (every mod's header and areas, then every spawn, in one list)
        const bool g_flat = sa_env::off("SA_MODPLACES_GROUPS");

        // ---- the coarse map table: the first box that holds the point names it (small places first) ----
        struct Box
        {
            const char *name;
            float x0, y0, x1, y1;
        };
        const Box kBoxes[] = {
            {"Grove Street, Los Santos", 2250, -1850, 2750, -1550},
            {"Commerce, Los Santos", 1300, -1900, 1700, -1500},
            {"Vinewood, Los Santos", 1000, -1100, 1500, -700},
            {"Angel Pine", -2300, -2700, -1850, -2150},
            {"Mount Chiliad", -2700, -2000, -1950, -1300},
            {"Blueberry", 0, -450, 500, 100},
            {"Dillimore", 500, -800, 950, -350},
            {"Montgomery", 1000, 50, 1450, 450},
            {"Palomino Creek", 2050, -150, 2550, 300},
            {"Fort Carson", -400, 800, 100, 1300},
            {"Area 69, Bone County", -200, 1500, 650, 2300},
            {"Verdant Meadows", 100, 2200, 800, 2800},
            {"El Quebrados", -1800, 2300, -1200, 2900},
            {"Las Payasadas", -500, 2300, 0, 2900},
            {"Los Santos", 44, -2892, 2997, -768},
            {"Las Venturas", 866, 596, 2997, 2993},
            {"San Fierro", -2997, -1115, -1213, 1659},
            {"Flint County", -1213, -2892, 44, -768},
            {"Whetstone", -2997, -2892, -1213, -1115},
            {"Red County", -1213, -768, 2997, 596},
            {"Bone County", -480, 596, 866, 2993},
            {"Tierra Robada", -2997, 1659, -480, 2993},
        };

        // ---- areas ----
        struct Cl
        {
            float ax, ay; // the first placement (join test)
            std::vector<std::array<float, 3>> m;
        };
    }

    bool enabled() { return !g_off; }

    std::string districtName(float x, float y)
    {
        for (const Box &b : kBoxes)
            if (x >= b.x0 && x <= b.x1 && y >= b.y0 && y <= b.y1)
                return b.name;
        return fmt<320>("%.0f, %.0f", x, y);
    }

    ModAreas computeAreas(const std::string &mod, const std::vector<std::array<float, 3>> &in)
    {
        ModAreas out;
        out.mod = mod;
        out.placed = in.size();
        std::vector<std::array<float, 3>> pts = in;
        std::sort(pts.begin(), pts.end()); // lexicographic x, y, z: the same input in any order gives the same areas
        std::vector<Cl> cl;
        std::map<std::pair<int, int>, std::vector<size_t>> grid; // 150 m cells of the first placements
        auto cellOf = [](float v) { return static_cast<int>(std::floor(v / kJoin)); };
        for (const auto &p : pts)
        {
            const int cx = cellOf(p[0]), cy = cellOf(p[1]);
            size_t best = static_cast<size_t>(-1);
            for (int dx = -1; dx <= 1; ++dx)
                for (int dy = -1; dy <= 1; ++dy)
                {
                    auto it = grid.find({cx + dx, cy + dy});
                    if (it == grid.end())
                        continue;
                    for (size_t k : it->second)
                    {
                        const float ax = cl[k].ax - p[0], ay = cl[k].ay - p[1];
                        if (ax * ax + ay * ay <= kJoin * kJoin && k < best)
                            best = k;
                    }
                }
            if (best == static_cast<size_t>(-1))
            {
                cl.push_back({p[0], p[1], {}});
                best = cl.size() - 1;
                grid[{cx, cy}].push_back(best);
            }
            cl[best].m.push_back(p);
        }
        std::vector<size_t> order(cl.size());
        for (size_t i = 0; i < order.size(); ++i)
            order[i] = i;
        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
            if (cl[a].m.size() != cl[b].m.size())
                return cl[a].m.size() > cl[b].m.size();
            return cl[a].ax != cl[b].ax ? cl[a].ax < cl[b].ax : cl[a].ay < cl[b].ay;
        });
        for (size_t r = 0; r < order.size(); ++r)
        {
            const Cl &c = cl[order[r]];
            if (r >= kMaxAreas)
            {
                ++out.moreSpots;
                out.morePlacements += c.m.size();
                continue;
            }
            double sx = 0, sy = 0;
            float x0 = c.m[0][0], x1 = x0, y0 = c.m[0][1], y1 = y0;
            for (const auto &p : c.m)
            {
                sx += p[0], sy += p[1];
                x0 = std::min(x0, p[0]), x1 = std::max(x1, p[0]);
                y0 = std::min(y0, p[1]), y1 = std::max(y1, p[1]);
            }
            Area a;
            a.mod = mod;
            a.cx = static_cast<float>(sx / static_cast<double>(c.m.size()));
            a.cy = static_cast<float>(sy / static_cast<double>(c.m.size()));
            a.count = static_cast<int>(c.m.size());
            a.extent = std::max(x1 - x0, y1 - y0);
            // the spot: the placement nearest the centre (a real object of the mod), a little above it
            const std::array<float, 3> *best = &c.m[0];
            float bd = 1e30f;
            for (const auto &p : c.m)
            {
                const float d = (p[0] - a.cx) * (p[0] - a.cx) + (p[1] - a.cy) * (p[1] - a.cy);
                if (d < bd)
                    bd = d, best = &p;
            }
            a.x = (*best)[0], a.y = (*best)[1];
            a.z = std::clamp((*best)[2] + kMargin, -40.0f, 900.0f);
            a.name = districtName(a.cx, a.cy);
            out.areas.push_back(std::move(a));
        }
        return out;
    }

    namespace
    {
        // ---- the cache of every enabled mod's areas, rebuilt when the mods layer scans again ----
        struct Cache
        {
            uint64_t gen = 0;
            bool have = false;
            std::vector<ModAreas> mods;
            std::map<std::string, std::string> titles; // folder name -> display name (mod.ini name=) of every enabled mod
            std::vector<const Area *> flat; // points into `mods`; the numbers the control command and the pages use
        };
        std::mutex g_cacheMutex;
        std::shared_ptr<const Cache> g_cache;

        std::shared_ptr<const Cache> cache()
        {
            std::lock_guard<std::mutex> lock(g_cacheMutex);
            auto *md = mods::current();
            const uint64_t gen = md ? md->generation() : 0;
            if (g_cache && g_cache->have && g_cache->gen == gen)
                return g_cache;
            auto c = std::make_shared<Cache>();
            c->gen = gen;
            c->have = true;
            if (md)
            {
                std::set<std::string> on;
                for (const auto &e : md->enabledMods())
                    on.insert(e.name);
                std::map<std::string, size_t> binary;
                std::map<std::string, std::string> &titles = c->titles;
                for (const auto &r : md->reports())
                    if (r.enabled && !r.title.empty())
                        titles[r.name] = r.title;
                for (const auto &r : md->reports())
                    if (r.enabled)
                        for (const auto &f : r.entries)
                            if (f.ext == ".ipl" && f.status == mods::ModDisc::FileStatus::Skipped && f.detail.rfind("binary IPL", 0) == 0)
                                ++binary[r.name];
                std::map<std::string, size_t> bin = binary;
                const auto placed = md->placements();
                std::set<std::string> names;
                for (const auto &[n, p] : placed)
                    if (on.count(n))
                        names.insert(n);
                for (const auto &[n, b] : bin)
                    if (on.count(n))
                        names.insert(n);
                for (const std::string &n : names) // std::set: sorted by mod name
                {
                    ModAreas m;
                    size_t interior = 0, leftOut = 0;
                    if (auto it = placed.find(n); it != placed.end())
                    {
                        m = computeAreas(n, it->second.pts);
                        interior = it->second.interior, leftOut = it->second.leftOut;
                    }
                    m.mod = n;
                    m.title = titles.count(n) ? titles[n] : n;
                    m.interior = interior;
                    m.leftOut = leftOut;
                    m.binaryFiles = bin.count(n) ? bin[n] : 0;
                    c->mods.push_back(std::move(m));
                }
            }
            for (const ModAreas &m : c->mods)
                for (const Area &a : m.areas)
                    c->flat.push_back(&a);
            g_cache = c;
            return g_cache;
        }

        // ---- spawn log ----
        std::mutex g_spawnMutex;
        std::deque<Spawn> g_spawns; // oldest first
        unsigned g_spawnSeq = 0;
        const std::chrono::steady_clock::time_point g_t0 = std::chrono::steady_clock::now();

        // ---- the map marker ----
        int g_ourBlip = -1;

        Row action(std::string label, std::function<void()> f, std::string value = "", std::string help = "")
        {
            Row r;
            r.label = std::move(label);
            r.value = std::move(value);
            r.enter = std::move(f);
            r.help = std::move(help);
            return r;
        }
        Row info(std::string label, std::string value, std::string help = "")
        {
            Row r;
            r.kind = Row::Info;
            r.label = std::move(label);
            r.value = std::move(value);
            r.help = std::move(help);
            return r;
        }
        Row sub(std::string label, int page, int arg, std::string value, std::string help = "")
        {
            Row r;
            r.kind = Row::Sub;
            r.longName = true; // a name from a mod's files: cut with "..." on purpose, the description starts with the whole name
            r.help = label.substr(label.find_first_not_of(' ') == std::string::npos ? 0 : label.find_first_not_of(' ')) + (help.empty() ? "" : "\n\n" + help);
            r.label = std::move(label);
            r.value = std::move(value);
            r.page = page;
            r.arg = arg;
            return r;
        }

        void gotoXyz(float x, float y, float z, const std::string &label, const Reply &reply = nullptr)
        {
            if (!g_hooks.teleport)
                return reply ? reply("error trainer teleport not available") : void();
            g_hooks.teleport(x, y, z, 0, label, reply);
        }
        void markXyz(float x, float y, float z, const std::string &label, const Reply &reply = nullptr)
        {
            setWaypoint(x, y, z, [label, reply](const std::string &m) {
                if (g_hooks.toast)
                    g_hooks.toast(m.rfind("ok", 0) == 0 ? "Map waypoint set: " + label : "Map waypoint: " + m);
                if (reply)
                    reply(m);
            });
        }

        const Spawn *findSpawn(const std::vector<Spawn> &v, unsigned seq)
        {
            for (const Spawn &s : v)
                if (s.seq == seq)
                    return &s;
            return nullptr;
        }
        std::string areaLabel(const Area &a) { return a.mod + ": " + a.name; }
        std::string spawnLabel(const Spawn &s) { return fmt<320>("%s %s", s.kind == 'c' ? "ped" : s.kind == 'v' ? "vehicle" : "object", modelName(s.kind, s.model).c_str()); }
        std::string ago(double t)
        {
            const double now = std::chrono::duration<double>(std::chrono::steady_clock::now() - g_t0).count();
            const int d = std::max(0, static_cast<int>(now - t));
            return d < 90 ? fmt<320>("%ds ago", d) : fmt<320>("%dm ago", d / 60);
        }

        // ---- [sa] groups: one per mod, in a fixed order ----
        struct Group
        {
            std::string mod, title;
            const ModAreas *areas = nullptr; // null: a mod with spawns only
            int flatStart = 0;               // number of the group's first area in the flat list (areaRow / `modplaces goto`)
            std::vector<Spawn> spawns;       // sorted by script, kind, model, position, then sequence
        };
        std::string modOfWho(const std::string &who)
        {
            if (who.rfind("lua/", 0) == 0)
                return who.substr(4);
            return who.substr(0, who.find('/'));
        }
        std::vector<Group> makeGroups(const Cache &c)
        {
            std::map<std::string, Group> byMod;
            int flat = 0;
            for (const ModAreas &m : c.mods)
            {
                Group &g = byMod[m.mod];
                g.mod = m.mod, g.title = m.title.empty() ? m.mod : m.title, g.areas = &m, g.flatStart = flat;
                flat += static_cast<int>(m.areas.size());
            }
            for (const Spawn &s : spawns())
            {
                const std::string mod = modOfWho(s.who);
                Group &g = byMod[mod];
                if (g.mod.empty())
                {
                    const auto t = c.titles.find(mod);
                    g.mod = mod, g.title = t != c.titles.end() ? t->second : mod;
                }
                g.spawns.push_back(s);
            }
            std::vector<Group> out;
            for (auto &kv : byMod)
            {
                std::stable_sort(kv.second.spawns.begin(), kv.second.spawns.end(), [](const Spawn &a, const Spawn &b) {
                    return std::tie(a.who, a.kind, a.model, a.x, a.y, a.z, a.seq) < std::tie(b.who, b.kind, b.model, b.x, b.y, b.z, b.seq);
                });
                out.push_back(std::move(kv.second));
            }
            std::stable_sort(out.begin(), out.end(), [](const Group &a, const Group &b) {
                const std::string la = sa_util::lower(a.title), lb = sa_util::lower(b.title);
                return la != lb ? la < lb : a.mod < b.mod; // display name (case-insensitive), then folder name
            });
            return out;
        }
        Row modHeader(const ModAreas &m)
        {
            std::string v = fmt<320>("%zu placed", m.placed);
            if (m.leftOut)
                v += fmt<320>(", %zu left out", m.leftOut);
            if (m.interior)
                v += fmt<320>(", %zu indoors", m.interior);
            if (m.binaryFiles)
                v += fmt<320>(", %zu binary IPL left out", m.binaryFiles);
            const std::string name = m.title.empty() ? m.mod : m.title;
            Row r = info(name, "", name + "\n" + v + "\n\nPlacements are the text IPL lines the game could use. Left out: models the game has no slot for and binary IPL files (no model names).");
            r.longName = true; // the mod's own title: cut with "..." on purpose, the second line says what it placed
            r.sub = v;
            return r;
        }
        Row areaRow(const Area &a, int flatIndex)
        {
            return sub("  " + a.name, trainer::world::kModPlace, flatIndex, fmt<320>("%d, ~%.0f m", a.count, a.extent),
                       "An area of this mod's placements: Enter opens Teleport and Set map waypoint.");
        }
    }

    std::string modelName(char kind, int model)
    {
        if (kind == 'c' || kind == 'v')
            for (const auto &it : kind == 'c' ? trainer::lists::peds() : trainer::lists::vehicles())
                if (it.id == model)
                    return fmt<320>("%s (%d)", it.name, model);
        return fmt<320>("%d", model);
    }

    void recordSpawn(const std::string &who, char kind, int model, float x, float y, float z)
    {
        if (g_off || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
            return;
        const double now = std::chrono::duration<double>(std::chrono::steady_clock::now() - g_t0).count();
        std::lock_guard<std::mutex> lock(g_spawnMutex);
        const size_t n = g_spawns.size();
        for (size_t k = 0; k < std::min<size_t>(n, 40); ++k) // the latest 40 are compared
        {
            const size_t i = n - 1 - k;
            const Spawn &o = g_spawns[i];
            if (o.who == who && o.kind == kind && o.model == model && std::fabs(o.x - x) < kSpawnNear && std::fabs(o.y - y) < kSpawnNear)
            {
                Spawn s = o;
                ++s.times;
                s.t = now;
                s.x = x, s.y = y, s.z = z;
                s.seq = ++g_spawnSeq; // counts as the newest
                g_spawns.erase(g_spawns.begin() + static_cast<std::ptrdiff_t>(i));
                g_spawns.push_back(std::move(s));
                return;
            }
        }
        Spawn s;
        s.seq = ++g_spawnSeq;
        s.who = who, s.kind = kind, s.model = model, s.x = x, s.y = y, s.z = z, s.t = now;
        g_spawns.push_back(std::move(s));
        while (g_spawns.size() > kSpawnCap)
            g_spawns.pop_front();
    }

    std::vector<Spawn> spawns()
    {
        std::lock_guard<std::mutex> lock(g_spawnMutex);
        return std::vector<Spawn>(g_spawns.rbegin(), g_spawns.rend());
    }

    void setWaypoint(float x, float y, float z, Reply reply)
    {
        // ADD_SPRITE_BLIP_FOR_COORD (02A7) with the waypoint's radar sprite (41): the pause menu map and the radar show it, and the
        // trainer's "Teleport to the map marker" finds it like the one set on the map (a marker set there with Circle is separate)
        const int old = g_ourBlip;
        g_ourBlip = -1;
        if (old >= 0)
            script::call(0x0164, {script::Arg::integer(old)}, [](const script::Result &) {});
        const bool queued = script::call(0x02A7, {script::Arg::real(x), script::Arg::real(y), script::Arg::real(z), script::Arg::integer(41), script::Arg::out()},
                                         [reply](const script::Result &r) {
                                             if (r.ok && !r.out.empty())
                                             {
                                                 g_ourBlip = r.out[0].asInt();
                                                 if (reply)
                                                     reply("ok waypoint set");
                                             }
                                             else if (reply)
                                                 reply("error waypoint: " + (r.error.empty() ? std::string("no answer") : r.error));
                                         });
        if (!queued && reply)
            reply("error waypoint: the game thread is not available");
    }

    const char *pageTitle(int page)
    {
        return page == kArea ? "Mod place" : page == kSpawn ? "Script spawn" : page == kGroup ? "Mod" : "Mod places";
    }

    size_t summaryCount()
    {
        const auto c = cache();
        return g_flat ? c->flat.size() + spawns().size() : makeGroups(*c).size(); // grouped: the number of mods listed
    }

    void buildPage(int page, int arg, std::vector<Row> &rows)
    {
        const auto c = cache();
        if (page == kArea)
        {
            if (arg < 0 || arg >= static_cast<int>(c->flat.size()))
            {
                rows.push_back(info("This place is gone (the mods were reloaded)", ""));
                return;
            }
            const Area a = *c->flat[static_cast<size_t>(arg)];
            // names from the mod's files: on the second line (cut with "..." on purpose, the whole name is in the description)
            rows.push_back(info("Mod", "", a.mod));
            rows.back().sub = a.mod;
            rows.push_back(info("Where", "", a.name));
            rows.back().sub = a.name;
            rows.push_back(info("Placements", fmt<320>("%d, about %.0f m wide", a.count, a.extent)));
            rows.push_back(info("Coordinates", fmt<320>("%.0f, %.0f, %.0f", a.x, a.y, a.z)));
            rows.push_back(action("Teleport here", [a] { gotoXyz(a.x, a.y, a.z, areaLabel(a)); }, "",
                                  "Go to one of the mod's placements in this area. The ground below is found before you are let go."));
            rows.push_back(action("Set map waypoint", [a] { markXyz(a.x, a.y, a.z, areaLabel(a)); }, "",
                                  "Put a waypoint on the pause menu map here (the Teleport page's map marker row then goes there too)."));
            return;
        }
        if (page == kSpawn)
        {
            const auto v = spawns();
            const Spawn *s = findSpawn(v, static_cast<unsigned>(arg));
            if (!s)
            {
                rows.push_back(info("This entry is gone (a newer one replaced it)", ""));
                return;
            }
            const Spawn sp = *s;
            const float z = sp.z < -50.0f ? 20.0f : sp.z + 2.0f; // -100: the script asked for the ground
            rows.push_back(info("Script", sp.who));
            rows.push_back(info("Created", spawnLabel(sp), sp.times > 1 ? fmt<320>("%d times, latest %s", sp.times, ago(sp.t).c_str()) : ago(sp.t)));
            rows.push_back(info("Coordinates", fmt<320>("%.0f, %.0f, %.0f", sp.x, sp.y, sp.z)));
            rows.push_back(action("Teleport here", [sp, z] { gotoXyz(sp.x, sp.y, z, sp.who); }, "", "Go to where the script created it (it may have moved since)."));
            rows.push_back(action("Set map waypoint", [sp, z] { markXyz(sp.x, sp.y, z, sp.who); }, ""));
            return;
        }
        if (g_flat)
        {
            int flatIndex = 0;
            if (c->mods.empty())
                rows.push_back(info("No enabled map mod places anything", "",
                                    "Map mods (text IPL files) that are switched on in the Mods tab are listed here with the areas they build in."));
            for (const ModAreas &m : c->mods)
            {
                rows.push_back(modHeader(m));
                for (const Area &a : m.areas)
                    rows.push_back(areaRow(a, flatIndex++));
                if (m.moreSpots)
                    rows.push_back(info("  and more", fmt<320>("%zu smaller spots, %zu placements", m.moreSpots, m.morePlacements)));
            }
            const auto sp = spawns();
            rows.push_back(info("Spawned by scripts (seen this session)", fmt<320>("%zu", sp.size()),
                                "Peds, vehicles and objects that CLEO and Lua mod scripts created. Things made by the game's own main script are not listed."));
            if (sp.empty())
                rows.push_back(info("  nothing yet", ""));
            for (const Spawn &s : sp)
                rows.push_back(sub("  " + spawnLabel(s), trainer::world::kModSpawn, static_cast<int>(s.seq), s.who + (s.times > 1 ? fmt<320>(" x%d", s.times) : std::string())));
            return;
        }
        const std::vector<Group> groups = makeGroups(*c);
        if (page == kGroup)
        {
            if (arg < 0 || arg >= static_cast<int>(groups.size()))
            {
                rows.push_back(info("This group is gone (the mods were reloaded)", ""));
                return;
            }
            const Group &g = groups[static_cast<size_t>(arg)];
            if (g.areas)
            {
                rows.push_back(modHeader(*g.areas));
                int flatIndex = g.flatStart;
                for (const Area &a : g.areas->areas)
                    rows.push_back(areaRow(a, flatIndex++));
                if (g.areas->moreSpots)
                    rows.push_back(info("  and more", fmt<320>("%zu smaller spots, %zu placements", g.areas->moreSpots, g.areas->morePlacements)));
            }
            else
                {
                rows.push_back(info(g.title, "", g.title + "\n\nThis mod has no text IPL placements; only its scripts' spawns are listed."));
                rows.back().longName = true;
                rows.back().sub = "no map placements";
            }
            rows.push_back(info("Spawned by scripts (seen this session)", fmt<320>("%zu", g.spawns.size()),
                                "Peds, vehicles and objects that this mod's CLEO and Lua scripts created. Things made by the game's own main script are not listed."));
            if (g.spawns.empty())
                rows.push_back(info("  nothing yet", ""));
            for (const Spawn &s : g.spawns)
                rows.push_back(sub("  " + spawnLabel(s), trainer::world::kModSpawn, static_cast<int>(s.seq),
                                   s.who + (s.times > 1 ? fmt<320>(" x%d", s.times) : std::string())));
            return;
        }
        // the list: one row per mod (a group)
        if (groups.empty())
            rows.push_back(info("No enabled mod places or spawns anything", "",
                                "Map mods (text IPL files) switched on in the Mods tab are listed here with the areas they build in, and mods whose scripts create peds, vehicles or objects with what they spawned. One row per mod; Enter opens it."));
        for (size_t i = 0; i < groups.size(); ++i)
        {
            const Group &g = groups[i];
            std::string v;
            const size_t na = g.areas ? g.areas->areas.size() : 0;
            if (na)
                v = fmt<320>("%zu area%s", na, na == 1 ? "" : "s");
            if (!g.spawns.empty())
                v += (v.empty() ? "" : ", ") + fmt<320>("%zu spawn%s", g.spawns.size(), g.spawns.size() == 1 ? "" : "s");
            if (v.empty())
                v = "nothing yet";
            rows.push_back(sub(g.title, trainer::world::kModGroup, static_cast<int>(i), v, "This mod's places: Enter opens its map areas and what its scripts spawned."));
        }
    }

    void install(Hooks hooks)
    {
        if (g_off)
            return;
        g_hooks = std::move(hooks);
        ps2control::addCommand("modplaces", [](const std::string &args, ps2control::Reply reply) {
            std::string verb, rest;
            sa_util::splitVerb(args, verb, rest);
            const int n = std::atoi(rest.c_str());
            const auto c = cache();
            if (verb == "list")
            {
                std::string out = fmt<320>("ok areas=%zu", c->flat.size());
                size_t i = 0;
                for (const ModAreas &m : c->mods)
                {
                    out += fmt<320>(" ;; mod=%s placed=%zu interior=%zu leftout=%zu binary=%zu more=%zu/%zu", m.mod.c_str(), m.placed, m.interior, m.leftOut,
                               m.binaryFiles, m.moreSpots, m.morePlacements);
                    for (const Area &a : m.areas)
                        out += fmt<320>(" ;; %zu %s | %s | %.1f %.1f %.1f | n=%d | extent=%.0f | centre=%.1f %.1f", ++i, a.mod.c_str(), a.name.c_str(), a.x, a.y, a.z, a.count, a.extent, a.cx, a.cy);
                }
                return reply(out);
            }
            if (verb == "groups") // the grouped page's order: group, its areas, its spawns (no sequence numbers or times: comparable across boots)
            {
                const auto gs = makeGroups(*c);
                std::string out = fmt<320>("ok groups=%zu", gs.size());
                int gi = 0;
                for (const Group &g : gs)
                {
                    out += fmt<320>(" ;; group %d %s | mod=%s | areas=%zu | spawns=%zu", ++gi, g.title.c_str(), g.mod.c_str(), g.areas ? g.areas->areas.size() : 0, g.spawns.size());
                    int ai = g.flatStart;
                    if (g.areas)
                        for (const Area &a : g.areas->areas)
                            out += fmt<320>(" ;; area %d %s | %.1f %.1f %.1f", ++ai, a.name.c_str(), a.x, a.y, a.z);
                    for (const Spawn &s : g.spawns)
                        out += fmt<320>(" ;; spawn %s | %s %s | %.1f %.1f %.1f", s.who.c_str(), s.kind == 'c' ? "ped" : s.kind == 'v' ? "vehicle" : "object",
                                   modelName(s.kind, s.model).c_str(), s.x, s.y, s.z);
                }
                return reply(out);
            }
            if (verb == "goto" || verb == "mark")
            {
                if (n < 1 || n > static_cast<int>(c->flat.size()))
                    return reply(fmt<320>("error no area %d (1..%zu)", n, c->flat.size()));
                const Area a = *c->flat[static_cast<size_t>(n - 1)];
                if (verb == "goto")
                    return gotoXyz(a.x, a.y, a.z, areaLabel(a), reply);
                return markXyz(a.x, a.y, a.z, areaLabel(a), reply);
            }
            if (verb == "spawns")
            {
                const auto v = spawns();
                std::string out = fmt<320>("ok spawns=%zu", v.size());
                size_t i = 0;
                for (const Spawn &s : v)
                    out += fmt<320>(" ;; %zu %s | %s %s | %.1f %.1f %.1f | x%d", ++i, s.who.c_str(), s.kind == 'c' ? "ped" : s.kind == 'v' ? "vehicle" : "object",
                               modelName(s.kind, s.model).c_str(), s.x, s.y, s.z, s.times);
                return reply(out);
            }
            if (verb == "gospawn" || verb == "markspawn")
            {
                const auto v = spawns();
                if (n < 1 || n > static_cast<int>(v.size()))
                    return reply(fmt<320>("error no spawn %d (1..%zu)", n, v.size()));
                const Spawn &s = v[static_cast<size_t>(n - 1)];
                const float z = s.z < -50.0f ? 20.0f : s.z + 2.0f;
                if (verb == "gospawn")
                    return gotoXyz(s.x, s.y, z, s.who, reply);
                return markXyz(s.x, s.y, z, s.who, reply);
            }
            reply("error usage: modplaces list | groups | goto N | mark N | spawns | gospawn N | markspawn N");
        });
    }
}
