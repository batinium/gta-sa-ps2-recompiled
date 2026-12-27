// [sa] See sa_cleo_urbanize.h.
#include "game/sa_cleo_urbanize.h"

#include "game/sa_addr.h"
#include "game/sa_cleo_plus.h"
#include "util/env.h"
#include "game/sa_wideids.h"
#include "util/u8path.h"
#include "util/file_io.h"
#include "util/str.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

namespace gtasa::cleo::urbanize
{
    namespace
    {
        namespace fs = std::filesystem;
        namespace ax = ::gtasa::addr::byfile::cleoext;
        using memshim::Guest;
        using sa_util::lower;

        constexpr uint32_t kMessedMs = 5 * 60 * 1000; // a place whose people were hurt or chased away stays empty this long
        constexpr float kObjectReach = 70.0f, kPersonReach = 60.0f;
        constexpr uint32_t kNodeLookMs = 8000; // [sa] street scenes: how often each one rolls its chance
        constexpr float kNodeBehind = 6.0f;    // metres behind the walking person

        using plus::modelRecord;
        bool inMemory(const Guest &g, uint32_t id) { return plus::modelInMemory(g, id); }
        bool whereIs(const Guest &g, uint32_t entity, float p[3])
        {
            const uint32_t m = g.get<uint32_t>(entity + 0x14);
            for (int i = 0; i < 3; ++i)
                p[i] = g.get<float>((m ? m + 0x30 : entity + 4) + 4 * i);
            return std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]);
        }
        bool within(const float a[3], const float b[3], float r)
        {
            const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
            return x * x + y * y + z * z < r * r;
        }
        std::vector<std::string> listWords(std::string line)
        {
            line = line.substr(0, line.find_first_of("#;"));
            std::istringstream in(line);
            std::vector<std::string> out;
            for (std::string w; in >> w;)
                out.push_back(w);
            return out;
        }
        uint32_t mask(const std::string &w) { return static_cast<uint32_t>(std::strtoll(w.c_str(), nullptr, 0)); }
        // a place's own values are floats, "11" too: every script turns its number into a whole one itself (0092). As a whole number it read 0,
        // so each beach, court, queue, patrol and gas station ran as the first one of its list
        uint32_t startValue(const std::string &w)
        {
            const float f = std::strtof(w.c_str(), nullptr);
            uint32_t v;
            std::memcpy(&v, &f, 4);
            return v;
        }
        const char *const kFunctions[] = {
            "Ext_GetCharModel", "Ext_GetCharModelWithSeed", "Ext_GetCharModelByStyleUsingIndex", "Ext_GetVehicleModel", "Ext_GetVehicleModelWithSeed",
            "Ext_GetVehicleModelByStyleUsingIndex", "Ext_GetObjectModel", "Ext_GetObjectModelByStyleUsingIndex", "Ext_SetMessedPlace",
            "Ext_IsScriptInstalled", "Ext_IsScriptRunning", "Ext_AddExclusionZone", "Ext_GetObjectModelChances", "Ext_SetObjectModelChances",
            "Ext_ProcessObject", "Ext_SetCarSeed"}; // [sa] Ext_SetCarSeed: answered, nothing done (the car of a scene is picked without a seed)
        // everyday cars for a parked or passing one when nothing that fits is in memory
        const uint32_t kPlainCars[] = {401, 404, 405, 410, 419, 421, 426, 436, 445, 466, 474, 475, 479, 491, 492, 496, 507, 516, 517, 518, 526, 527,
                                       529, 540, 546, 547, 549, 550, 551, 561, 566, 580, 585, 589, 600};
    } // namespace

    bool standIn()
    {
        static const bool on = sa_env::defaultOn("SA_CLEO_URBANIZE");
        return on;
    }

    bool isPart(const fs::path &script, const fs::path &modDir)
    {
        std::error_code ec;
        for (fs::path d = script.parent_path().parent_path(); d.native().size() >= modDir.native().size(); d = d.parent_path())
            if (fs::exists(d / "Urbanize.dat", ec))
                return true;
            else if (d == d.parent_path())
                break;
        return false;
    }

    void readLists(const std::string &text, Lists &out)
    {
        std::istringstream in(text);
        std::string section;
        const auto f = [](const std::string &w) { return std::strtof(w.c_str(), nullptr); };
        for (std::string line; std::getline(in, line);)
        {
            const std::vector<std::string> w = listWords(line);
            if (w.empty())
                continue;
            if (lower(w[0]) == "end")
            {
                section.clear();
                continue;
            }
            if (section.empty())
            {
                section = w[0];
                continue;
            }
            if (section == "EXCLUSION")
            {
                if (w.size() >= 4)
                    out.zones.push_back({{f(w[0]), f(w[1]), f(w[2])}, f(w[3]), w.size() > 4 ? std::atoi(w[4].c_str()) : 0});
            }
            else if (section == "OBJ")
            {
                if (w.size() >= 2)
                    out.objects.push_back({w[0], w[1], 0, 0, w.size() > 2 ? std::atoi(w[2].c_str()) : 100});
            }
            else if (section == "PED")
            {
                if (w.size() >= 4)
                    out.people.push_back({w[0], "", mask(w[1]), mask(w[2]), std::atoi(w[3].c_str())});
            }
            else if (section == "NODE") // [sa] street scenes: script, the zone kinds (any), the conditions (all), the chance
            {
                if (w.size() >= 4)
                    out.nodes.push_back({w[0], "", mask(w[1]), mask(w[2]), std::atoi(w[3].c_str())});
            }
            else if (w.size() >= 5)
            {
                Place p;
                p.section = section, p.script = w[0], p.radius = f(w[4]);
                for (int i = 0; i < 3; ++i)
                    p.at[i] = f(w[1 + i]);
                size_t rest = 5;
                if (section == "IN" && w.size() > 5)
                    p.area = std::atoi(w[rest++].c_str());
                for (; rest < w.size(); ++rest)
                    p.args.push_back(startValue(w[rest]));
                out.places.push_back(std::move(p));
            }
        }
    }

    void readModels(const std::string &text, std::map<int, std::vector<std::string>> &out)
    {
        // "# 3" above a block is its number, the block's first line its name, then one model a line, "End"
        std::istringstream in(text);
        int style = -1;
        bool inside = false;
        for (std::string line; std::getline(in, line);)
        {
            if (!inside && line.rfind("# ", 0) == 0 && line.size() > 2 && std::isdigit(static_cast<unsigned char>(line[2])))
            {
                style = std::atoi(line.c_str() + 2) - 1; // the name line moves on to it
                continue;
            }
            const std::vector<std::string> w = listWords(line);
            if (w.empty())
                continue;
            if (!inside)
                ++style, inside = true; // the name
            else if (lower(w[0]) == "end")
                inside = false;
            else if (w[0] == "-")
                out[style].clear();
            else
                out[style].push_back(w[0]);
        }
    }

    bool Director::open(const fs::path &modDir)
    {
        *this = {};
        std::error_code ec;
        for (fs::recursive_directory_iterator it(modDir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
            if (it->is_regular_file(ec) && lower(sa_util::u8(it->path().filename())) == "urbanize.dat")
            {
                m_dir = it->path().parent_path();
                break;
            }
        if (m_dir.empty())
            return false;
        std::vector<fs::path> dats;
        for (fs::recursive_directory_iterator it(m_dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
            if (it->is_regular_file(ec) && lower(sa_util::u8(it->path().extension())) == ".dat")
                dats.push_back(it->path());
        std::sort(dats.begin(), dats.end()); // "_Default ..." before the files a player adds
        for (const fs::path &p : dats)
        {
            const std::string name = lower(sa_util::u8(p.filename()));
            if (lower(sa_util::u8(p.parent_path().filename())) != "_models")
                readLists(sa_util::readFile(p), m_lists);
            else
                readModels(sa_util::readFile(p), name.find("vehicle") != std::string::npos ? m_lists.vehicles : name.find("object") != std::string::npos ? m_lists.props : m_lists.peds);
        }
        return !m_lists.places.empty() || !m_lists.objects.empty();
    }

    uint32_t Director::random()
    {
        m_rng ^= m_rng << 13;
        m_rng ^= m_rng >> 17;
        return m_rng ^= m_rng << 5;
    }

    uint32_t Director::idOf(const Guest &g, const std::string &name)
    {
        const auto it = m_ids.find(name);
        return it != m_ids.end() ? it->second : m_ids[name] = plus::modelByName(g, name);
    }

    bool Director::shut(const float at[3], int mode) const
    {
        for (const Zone &z : m_lists.zones)
            if ((z.mode == mode || z.mode == 2) && within(at, z.at, z.radius))
                return true;
        return false;
    }

    fs::path Director::file(const std::string &section, const std::string &script) const { return m_dir / section / (script + ".cs"); }

    bool nodeFits(const Trigger &t, const Now &now)
    {
        const bool day = now.hour >= 6 && now.hour < 20;
        if (t.any != 0 && (now.zone >= 32 || !(t.any >> now.zone & 1u)))
            return false;
        return !((t.all & 1) && now.rain) && !((t.all & 0x10) && day) && !((t.all & 0x20) && !day); // 0x40 (no dirt road) is not known here
    }

    std::vector<Start> Director::poll(const Now &now, size_t room)
    {
        std::vector<Start> out;
        std::error_code ec;
        const auto start = [&](const std::string &section, const std::string &script, const std::string &key, std::vector<uint32_t> locals) {
            const fs::path p = file(section, script);
            const std::string name = section + "/" + script;
            if (m_failed.count(name) || !fs::exists(p, ec))
                return;
            m_live.insert(key);
            m_fileOf[key] = name;
            out.push_back({p, key, std::move(locals)});
        };
        for (auto it = m_rest.begin(); it != m_rest.end();)
            it = static_cast<int32_t>(now.ms - it->second) >= 0 ? m_rest.erase(it) : std::next(it);
        m_messed.erase(std::remove_if(m_messed.begin(), m_messed.end(), [&](const auto &m) { return static_cast<int32_t>(now.ms - m.second) >= 0; }), m_messed.end());

        // the nearest places first
        std::vector<std::pair<float, size_t>> near;
        for (size_t i = 0; i < m_lists.places.size(); ++i)
        {
            const Place &p = m_lists.places[i];
            const std::string key = p.section + ":" + std::to_string(i);
            if (p.area != now.area || !within(now.camera, p.at, p.radius))
            {
                m_done.erase(key);
                continue;
            }
            if (m_done.count(key) || m_live.count(key) || m_rest.count(key) || shut(p.at, 1) ||
                std::any_of(m_messed.begin(), m_messed.end(), [&](const auto &m) { return within(p.at, m.first.at, m.first.radius); }))
                continue;
            float d = 0;
            for (int k = 0; k < 3; ++k)
                d += (p.at[k] - now.camera[k]) * (p.at[k] - now.camera[k]);
            near.push_back({d, i});
        }
        std::sort(near.begin(), near.end());
        for (const auto &[d, i] : near)
        {
            if (out.size() >= room)
                return out;
            const Place &p = m_lists.places[i];
            std::vector<uint32_t> locals = {now.root, 0, 0, 0, 0};
            std::memcpy(&locals[1], p.at, 12);
            std::memcpy(&locals[4], &p.radius, 4);
            if (p.section == "IN")
                locals.push_back(static_cast<uint32_t>(p.area));
            locals.insert(locals.end(), p.args.begin(), p.args.end());
            start(p.section, p.script, p.section + ":" + std::to_string(i), std::move(locals));
        }

        // [sa] street scenes (NODE, the two people who chat on a pavement): every few seconds each one rolls its chance; its spot is a few
        // metres behind an everyday person walking 30-100 m from the camera, where that person just walked (the PC library takes a node of
        // the paths for people, which this stand-in does not read). The scene checks itself that the spot is free. A scene that asks for
        // the kind of zone (SWEEP: business, beach ...) starts where the game's own population says the player is in one of them.
        if (now.area == 0 && !m_lists.nodes.empty() && static_cast<int32_t>(now.ms - m_nodeAt) >= static_cast<int32_t>(kNodeLookMs))
        {
            m_nodeAt = now.ms;
            for (size_t i = 0; i < m_lists.nodes.size() && out.size() < room; ++i)
            {
                const Trigger &t = m_lists.nodes[i];
                const std::string key = "NODE:" + std::to_string(i);
                m_done.erase(key); // a scene that ended may come again
                if (m_live.count(key) || m_rest.count(key) || !nodeFits(t, now) || static_cast<int>(random() % 100) >= t.chance)
                    continue;
                uint32_t slot = random() % 64, h = 0, p = 0;
                for (int tries = 0; tries < 200 && memshim::nextEntity(now.guest, 'c', slot, h, p); ++tries)
                {
                    float at[3];
                    const uint32_t m = now.guest.get<uint32_t>(p + 0x14);
                    if (!m || now.guest.get<uint8_t>(p + ax::kPedCreatedBy) != 1 || (now.guest.get<uint32_t>(p + ::gtasa::addr::net::kPedFlags) & ::gtasa::addr::net::kPedInVehicle) || !whereIs(now.guest, p, at) ||
                        within(now.camera, at, 30.0f) || !within(now.camera, at, 100.0f))
                        continue;
                    for (int k = 0; k < 2; ++k) // back along the way it faces (the matrix's second row)
                        at[k] -= kNodeBehind * now.guest.get<float>(m + 0x10 + 4 * k);
                    if (shut(at, 1) || !std::isfinite(at[0]) || !std::isfinite(at[1]))
                        continue;
                    std::vector<uint32_t> locals = {now.root, 0, 0, 0, 0};
                    std::memcpy(&locals[1], at, 12);
                    const float r = 4.0f;
                    std::memcpy(&locals[4], &r, 4);
                    start("NODE", t.script, key, std::move(locals));
                    break;
                }
            }
        }

        // an object or a person that was not there at the last look
        if (m_byModel.empty())
            for (size_t i = 0; i < m_lists.objects.size(); ++i)
                m_byModel[idOf(now.guest, m_lists.objects[i].model)].push_back(i);
        for (const char kind : {'j', 'c'})
        {
            std::set<uint32_t> &seen = kind == 'j' ? m_seenObjects : m_seenPeople, still;
            uint32_t slot = 0, h = 0, p = 0;
            while (memshim::nextEntity(now.guest, kind, slot, h, p))
            {
                float at[3];
                if (seen.count(h))
                {
                    still.insert(h);
                    continue;
                }
                if (out.size() >= room || !whereIs(now.guest, p, at) || !within(now.camera, at, kind == 'j' ? kObjectReach : kPersonReach))
                    continue; // asked again next time
                still.insert(h);
                if (kind == 'j')
                {
                    const uint32_t model = now.guest.get<uint16_t>(p + 0x22);
                    const auto it = m_byModel.find(model);
                    if (it == m_byModel.end() || shut(at, 0) || now.guest.get<uint8_t>(p + ax::kObjectKind) == 2) // a script's own object is its own business
                        continue;
                    for (const size_t i : it->second)
                    {
                        const Trigger &t = m_lists.objects[i];
                        const auto c = m_chance.find(model);
                        if (static_cast<int>(random() % 100) < (c == m_chance.end() ? t.chance : c->second))
                            start("OBJ", t.script, "OBJ:" + std::to_string(h), {h, now.root});
                    }
                    continue;
                }
                if (now.guest.get<uint8_t>(p + ax::kPedCreatedBy) != 1)
                    continue;
                const uint32_t stats = now.guest.get<uint32_t>(p + ::gtasa::addr::net::kPedStats), all = now.guest.get<uint32_t>(ax::kStatsPtr);
                const uint32_t stat = stats >= all ? (stats - all) / ax::kStatsBytes : 99;
                // the list's bits: police, medics, firemen, gangs (stats 4-13), then the stats from 14 on one by one
                const uint32_t bit = stat >= 1 && stat <= 3 ? stat - 1 : stat >= 4 && stat <= 13 ? 3 : stat >= 14 && stat <= 41 ? stat - 10 : 99;
                for (const Trigger &t : m_lists.people)
                {
                    const bool rainOk = !((t.all & 0x80) && !now.rain) && !((t.all & 1) && now.rain);
                    // LEAN1 turns a body against a wall with the PC's collision data; UMBRL has nothing to show without the umbrella
                    if (bit < 32 && (t.any >> bit & 1) && rainOk && t.script != "LEAN1" && t.script != "UMBRL" && static_cast<int>(random() % 100) < t.chance)
                    {
                        start("PED", t.script, "PED:" + std::to_string(h), {h, now.root});
                        break;
                    }
                }
            }
            seen = std::move(still);
        }
        return out;
    }

    void Director::ended(const std::string &key, bool never, uint32_t now, uint32_t restMs)
    {
        if (never)
            m_failed.insert(m_fileOf[key]);
        if (restMs)
            m_rest[key] = now + restMs;
        m_live.erase(key);
        m_fileOf.erase(key);
    }

    uint32_t Director::charModel(const Guest &g, int style, int stat, int sex)
    {
        const auto fits = [&](uint32_t id) {
            const uint32_t i = modelRecord(g, id);
            if (!i || (id >= 290 && id <= 299)) // the slots for the story's people
                return false;
            const uint32_t type = g.get<uint32_t>(i + ax::kModelPedType), st = g.get<uint32_t>(i + ax::kModelStat);
            const bool woman = type == 5 || type == 22;
            if ((sex >= 0 && woman != (sex == 1)) || (stat >= 0 && st != static_cast<uint32_t>(stat)))
                return false;
            return style >= 0 || stat >= 0 || ((type == 4 || type == 5) && st >= 14 && st <= 25); // "anybody": an everyday person
        };
        std::vector<uint32_t> can;
        const auto pick = [&] { return can[random() % can.size()]; };
        if (style >= 0)
        {
            for (const std::string &n : m_lists.peds[style])
                if (const uint32_t id = idOf(g, n); id != kNone && fits(id))
                    can.push_back(id);
            return can.empty() ? kNoChar : pick();
        }
        // the people the game has in memory for this part of town; most of the time one of them, so that the streaming has little to do
        for (uint32_t i = 0; i < std::min<uint32_t>(g.get<uint32_t>(wideids::kLoadedVehCountAddr), wideids::kLoadedVehCapacity); ++i)
            if (const uint32_t id = g.get<uint32_t>(wideids::kLoadedVeh + wideids::kLoadedVehStride * i); id < 300 && inMemory(g, id) && fits(id))
                can.push_back(id);
        if (!can.empty() && (style == -2 || random() % 100 < 70))
            return pick();
        if (style == -2)
            return kNoChar;
        can.clear();
        for (uint32_t id = 7; id < 290; ++id)
            if (fits(id))
                can.push_back(id);
        return can.empty() ? kNoChar : pick();
    }

    uint32_t Director::vehicleModel(const Guest &g, int style)
    {
        std::vector<uint32_t> can;
        if (style >= 0)
        {
            for (const std::string &n : m_lists.vehicles[style])
                if (const uint32_t id = idOf(g, n); id != kNone)
                    can.push_back(id);
            return can.empty() ? kNone : can[random() % can.size()];
        }
        for (const uint32_t id : kPlainCars)
            if (inMemory(g, id))
                can.push_back(id);
        if (!can.empty())
            return can[random() % can.size()];
        return style == -2 ? kNone : kPlainCars[random() % (sizeof kPlainCars / sizeof kPlainCars[0])];
    }

    bool Director::has(const std::string &function) const
    {
        return std::any_of(std::begin(kFunctions), std::end(kFunctions), [&](const char *f) { return lower(f) == lower(function); });
    }

    uint32_t Director::call(const std::string &function, std::vector<uint32_t> a, const Guest &g, uint32_t ms, const TextAt &textAt)
    {
        std::reverse(a.begin(), a.end()); // a script gives the last one first
        a.resize(std::max<size_t>(a.size(), 5));
        const std::string f = lower(function);
        const auto num = [&](size_t i) { return static_cast<int>(a[i]); };
        const auto real = [&](size_t i) { float v; std::memcpy(&v, &a[i], 4); return v; };
        const uint32_t before = m_rng;
        const auto seeded = [&](uint32_t seed, auto &&what) {
            m_rng = (seed + 1) * 2654435761u | 1u;
            random();
            const uint32_t r = what();
            m_rng = before;
            return r;
        };
        const auto nth = [&](std::map<int, std::vector<std::string>> &lists) {
            const auto &l = lists[num(0)];
            // the index goes round: planes and helicopters pass the weekday (1-7) to lists of one model. A model the disc lacks: the next one
            for (size_t i = 0; i < l.size(); ++i)
                if (const uint32_t id = idOf(g, l[(static_cast<size_t>(a[1]) + i) % l.size()]); id != kNone)
                    return id;
            return kNone;
        };
        if (f == "ext_getcharmodel")
            return charModel(g, num(0), num(1), num(2));
        if (f == "ext_getcharmodelwithseed")
            return seeded(a[3], [&] { return charModel(g, num(0), num(1), num(2)); });
        if (f == "ext_getvehiclemodel")
            return vehicleModel(g, num(0));
        if (f == "ext_getvehiclemodelwithseed")
            return seeded(a[2], [&] { return vehicleModel(g, num(0)); });
        if (f == "ext_getcharmodelbystyleusingindex")
            return nth(m_lists.peds);
        if (f == "ext_getvehiclemodelbystyleusingindex")
            return nth(m_lists.vehicles);
        if (f == "ext_getobjectmodelbystyleusingindex")
            return nth(m_lists.props);
        if (f == "ext_getobjectmodel")
        {
            const auto &l = m_lists.props[num(0)];
            return l.empty() ? kNone : idOf(g, l[random() % l.size()]);
        }
        if (f == "ext_setmessedplace")
            m_messed.push_back({{{real(0), real(1), real(2)}, 15.0f, 2}, ms + kMessedMs});
        else if (f == "ext_addexclusionzone")
            m_lists.zones.push_back({{real(0), real(1), real(2)}, real(3), num(4)});
        else if (f == "ext_setobjectmodelchances")
            m_chance[a[0]] = num(1);
        else if (f == "ext_getobjectmodelchances")
        {
            if (const auto c = m_chance.find(a[0]); c != m_chance.end())
                return static_cast<uint32_t>(c->second);
            for (const Trigger &t : m_lists.objects)
                if (idOf(g, t.model) == a[0])
                    return static_cast<uint32_t>(t.chance);
        }
        else if (f == "ext_isscriptinstalled" || f == "ext_isscriptrunning")
        {
            std::string name;
            if (!textAt(a[0], name))
                return 0;
            std::replace(name.begin(), name.end(), '\\', '/');
            std::error_code ec;
            if (f == "ext_isscriptinstalled")
                return name.find("..") == std::string::npos && fs::is_regular_file(m_dir / name, ec);
            for (const auto &[key, file] : m_fileOf)
                if (lower(file + ".cs") == lower(name))
                    return 1;
        }
        return 0;
    }
}
