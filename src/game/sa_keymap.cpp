// See sa_keymap.h.
#include "game/sa_keymap.h"

#include "game/sa_keymap_view.h"
#include "game/sa_modkeys.h"
#include "core/input/tool_keys.h"
#include "platform/platform.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "ui/prompts_menus.h"
#include "ui/unified_nav.h"
#include "util/env.h"
#include "util/str.h"

#include <algorithm>

namespace gtasa::keymap
{
    namespace
    {
        int effectiveKey(const settings::Spec &s) { return bindingNow(s); }
        void chordKeysOf(const std::string &chord, std::vector<int> &out)
        {
            const std::string l = sa_util::lower(chord);
            if (l.find("ctrl") != std::string::npos)
                out.push_back(platform::KEY_LEFT_CONTROL), out.push_back(platform::KEY_RIGHT_CONTROL);
            if (l.find("shift") != std::string::npos)
                out.push_back(platform::KEY_LEFT_SHIFT), out.push_back(platform::KEY_RIGHT_SHIFT);
            if (l.find("alt") != std::string::npos)
                out.push_back(platform::KEY_LEFT_ALT), out.push_back(platform::KEY_RIGHT_ALT);
        }
        void fixed(Inputs &in, int key, Owner o, const char *what, bool followsMode = false)
        {
            Binding b;
            b.key = key;
            b.owner = o;
            b.what = what;
            b.followsMode = followsMode;
            in.bindings.push_back(std::move(b));
        }
        int keyByLabel(const std::string &name)
        {
            const std::string want = sa_util::lower(sa_util::trim(name));
            for (const Cell &c : pictureLayout())
                if (sa_util::lower(keyLabel(c.key)) == want || sa_util::lower(c.label) == want)
                    return c.key;
            return 0;
        }
    }

    // The key a setting really uses now: the PS2 layout (controls.keymap = 1) ignores the bindings and has its own keys.
    int bindingNow(const settings::Spec &s)
    {
        if (s.locked && s.locked() && s.lockedValueFn)
            return s.lockedValueFn();
        return settings::value(s.key);
    }

    bool controlsPageOn()
    {
        static const bool on = pageOn() && sa_env::defaultOn("SA_CONTROLS_PAGE");
        return on;
    }

    bool pageOn()
    {
        static const bool on = sa_env::defaultOn("SA_KEYMAP_PAGE");
        return on;
    }

    std::string keyLabel(int key)
    {
        switch (key)
        {
        case platform::KEY_MOUSE_LEFT: return "Left mouse";
        case platform::KEY_MOUSE_RIGHT: return "Right mouse";
        case platform::KEY_MOUSE_MIDDLE: return "Middle mouse";
        case platform::KEY_MOUSE_X1: return "Mouse button 4";
        case platform::KEY_MOUSE_X2: return "Mouse button 5";
        case platform::KEY_WHEEL_UP: return "Wheel up";
        case platform::KEY_WHEEL_DOWN: return "Wheel down";
        default: return platform::keyName(key);
        }
    }

