// [sa] See sa_mods_merge.h.
#include "game/sa_mods_merge.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "game/sa_mod_datafiles.h" // [sa] Kind::DataFile
#include "game/sa_wideids.h"       // [sa] kCarColsCapacity / kCarColsByteLimit
#include "util/str.h"              // lower / join: the shared string helpers

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <unordered_map>

namespace gtasa::mods::merge
{
    namespace
    {
        using sa_util::lower;

        std::vector<std::string> splitLines(const std::vector<uint8_t> &bytes)
        {
            std::vector<std::string> out;
            std::string cur;
            for (uint8_t b : bytes)
            {
                if (b == '\n')
                {
                    if (!cur.empty() && cur.back() == '\r')
                        cur.pop_back();
                    out.push_back(std::move(cur));
                    cur.clear();
                }
                else
                    cur.push_back(static_cast<char>(b));
            }
            if (!cur.empty())
            {
                if (cur.back() == '\r')
                    cur.pop_back();
                out.push_back(std::move(cur));
            }
            return out;
        }

        // Fields of a line: split at white space and commas; the comment part (from `comment` on) dropped.
        std::vector<std::string> fields(const std::string &line, char comment)
        {
            std::vector<std::string> out;
            std::string cur;
            for (char c : line)
            {
                if (comment && c == comment)
                    break;
                if (c == ' ' || c == '\t' || c == ',' || c == '\r')
                {
                    if (!cur.empty())
                        out.push_back(std::move(cur)), cur.clear();
                }
                else
                    cur.push_back(c);
            }
            if (!cur.empty())
                out.push_back(std::move(cur));
            return out;
        }

        // comparison form: lower case, numbers by value (0.70 == 0.7), single spaces
        std::string joined(const std::vector<std::string> &f)
        {
            std::string s;
            for (const std::string &x : f)
            {
                std::string t = lower(x);
                char *end = nullptr;
                const double d = std::strtod(t.c_str(), &end);
                if (!t.empty() && end && *end == 0 && (std::isdigit(static_cast<unsigned char>(t[0])) || t[0] == '-' || t[0] == '.' || t[0] == '+'))
                {
                    char buf[40];
                    std::snprintf(buf, sizeof buf, "%.9g", d);
                    t = buf;
                }
                s += (s.empty() ? "" : " ") + t;
            }
            return s;
        }

        char commentChar(Kind k)
        {
            switch (k)
            {
            case Kind::Handling: return 0; // ';' only at the start of a line (handled in classify)
            default: return '#';
            }
        }

        // A weapon / handling marker: a first field that is not a name (%, !, $, ^, the pound sign in Latin-1 or UTF-8, &)
        bool isMarker(const std::string &f)
        {
            if (f.empty() || f.size() > 2)
                return false;
            const unsigned char c = static_cast<unsigned char>(f[0]);
            return !(std::isalnum(c) || c == '_');
        }

        bool isSectionWord(const std::vector<std::string> &f, const std::string &line)
        {
            if (f.size() != 1) // (commas around the one word are a spreadsheet's padding)
                return false;
            const std::string &w = f[0];
            if (w.empty() || w.size() > 8)
                return false;
            for (char c : w)
                if (!std::isalnum(static_cast<unsigned char>(c)))
                    return false;
            return !std::isdigit(static_cast<unsigned char>(w[0]));
        }

        // One line's role: a key (merge unit) and the group it belongs to (where added keys are inserted).
        struct Line
        {
            std::string text;   // as in the file
            std::string key;    // empty: not a record (comment, blank, section header, end)
            std::string group;  // section / record type
            std::string value;  // normalized fields (comparison)
            size_t nfields = 0; // number of fields (the column count)
        };

        struct Parser
        {
            Kind kind;
            std::string section;
            std::unordered_map<std::string, int> seen; // occurrence counts (weapon skill levels, carcols col index)

