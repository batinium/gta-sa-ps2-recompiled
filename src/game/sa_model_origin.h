// [sa] Where a model comes from, as the overlays show it (sa_aimbar's health bar, sa_dbgoverlay's pages): its name (the
// trainer lists, or a mod's new model) and its source: "disc", the mod that added it, "replaced by <mod>" when a mod
// replaces its pc .dff and, with `imgToo`, "replaced by a mod" when a mod put its .dff into an img. Cleanup F6: was the
// same lookup in sa_aimbar.cpp and sa_dbgoverlay.cpp. Cached per kind + model + imgToo for 2 s (the pc file map is
// copied on every call).
#pragma once

#include "game/sa_mods.h"
#include "game/sa_newids.h"
#include "game/sa_trainer_lists.h"
#include "util/str.h" // sa_util::lower

#include <chrono>
#include <mutex>
#include <string>
#include <unordered_map>

namespace gtasa::modelorigin
{
    enum class Kind
    {
        Ped,
        Vehicle,
        Object
    };

    struct Origin
    {
        std::string name, source;
        std::chrono::steady_clock::time_point at;
    };

    // the name and source of `model` of `kind` (see the top of this file)
    inline Origin originOf(Kind kind, int model, bool imgToo)
    {
        static std::mutex mu;
        static std::unordered_map<int, Origin> cache;
        const int key = (model * 4 + static_cast<int>(kind)) * 2 + (imgToo ? 1 : 0);
        const auto now = std::chrono::steady_clock::now();
        std::lock_guard<std::mutex> lock(mu);
        if (auto it = cache.find(key); it != cache.end() && now - it->second.at < std::chrono::seconds(2))
            return it->second;
        Origin o;
        o.at = now;
        o.source = "disc";
        const char *what = kind == Kind::Ped ? "ped" : kind == Kind::Vehicle ? "vehicle" : "object";
        if (kind == Kind::Vehicle)
            for (const trainer::lists::Item &it : trainer::lists::vehicles())
                if (it.id == model)
                {
                    o.name = it.name;
                    break;
                }
        if (kind == Kind::Ped)
            for (const trainer::lists::Item &it : trainer::lists::peds())
                if (it.id == model)
                {
                    o.name = it.name;
                    break;
                }
        for (const newids::NewModel &m : newids::models()) // a new model of a mod: its name, its mod
            if (m.kind == what && (m.ideId == model || m.pcId == model))
            {
                o.name = m.name;
                o.source = m.mod;
                break;
            }
        if (o.source == "disc" && !o.name.empty())
            if (mods::ModDisc *md = mods::current())
            {
                const std::string lower = sa_util::lower(o.name);
                const auto pc = md->pcFiles();
                if (auto f = pc.find(lower + ".dff"); f != pc.end())
                    o.source = "replaced by " + f->second.mod;
                else if (imgToo && md->touchedImg(lower + ".dff"))
                    o.source = "replaced by a mod";
            }
        cache[key] = o;
        return o;
    }
}
