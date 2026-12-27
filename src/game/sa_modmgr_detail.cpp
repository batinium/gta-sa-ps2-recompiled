// [sa] See sa_modmgr_detail.h.
#include "game/sa_modmgr_detail.h"

#include "core/mods/mod_meta.h"
#include "ui/gametext.h"
#include "util/str.h"

#include <algorithm>
#include <map>
#include <set>

namespace gtasa::modmgr::detail
{
    namespace meta = ::core::modmeta; // the shared categories (core/mods/mod_meta.h)
    namespace
    {
        using Disc = mods::ModDisc;
        using FS = Disc::FileStatus;
        using sa_util::endsWith;
        using sa_util::lower;
        using sa_util::startsWith;

        bool isOne(const std::string &s, std::initializer_list<const char *> names)
        {
            for (const char *n : names)
                if (s == n)
                    return true;
            return false;
        }

        // PC code / PC CLEO data: not used here, the mod works without it (the same rule as the card and the verdict)
        bool isPcCode(const Disc::FileReport &f, const std::string &ext, const std::string &lrel)
        {
            if (isOne(ext, {".asi", ".dll", ".exe", ".cleo"}))
                return true;
            return f.status == FS::Unsupported && (startsWith(lrel, "cleo/") || f.detail.find("CLEO folder") != std::string::npos);
        }

        // The kind of one file; false = a document, a picture or the like: not a change to the game
        bool fileKind(const Disc::FileReport &f, Kind &out, bool &model)
        {
            model = false;
            const std::string lrel = lower(f.rel);
            const std::string ext = lower(f.ext.empty() && lrel.rfind('.') != std::string::npos ? lrel.substr(lrel.rfind('.')) : f.ext);
            if (ext == ".lua")
                return out = Kind::Lua, true;
            if (isOne(ext, {".cs", ".csa", ".csi", ".cs3", ".cs4", ".cm"}))
                return out = Kind::Cleo, true;
            if (isPcCode(f, ext, lrel))
                return out = Kind::PcPlugin, true;
            if (isOne(ext, {".fxt", ".gxt"}))
                return out = Kind::Text, true;
            if (ext == ".ifp")
                return out = Kind::Animation, true;
            meta::Category cat;
            if (!meta::classifyFile(f.rel, cat))
                return false;
            const bool modelExt = isOne(ext, {".dff", ".txd", ".col"});
            switch (cat)
            {
            case meta::Category::Vehicles:
                model = modelExt;
                out = modelExt ? Kind::Vehicle : Kind::Data;
                return true;
            case meta::Category::Weapons:
                model = modelExt;
                out = modelExt ? Kind::Weapon : Kind::Data;
                return true;
            case meta::Category::Peds:
                model = modelExt;
                out = modelExt ? Kind::Ped : Kind::Data;
                return true;
            case meta::Category::Maps: out = Kind::Map; return true;
            case meta::Category::Audio: out = Kind::Sound; return true;
            case meta::Category::UI: out = Kind::Texture; return true;
            case meta::Category::Scripts: out = Kind::Data; return true; // .scm / script.img: the story script
            case meta::Category::Other:
            default:
                if (isOne(ext, {".txd", ".png", ".dds", ".tga", ".bmp"}))
                    out = Kind::Texture;
                else if (isOne(ext, {".dat", ".cfg", ".ini"}))
                    out = Kind::Data;
                else
                    out = Kind::Other;
                return true;
            }
        }

        State stateOf(const Disc::FileReport &f, bool modEnabled)
        {
            if (!modEnabled || f.status == FS::Disabled)
                return State::Off;
            switch (f.status)
            {
            case FS::Loaded:
            case FS::Merged:
            case FS::Script: return State::Applied;
            case FS::PcFormat: return f.detail.find("loaded by") != std::string::npos ? State::Applied : State::NotUsed;
            case FS::Overridden: return State::Loses;
            default: return State::NotUsed;
            }
        }
        int rank(State s) // the best state of the files behind one thing wins
        {
            switch (s)
            {
            case State::Applied: return 0;
            case State::Loses: return 1;
            case State::Off: return 2;
            case State::NotUsed: return 3;
            }
            return 3;
        }
        std::string joinWords(const std::vector<std::string> &v, const char *sep = ", ") { return sa_util::join(v, sep); }
        void addUnique(std::vector<std::string> &v, const std::string &s)
        {
            if (!s.empty() && std::find(v.begin(), v.end(), s) == v.end())
                v.push_back(s);
        }
    }

