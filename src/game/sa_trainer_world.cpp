// [sa] See sa_trainer_world.h.
#include "game/sa_trainer_world.h"
#include "util/vec3.h" // sa_util::dist3 / dist3Sq
#include "util/strfmt.h" // sa_str::fmt
#include "util/str.h" // sa_util::trimEnds
#include "game/sa_addr.h" // game addresses (SLUS_209.46)
#include "game/sa_guest.h" // guest RAM view: inRam / rd32 / rd8 / rd16s / rdf / wr32 / wrf of the live RAM
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "game/sa_modplaces.h"
#include "game/sa_wardrobe.h"
#include "game/sa_script.h"
#include "game/sa_trainer.h"
#include "ui/gametext.h"
#include "game/sa_trainer_lists.h"
#include "game/sa_trainer_places.h"
#include "ps2_runtime.h"
#include "settings/settings.h"
#include "util/settings_rows.h" // settings::Rows

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>

namespace gt = ui::gametext;

namespace gtasa::trainer::world
{
    namespace
    {
        using Reply = std::function<void(const std::string &)>;

        // ---- guest RAM (read on any thread, written only on the game thread) ----
        // the live RAM (guestRam()) through src/game/sa_guest.h: the same bound, alignment and null rules as the old copies
        using sa_guest::inRam;
        using sa_guest::rd16s;
        using sa_guest::rdf;
        using sa_guest::wr32;
        using sa_guest::wrf;
        uint32_t rdu(uint32_t a) { return sa_guest::rd32(a); }
        uint32_t rd8(uint32_t a) { return static_cast<uint32_t>(sa_guest::rd8(a)); } // unsigned, as before (printed with %u)
        using sa_str::fmt; // printf into a std::string (util/strfmt.h); fmt<320>: this file's old buffer, longer text is cut as before

        // ---- the game's state (SLUS_209.46 v1.03; see sa_trainer.cpp for the player / ped fields) ----
        constexpr uint32_t kPedSize = 0x810u, kVehSize = 0xA80u, kObjSize = 0x19Cu;
        constexpr uint32_t kPedFlags = 0x4A4u, kPedHealth = 0x580u, kPedVehicle = 0x5CCu, kPedHeading = 0x558u, kPedWeapons = 0x5E0u,
                           kPedActiveSlot = 0x758u, kPedLockTarget = 0x75Cu; // lock-on target: the CEntity the player aims at (0 = free aim)
        constexpr uint32_t kWeaponStride = 0x1Cu, kWeaponClip = 0x08u, kWeaponAmmo = 0x0Cu;
        // [sa] CWeather::WeatherTypeInList (u32, 0x66BD34): the forecast position; the weather cycle steps it. With the clock frozen
        // by the trainer (hours / minutes rewritten every frame) it stepped about once a second instead of once per game hour, so the
        // weather (and with it ambient / sky / fog) changed every second: the whole frame's brightness flipped (SA_TRAINER_FREEZE_WEATHER=0: as before)
        const bool g_freezeKeepsWeather = sa_env::defaultOn("SA_TRAINER_FREEZE_WEATHER");
        std::atomic<bool> g_clockFrozen{false};
        std::atomic<uint32_t> g_forecastHeld{0xFFFFFFFFu}, g_forecastRewrites{0};

        Hooks g_hooks;
        bool g_installed = false;
        const bool g_off = sa_env::off("SA_TRAINER_WORLD");

        void toast(const std::string &t)
        {
            if (g_hooks.toast)
                g_hooks.toast(t);
        }