    Inputs gatherInputs(bool scanNow)
    {
        Inputs in;
        in.mode = core::toolkeys::toolMode(); // the dispatcher's own mode and chord: one source
        in.chord = core::toolkeys::chordName(core::toolkeys::chord());
        chordKeysOf(in.chord, in.chordKeys);
        // the bindings the settings menu lists: controls.k_* (game), the key settings of the "keys" group (the port's)
        for (const settings::Spec &s : settings::all())
        {
            if (s.type != settings::Type::Key)
                continue;
            Binding b;
            b.key = effectiveKey(s);
            if (b.key <= 0 || (s.key == "controls.trainer_key" && !ui::prompts::trainerMenuOn()))
                continue;
            b.setting = s.key;
            b.what = s.label + (s.hidden ? " (second key)" : "");
            if (s.group == "keys")
            {
                b.owner = s.key == "controls.menu_key" || s.key == "controls.trainer_key" || s.key == "controls.map_key" ? Owner::Menu : Owner::Tool;
                b.followsMode = b.owner == Owner::Tool;
            }
            else
                b.owner = Owner::Game;
            in.bindings.push_back(std::move(b));
        }
        // fixed keys: the port's menu keys, the debug keys the runtime hard-codes, the game controls with no setting
        if (ui::prompts::trainerMenuOn())
            fixed(in, platform::KEY_INSERT, Owner::Menu, "Trainer menu (the hub)");
        fixed(in, platform::KEY_ESCAPE, Owner::Menu, "Pause menu (Start)");
        for (int k : {platform::KEY_UP, platform::KEY_DOWN, platform::KEY_LEFT, platform::KEY_RIGHT})
            fixed(in, k, Owner::Game, "D-pad (gang commands, radio, menus)");
        for (int k : {platform::KEY_UP, platform::KEY_KP_8})
            fixed(in, k, Owner::Game, "Flying: nose down (helicopter: forward); bike: lean forward");
        for (int k : {platform::KEY_DOWN, platform::KEY_KP_2})
            fixed(in, k, Owner::Game, "Flying: nose up (helicopter: back); bike: lean back (wheelie)");
        fixed(in, platform::KEY_ENTER, Owner::Game, "Select in menus (Alt + Enter: full screen)");
        fixed(in, platform::KEY_BACKSPACE, Owner::Game, "Back in menus");
        fixed(in, platform::KEY_LEFT_CONTROL, Owner::Game, "Fire / attack (the same as the Fire key)");
        fixed(in, platform::KEY_I, Owner::Game, "On foot: camera as a stick (up)");
        fixed(in, platform::KEY_J, Owner::Game, "On foot: camera as a stick (left)");
        fixed(in, platform::KEY_K, Owner::Game, "On foot: camera as a stick (down)");
        fixed(in, platform::KEY_L, Owner::Game, "On foot: camera as a stick (right)");
        fixed(in, platform::KEY_WHEEL_UP, Owner::Game, "Mouse wheel: previous weapon (radio in a vehicle)");
        fixed(in, platform::KEY_WHEEL_DOWN, Owner::Game, "Mouse wheel: next weapon (radio in a vehicle)");
        // F3 / F4 (debug overlay, performance log) and F8 / F9 / F12 / F10 are controls.*_key settings of the dispatcher: gathered above
        for (const modkeys::KeyUse &u : modkeys::keyUses(scanNow))
            in.mods.push_back({u.key, u.mod, u.file, u.exact});
        return in;
    }

    Snapshot currentOwners(bool scanNow)
    {
        Snapshot s;
        s.in = gatherInputs(scanNow);
        s.keys = resolveOwners(s.in);
        return s;
    }
    std::vector<KeyInfo> owners(bool scanNow) { return currentOwners(scanNow).keys; }

    void install()
    {
        static bool done = false;
        if (done || !pageOn())
            return;
        done = true;
        ps2control::addCommand("keymap", [](const std::string &args, ps2control::Reply reply) {
            std::string verb, rest;
            sa_util::splitVerb(args, verb, rest);
            if (verb == "open" || verb == "close" || verb == "state" || verb == "view" || verb == "select" || verb == "bind")
                return reply(view::command(verb, rest));
            const NameFn name = [](int k) { return keyLabel(k); };
            const Snapshot snap = currentOwners(true); // a test command: the answer has the current files
            const Inputs &in = snap.in;
            const std::vector<KeyInfo> &ks = snap.keys;
            if (verb == "key")
            {
                const int key = keyByLabel(rest);
                if (!key)
                    return reply("error unknown key: " + rest);
                KeyInfo k;
                k.key = key;
                for (const KeyInfo &c : ks)
                    if (c.key == key)
                        k = c;
                std::string text = detailText(k, in, name);
                for (size_t p = 0; (p = text.find('\n', p)) != std::string::npos;)
                    text.replace(p, 1, " ;; ");
                return reply("ok " + keyLine(k, name) + " | " + text);
            }
            if (!verb.empty() && verb != "list")
                return reply("error usage: keymap [list | key <name> | open | close | state | view picture|list|actions|pad | select <name> | bind <setting> <key|none>]");
            std::string out = std::string("ok mode=") + toolModeName(in.mode) + " chord=" + in.chord + " keys=" + std::to_string(ks.size());
            for (const KeyInfo &k : ks)
                out += " | " + keyLine(k, name);
            reply(out);
        });
    }
}