            Line classify(const std::string &text)
            {
                Line l;
                l.text = text;
                const char cc = commentChar(kind);
                size_t first = text.find_first_not_of(" \t");
                if (first == std::string::npos)
                    return l;
                if (kind == Kind::Handling && text[first] == ';')
                    return l;
                if (cc && text[first] == cc)
                    return l;
                std::vector<std::string> f = fields(text, cc);
                if (f.empty())
                    return l;
                l.value = joined(f);
                l.nfields = f.size();
                switch (kind)
                {
                case Kind::Handling:
                {
                    if (isMarker(f[0]))
                    {
                        // "% PREDATOR ..." or "^ 0 ...": a marker field, then the name / id
                        if (f.size() < 2)
                            return l;
                        l.group = f[0];
                        l.key = f[0] + lower(f[1]);
                    }
                    else if (f[0].size() > 1 && isMarker(f[0].substr(0, 1)))
                    {
                        l.group = f[0].substr(0, 1); // "%PREDATOR" written without a space
                        l.key = l.group + lower(f[0].substr(1));
                    }
                    else
                    {
                        l.group = "car";
                        l.key = lower(f[0]);
                    }
                    return l;
                }
                case Kind::Weapon:
                {
                    if (lower(f[0]) == "endweapondata")
                        return l;
                    if (!isMarker(f[0]) || f.size() < 2)
                        return l;
                    l.group = f[0];
                    const std::string base = f[0] + lower(f[1]);
                    // gun lines ("$"): the skill level (field P) names the line, so a mod that ships only the STD line does not
                    // become occurrence 0 (= the POOR line); other markers count occurrences
                    if (f[0] == "$" && f.size() > 14 && f[14].size() == 1 && std::isdigit(static_cast<unsigned char>(f[14][0])))
                        l.key = base + "#s" + f[14];
                    else
                        l.key = base + "#" + std::to_string(seen[base]++);
                    return l;
                }
                case Kind::GtaDat:
                    l.group = lower(f[0]);
                    l.key = l.value;
                    return l;
                case Kind::Ide:
                case Kind::CarCols:
                case Kind::CarMods:
                {
                    if (isSectionWord(f, text))
                    {
                        const std::string w = lower(f[0]);
                        section = w == "end" ? std::string() : w;
                        return l;
                    }
                    if (section.empty())
                        return l; // outside a section: kept as text, never merged
                    l.group = section;
                    if (kind == Kind::Ide)
                    {
                        static const char *keyed[] = {"objs", "tobj", "anim", "cars", "peds", "weap", "hier", "txdp"};
                        const bool byId = std::any_of(std::begin(keyed), std::end(keyed), [&](const char *s) { return section == s; });
                        l.key = section + ":" + (byId ? lower(f[0]) : l.value);
                    }
                    else if (kind == Kind::CarCols && section == "col")
                        l.key = "col:" + std::to_string(seen["col"]++);
                    else
                        l.key = section + ":" + lower(f[0]);
                    return l;
                }
                case Kind::None:
                case Kind::DataFile:
                    break;
                }
                return l;
            }
        };

        std::vector<Line> parse(Kind kind, const std::vector<uint8_t> &bytes)
        {
            Parser p{kind, {}, {}};
            std::vector<Line> out;
            for (const std::string &t : splitLines(bytes))
                out.push_back(p.classify(t));
            return out;
        }

        // Records whose column count is fixed by the game's format: a mod line made for another version of the game (PC data with
        // other columns) would be read shifted, so such a line is never applied.
        bool columnsChecked(Kind k, const std::string &group)
        {
            if (k == Kind::Handling || k == Kind::Weapon)
                return true;
            if (k == Kind::Ide)
                return group == "cars" || group == "peds" || group == "weap";
            return false;
        }
        bool sectioned(Kind k) { return k == Kind::Ide || k == Kind::CarCols || k == Kind::CarMods; }