        uint32_t playerPed()
        {
            const uint32_t ped = rdu(addr::kPlayersPed);
            return inRam(ped, kPedSize) ? ped : 0u;
        }
        uint32_t pedVehicle(uint32_t ped)
        {
            if (!(rdu(ped + kPedFlags) & 0x100u))
                return 0;
            const uint32_t v = rdu(ped + kPedVehicle);
            return inRam(v, kVehSize) ? v : 0u;
        }
        bool entityPos(uint32_t ent, float p[3])
        {
            const uint32_t m = rdu(ent + 0x14);
            const uint32_t a = inRam(m, 0x40) ? m + 0x30u : ent + 4u;
            for (int i = 0; i < 3; ++i)
                p[i] = rdf(a + 4u * i);
            return std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]);
        }
        float headingOf(uint32_t ent)
        {
            const uint32_t m = rdu(ent + 0x14);
            return inRam(m, 0x40) ? std::atan2(-rdf(m + 0x10), rdf(m + 0x14)) : 0.0f;
        }

        // ---- pools ----
        struct Pool
        {
            uint32_t objs = 0, flags = 0, size = 0, item = 0;
            bool ok = false;
            bool live(uint32_t i) const { return !(rd8(flags + i) & 0x80u); }
            uint32_t at(uint32_t i) const { return objs + i * item; }
            // script handle of an entity of this pool: slot << 8 | the slot's flags byte; 0 when not in the pool
            int32_t handle(uint32_t ent) const
            {
                if (!ok || ent < objs || (ent - objs) % item)
                    return 0;
                const uint32_t i = (ent - objs) / item;
                return i < size && live(i) ? static_cast<int32_t>(i << 8 | rd8(flags + i)) : 0;
            }
        };
        Pool pool(uint32_t ptr, uint32_t item)
        {
            Pool p;
            const uint32_t pl = rdu(ptr);
            if (!inRam(pl, 0x14))
                return p;
            p.objs = rdu(pl);
            p.flags = rdu(pl + 4);
            p.size = rdu(pl + 8);
            p.item = item;
            p.ok = inRam(p.objs, item) && inRam(p.flags, 1) && p.size > 0 && p.size < 0x10000u;
            return p;
        }
        bool handleLive(uint32_t ptr, uint32_t item, int32_t h)
        {
            const Pool p = pool(ptr, item);
            const uint32_t i = static_cast<uint32_t>(h) >> 8;
            return p.ok && h > 0 && i < p.size && p.live(i) && rd8(p.flags + i) == (static_cast<uint32_t>(h) & 0xFFu);
        }

        struct Counts
        {
            int peds = 0, vehicles = 0, objects = 0;
        };
        // entities of each pool within `radius` of `c` (the player and the player's vehicle not counted)
        Counts countNear(const float c[3], float radius)
        {
            Counts n;
            const uint32_t me = playerPed(), myVeh = me ? pedVehicle(me) : 0u;
            auto scan = [&](uint32_t ptr, uint32_t item, int &out, uint32_t skipA, uint32_t skipB) {
                const Pool p = pool(ptr, item);
                if (!p.ok)
                    return;
                for (uint32_t i = 0; i < p.size; ++i)
                {
                    if (!p.live(i))
                        continue;
                    const uint32_t e = p.at(i);
                    float q[3];
                    if (e == skipA || e == skipB || !entityPos(e, q))
                        continue;
                    const float dx = q[0] - c[0], dy = q[1] - c[1], dz = q[2] - c[2];
                    if (dx * dx + dy * dy + dz * dz <= radius * radius)
                        ++out;
                }
            };
            scan(addr::kPedPoolPtr, kPedSize, n.peds, me, 0);
            scan(addr::kVehPoolPtr, kVehSize, n.vehicles, myVeh, 0);
            scan(addr::kObjPoolPtr, kObjSize, n.objects, 0, 0);
            return n;
        }

        const char *pedName(uint32_t ped)
        {
            const int model = rd16s(ped + 0x22);
            for (const lists::Item &it : lists::peds())
                if (it.id == model)
                    return it.name;
            return "ped";
        }

        // ---- SCM command chains (each command runs on the game thread, the next is queued from the previous one's answer) ----
        struct Cmd
        {
            uint16_t op;
            std::vector<script::Arg> args;
        };
        using Arg = script::Arg;
        void runCmds(std::shared_ptr<std::vector<Cmd>> cmds, size_t i, Reply fin)
        {
            if (i == 0 && trainer::forbidden())
                return fin("error the host has switched the trainer off");
            if (i >= cmds->size())
                return fin("ok");
            const uint16_t op = (*cmds)[i].op;
            const bool queued = script::call(op, (*cmds)[i].args, [cmds, i, fin, op](const script::Result &r) {
                if (!r.ok)
                    return fin(fmt<320>("error %04X: %s", op, r.error.c_str()));
                if (!r.warning.empty())
                    return fin(fmt<320>("error %04X: %s", op, r.warning.c_str()));
                runCmds(cmds, i + 1, fin);
            });
            if (!queued)
                fin("error trainer queue full");
        }

        // ======================================================================================================================
        // Saved places (saved_places.ini next to sa.ini; SA_TRAINER_PLACES=path uses another file). Plain text, safe to edit.
        // ======================================================================================================================
        struct Saved
        {
            std::string name;
            float x = 0, y = 0, z = 0, heading = 0;
            int interior = 0;
        };
        std::mutex g_savedMutex;
        std::vector<Saved> g_saved;
        bool g_savedLoaded = false;

        std::string placesPath() { return iniFolderFile("SA_TRAINER_PLACES", "saved_places.ini"); }
        // a saved_places.ini line or part of one: '\r', '\n', ' ', '\t' off its end, ' ', '\t' off its start (util/str.h)
        std::string trimLine(const std::string &s) { return sa_util::trimEnds(s, "\r\n \t", " \t"); }
        void loadSavedLocked()
        {
            if (g_savedLoaded)
                return;
            g_savedLoaded = true;
            std::ifstream in(placesPath());
            std::string line;
            Saved cur;
            bool have = false;
            auto flush = [&] {
                if (have && std::isfinite(cur.x) && std::isfinite(cur.y) && std::isfinite(cur.z))
                {
                    if (cur.name.empty())
                        cur.name = fmt<320>("Place %zu", g_saved.size() + 1);
                    g_saved.push_back(cur);
                }
                cur = Saved{};
                have = false;
            };
            while (std::getline(in, line))
            {
                line = trimLine(line);
                if (line.empty() || line[0] == ';' || line[0] == '#')
                    continue;
                if (line == "[place]")
                {
                    flush();
                    continue;
                }
                const size_t eq = line.find('=');
                if (eq == std::string::npos)
                    continue;
                const std::string k = trimLine(line.substr(0, eq)), v = trimLine(line.substr(eq + 1));
                if (k == "name")
                    cur.name = v.substr(0, 64);
                else if (k == "pos")
                    have = std::sscanf(v.c_str(), "%f %f %f", &cur.x, &cur.y, &cur.z) == 3;
                else if (k == "heading")
                    cur.heading = static_cast<float>(std::atof(v.c_str()));
                else if (k == "interior")
                    cur.interior = std::clamp(std::atoi(v.c_str()), 0, 255);
            }
            flush();
        }
        bool saveSavedLocked()
        {
            const std::string path = placesPath(), tmp = path + ".tmp";
            {
                std::ofstream out(tmp, std::ios::trunc);
                if (!out)
                    return false;
                out << "; Field Kit (F5) > Teleport > Saved places. One [place] per entry: name, pos = x y z, heading (degrees), interior\n"
                       "; (0 = outside). Safe to edit (rename an entry here) or delete.\n";
                for (const Saved &s : g_saved)
                    out << "\n[place]\nname=" << s.name << "\n" << fmt<320>("pos=%.2f %.2f %.2f\nheading=%.0f\ninterior=%d\n", s.x, s.y, s.z, s.heading, s.interior);
            }
            std::error_code ec;
            std::filesystem::rename(tmp, path, ec);
            return !ec;
        }
        std::vector<Saved> savedCopy()
        {
            std::lock_guard<std::mutex> lock(g_savedMutex);
            loadSavedLocked();
            return g_saved;
        }

        // "near <closest built-in place>" for a position outside, "Interior N" inside
        std::string autoName(const float p[3], int interior, size_t index)
        {
            const places::Place *best = nullptr;
            float bestD = 1e30f;
            for (const places::Place &pl : places::all())
            {
                if (pl.interior != interior)
                    continue;
                const float dx = pl.x - p[0], dy = pl.y - p[1], d = dx * dx + dy * dy;
                if (d < bestD)
                    bestD = d, best = &pl;
            }
            if (best && std::sqrt(bestD) < (interior ? 60.0f : 500.0f))
                return fmt<320>("#%zu near %s", index, best->name);
            return interior ? fmt<320>("#%zu interior %d", index, interior) : fmt<320>("#%zu at %.0f, %.0f", index, p[0], p[1]);
        }

        // where the player is now (the vehicle's position when driving)
        bool here(Saved &s)
        {
            const uint32_t ped = playerPed();
            if (!ped)
                return false;
            const uint32_t veh = pedVehicle(ped);
            float p[3];
            if (!entityPos(veh ? veh : ped, p))
                return false;
            s.x = p[0], s.y = p[1], s.z = p[2];
            s.heading = headingOf(veh ? veh : ped) * 57.29578f;
            s.interior = static_cast<int>(rdu(addr::kCurrArea) & 0xFFu);
            return true;
        }

        std::string savePlace(std::string name, int replace = -1)
        {
            Saved s;
            if (!here(s))
                return "error no player ped (loading?)";
            std::lock_guard<std::mutex> lock(g_savedMutex);
            loadSavedLocked();
            const float p[3] = {s.x, s.y, s.z};
            if (replace >= 0 && replace < static_cast<int>(g_saved.size()))
            {
                s.name = g_saved[static_cast<size_t>(replace)].name;
                g_saved[static_cast<size_t>(replace)] = s;
            }
            else
            {
                s.name = name.empty() ? autoName(p, s.interior, g_saved.size() + 1) : name.substr(0, 64);
                g_saved.push_back(s);
            }
            const bool ok = saveSavedLocked();
            toast(ok ? gt::tagged("Saved: {0}", {s.name}) : std::string(TR_NOOP("Saving the place failed (file not writable)")));
            return ok ? fmt<320>("ok %zu %s", g_saved.size(), s.name.c_str()) : std::string("error cannot write ") + placesPath();
        }
        std::string deletePlace(int idx)
        {
            std::lock_guard<std::mutex> lock(g_savedMutex);
            loadSavedLocked();
            if (idx < 0 || idx >= static_cast<int>(g_saved.size()))
                return "error no such saved place";
            const std::string n = g_saved[static_cast<size_t>(idx)].name;
            g_saved.erase(g_saved.begin() + idx);
            saveSavedLocked();
            toast(gt::tagged("Deleted: {0}", {n}));
            return fmt<320>("ok %zu left", g_saved.size());
        }
        void goPlace(int idx, Reply reply)
        {
            const std::vector<Saved> all = savedCopy();
            if (idx < 0 || idx >= static_cast<int>(all.size()))
            {
                if (reply)
                    reply("error no such saved place");
                return;
            }
            const Saved s = all[static_cast<size_t>(idx)];
            if (!g_hooks.teleport)
                return;
            g_hooks.teleport(s.x, s.y, s.z, s.interior, s.name, reply);
            // then the heading (on foot): the ped's current / wanted heading and its matrix, as the no-clip does
            const float h = s.heading / 57.29578f;
            postGuest([h](uint32_t, uint32_t, int) {
                GuestStep gs;
                const uint32_t ped = playerPed();
                if (!ped || pedVehicle(ped))
                    return gs;
                const uint32_t m = rdu(ped + 0x14);
                if (!inRam(m, 0x40))
                    return gs;
                const float fx = -std::sin(h), fy = std::cos(h);
                const float rows[2][3] = {{fy, -fx, 0.0f}, {fx, fy, 0.0f}};
                for (int r = 0; r < 2; ++r)
                    for (int c = 0; c < 3; ++c)
                        wrf(m + 0x10u * r + 4u * c, rows[r][c]);
                wrf(ped + kPedHeading, h);
                wrf(ped + kPedHeading + 4u, h);
                return gs;
            }, true); // [sa] a trainer world action: the achievements session lock
        }

        // ======================================================================================================================
        // Clear area: the game's CLEAR_AREA (0395: x, y, z, radius, flag) around the player
        // ======================================================================================================================
        const int kRadii[] = {5, 10, 25, 50, 100, 250};
        void clearArea(float radius, Reply reply)
        {
            postGuest([radius, reply](uint32_t, uint32_t, int) {
                GuestStep gs;
                const uint32_t ped = playerPed();
                float p[3];
                if (!ped || !entityPos(pedVehicle(ped) ? pedVehicle(ped) : ped, p))
                {
                    toast("Clear area: no player");
                    if (reply)
                        reply("error no player ped (loading?)");
                    return gs;
                }
                const Counts before = countNear(p, radius);
                const float c[3] = {p[0], p[1], p[2]};
                const bool queued = script::call(0x0395, {Arg::real(p[0]), Arg::real(p[1]), Arg::real(p[2]), Arg::real(radius), Arg::integer(1)},
                                                 [radius, reply, before, c](const script::Result &r) {
                                                     if (!r.ok || !r.warning.empty())
                                                     {
                                                         toast("Clear area failed");
                                                         if (reply)
                                                             reply("error " + (r.ok ? r.warning : r.error));
                                                         return;
                                                     }
                                                     const Counts after = countNear(c, radius);
                                                     toast(gt::tagged("Cleared {0} m: {1} peds, {2} vehicles, {3} objects", {fmt<48>("%.0f", radius), fmt<48>("%d", before.peds - after.peds), fmt<48>("%d", before.vehicles - after.vehicles), fmt<48>("%d", before.objects - after.objects)}));
                                                     if (reply)
                                                         reply(fmt<320>("ok r=%.0f peds %d->%d vehicles %d->%d objects %d->%d", radius, before.peds,
                                                                   after.peds, before.vehicles, after.vehicles, before.objects, after.objects));
                                                 });
                if (!queued && reply)
                    reply("error trainer queue full");
                return gs;
            }, true); // [sa] a trainer world action: the achievements session lock
        }

        // ======================================================================================================================
        // Weather lock: holds the chosen weather (forced, old and new type) while on; persisted (trainer.lock_weather, -1 = off)
        // ======================================================================================================================
        std::atomic<bool> g_noFade{false};
        std::atomic<uint32_t> g_fadesHidden{0};
        PS2Runtime::RecompiledFunction g_origFade = nullptr;
        std::atomic<int> g_lockWeather{-1}; // the weather held, -1 = off
        std::atomic<int> g_pickWeather{0};  // the weather the panel row shows (the one a lock would hold)
        std::atomic<bool> g_weatherPending{false};
        std::atomic<uint32_t> g_weatherReforced{0};
        std::atomic<bool> g_clockApplied{false};

        const char *weatherName(int id) { return lists::nameOf(lists::weather(), id, "?"); }
        void setWeatherLock(int id, bool persist)
        {
            g_lockWeather = id;
            if (id >= 0)
                g_pickWeather = id;
            if (persist && settings::value("trainer.lock_weather") != id)
                settings::set("trainer.lock_weather", id);
            toast(id >= 0 ? gt::tagged("Weather locked: {0}", {weatherName(id)}) : std::string(TR_NOOP("Weather lock off")));
        }
        // game thread, once per frame (trainer::addFrameCallback)
        void frameTick()
        {
            static uint32_t frame = 0;
            ++frame;
            // a finished fade-out is not stepped any more (the value stays at 255): cleared here every frame as well
            if (g_noFade.load(std::memory_order_relaxed) && g_origFade && rd8(addr::kFadeValue))
            {
                guestRam()[addr::kFadeValue] = 0;
                g_fadesHidden.fetch_add(1, std::memory_order_relaxed);
            }
            if (!playerPed())
                return;
            if (g_freezeKeepsWeather && g_clockFrozen.load(std::memory_order_relaxed))
            {
                // frozen clock: the forecast stays where it was when the clock was frozen (the weather itself blends on as before)
                const uint32_t cur = rdu(addr::kWeatherInList);
                const uint32_t held = g_forecastHeld.load();
                if (held == 0xFFFFFFFFu)
                    g_forecastHeld = cur;
                else if (cur != held && held < 256u)
                {
                    wr32(addr::kWeatherInList, held);
                    g_forecastRewrites.fetch_add(1, std::memory_order_relaxed);
                }
            }
            if (!g_clockApplied.exchange(true))
            {
                const int t = settings::value("trainer.lock_time");
                if (t >= 0 && g_hooks.setTime)
                    g_hooks.setTime(t / 60, t % 60, true);
            }
            const int w = g_lockWeather.load();
            static uint32_t askedAt = 0;
            // a request can be thrown away unanswered (the list is full, the host switched the trainer off): asked again after 5 s
            if (w >= 0 && frame % 10 == 0 && (!g_weatherPending.load() || frame - askedAt > 300u) && !forbidden() &&
                (rd16s(addr::kForcedWeather) != w || rd16s(addr::kOldWeather) != w || rd16s(addr::kNewWeather) != w))
            {
                g_weatherPending = true;
                askedAt = frame;
                postGuest([w](uint32_t, uint32_t, int stage) {
                    GuestStep gs;
                    if (stage == 0)
                    {
                        gs.done = false;
                        gs.addr = addr::kFnForceWeatherNow;
                        gs.a[0] = static_cast<uint32_t>(w);
                        return gs;
                    }
                    g_weatherReforced.fetch_add(1);
                    g_weatherPending = false;
                    return gs;
                }, true); // [sa] a trainer world action: the achievements session lock
            }
        }

        // ======================================================================================================================
        // People: the pedestrian nearest to the player, or the one the player has locked on to (aim)
        // ======================================================================================================================
        std::atomic<int> g_targetMode{0}; // 0 nearest, 1 aimed at (lock-on)
        int g_pedWeapon = 0;              // index into kGiveWeapons
        struct PedWeapon
        {
            int type, model;
        };
        const PedWeapon kGiveWeapons[] = {{22, 346}, {24, 348}, {25, 349}, {28, 352}, {29, 353}, {30, 355}, {31, 356}, {34, 358}, {35, 359}, {5, 336}, {4, 335}};
        const char *weaponName(int type) { return lists::nameOf(lists::weapons(), type, "?"); }

        // the target ped (0 = none) and its distance; any thread (read only)
        uint32_t findTarget(int mode, float &dist)
        {
            dist = 0;
            const uint32_t me = playerPed();
            float c[3];
            if (!me || !entityPos(me, c))
                return 0;
            const Pool p = pool(addr::kPedPoolPtr, kPedSize);
            if (!p.ok)
                return 0;
            if (mode == 1)
            {
                const uint32_t t = rdu(me + kPedLockTarget);
                float q[3];
                if (t == me || !p.handle(t) || !entityPos(t, q))
                    return 0;
                dist = sa_util::dist3(q, c); // util/vec3.h
                return t;
            }
            uint32_t best = 0;
            float bestD = 60.0f * 60.0f; // within 60 m
            for (uint32_t i = 0; i < p.size; ++i)
            {
                if (!p.live(i))
                    continue;
                const uint32_t e = p.at(i);
                float q[3];
                if (e == me || rdf(e + kPedHealth) <= 0.0f || !entityPos(e, q))
                    continue;
                const float d = sa_util::dist3Sq(q, c);
                if (d < bestD)
                    bestD = d, best = e;
            }
            dist = std::sqrt(bestD);
            return best;
        }

        enum PedAct { PA_Heal, PA_Kill, PA_Remove, PA_Weapon, PA_Friendly, PA_Angry, PA_Follow, PA_Freeze, PA_Unfreeze, PA_Info };
        const char *actName(int a)
        {
            static const char *n[] = {"Healed", "Killed", "Removed", "Armed", "Calmed", "Angered", "Following you", "Frozen", "Unfrozen", "Info"};
            return a >= 0 && a <= PA_Info ? n[a] : "?";
        }
        // runs on the game thread: the target is found there, so its handle is live when the first command runs
        void pedAction(int act, int mode, int weaponIdx, Reply reply)
        {
            postGuest([act, mode, weaponIdx, reply](uint32_t, uint32_t, int) {
                GuestStep gs;
                float dist = 0;
                const uint32_t ped = findTarget(mode, dist);
                const Pool p = pool(addr::kPedPoolPtr, kPedSize);
                const int32_t h = ped ? p.handle(ped) : 0, me = p.handle(playerPed());
                if (!h || !me)
                {
                    toast(mode == 1 ? "People: nobody aimed at (lock on first)" : "People: nobody near");
                    if (reply)
                        reply("error no target ped");
                    return gs;
                }
                const std::string who = fmt<320>("%s (%.0f m)", pedName(ped), dist);
                if (act == PA_Info)
                {
                    if (reply)
                        reply(fmt<320>("ok ped=%08x handle=%d model=%d hp=%.0f dist=%.1f name=%s", ped, h, rd16s(ped + 0x22), rdf(ped + kPedHealth), dist,
                                  pedName(ped)));
                    return gs;
                }
                auto cmds = std::make_shared<std::vector<Cmd>>();
                auto I = [](int v) { return Arg::integer(v); };
                switch (act)
                {
                case PA_Heal: cmds->push_back({0x0223, {I(h), I(100)}}); break;                                  // SET_CHAR_HEALTH
                case PA_Kill: cmds->push_back({0x0321, {I(h)}}); break;                                          // EXPLODE_CHAR_HEAD
                case PA_Remove: cmds->push_back({0x009B, {I(h)}}); break;                                        // DELETE_CHAR
                case PA_Weapon:
                {
                    const PedWeapon &w = kGiveWeapons[std::clamp(weaponIdx, 0, static_cast<int>(std::size(kGiveWeapons)) - 1)];
                    cmds->push_back({0x0247, {I(w.model)}});              // REQUEST_MODEL
                    cmds->push_back({0x038B, {}});                        // LOAD_ALL_MODELS_NOW
                    cmds->push_back({0x01B2, {I(h), I(w.type), I(500)}}); // GIVE_WEAPON_TO_CHAR
                    cmds->push_back({0x01B9, {I(h), I(w.type)}});         // SET_CURRENT_CHAR_WEAPON
                    cmds->push_back({0x0249, {I(w.model)}});              // MARK_MODEL_AS_NO_LONGER_NEEDED: else it stays in memory for good
                    break;
                }
                case PA_Friendly:
                    cmds->push_back({0x0687, {I(h)}});             // CLEAR_CHAR_TASKS
                    cmds->push_back({0x077A, {I(h), I(1), I(0)}}); // SET_CHAR_RELATIONSHIP: like the player (ped type 0)
                    break;
                case PA_Angry:
                    cmds->push_back({0x077A, {I(h), I(4), I(0)}}); // SET_CHAR_RELATIONSHIP: hate the player
                    cmds->push_back({0x05E2, {I(h), I(me)}});      // TASK_KILL_CHAR_ON_FOOT the player
                    break;
                case PA_Freeze: cmds->push_back({0x04D7, {I(h), I(1)}}); break;   // FREEZE_CHAR_POSITION
                case PA_Unfreeze: cmds->push_back({0x04D7, {I(h), I(0)}}); break;
                case PA_Follow: break; // below: needs the player's group first
                }
                auto fin = [reply, who, act](const std::string &m) {
                    toast(m.rfind("ok", 0) == 0 ? fmt<320>("%s: %s", actName(act), who.c_str()) : "People: action failed");
                    if (reply)
                        reply(m.rfind("ok", 0) == 0 ? fmt<320>("ok %s %s", actName(act), who.c_str()) : m);
                };
                if (act == PA_Follow)
                {
                    // GET_PLAYER_GROUP (07AF player 0 -> group), then SET_GROUP_MEMBER (0631 group, char)
                    const bool q = script::call(0x07AF, {I(0), Arg::out()}, [h, fin](const script::Result &r) {
                        if (!r.ok || r.out.empty())
                            return fin("error 07AF: " + r.error);
                        auto c2 = std::make_shared<std::vector<Cmd>>();
                        c2->push_back({0x0631, {Arg::integer(r.out[0].asInt()), Arg::integer(h)}});
                        runCmds(c2, 0, fin);
                    });
                    if (!q)
                        fin("error trainer queue full");
                    return gs;
                }
                runCmds(cmds, 0, fin);
                return gs;
            }, true); // [sa] a trainer world action: the achievements session lock
        }

        // ======================================================================================================================
        // Ammo set: the total ammo of every weapon the player carries (or of the one in hand) set to N
        // ======================================================================================================================
        std::atomic<bool> g_ammoHandOnly{false};
        const int kAmmoSets[] = {100, 500, 1000, 9999};
        bool hasAmmo(uint32_t type) { return (type >= 16 && type <= 18) || (type >= 22 && type <= 39) || (type >= 41 && type <= 43); } // thrown, guns, satchels, sprays, camera
        void ammoSet(int n, bool handOnly, Reply reply)
        {
            postGuest([n, handOnly, reply](uint32_t, uint32_t, int) {
                GuestStep gs;
                const uint32_t ped = playerPed();
                if (!ped)
                {
                    if (reply)
                        reply("error no player ped (loading?)");
                    return gs;
                }
                const uint32_t hand = rd8(ped + kPedActiveSlot);
                int changed = 0;
                for (uint32_t slot = 0; slot < 13; ++slot)
                {
                    if (handOnly && slot != hand)
                        continue;
                    const uint32_t w = ped + kPedWeapons + kWeaponStride * slot, type = rdu(w);
                    if (!hasAmmo(type))
                        continue;
                    wr32(w + kWeaponAmmo, static_cast<uint32_t>(n));
                    if (rdu(w + kWeaponClip) > static_cast<uint32_t>(n))
                        wr32(w + kWeaponClip, static_cast<uint32_t>(n));
                    ++changed;
                }
                toast(changed ? fmt<320>("Ammo set to %d (%d weapon%s)", n, changed, changed == 1 ? "" : "s")
                              : std::string(handOnly ? "Ammo set: the weapon in hand takes no ammo" : "Ammo set: no weapon with ammo"));
                if (reply)
                    reply(fmt<320>("ok %d weapons", changed));
                return gs;
            }, true); // [sa] a trainer world action: the achievements session lock
        }
        std::string ammoReport()
        {
            const uint32_t ped = playerPed();
            if (!ped)
                return "error no player ped";
            std::string out = fmt<320>("ok hand=%u", rd8(ped + kPedActiveSlot));
            for (uint32_t slot = 0; slot < 13; ++slot)
            {
                const uint32_t w = ped + kPedWeapons + kWeaponStride * slot, type = rdu(w);
                if (type)
                    out += fmt<320>(" [%u %u clip %u ammo %u]", slot, type, rdu(w + kWeaponClip), rdu(w + kWeaponAmmo));
            }
            return out;
        }

        // ======================================================================================================================
        // Screen fading. CCamera's fade step (0x21F170) turns the camera's fade level into CDraw::FadeValue (u8 at $gp + 0x10C =
        // 0x66B1FC), which the fade rectangle is drawn with (found by a RAM diff around DO_FADE: 0 -> 255 when faded out). The
        // wrapper runs the original (the camera's fade state and GET_FADING_STATUS stay as the game expects, so scripts that wait
        // for a fade still go on) and then zeroes only the drawn value.
        // ======================================================================================================================
        PS2_GUEST_CC void fadeHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            g_origFade(rdram, ctx, runtime);
            if (g_noFade.load(std::memory_order_relaxed) && rdram[addr::kFadeValue])
            {
                rdram[addr::kFadeValue] = 0;
                g_fadesHidden.fetch_add(1, std::memory_order_relaxed);
            }
        }

        Row toggleRow(const char *label, bool on, std::function<void()> flip)
        {
            Row r;
            r.kind = Row::Toggle;
            r.label = label;
            r.on = on;
            r.enter = r.left = r.right = std::move(flip);
            return r;
        }
        Row actionRow(std::string label, std::function<void()> f, std::string value = "")
        {
            Row r;
            r.label = std::move(label);
            r.value = std::move(value);
            r.enter = std::move(f);
            return r;
        }
        Row infoRow(std::string label, std::string value)
        {
            Row r;
            r.kind = Row::Info;
            r.label = std::move(label);
            r.value = std::move(value);
            return r;
        }
        Row subRow(std::string label, int page, int arg = 0, std::string value = "")
        {
            Row r;
            r.kind = Row::Sub;
            r.label = std::move(label);
            r.value = std::move(value);
            r.page = page;
            r.arg = arg;
            return r;
        }
        Row choiceRow(const char *label, std::string value, std::function<void(int)> step, std::function<void()> apply = nullptr)
        {
            Row r;
            r.kind = Row::Adjust;
            r.label = label;
            r.value = std::move(value);
            r.left = [step] { step(-1); };
            r.right = [step] { step(+1); };
            r.enter = std::move(apply);
            return r;
        }
    } // namespace

    std::string iniFolderFile(const char *envName, const char *fileName)
    {
        if (const char *e = sa_env::nonEmpty(envName))
            return e;
        std::filesystem::path dir = settings::iniPath().parent_path();
        return (dir.empty() ? std::filesystem::path(".") : dir).append(fileName).string();
    }

    bool enabled() { return g_installed && !g_off; }

    const char *pageTitle(int page, int arg)
    {
        switch (page)
        {
        case kSavedPlaces: return "Saved places";
        case kSavedPlace: return "Saved place";
        case kPeople: return "People";
        case kClearArea: return "Clear area";
        case kAmmoSet: return "Ammo set";
        case kModPlaces: return modplaces::pageTitle(modplaces::kList);
        case kModPlace: return modplaces::pageTitle(modplaces::kArea);
        case kModSpawn: return modplaces::pageTitle(modplaces::kSpawn);
        case kModGroup: return modplaces::pageTitle(modplaces::kGroup);
        case kWardrobe: return wardrobe::wardrobePageTitle(wardrobe::kHome, arg);
        case kWardrobeSlot: return wardrobe::wardrobePageTitle(wardrobe::kSlot, arg);
        case kWardrobeTattoos: return wardrobe::wardrobePageTitle(wardrobe::kTattoos, arg);
        case kWardrobeOutfits: return wardrobe::wardrobePageTitle(wardrobe::kOutfits, arg);
        }
        return "";
    }

    void buildPage(int page, int arg, std::vector<Row> &rows)
    {
        switch (page)
        {
        case kModPlaces: return modplaces::buildPage(modplaces::kList, arg, rows);
        case kModPlace: return modplaces::buildPage(modplaces::kArea, arg, rows);
        case kModSpawn: return modplaces::buildPage(modplaces::kSpawn, arg, rows);
        case kModGroup: return modplaces::buildPage(modplaces::kGroup, arg, rows);
        case kWardrobe: return wardrobe::buildWardrobePage(wardrobe::kHome, arg, rows);
        case kWardrobeSlot: return wardrobe::buildWardrobePage(wardrobe::kSlot, arg, rows);
        case kWardrobeTattoos: return wardrobe::buildWardrobePage(wardrobe::kTattoos, arg, rows);
        case kWardrobeOutfits: return wardrobe::buildWardrobePage(wardrobe::kOutfits, arg, rows);
        case kSavedPlaces:
        {
            const std::vector<Saved> all = savedCopy();
            rows.push_back(actionRow("Save this position", [] { savePlace(""); }, gt::tagged("{0} saved", {std::to_string(all.size())})));
            for (size_t i = 0; i < all.size(); ++i)
                rows.push_back(subRow(all[i].name, kSavedPlace, static_cast<int>(i), all[i].interior ? fmt<320>("int %d", all[i].interior) : ""));
            if (all.empty())
                rows.push_back(infoRow("No saved places yet", ""));
            break;
        }
        case kSavedPlace:
        {
            const std::vector<Saved> all = savedCopy();
            if (arg < 0 || arg >= static_cast<int>(all.size()))
            {
                rows.push_back(infoRow("This place was deleted", ""));
                break;
            }
            const Saved &s = all[static_cast<size_t>(arg)];
            rows.push_back(actionRow("Go there", [arg] { goPlace(arg, nullptr); }));
            rows.push_back(infoRow("Name", s.name));
            rows.push_back(infoRow("Position", fmt<320>("%.0f  %.0f  %.0f", s.x, s.y, s.z)));
            rows.push_back(infoRow("Interior", s.interior ? std::to_string(s.interior) : "outside"));
            rows.push_back(actionRow("Replace with this position", [arg] { savePlace("", arg); }));
            Row del = actionRow("Delete", [arg] { deletePlace(arg); });
            del.back = true;
            rows.push_back(std::move(del));
            break;
        }
        case kPeople:
        {
            const int mode = g_targetMode.load();
            float dist = 0;
            const uint32_t t = findTarget(mode, dist);
            rows.push_back(choiceRow("Target", mode ? "Aimed at (lock-on)" : "Nearest", [](int) { g_targetMode = 1 - g_targetMode.load(); }));
            rows.push_back(infoRow(t ? pedName(t) : "Nobody", t ? fmt<320>("%.0f m, %.0f hp", dist, rdf(t + kPedHealth)) : (mode ? "lock on first" : "within 60 m")));
            auto act = [](int a) { return [a] { pedAction(a, g_targetMode.load(), g_pedWeapon, nullptr); }; };
            rows.push_back(actionRow("Heal", act(PA_Heal)));
            rows.push_back(actionRow("Kill", act(PA_Kill)));
            rows.push_back(actionRow("Remove", act(PA_Remove)));
            const int n = static_cast<int>(std::size(kGiveWeapons));
            rows.push_back(choiceRow("Give weapon", weaponName(kGiveWeapons[g_pedWeapon].type), [n](int d) { g_pedWeapon = ((g_pedWeapon + d) % n + n) % n; },
                                     act(PA_Weapon)));
            rows.push_back(actionRow("Make friendly", act(PA_Friendly)));
            rows.push_back(actionRow("Make angry (attacks you)", act(PA_Angry)));
            rows.push_back(actionRow("Follow me (join your group)", act(PA_Follow)));
            rows.push_back(actionRow("Freeze in place", act(PA_Freeze)));
            rows.push_back(actionRow("Unfreeze", act(PA_Unfreeze)));
            break;
        }
        case kClearArea:
        {
            const uint32_t ped = playerPed();
            float p[3] = {};
            const bool have = ped && entityPos(pedVehicle(ped) ? pedVehicle(ped) : ped, p);
            for (int r : kRadii)
            {
                const Counts c = have ? countNear(p, static_cast<float>(r)) : Counts{};
                rows.push_back(actionRow(gt::tagged("Clear {0} m around you", {std::to_string(r)}), [r] { clearArea(static_cast<float>(r), nullptr); },
                                         have ? gt::tagged("{0} peds, {1} cars", {std::to_string(c.peds), std::to_string(c.vehicles)}) : ""));
            }
            break;
        }
        case kAmmoSet:
        {
            rows.push_back(toggleRow("Only the weapon in hand", g_ammoHandOnly.load(), [] { g_ammoHandOnly = !g_ammoHandOnly.load(); }));
            for (int n : kAmmoSets)
                rows.push_back(actionRow(gt::tagged("Set ammo to {0}", {std::to_string(n)}), [n] { ammoSet(n, g_ammoHandOnly.load(), nullptr); }));
            if (const uint32_t ped = playerPed())
            {
                const uint32_t w = ped + kPedWeapons + kWeaponStride * rd8(ped + kPedActiveSlot), type = rdu(w);
                rows.push_back(infoRow("In hand", !type ? std::string("fists") : hasAmmo(type) ? fmt<320>("%s, %u", weaponName(static_cast<int>(type)), rdu(w + kWeaponAmmo)) : std::string(weaponName(static_cast<int>(type)))));
            }
            break;
        }
        }
    }

    // Teleport page, top: save here, then the saved places themselves (Enter goes there), then the page that edits them.
    void teleportTopRows(std::vector<Row> &rows)
    {
        if (!enabled())
            return;
        const std::vector<Saved> all = savedCopy();
        rows.push_back(actionRow("Save this position", [] { savePlace(""); }, gt::tagged("{0} saved", {std::to_string(all.size())})));
        rows.back().help = "Saves where you stand (or drive) as a new place. It is added to the list just below.";
        constexpr size_t kShown = 6; // the newest ones; the rest are on the edit page
        for (size_t k = 0; k < all.size() && k < kShown; ++k)
        {
            const size_t i = all.size() - 1 - k;
            const int idx = static_cast<int>(i);
            rows.push_back(actionRow(all[i].name, [idx] { goPlace(idx, nullptr); }, all[i].interior ? "saved, inside" : "saved"));
            rows.back().help = "A place you saved. Enter moves you there. Edit saved places renames, replaces or deletes it.";
        }
        rows.push_back(subRow("Edit saved places", kSavedPlaces, 0, all.empty() ? std::string("none yet") : fmt<320>("%zu", all.size())));
        rows.back().help = "Every saved place: go there, replace it with where you stand now, or delete it.";
    }
    // Teleport page, "More": the places the mods added.
    void teleportMoreRows(std::vector<Row> &rows)
    {
        if (!enabled())
            return;
        if (modplaces::enabled())
        {
            rows.push_back(subRow("Mod places", kModPlaces, 0, fmt<320>("%zu", modplaces::summaryCount()))); // [sa] where the mods add things
            rows.back().help = "Places the enabled mods use: their map areas and what their scripts created. Enter on one moves you there.";
        }
    }
    void worldRows(std::vector<Row> &rows)
    {
        if (!enabled())
            return;
        rows.push_back(subRow("Clear the area", kClearArea));
    }
    void weatherRows(std::vector<Row> &rows)
    {
        if (!enabled())
            return;
        const int lock = g_lockWeather.load();
        rows.push_back(toggleRow("Lock the weather", lock >= 0, [] {
            setWeatherLock(g_lockWeather.load() >= 0 ? -1 : g_pickWeather.load(), true);
        }));
        const std::vector<lists::Item> &w = lists::weather();
        rows.push_back(choiceRow("Lock to", weatherName(lock >= 0 ? lock : g_pickWeather.load()), [&w](int d) {
            const int cur = g_lockWeather.load() >= 0 ? g_lockWeather.load() : g_pickWeather.load();
            int i = 0;
            for (size_t k = 0; k < w.size(); ++k)
                if (w[k].id == cur)
                    i = static_cast<int>(k);
            const int n = static_cast<int>(w.size());
            const int id = w[static_cast<size_t>(((i + d) % n + n) % n)].id;
            if (g_lockWeather.load() >= 0)
                setWeatherLock(id, true);
            else
                g_pickWeather = id;
        }, [] { setWeatherLock(g_pickWeather.load(), true); }));
    }
    void miscRows(std::vector<Row> &rows)
    {
        if (!enabled())
            return;
        if (!g_origFade)
            return;
        rows.push_back(toggleRow("Disable screen fading", g_noFade.load(), [] {
            g_noFade = !g_noFade.load();
            settings::set("trainer.no_fade", g_noFade.load() ? 1 : 0);
            toast(g_noFade.load() ? "Screen fading disabled" : "Screen fading back on");
        }));
    }

    void onWeatherPicked(int id)
    {
        if (!enabled())
            return;
        if (id >= 0)
            g_pickWeather = id;
        if (g_lockWeather.load() >= 0)
            setWeatherLock(id, true); // the lock follows the pick; the normal cycle ends it
    }
    void onClockSet(int hour, int minute, bool freeze)
    {
        if (g_off)
            return;
        g_clockFrozen = freeze;
        g_forecastHeld = 0xFFFFFFFFu; // taken again at the next frame
        const int v = freeze ? std::clamp(hour, 0, 23) * 60 + std::clamp(minute, 0, 59) : -1;
        if (settings::value("trainer.lock_time") != v)
            settings::set("trainer.lock_time", v);
    }

    void install(PS2Runtime &runtime, Hooks hooks)
    {
        if (g_off || !guestAvailable())
            return;
        g_origFade = runtime.lookupFunction(addr::kFnCameraFade);
        if (!g_origFade || !runtime.replaceFunction(addr::kFnCameraFade, &fadeHook))
        {
            g_origFade = nullptr;
            std::fprintf(stderr, "[sa-trainer] cannot hook the camera fade; 'Disable screen fading' off\n");
        }
        g_hooks = std::move(hooks);
        g_installed = true;
        g_lockWeather = settings::value("trainer.lock_weather");
        if (g_lockWeather.load() >= 0)
            g_pickWeather = g_lockWeather.load();
        g_noFade = settings::value("trainer.no_fade") != 0;
        addFrameCallback(frameTick);
        wardrobe::install();
    }

    void registerSettings()
    {
        // page Sound: the page of the other trainer setting (audio.trainer_beep); hidden, so no row is drawn
        const settings::Rows soundTrainer{"Sound", "Trainer"}; // util/settings_rows.h
        auto hidden = [&soundTrainer](const char *key, int def, int lo, int hi, const char *label) {
            settings::Spec s = soundTrainer.spec(key, label, "", settings::Type::Integer, def);
            s.min = lo;
            s.max = hi;
            s.hidden = true; // set from the F5 panel, kept in sa.ini
            settings::add(s);
        };
        hidden("trainer.lock_weather", -1, -1, 22, "Locked weather (-1 = off)");
        hidden("trainer.lock_time", -1, -1, 1439, "Frozen clock, minutes after midnight (-1 = running)");
        hidden("trainer.no_fade", 0, 0, 1, "Screen fading disabled");
    }

    bool command(const std::string &verb, const std::string &rest, const std::function<void(const std::string &)> &reply)
    {
        if (g_off)
            return false;
        if (wardrobe::command(verb, rest, reply)) // [sa] trainer wardrobe ...
            return true;
        const char *r = rest.c_str();
        auto arg = [&]() { return trimLine(rest); };
        int i1 = 0;
        float f1 = 0;
        // trainer places | saveplace [NAME] | goplace N | delplace N  (N counts from 1, as listed)
        if (verb == "places")
        {
            std::string out = fmt<320>("ok %zu file=%s", savedCopy().size(), placesPath().c_str());
            int k = 1;
            for (const Saved &s : savedCopy())
                out += fmt<320>(" [%d %s %.1f,%.1f,%.1f int %d hdg %.0f]", k++, s.name.c_str(), s.x, s.y, s.z, s.interior, s.heading);
            return reply(out), true;
        }
        if (verb == "saveplace")
            return reply(savePlace(arg())), true;
        if (verb == "goplace" && std::sscanf(r, "%d", &i1) == 1)
            return goPlace(i1 - 1, reply), true;
        if (verb == "delplace" && std::sscanf(r, "%d", &i1) == 1)
            return reply(deletePlace(i1 - 1)), true;
        // trainer clear RADIUS | near RADIUS (counts only)
        if (verb == "clear" && std::sscanf(r, "%f", &f1) == 1)
            return clearArea(std::clamp(f1, 1.0f, 1000.0f), reply), true;
        if (verb == "near" && std::sscanf(r, "%f", &f1) == 1)
        {
            const uint32_t ped = playerPed();
            float p[3];
            if (!ped || !entityPos(pedVehicle(ped) ? pedVehicle(ped) : ped, p))
                return reply("error no player ped"), true;
            const Counts c = countNear(p, f1);
            return reply(fmt<320>("ok peds=%d vehicles=%d objects=%d", c.peds, c.vehicles, c.objects)), true;
        }
        // trainer lockweather ID|-1 | weatherstate
        if (verb == "lockweather" && std::sscanf(r, "%d", &i1) == 1)
            return setWeatherLock(std::clamp(i1, -1, 22), true), reply("ok"), true;
        if (verb == "weatherstate")
            return reply(fmt<320>("ok lock=%d forced=%d old=%d new=%d reforced=%u frozen=%d forecast=%u held=%d rewrites=%u", g_lockWeather.load(),
                             rd16s(addr::kForcedWeather), rd16s(addr::kOldWeather), rd16s(addr::kNewWeather), g_weatherReforced.load(), g_clockFrozen.load() ? 1 : 0,
                             rdu(addr::kWeatherInList), static_cast<int>(g_forecastHeld.load()), g_forecastRewrites.load())),
                   true;
        // trainer people [aim] info|heal|kill|remove|weapon [N]|friendly|angry|follow|freeze|unfreeze
        if (verb == "people")
        {
            char a[16] = {}, b[16] = {};
            const int n = std::sscanf(r, "%15s %15s", a, b);
            int mode = 0;
            std::string what = n >= 1 ? a : "info";
            std::string extra = n >= 2 ? b : "";
            if (what == "aim")
            {
                mode = 1;
                what = n >= 2 ? b : "info";
                extra.clear();
                char c3[16] = {};
                if (std::sscanf(r, "%*s %*s %15s", c3) == 1)
                    extra = c3;
            }
            static const char *names[] = {"heal", "kill", "remove", "weapon", "friendly", "angry", "follow", "freeze", "unfreeze", "info"};
            for (int k = 0; k <= PA_Info; ++k)
                if (what == names[k])
                {
                    const int w = extra.empty() ? g_pedWeapon : std::clamp(std::atoi(extra.c_str()), 0, static_cast<int>(std::size(kGiveWeapons)) - 1);
                    return pedAction(k, mode, w, reply), true;
                }
            return reply("error usage: trainer people [aim] info|heal|kill|remove|weapon [N]|friendly|angry|follow|freeze|unfreeze"), true;
        }
        // trainer ammoset N [hand] | ammo (the player's weapon slots)
        if (verb == "ammoset" && std::sscanf(r, "%d", &i1) == 1)
            return ammoSet(std::clamp(i1, 0, 99999), rest.find("hand") != std::string::npos, reply), true;
        if (verb == "ammo")
            return reply(ammoReport()), true;
        if (verb == "nofade" && std::sscanf(r, "%d", &i1) == 1)
        {
            if (!g_origFade)
                return reply("error the camera fade is not hooked"), true;
            g_noFade = i1 != 0;
            settings::set("trainer.no_fade", i1 ? 1 : 0);
            return reply(fmt<320>("ok hidden so far %u", g_fadesHidden.load())), true;
        }
        return false;
    }
}
