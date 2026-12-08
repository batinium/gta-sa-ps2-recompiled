// [sa] settings::Rows: the settings::Spec boilerplate once. A registerSettings() names its page / section one time and
// registers each row with one call (key, label, help, default, and what it has besides); a row with more fields takes
// spec(), sets the rest and calls settings::add(). Same Spec, same order of add() as the open-coded `s = {}; s.key = ...`
// blocks it replaces (cleanup stage 3, the 239-token settings-registration clone class).
#pragma once

#include "settings/settings.h"

#include <functional>
#include <string>
#include <utility>
#include <vector>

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

        // a key binding of the "keys" group that may be unbound (the menu keys: F9 bug capture, F10 report page)
        void menuKey(std::string key, std::string label, std::string help, int def) const
        {
            Spec s = spec(std::move(key), std::move(label), std::move(help), Type::Key, def);
            s.group = "keys";
            s.optional = true;
            add(std::move(s));
        }
    };
}