        // [sa] the guards of Context (sa_mods_merge.h). false: the line is refused. May rewrite l.text / l.value.
        bool isInt(const std::string &t)
        {
            size_t i = t.size() > 1 && (t[0] == '-' || t[0] == '+') ? 1 : 0;
            if (i >= t.size())
                return false;
            for (; i < t.size(); ++i)
                if (!std::isdigit(static_cast<unsigned char>(t[i])))
                    return false;
            return true;
        }
        // [sa] The weapon of the disc a weapon.dat line with a name of its own is most like: the same kind of line and slot, then the same fire type,
        // animation group and flags. Slots 1 to 9 are weapons to hit, shoot and throw with. base "": the name is the game's own. false: none.
        bool weaponBase(const std::vector<std::vector<std::string>> &disc, const std::vector<std::string> &f, std::string &base)
        {
            int best = 0;
            for (const auto &d : disc)
            {
                if (d.size() > 1 && lower(d[1]) == lower(f[1]))
                    return base.clear(), true;
                if (d.size() < 9 || f.size() < 9 || (d[0] == "$") != (f[0] == "$") || d[7] != f[7] || std::atoi(f[7].c_str()) < 1 || std::atoi(f[7].c_str()) > 9)
                    continue;
                const auto same = [&](size_t c) { return c < d.size() && c < f.size() && lower(d[c]) == lower(f[c]); };
                const int score = 1 + 8 * same(2) + 4 * same(8) + 2 * same(f[0] == "$" ? 25 : 10);
                if (score > best)
                    best = score, base = d[1];
            }
            return best > 0;
        }

