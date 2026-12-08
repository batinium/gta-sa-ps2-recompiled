// See sa_envpage.h.
#include "game/sa_envpage.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "platform/env_file.h"
#include "settings/settings.h"
#include "util/settings_rows.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace gtasa::envpage
{
    namespace
    {
        enum class Kind
        {
            OnOff,   // 1 on / 0 off
            Number,  // a few presets
        };

        struct Row
        {
            const char *name;
            const char *section;
            const char *label;
            const char *help;
            Kind kind;
            std::vector<int> presets; // Number
        };

        const std::vector<Row> &rows()
        {
            static const std::vector<Row> r = {
                {"SA_RAM_MB", "Memory", "Game memory override",
                 "Overrides System > Memory and limits > Game memory.",
                 Kind::Number, {32, 64, 128, 256}},
                {"SA_STREAM_CAP", "Memory", "Stream cap",
                 "Limit model streaming by free memory.", Kind::OnOff, {}},
                {"SA_HOST_TEX_DROP", "Memory", "Drop texture pixels",
                 "Free mod texture memory once the graphics card has it.",
                 Kind::OnOff, {}},
                {"SA_TEX_ARENA", "Memory", "Texture arena",
                 "Separate memory for textures, with 256 MB of game memory.", Kind::OnOff, {}},
                {"SA_TEX_ARENA_STREAM", "Memory", "Arena streaming",
                 "Count texture memory against model streaming.", Kind::OnOff, {}},
                {"SA_MEMPROBE", "Memory", "Memory probe",
                 "Collect memory details for bug reports.",
                 Kind::OnOff, {}},
                {"SA_TXD_DEDUPE", "Slots and lists", "Dedupe texture dictionaries",
                 "Reuse identical texture files to save slots.", Kind::OnOff, {}},
                {"SA_NEWIDS_TXD_SHARE", "Slots and lists", "Shared object dictionary",
                 "New mod objects share texture slots.", Kind::OnOff, {}},
                {"SA_ALPHA_EXTRA", "Slots and lists", "Extra alpha lists",
                 "Longer draw lists for busy city areas.", Kind::OnOff, {}},
                {"SA_MODDRAW_BUDGET_AUTO", "Mod drawing", "Budget follows RAM",
                 "Size mod model memory to this computer.", Kind::OnOff, {}},
                {"SA_MODDRAW_BUDGET_MB", "Mod drawing", "Budget in MB",
                 "Fixed memory for mod models, in MB.", Kind::Number,
                 {768, 1536, 2048, 4096, 8192}},
                {"SA_MODDRAW_WORKERS", "Mod drawing", "Loader threads",
                 "How many threads load mod models.", Kind::Number,
                 {1, 2, 3, 4, 6, 8}},
                {"SA_MODDRAW_MATLIT", "Mod drawing", "Vehicle lighting",
                 "Better lighting on HD vehicle parts.", Kind::OnOff, {}},
                {"SA_MODDRAW_CHASSIS_VLO", "Mod drawing", "Vehicle far chassis",
                 "Draw the low detail chassis of HD vehicles.", Kind::OnOff, {}},
                {"SA_MODDRAW_ENV_TME", "Mod drawing", "Vehicle env texture fix",
                 "Fixes dark bonnets and doors on some HD cars.",
                 Kind::OnOff, {}},
                {"SA_MENU_COMPACT", "Menus", "Compact menus",
                 "Smaller menus on short screens.", Kind::OnOff, {}},
            };
            return r;
        }

        std::filesystem::path g_file;
        bool g_synced = false; // the menu has read the file (refresh()): from then on a changed row is a player's edit

        // The file's value of `name` as a number, -1 when the line is absent or not a number.
        int fileValue(const char *name)
        {
            for (const auto &[n, v] : platform::readEnvFile(g_file))
                if (n == name)
                {
                    char *end = nullptr;
                    const long x = std::strtol(v.c_str(), &end, 10);
                    return (end && end != v.c_str() && *end == 0 && x >= 0) ? static_cast<int>(x) : -1;
                }
            return -1;
        }

        std::string label(const Row &r, int v)
        {
            if (v < 0)
                return "Default";
            if (r.kind == Kind::OnOff)
                return v ? "On" : "Off";
            return std::to_string(v);
        }
    }

    void registerSettings(const std::filesystem::path &envFile)
    {
        g_file = envFile;
        for (const Row &row : rows())
        {
            settings::Spec s = settings::Rows{"Overrides", row.section}.spec(
                std::string("env.") + row.name, row.label, std::string(row.help) + " Applies after a restart.",
                settings::Type::Choice, -1);
            s.transient = true; // lives in env.txt: never in sa.ini, never reset with the page
            s.choices.push_back({"Default", -1});
            if (row.kind == Kind::OnOff)
            {
                s.choices.push_back({"Off", 0});
                s.choices.push_back({"On", 1});
            }
            else
                for (int p : row.presets)
                    s.choices.push_back({std::to_string(p), p});
            const std::string name = row.name;
            const Row *rp = &row;
            s.read = [name, rp] {
                g_synced = true;
                const int v = fileValue(name.c_str());
                const auto &spec = settings::all();
                for (const settings::Spec &sp : spec)
                    if (sp.key == "env." + name)
                    {
                        const bool known = std::any_of(sp.choices.begin(), sp.choices.end(), [v](const settings::Choice &c) { return c.value == v; });
                        if (!known) // a number typed into the file by hand: the row shows it
                        {
                            auto choices = sp.choices;
                            choices.push_back({label(*rp, v) + " (from the file)", v});
                            settings::setChoices(sp.key, std::move(choices));
                        }
                    }
                return v;
            };
            s.onChange = [name](int v) {
                if (!g_synced || fileValue(name.c_str()) == v)
                    return; // start-up (applyAll) or nothing new: never rewrite the file for that
                const std::string text = std::to_string(v);
                if (!platform::writeEnvFileValue(g_file, name, v < 0 ? nullptr : &text))
                    std::fprintf(stderr, "[env] could not write %s\n", g_file.string().c_str());
                else
                    std::fprintf(stderr, "[env] %s %s in %s (applies after a restart)\n", name.c_str(), v < 0 ? "removed" : ("= " + text).c_str(), g_file.string().c_str());
            };
            // a variable of the real environment wins over the file: the row cannot change it
            s.locked = [name] { return platform::fromRealEnvironment(name); };
            s.lockedValueFn = [name] {
                const auto e = sa_env::optInt(name.c_str());
                return e ? std::max(0, *e) : -1;
            };
            s.lockedNote = "Set by the system environment for this run.";
            settings::add(std::move(s));
        }
        settings::setPageNote("Overrides", [] {
            const auto all = platform::readEnvFile(g_file);
            int other = 0;
            for (const auto &kv : all)
                if (std::none_of(rows().begin(), rows().end(), [&](const Row &r) { return kv.first == r.name; }))
                    ++other;
            std::string t = "Changes apply after a restart";
            if (other)
                t += "; " + std::to_string(other) + " more line(s) in the file are edited there";
            return t;
        });
    }
}