    namespace
    {
        struct KindName
        {
            const char *label, *one, *many;
        };
        const KindName &kindWords(Kind k)
        {
            static const KindName names[kKindCount] = {
                {"Vehicles", "vehicle", "vehicles"},
                {"Peds / skins", "ped", "peds"},
                {"Weapons", "weapon", "weapons"},
                {"Maps (IDE / IPL)", "map file", "map files"},
                {"Textures", "texture", "textures"},
                {"Sounds", "sound", "sounds"},
                {"Animations", "animation file", "animation files"},
                {"Lua scripts", "Lua script", "Lua scripts"},
                {"CLEO scripts", "CLEO script", "CLEO scripts"},
                {"Data files", "data file", "data files"},
                {"Text (GXT / FXT)", "text file", "text files"},
                {"Other files", "other file", "other files"},
                {"PC code and CLEO data", "PC code / CLEO data file", "PC code / CLEO data files"}};
            const int i = static_cast<int>(k);
            return names[i >= 0 && i < kKindCount ? i : kKindCount - 1];
        }
    }
    const char *kindLabel(Kind k) { return kindWords(k).label; }
    const char *kindNoun(Kind k, int n) { return n == 1 ? kindWords(k).one : kindWords(k).many; }
    const char *stateText(State s) // dup-ok: a switch over this enum, not the renderer's backend names
    {
        switch (s)
        {
        case State::Applied: return "in use";
        case State::Loses: return "loses to another mod";
        case State::NotUsed: return "not used";
        case State::Off: return "mod is off";
        }
        return "";
    }

    std::string itemLineText(const Item &it) { return it.name + (it.what.empty() ? "" : "  -  " + it.what); }
    std::string itemMoreText(const Item &it)
    {
        std::string s = it.replaces;
        if (!it.rivals.empty())
            s += (s.empty() ? "" : ". ") + std::string(it.merged ? "Merged with: " : it.wins ? "Also changed by: " : "Another mod wins it: ") + joinWords(it.rivals) +
                 (it.merged ? "" : it.wins ? " (this mod wins)" : "");
        if (it.state != State::Applied)
            s += (s.empty() ? "" : ". ") + std::string(it.state == State::NotUsed ? "Not used" : it.state == State::Off ? "The mod is off" : "Loses") +
                 (it.note.empty() ? "" : ": " + it.note);
        return s;
    }

    std::string replacesText(const std::string &target, const std::string &modelNote)
    {
        if (target.empty())
            return "";
        const std::string t = lower(target);
        const std::string leaf = sa_util::leafName(target);
        const std::string note = modelNote.empty() ? "" : " (" + modelNote + ")";
        if (startsWith(t, "gta3.img/"))
            return "replaces the game's " + leaf + note;
        if (startsWith(t, "models/modadd.img/"))
            return "adds a new model, " + leaf + " (not in the game)";
        if (t == "host model drawer")
            return "PC model drawn by the host in place of the game's" + note;
        return "replaces the game's file " + target + note;
    }