        bool guardLine(Kind kind, Line &l, const Line *baseLine, const Context &ctx, const std::string &mod, Result &r)
        {
            if (!ctx.guards)
                return true;
            auto note = [&](const std::string &what) {
                ++r.guarded;
                r.guardNotes.push_back(mod + ": '" + l.key + "' " + what);
            };
            std::vector<std::string> f = fields(l.text, commentChar(kind));
            bool rewrite = false;
            if (kind == Kind::Ide && l.group == "cars" && (f.size() == 15 || f.size() == 11))
            {
                static const int intCols[] = {0, 8, 9, 11, 14};
                for (int c : intCols)
                    if (c < static_cast<int>(f.size()) && !isInt(f[c]))
                    {
                        note("refused: column " + std::to_string(c + 1) + " '" + f[c] + "' is not an integer (the game would stop reading the line there)");
                        return false;
                    }
                // [sa] new IDs: CModelInfo::AddVehicleModel 0x28BC40 has no bound check and its store (0x798C20, 0xB8 bytes an entry)
                // holds 212 vehicles, all of them the disc's (400-611): a vehicle id the disc does not have would be written past it
                if (!baseLine)
                {
                    std::string why;
                    if (!ctx.newVehicle)
                    {
                        note("refused: a new vehicle id (the PS2 game holds 212 vehicle models, all used by the disc's; see MODS_IDS.md)");
                        return false;
                    }
                    const std::string before = sa_util::join(f, ", ");
                    if (!ctx.newVehicle(f, why))
                    {
                        note("refused: a new vehicle: " + why);
                        return false;
                    }
                    if (sa_util::join(f, ", ") != before)
                    {
                        note("new vehicle: " + why);
                        l.key = "cars:" + lower(f[0]);
                        rewrite = true;
                    }
                    else
                        note("new vehicle " + f[1] + " (id " + f[0] + ")" + (why.empty() ? "" : ": " + why));
                    --r.guarded; // a note, not a change of the mod's line
                }
                if (baseLine)
                {
                    const std::vector<std::string> bf = fields(baseLine->text, commentChar(kind));
                    if (bf.size() == f.size())
                    {
                        if (lower(f[3]) != lower(bf[3]))
                        {
                            note("type " + f[3] + " -> " + bf[3] + " (the disc's model is of that type)");
                            f[3] = bf[3];
                            rewrite = true;
                        }
                        if (std::atoi(f[8].c_str()) < 0)
                        {
                            note("frequency " + f[8] + " -> " + bf[8] + " (the disc's)");
                            f[8] = bf[8];
                            rewrite = true;
                        }
                        if (f.size() == 15 && std::atoi(f[11].c_str()) < -1)
                        {
                            note("wheel model " + f[11] + " -> " + bf[11] + " (the disc's)");
                            f[11] = bf[11];
                            rewrite = true;
                        }
                    }
                }
            }
            else if (kind == Kind::Ide && l.group == "peds" && !baseLine && ctx.newPed) // [sa] new people
            {
                std::string why;
                const std::string before = sa_util::join(f, ", ");
                if (!ctx.newPed(f, why))
                {
                    note("refused: a new pedestrian: " + why);
                    return false;
                }
                note("new pedestrian " + f[1] + " (id " + f[0] + "): " + why);
                --r.guarded;
                if (sa_util::join(f, ", ") != before)
                {
                    l.key = "peds:" + lower(f[0]);
                    rewrite = true;
                }
            }
            // [sa] "^" lines are animation groups, named by a number. The bike, boat and aircraft lines ("!", "%", "$") too: the loader takes
            // the table's end for a name it does not find, and writes the row behind the table
            else if (kind == Kind::Handling && l.group != "^" && !baseLine && ctx.handlingNames && !f.empty())
            {
                std::string up = l.group == "car" ? f[0] : l.key.substr(l.group.size());
                for (char &c : up)
                    c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                const bool own = ctx.newHandling && std::find(ctx.newHandling->begin(), ctx.newHandling->end(), up) != ctx.newHandling->end();
                if (!own && std::find(ctx.handlingNames->begin(), ctx.handlingNames->end(), up) == ctx.handlingNames->end())
                {
                    note("refused: a new handling name (the game's handling table has the disc's names, and those of the vehicles the mods add)");
                    return false;
                }
            }
            else if (kind == Kind::Ide && l.group == "weap" && f.size() >= 4 && (ctx.animBlocks || ctx.weaponFree >= 0)) // [sa] WEAPIDE (Context::weaponFree / animBlocks)
            {
                const std::vector<std::string> bf = baseLine ? fields(baseLine->text, commentChar(kind)) : std::vector<std::string>{};
                if (baseLine && bf.size() >= 4)
                {
                    if (lower(f[1]) != lower(bf[1]) || lower(f[2]) != lower(bf[2]))
                    {
                        note("model / texture " + f[1] + " / " + f[2] + " -> " + bf[1] + " / " + bf[2] + " (the disc's model of that id is what the game streams)");
                        f[1] = bf[1];
                        f[2] = bf[2];
                        rewrite = true;
                    }
                }
                const std::string anim = lower(f[3]);
                if (ctx.animBlocks && anim != "null" && std::find(ctx.animBlocks->begin(), ctx.animBlocks->end(), anim) == ctx.animBlocks->end())
                {
                    if (!baseLine || bf.size() < 4)
                    {
                        note("refused: a new weapon with animation file '" + f[3] + "', which the PS2 game does not have");
                        return false;
                    }
                    note("animation file " + f[3] + " -> " + bf[3] + " (no animation file '" + f[3] + "' on the PS2: a PC animation add-on's group)");
                    f[3] = bf[3];
                    rewrite = true;
                }
                if (!baseLine && ctx.newWeapon)
                {
                    std::string why;
                    const std::string before = f[0];
                    if (!ctx.newWeapon(mod, f, why))
                    {
                        note("refused: a new weapon: " + why);
                        return false;
                    }
                    if (f[0] != before)
                    {
                        note("new weapon " + f[1] + ": " + why);
                        --r.guarded; // a note, not a change of the mod's line
                        l.key = "weap:" + f[0];
                        rewrite = true;
                    }
                }
            }
            else if (kind == Kind::Weapon && ctx.weaponModel && f.size() >= 7 && (f[0] == "$" || lower(f[2]) == "melee")) // [sa] new weapon ids
            {
                std::string base;
                if (!baseLine && ctx.weaponNames && !weaponBase(*ctx.weaponNames, f, base))
                {
                    note(ctx.newWeaponType ? "refused: a new weapon in slot " + (f.size() > 7 ? f[7] : "?") + ", where the game has no weapon of its kind to make it from"
                                           : "refused: a new weapon name (the game's list of weapons is fixed; a new weapon model is used through the line of one of them)");
                    return false;
                }
                const std::vector<std::string> bf = baseLine ? fields(baseLine->text, commentChar(kind)) : std::vector<std::string>{};
                for (const size_t c : {size_t(5), size_t(6)})
                {
                    const int id = std::atoi(f[c].c_str());
                    if (!isInt(f[c]) || id <= 0 || (bf.size() > c && bf[c] == f[c]))
                        continue;
                    const int to = ctx.weaponModel(mod, id);
                    if (to == id)
                        continue;
                    if (to < 0 && bf.size() <= c)
                    {
                        note("refused: model " + f[c] + " is no weapon model");
                        return false;
                    }
                    const std::string v = to < 0 ? bf[c] : std::to_string(to);
                    note("model " + f[c] + " -> " + v + (to < 0 ? " (the disc's: no weapon model has that id)" : " (the id its new weapon got)"));
                    f[c] = v;
                    rewrite = true;
                }
                for (const size_t c : {size_t(5), size_t(6)})
                    if (ctx.weaponSwap && bf.size() > c && bf[c] != f[c] && std::atoi(bf[c].c_str()) > 0 && std::atoi(f[c].c_str()) > 0)
                        ctx.weaponSwap(std::atoi(bf[c].c_str()), std::atoi(f[c].c_str()));
                if (!base.empty())
                {
                    std::string why = "new weapon names are switched off (SA_NEWIDS_WEAPON_TYPES=0); a new weapon model is used through the line of a weapon the game has";
                    if (!ctx.newWeaponType || !ctx.newWeaponType(mod, f[1], base, why))
                    {
                        note("refused: " + why);
                        return false;
                    }
                    note("new weapon " + f[1] + ": a variant of " + base);
                    --r.guarded; // a note, not a change of the mod's line
                }
            }
            else if (kind == Kind::Ide && (l.group == "objs" || l.group == "tobj") && f.size() >= 3 && lower(f[2]) == "vehshare")
            {
                note("txd vehshare -> vehicle (no vehshare dictionary on the disc)");
                f[2] = "vehicle";
                rewrite = true;
            }
            else if (kind == Kind::CarCols && l.group == "col" && l.key.size() > 4)
            {
                const bool wideOn = sa_env::flagExact("SA_CARCOLS_WIDE", true);
                const int cap = (wideOn && gtasa::wideids::kCarColsCapacity > 128u)
                                    ? static_cast<int>(std::min(gtasa::wideids::kCarColsCapacity, gtasa::wideids::kCarColsByteLimit))
                                    : 128;
                if (std::atoi(l.key.c_str() + 4) >= cap)
                {
                    note(cap == 128 ? "refused: the game's colour table holds 128 colours"
                                    : "refused: vehicle colour index >= 256 cannot fit in uint8_t (table has 400 slots, 256 byte-indexable)");
                    return false;
                }
            }
            else if (kind == Kind::CarMods && l.group == "mods" && !f.empty())
            {
                if (ctx.vehicles && std::find(ctx.vehicles->begin(), ctx.vehicles->end(), lower(f[0])) == ctx.vehicles->end())
                {
                    note("refused: no vehicle '" + f[0] + "' in vehicles.ide");
                    return false;
                }
                // [sa] E5: stock holds 16 parts (+ hydraulics + stereo = 18 slots); a recompile with SA_CARMODS_WIDE keeps
                // up to kCarmodsSlots - 2 parts (the rest in a host side table); env SA_CARMODS_WIDE=0 is the stock count.
                const bool carmodsWide = [] {
                    if (gtasa::wideids::kCarmodsSlots <= gtasa::wideids::kCarmodsInlineSlots)
                        return false;
                    return sa_env::flagExact("SA_CARMODS_WIDE", true);
                }();
                const size_t maxParts = carmodsWide ? gtasa::wideids::kCarmodsSlots - 2u : 16u;
                if (f.size() > maxParts + 1)
                {
                    note("parts cut to " + std::to_string(maxParts) + " (of " + std::to_string(f.size() - 1) + "): the game holds " +
                         std::to_string(maxParts) + " a vehicle");
                    f.resize(maxParts + 1);
                    rewrite = true;
                }
                // [sa] the guest LoadLine (0x3C70A0) reads at most 512 bytes (511 chars) of a carmods.dat line; a longer line is
                // split and the cut token repeats the previous part id. Drop whole trailing parts until the line fits 500 chars
                // (the model name stays first). SA_CARMODS_LINECUT=0 keeps the lines as they are.
                if (sa_env::flagExact("SA_CARMODS_LINECUT", true))
                {
                    constexpr size_t kMaxLine = 500;
                    const size_t before = f.size() - 1;
                    while (f.size() > 1 && sa_util::join(f, ", ").size() > kMaxLine)
                        f.pop_back();
                    if (f.size() - 1 != before)
                    {
                        note("line too long for the game's 512-byte line reader: dropped " + std::to_string(before - (f.size() - 1)) +
                             " trailing parts of '" + f[0] + "' (kept " + std::to_string(f.size() - 1) + " of " + std::to_string(before) + ", line limit " +
                             std::to_string(kMaxLine) + " chars)");
                        rewrite = true;
                    }
                }
            }
            if (rewrite)
            {
                l.text = sa_util::join(f, kind == Kind::Weapon ? "\t" : ", ");
                l.value = joined(f);
                l.nfields = f.size();
            }
            return true;
        }
    } // namespace

