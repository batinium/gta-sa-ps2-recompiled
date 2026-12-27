// [sa] See sa_profile.h.
#include "game/sa_profile.h"
#include "core/display/first_start.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "game/sa_profile_pick.h"
#include "game/sa_trainer.h"

#include "platform/platform.h"
#include "render/presenter.h"
#include "settings/look_registry.h"
#include "settings/settings.h"
#include "ui/gametext.h"
#include "util/settings_rows.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace gtasa::profile
{
    namespace
    {
        constexpr const char *kStateKey = "profile.first_pick"; // sa.ini: the profile the first start picked

        using core::display::firststart::devicePick;

        // `keepLook`: the settings of a look the player picked before the first start (the launcher) stay
        void apply(Level level, const char *why, bool keepLook = false)
        {
            for (const Value &v : values(level))
                if (!keepLook || !settings::look::partOfLook(v.key))
                    settings::set(v.key, v.value);
            std::fprintf(stderr, "[profile] %s applied (%s)\n", name(level), why);
            gtasa::trainer::notify(std::string("Performance profile: ") + name(level));
        }

        // which profile the current values are (kCustom: none)
        Level current()
        {
            for (Level l : {kBattery, kBalanced, kHigh})
            {
                bool all = true;
                for (const Value &v : values(l))
                    all = all && settings::value(v.key) == v.value;
                if (all)
                    return l;
            }
            return kCustom;
        }

        void addButton(Level level, const char *help)
        {
            settings::Spec s = settings::Rows{"Display", "Performance profile"}.spec(
                std::string("profile.") + (level == kBattery ? "battery" : level == kBalanced ? "balanced" : "high"), name(level),
                help, settings::Type::Action);
            s.button = "Apply";
            s.hidden = true; // no row of its own: the Performance choice below is the menu's; these keep their control names
            s.onChange = [level](int) { apply(level, "chosen in the menu"); };
            settings::add(s);
        }

        // Graphics > Quality and speed > Performance: the three profiles as one choice (the value is worked out from the settings
        // each time, like Look; choosing one applies it). "Custom": none of the three fits, choosing it changes nothing.
        void levelChoice()
        {
            settings::Spec s = settings::Rows{"Display", "Performance profile"}.spec(
                "profile.level", "Performance",
                "Sets the frame rate, render scale, filtering, distances and traffic together. Battery: 30 fps and PS2 detail, cool and long on "
                "battery. Balanced: 30 fps at twice the resolution, a little more traffic. High: 60 fps and more detail, for fast devices. "
                "Custom: you changed something since.",
                settings::Type::Choice, kCustom);
            s.choices = {{name(kBattery), kBattery}, {name(kBalanced), kBalanced}, {name(kHigh), kHigh}, {"Custom", kCustom}};
            s.transient = true; // the settings below hold it
            s.derived = [] { return static_cast<int>(current()); };
            s.onChange = [](int v) {
                if (v != kCustom)
                    apply(static_cast<Level>(v), "chosen in the menu");
            };
            s.helpExtra = [] {
                const Pick p = devicePick();
                return ui::gametext::tagged("For this device ({0}): {1}.", {p.reason, name(p.level)});
            };
            settings::add(s);
        }
    }

#if defined(__ANDROID__)
    // Display > External frame generation: a phone's third-party capture app (Lossless Scaling style) reads the game's window.
    void addExternalFrameGen()
    {
        const settings::Rows rows{"Display", "External frame generation"};
        rows.choice("extfg.cap", "Frame rate for the app",
                    "The fixed rate the game runs at while a frame generation / scaling app is on top: 30 gives the app the "
                    "most to work with, 60 for a phone that holds it. Press Apply below to use it.",
                    {{"30 fps", 30}, {"60 fps", 60}}, 30);
        rows.toggle("extfg.hide_touch", "Hide the on-screen controls",
                    "Turns the touch buttons off while applying, so they are not smoothed or stretched with the picture "
                    "(play with a gamepad; the top row of hide / settings / trainer stays).",
                    0);
        settings::Spec s = rows.spec("extfg.apply", "External frame generation / scaling",
                                     "Sets the game up for a frame generation or upscaling app you installed yourself (Lossless "
                                     "Scaling and similar): a fixed frame rate on v-sync, the game's own frame interpolation and "
                                     "upscaler off, the original resolution, the screen kept on. The game's window can be "
                                     "captured (it is not marked secure). No such app comes with the game and none is tested "
                                     "by us. The Performance choice in Graphics undoes it.",
                                     settings::Type::Action);
        s.button = "Apply";
        s.onChange = [](int) {
            for (const Value &v : extFramegenValues(settings::value("extfg.cap"), settings::value("extfg.hide_touch") != 0))
                if (std::string(v.key) != "touch.mode" || v.value != 0 || settings::value(v.key) == 2) // Auto only takes our own Off back, not "Always on"
                    settings::set(v.key, v.value);
            std::fprintf(stderr, "[profile] external frame generation applied\n");
            gtasa::trainer::notify("External frame generation: settings applied");
        };
        settings::add(s);
    }
#endif

    namespace
    {
        bool g_newInstall = false;
    }

    void noteNewInstall(bool newInstall) { g_newInstall = newInstall; }

    void registerSettings()
    {
#if defined(__ANDROID__)
        addExternalFrameGen();
#endif
        levelChoice();
        addButton(kBattery, "30 fps and PS2 detail. Cool and long on battery.");
        addButton(kBalanced, "30 fps at twice the resolution, light texture filtering, a little more traffic.");
        addButton(kHigh, "60 fps and more detail, for fast phones and tablets.");
    }

    void frame()
    {
        static bool done = false;
        if (done || !present::device())
            return;
        done = true;
        if (sa_env::isNonEmpty("SA_PROFILE"))
        {
            const Level l = sa_env::equalsAny("SA_PROFILE", {"battery"}).value_or(false) ? kBattery
                            : sa_env::equalsAny("SA_PROFILE", {"high"}).value_or(false)  ? kHigh
                            : sa_env::equalsAny("SA_PROFILE", {"balanced"}).value_or(false) ? kBalanced
                                                                                            : kCustom;
            if (l != kCustom)
                apply(l, "SA_PROFILE");
            return;
        }
        if (!platform::handheld()) // a computer's first start: the render scale for this window and graphics chip
        {
            if (g_newInstall)
            {
                core::display::firststart::pickScale("[profile]");
                // [sa] 0.1.3: Grass Simple on a gentle start (M chip, 8 GB or less): one pass without depth, about a quarter less
                // pixels; the file's own choice stays
                if (core::display::firststart::gentleStart() && settings::state("graphics.grass").empty())
                {
                    settings::set("graphics.grass", 2);
                    std::fprintf(stderr, "[profile] first start on a small Apple chip: Grass Simple\n");
                }
            }
            return;
        }
        if (!settings::state(kStateKey).empty())
            return;
        const Pick p = devicePick();
        apply(p.level, ("first start on " + p.reason).c_str(), settings::look::chosen());
        settings::setState({{kStateKey, name(p.level)}});
    }
}