    ModDetail buildDetail(const Disc::ModReport &mod, const std::vector<Disc::Conflict> &conflicts, const Resolver &resolve)
    {
        ModDetail d;
        // the conflicts this mod is part of, by asset
        std::map<std::string, size_t> conflictOf;
        for (const Disc::Conflict &cf : conflicts)
        {
            const bool wins = cf.winner == mod.name;
            const bool loses = std::find(cf.losers.begin(), cf.losers.end(), mod.name) != cf.losers.end();
            if (!wins && !loses)
                continue;
            ConflictLine l;
            l.target = cf.target, l.winner = cf.winner, l.wins = wins, l.merged = cf.merged, l.note = cf.note, l.by = cf.by;
            if (!wins)
                l.others.push_back(cf.winner);
            for (const std::string &o : cf.losers)
                if (o != mod.name)
                    l.others.push_back(o);
            conflictOf[lower(cf.target)] = d.conflicts.size();
            d.conflicts.push_back(std::move(l));
            if (!cf.merged)
                (wins ? d.wins : d.loses)++;
        }

        // things: a vehicle / weapon / ped is one thing however many files it has; every other file is a thing of its own
        std::map<std::string, Item> things;                 // key: kind + name (models) or kind + rel
        std::map<std::string, std::set<std::string>> parts; // key -> "model", "textures", "collision"
        std::vector<std::string> keys;
        for (const Disc::FileReport &f : mod.entries)
        {
            Kind k;
            bool model = false;
            if (!fileKind(f, k, model))
                continue;
            if (f.status == FS::Duplicate)
                continue; // a second copy inside the same mod: not a change of its own
            const std::string leaf = sa_util::leafName(f.rel);
            const std::string lleaf = lower(leaf);
            const std::string ext = lleaf.rfind('.') == std::string::npos ? "" : lleaf.substr(lleaf.rfind('.'));
            // the same rule as the verdict: PC installer packages, and an archive inside a mod that works, are not changes
            if (isOne(ext, {".ggm", ".tmm"}) || (mod.files > 0 && isOne(ext, {".zip", ".7z", ".rar"})))
                continue;
            std::string name = leaf, key, modelNote;
            if (model)
            {
                Named nm;
                const std::string stem = lleaf.substr(0, lleaf.size() - ext.size());
                if (resolve && resolve(leaf, nm))
                {
                    name = nm.name;
                    modelNote = nm.kind + (nm.id >= 0 ? " " + std::to_string(nm.id) : "");
                    if (nm.kind == "vehicle")
                        k = Kind::Vehicle;
                    else if (nm.kind == "weapon")
                        k = Kind::Weapon;
                    else if (nm.kind == "ped")
                        k = Kind::Ped;
                }
                else
                    name = stem;
                key = std::to_string(static_cast<int>(k)) + ":" + lower(name);
            }
            else
                key = std::to_string(static_cast<int>(k)) + "#" + lower(f.rel);
            auto it = things.find(key);
            if (it == things.end())
            {
                Item item;
                item.kind = k;
                item.name = name;
                item.state = stateOf(f, mod.enabled);
                it = things.emplace(key, std::move(item)).first;
                keys.push_back(key);
            }
            Item &item = it->second;
            const State st = stateOf(f, mod.enabled);
            if (rank(st) < rank(item.state))
                item.state = st;
            if (!item.files.empty() && item.files.find(leaf) == std::string::npos)
                item.files += ", ";
            if (item.files.find(leaf) == std::string::npos)
                item.files += leaf;
            if (model)
            {
                parts[key].insert(ext == ".dff" ? "model" : ext == ".txd" ? "textures" : "collision");
                if (item.replaces.empty() || (ext == ".dff" && !f.target.empty()))
                    item.replaces = replacesText(f.target, modelNote);
            }
            else
            {
                switch (k)
                {
                case Kind::Lua: item.what = "Lua script"; break;
                case Kind::Cleo: item.what = "CLEO script"; break;
                case Kind::PcPlugin:
                    item.what = isOne(ext, {".asi", ".dll", ".exe", ".cleo"}) ? TR_NOOP("Windows code: cannot run on this PS2 version") : TR_NOOP("CLEO script data, not installed (a script reads it itself)");
                    break;
                default: item.what = f.status == FS::Merged ? TR_NOOP("merged with the game's file") : f.target.empty() ? TR_NOOP("matches nothing in the game") : TR_NOOP("replaces the game's file"); break;
                }
                if (k == Kind::Data || k == Kind::Map || k == Kind::Text || k == Kind::Sound || k == Kind::Texture || k == Kind::Animation || k == Kind::Other)
                    item.replaces = replacesText(f.target, "");
                item.merged = f.status == FS::Merged;
            }
            if (item.state == State::NotUsed || item.state == State::Loses)
            {
                std::string why = f.detail;
                if (f.status == FS::Overridden && !f.by.empty())
                    why = "another mod wins it: " + f.by;
                if (item.note.empty() && !why.empty())
                    item.note = why;
            }
            // other mods in the same asset
            if (!f.target.empty())
                if (auto c = conflictOf.find(lower(f.target)); c != conflictOf.end())
                {
                    const ConflictLine &cl = d.conflicts[c->second];
                    for (const std::string &o : cl.others)
                        addUnique(item.rivals, o);
                    item.wins = item.wins || cl.wins;
                    if (!cl.wins && item.state == State::Applied && !cl.merged)
                        item.state = State::Loses;
                }
        }
        for (const auto &kv : parts)
        {
            Item &item = things[kv.first];
            std::vector<std::string> p(kv.second.begin(), kv.second.end());
            std::sort(p.begin(), p.end(), [](const std::string &a, const std::string &b) { return a == "model" || (b != "model" && a < b); });
            item.what = joinWords(p);
        }
        for (int ki = 0; ki < kKindCount; ++ki)
        {
            Group g;
            g.kind = static_cast<Kind>(ki);
            for (const std::string &key : keys)
                if (things[key].kind == g.kind)
                    g.items.push_back(things[key]);
            if (g.items.empty())
                continue;
            std::stable_sort(g.items.begin(), g.items.end(), [](const Item &a, const Item &b) { return lower(a.name) < lower(b.name); });
            if (g.kind == Kind::PcPlugin)
                d.pcOnly += static_cast<int>(g.items.size());
            else
                for (const Item &it : g.items)
                    d.notUsed += it.state == State::NotUsed ? 1 : 0;
            d.groups.push_back(std::move(g));
        }
        d.summary = summaryOf(d);
        return d;
    }

    std::vector<KindCount> kindCounts(const ModDetail &d, int maxKinds, int &hidden)
    {
        std::vector<KindCount> parts;
        hidden = 0;
        for (const Group &g : d.groups)
        {
            if (g.kind == Kind::PcPlugin)
                continue;
            int n = 0;
            for (const Item &it : g.items)
                n += it.state == State::NotUsed ? 0 : 1;
            if (n == 0)
                continue;
            if (static_cast<int>(parts.size()) >= maxKinds)
            {
                ++hidden;
                continue;
            }
            parts.push_back({g.kind, n});
        }
        return parts;
    }

    std::string summaryOf(const ModDetail &d, int maxKinds)
    {
        int hidden = 0;
        std::vector<std::string> parts;
        for (const KindCount &k : kindCounts(d, maxKinds, hidden))
            parts.push_back(std::to_string(k.n) + " " + kindNoun(k.kind, k.n));
        std::string s = joinWords(parts);
        if (hidden)
            s += (s.empty() ? "" : ", ") + std::string("+") + std::to_string(hidden) + " more kinds";
        return s;
    }
}