    Kind kindOf(const std::string &discPath)
    {
        const std::string p = lower(discPath);
        const size_t slash = p.rfind('/');
        const std::string leaf = slash == std::string::npos ? p : p.substr(slash + 1);
        auto ends = [&](const char *s) {
            const std::string e = s;
            return leaf.size() >= e.size() && leaf.compare(leaf.size() - e.size(), e.size(), e) == 0;
        };
        if (leaf == "handling.cfg")
            return Kind::Handling;
        if (ends(".ide"))
            return Kind::Ide;
        if (leaf == "carcols.dat")
            return Kind::CarCols;
        if (leaf == "carmods.dat")
            return Kind::CarMods;
        if (leaf == "weapon.dat")
            return Kind::Weapon;
        if (leaf == "gta.dat")
            return Kind::GtaDat;
        if (datafiles::handles(discPath)) // [sa] timecyc.dat, ped.dat, melee.dat ... (sa_mod_datafiles.h)
            return Kind::DataFile;
        return Kind::None;
    }

    const char *kindName(Kind kind)
    {
        switch (kind)
        {
        case Kind::Handling: return "handling";
        case Kind::Ide: return "ide";
        case Kind::CarCols: return "carcols";
        case Kind::CarMods: return "carmods";
        case Kind::Weapon: return "weapon";
        case Kind::GtaDat: return "gta.dat";
        case Kind::DataFile: return "data file";
        case Kind::None: break;
        }
        return "none";
    }

