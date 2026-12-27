// [sa] settings::Rows: the settings::Spec boilerplate once. A registerSettings() names its page / section one time and
// registers each row with one call (key, label, help, default, and what it has besides); a row with more fields takes
// spec(), sets the rest and calls settings::add(). Same Spec, same order of add() as the open-coded `s = {}; s.key = ...`
// blocks it replaces (cleanup stage 3, the 239-token settings-registration clone class).
#pragma once

#include "settings/look.h"
#include "settings/settings.h"

#include <functional>
#include <string>
#include <utility>
#include <vector>

#ifndef TR_NOOP
#define TR_NOOP(text) text // marks a text for tools/i18n.py (launcher/core/i18n.h and ui/gametext.h have the same line)
#endif

namespace settings
{
    // The 50 - 300 % steps of the distance settings; `at100` names the middle one.
    inline std::vector<Choice> distanceSteps(const char *at100)
    {
        std::vector<Choice> v = {{"50%", 50}, {"75%", 75}, {at100, 100}};
        for (int p : {125, 150, 175, 200, 250, 300})
            v.push_back({std::to_string(p) + "%", p});
        return v;
    }

    struct Rows
    {
        std::string page, section;

        // a row of this page / section with the fields every row has; set the extras on it, then settings::add() it
        Spec spec(std::string key, std::string label, std::string help, Type type, int def = 0, std::string env = {}) const
        {
            Spec s;
            s.key = std::move(key);
            s.page = page;
            s.section = section;
            s.label = std::move(label);
            s.help = std::move(help);
            s.type = type;
            s.defaultValue = def;
            s.env = std::move(env);
            return s;
        }

        // an on / off row
        void toggle(std::string key, std::string label, std::string help, int def, std::string env = {},
                    std::function<void(int)> onChange = {}) const
        {
            Spec s = spec(std::move(key), std::move(label), std::move(help), Type::Toggle, def, std::move(env));
            s.onChange = std::move(onChange);
            add(std::move(s));
        }

        // a row with a fixed list of values
        void choice(std::string key, std::string label, std::string help, std::vector<Choice> choices, int def,
                    std::string env = {}, std::function<void(int)> onChange = {}) const
        {
            Spec s = spec(std::move(key), std::move(label), std::move(help), Type::Choice, def, std::move(env));
            s.choices = std::move(choices);
            s.onChange = std::move(onChange);
            add(std::move(s));
        }

        // a row the Look choice sets (settings/look.h): its default and its environment variable come from the look table
        void lookRow(std::string key, std::string label, std::string help, std::vector<Choice> choices, std::function<void(int)> onChange) const
        {
            Spec s = spec(std::move(key), std::move(label), std::move(help), choices.empty() ? Type::Toggle : Type::Choice);
            s.choices = std::move(choices);
            s.onChange = std::move(onChange);
            look::setDefaults(s);
            add(std::move(s));
        }

        // a key binding of the "keys" group that may be unbound (the menu keys: F9 bug capture, F10 report page)
        void menuKey(std::string key, std::string label, std::string help, int def) const
        {
            Spec s = spec(std::move(key), std::move(label), std::move(help), Type::Key, def);
            s.group = "keys";
            s.optional = true;
            add(std::move(s));
        }
    };

    // [sa] One "Draw distance" row for a game's distance settings (San Andreas, Bully): Original (PS2) / Normal / Far / Very far,
    // 100 / 125 / 200 / 300 percent. Choosing a step sets each of `follow` to it and each of `fixed` to its value; the row's own
    // value is worked out from theirs (Custom when they hold anything else), so it keeps nothing of its own. Add it with add().
    inline Spec drawDistanceSpec(const Rows &at, std::string key, int def, std::vector<std::string> follow,
                                 std::vector<std::pair<std::string, int>> fixed = {})
    {
        Spec s = at.spec(std::move(key), "Draw distance", "How far you see the world in full detail. Farther costs frame rate.", Type::Choice, def);
        s.choices = {{"Original (PS2)", 100}, {"Normal", 125}, {"Far", 200}, {"Very far", 300}};
        s.transient = true;
        s.derived = [follow, fixed] {
            const int v = follow.empty() ? 0 : value(follow.front());
            if (v != 100 && v != 125 && v != 200 && v != 300)
                return 0; // values of the player's own
            for (const std::string &k : follow)
                if (value(k) != v)
                    return 0;
            for (const auto &[k, fixedValue] : fixed)
                if (value(k) != fixedValue)
                    return 0;
            return v;
        };
        s.displayValue = [](int v) { return std::string(v == 0 ? TR_NOOP("Custom") : ""); };
        s.onChange = [follow, fixed](int v) {
            for (const std::string &k : follow)
                set(k, v);
            for (const auto &[k, fixedValue] : fixed)
                set(k, fixedValue);
        };
        return s;
    }

    // [shared] A "Fog" row (Bully; ready for another game): 1 is the game's own haze, 0 light fog (the haze in front of you stays,
    // the far end moves out to the edge of the view). Saved as the on / off switch it was before.
    inline Spec fogSpec(const Rows &at, std::string key, std::string env = {})
    {
        Spec s = at.spec(std::move(key), "Fog", "The haze outdoors. Light: you see much farther, and far things fade softly into the sky.",
                         Type::Choice, 1, std::move(env));
        s.choices = {{"Original (PS2)", 1}, {"Light", 0}};
        return s;
    }
}