    Result run(Kind kind, const std::vector<uint8_t> &baseBytes, const std::vector<Source> &mods, const Context &ctxIn)
    {
        Context ctx = ctxIn;
        if (sa_env::off("SA_MODS_GUARDS"))
            ctx.guards = false;
        if (kind == Kind::DataFile) // [sa] its own module (sa_mod_datafiles.cpp)
            return datafiles::run(ctx.discPath, baseBytes, mods, ctx);
        Result r;
        std::vector<Line> base = parse(kind, baseBytes);
        std::vector<std::vector<std::string>> weaponNames; // [sa] Context::weaponNames
        if (kind == Kind::Weapon && ctx.weaponModel)
        {
            for (const Line &l : base)
                if (const auto f = l.key.empty() ? std::vector<std::string>{} : fields(l.text, commentChar(kind)); f.size() > 1)
                    weaponNames.push_back(f);
            ctx.weaponNames = &weaponNames;
        }
        std::unordered_map<std::string, size_t> baseAt; // key -> line index (first occurrence)
        std::unordered_map<std::string, size_t> groupEnd; // group -> index of its last keyed line
        std::unordered_map<std::string, std::map<size_t, int>> groupCols; // group -> column count -> lines
        // [sa] vehicles.ide: a boat's line has no wheel columns (11 instead of 15), so a new vehicle is measured by the disc's of its type
        auto typeGroup = [&](const Line &l) {
            const std::vector<std::string> f = kind == Kind::Ide && l.group == "cars" ? fields(l.text, commentChar(kind)) : std::vector<std::string>();
            return f.size() > 3 ? "cars:" + lower(f[3]) : std::string();
        };
        for (size_t i = 0; i < base.size(); ++i)
        {
            if (base[i].key.empty())
                continue;
            baseAt.emplace(base[i].key, i);
            groupEnd[base[i].group] = i;
            ++groupCols[base[i].group][base[i].nfields];
            if (const std::string type = typeGroup(base[i]); !type.empty())
                ++groupCols[type][base[i].nfields];
        }
        auto commonCols = [&](const std::string &group) -> size_t {
            size_t best = 0;
            int n = 0;
            for (const auto &[cols, count] : groupCols[group])
                if (count > n)
                    best = cols, n = count;
            return best;
        };

        struct Win
        {
            std::string text, value, mod;
        };
        std::unordered_map<std::string, Win> changed;           // key in the base, changed by a mod
        std::map<std::string, std::vector<std::string>> addedOrder; // group -> added keys in first-seen order
        std::unordered_map<std::string, Win> added;             // key -> the line (later mod wins)
        r.shares.resize(mods.size());
        for (const Source &s : mods)
        {
            Result::Share &own = r.shares[static_cast<size_t>(&s - mods.data())];
            if (!s.bytes)
                continue;
            for (Line &l : parse(kind, *s.bytes))
            {
                if (l.key.empty())
                    continue;
                auto b = baseAt.find(l.key);
                if (!guardLine(kind, l, b != baseAt.end() ? &base[b->second] : nullptr, ctx, s.mod, r))
                    continue;
                if (columnsChecked(kind, l.group))
                {
                    const size_t want = b != baseAt.end() ? base[b->second].nfields : commonCols(l.group);
                    const std::string type = b == baseAt.end() ? typeGroup(l) : std::string();
                    if (want && l.nfields != want && (type.empty() || l.nfields != commonCols(type)))
                    {
                        ++r.misfits, ++own.misfits;
                        r.notes.push_back("misfit " + s.mod + ": '" + l.key + "' has " + std::to_string(l.nfields) + " columns, the PS2 game's format has " +
                                          std::to_string(want) + ": line not applied");
                        continue;
                    }
                }
                if (b != baseAt.end())
                {
                    if (base[b->second].value == l.value)
                        continue; // the disc's value: does not dominate
                    auto c = changed.find(l.key);
                    if (c != changed.end() && c->second.value != l.value)
                    {
                        ++r.conflicts;
                        r.notes.push_back(l.key + ": changed by " + c->second.mod + " and " + s.mod + ", " + s.mod + " wins");
                    }
                    ++own.changed;
                    changed[l.key] = Win{l.text, l.value, s.mod};
                    continue;
                }
                auto a = added.find(l.key);
                // [sa] WEAPIDE: the PS2's weapon model store has ctx.weaponFree entries left after the disc's (Context)
                if (a == added.end() && kind == Kind::Ide && l.group == "weap" && ctx.guards && ctx.weaponFree >= 0 &&
                    [&] { const auto w = addedOrder.find("weap"); return w == addedOrder.end() ? 0 : static_cast<int>(w->second.size()); }() >= ctx.weaponFree)
                {
                    ++r.guarded;
                    r.guardNotes.push_back(s.mod + ": '" + l.key + "' refused: a new weapon id, and the weapon model store has " + std::to_string(ctx.weaponFree) +
                                           " places left after the disc's (one more would be written past it)");
                    continue;
                }
                if (a == added.end())
                    addedOrder[l.group].push_back(l.key);
                else if (a->second.value != l.value)
                {
                    ++r.conflicts;
                    r.notes.push_back(l.key + ": added by " + a->second.mod + " and " + s.mod + ", " + s.mod + " wins");
                }
                ++own.added;
                added[l.key] = Win{l.text, l.value, s.mod};
            }
        }

        // write: the base with changed lines replaced; added lines after the last line of their group
        std::unordered_map<size_t, std::vector<std::string>> after; // base index -> lines to insert after it
        std::vector<std::pair<std::string, std::vector<std::string>>> tail; // groups the base does not have
        for (const auto &[group, keys] : addedOrder)
        {
            std::vector<std::string> lines;
            for (const std::string &k : keys)
                lines.push_back(added[k].text);
            r.added += lines.size();
            auto g = groupEnd.find(group);
            if (g != groupEnd.end())
                for (std::string &t : lines)
                    after[g->second].push_back(std::move(t));
            else
                tail.emplace_back(group, std::move(lines));
        }
        std::string out;
        auto put = [&](const std::string &t) {
            out += t;
            out += "\r\n";
        };
        for (size_t i = 0; i < base.size(); ++i)
        {
            const Line &l = base[i];
            auto c = l.key.empty() ? changed.end() : changed.find(l.key);
            if (c != changed.end() && baseAt[l.key] == i)
            {
                put(c->second.text);
                ++r.changed;
            }
            else
                put(l.text);
            if (auto a = after.find(i); a != after.end())
                for (const std::string &t : a->second)
                    put(t);
        }
        for (const auto &[group, lines] : tail)
        {
            if (sectioned(kind))
                put(group);
            for (const std::string &t : lines)
                put(t);
            if (sectioned(kind))
                put("end");
        }
        r.bytes.assign(out.begin(), out.end());
        return r;
    }

    // [sa] WEAPIDE: the records of an IDE file's `weap` sections go to `weap` (as a `weap` ... `end` file), every other line
    // (other sections, comments, section words) to `keep`; `lines` = records moved
    void splitSection(const std::vector<uint8_t> &in, const std::string &name, std::vector<uint8_t> &keep, std::vector<uint8_t> &moved, size_t &lines)
    {
        lines = 0;
        keep.clear();
        moved.clear();
        std::vector<uint8_t> recs;
        std::string section;
        size_t p = 0;
        while (p < in.size())
        {
            size_t q = p;
            while (q < in.size() && in[q] != '\n')
                ++q;
            const size_t end = q < in.size() ? q + 1 : q;
            std::string t(reinterpret_cast<const char *>(in.data()) + p, q - p);
            if (const size_t h = t.find('#'); h != std::string::npos)
                t.resize(h);
            const size_t a = t.find_first_not_of(" \t\r");
            std::string w = a == std::string::npos ? std::string() : lower(t.substr(a));
            w.erase(w.find_last_not_of(", \t\r") + 1); // "weap,,,," is a section line too
            bool out = false;
            if (!w.empty() && w.find_first_of(", \t") == std::string::npos && !std::isdigit(static_cast<unsigned char>(w[0])))
                section = w == "end" ? std::string() : w;
            else if (section == name && !w.empty() && std::isdigit(static_cast<unsigned char>(w[0])))
                out = true;
            auto &dst = out ? recs : keep;
            dst.insert(dst.end(), in.begin() + static_cast<std::ptrdiff_t>(p), in.begin() + static_cast<std::ptrdiff_t>(end));
            if (out)
            {
                if (dst.back() != '\n')
                    dst.push_back('\n');
                ++lines;
            }
            p = end;
        }
        if (!lines)
            return;
        const std::string head = name + "\r\n", tail = "end\r\n";
        moved.assign(head.begin(), head.end());
        moved.insert(moved.end(), recs.begin(), recs.end());
        moved.insert(moved.end(), tail.begin(), tail.end());
    }
    void vehicleNames(const std::vector<uint8_t> &ide, std::vector<std::string> &out)
    {
        for (const Line &l : parse(Kind::Ide, ide))
            if (l.group == "cars")
            {
                const std::vector<std::string> f = fields(l.text, '#');
                if (f.size() > 1)
                    out.push_back(lower(f[1]));
            }
    }
}
