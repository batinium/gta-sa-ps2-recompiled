// [sa] See sa_toolkeys.h.
#include "game/sa_toolkeys.h"

#include "game/sa_trainer.h"
#include "platform/platform.h"
#include "runtime/ps2_control.h"
#include "runtime/ps2_perf.h"
#include "settings/settings.h"
#include "ui/settings_menu.h"
#include "util/settings_rows.h"

#include <atomic>

namespace gtasa::toolkeys
{
    namespace
    {
        bool heldNow(int k) { return platform::keyDown(k) || ps2control::keyDown(k); }

        Mods mods()
        {
            Mods m;
            m.ctrl = heldNow(platform::KEY_LEFT_CONTROL) || heldNow(platform::KEY_RIGHT_CONTROL);
            m.shift = heldNow(platform::KEY_LEFT_SHIFT) || heldNow(platform::KEY_RIGHT_SHIFT);
            m.alt = heldNow(platform::KEY_LEFT_ALT) || heldNow(platform::KEY_RIGHT_ALT);
            return m;
        }

        // the keys of every tool that has one (any thread: the settings are atomics behind settings::value)
        size_t toolKeys(int (&out)[kToolCount])
        {
            size_t n = 0;
            for (int i = 0; i < kToolCount; ++i)
                if (const int k = toolKey(static_cast<Tool>(i)); k > 0)
                    out[n++] = k;
            return n;
        }

        std::atomic<unsigned> g_pending{0}; // bit per Tool: asked for from a menu (request)
        std::atomic<int> g_fired[kToolCount]; // how many times a request was taken by the tool's owner (the `toolkeys` command, tests)

        void modeChanged(int)
        {
            static bool first = true; // applyAll() calls onChange once at the start: no toast then
            if (first)
            {
                first = false;
                return;
            }
            const std::string text = toolKeysText();
            gtasa::trainer::showToast(text.empty() ? "Tool keys: off (F5 > Tools only)" : "Tool keys: " + text, 6.0f);
        }
    }

    Mode toolMode() { return toolModeFrom(settings::value("controls.tool_keys")); }
    Chord chord() { return chordFrom(settings::value("controls.tool_chord")); }
    int toolKey(Tool t) { return settings::value(toolInfo(t).setting); }

    void startTool(Tool t) { g_pending.fetch_or(1u << static_cast<int>(t)); }
    bool requestPending(Tool t) { return (g_pending.load() >> static_cast<int>(t) & 1u) != 0; }

    bool pressed(Tool t)
    {
        if (g_pending.fetch_and(~(1u << static_cast<int>(t))) >> static_cast<int>(t) & 1u) // asked for by the Tools tab / the pad chord
        {
            ++g_fired[static_cast<int>(t)];
            return true;
        }
        const int k = toolKey(t);
        if (k <= 0 || ui::settingsMenuWaitingForKey())
            return false;
        const bool edge = platform::keyPressed(k) || ps2control::keyPressed(k);
        return fires(toolMode(), chord(), edge ? mods() : Mods{}, true, edge);
    }

    std::string toolKeyLabel(Tool t)
    {
        const int k = toolKey(t);
        return chordLabel(toolMode(), chord(), k > 0 ? platform::keyName(k) : "");
    }

    std::string toolKeysText()
    {
        std::string out;
        for (int i = 0; i < kToolCount; ++i)
        {
            const std::string l = toolKeyLabel(static_cast<Tool>(i));
            if (!l.empty())
                out += (out.empty() ? "" : ", ") + l + " " + toolInfo(static_cast<Tool>(i)).label;
        }
        return out;
    }

    bool hiddenFromMods(int k)
    {
        if (portKey(k, settings::value("controls.menu_key"), settings::value("controls.trainer_key")))
            return true;
        int keys[kToolCount];
        const size_t n = toolKeys(keys);
        return swallowedForMods(toolMode(), chord(), mods(), k, keys, n);
    }

    bool isPortSetting(const std::string &settingKey)
    {
        if (settingKey == "controls.menu_key" || settingKey == "controls.trainer_key")
            return true;
        for (int i = 0; i < kToolCount; ++i)
            if (settingKey == toolInfo(static_cast<Tool>(i)).setting)
                return true;
        return false;
    }

    std::vector<Reserved> reservedKeys()
    {
        std::vector<Reserved> r;
        if (const int mk = settings::value("controls.menu_key"); mk > 0)
            r.push_back({mk, "Settings menu", "controls.menu_key", false});
        if (const int tk = settings::value("controls.trainer_key"); tk > 0)
            r.push_back({tk, "Trainer menu", "controls.trainer_key", false});
        r.push_back({platform::KEY_INSERT, "Trainer menu", "", false});
        r.push_back({platform::KEY_ESCAPE, "Pause menu", "", true});
        if (toolMode() == Mode::Plain) // a plain tool key is the port's; a chord is not a key a mod script can bind
            for (int i = 0; i < kToolCount; ++i)
                if (const int k = toolKey(static_cast<Tool>(i)); k > 0)
                    r.push_back({k, toolInfo(static_cast<Tool>(i)).label, toolInfo(static_cast<Tool>(i)).setting, false});
        return r;
    }

    void registerSettings()
    {
        const settings::Rows menus{"Keyboard & mouse", "Menus"};
        settings::Spec s = menus.spec(
            "controls.tool_keys", "Tool keys",
            "How tool keys work. Chord leaves the plain F-keys free for mods.",
            settings::Type::Choice, static_cast<int>(Mode::Chord), "SA_TOOL_KEYS");
        s.choices = {{"Chord (Ctrl+Shift + key)", static_cast<int>(Mode::Chord)},
                     {"Plain F-keys", static_cast<int>(Mode::Plain)},
                     {"Off", static_cast<int>(Mode::Off)}};
        s.legacyDefault = static_cast<int>(Mode::Plain); // an sa.ini from before defaults.version 5 keeps the plain keys
        s.changedIn = 5;
        s.onChange = modeChanged;
        settings::add(s);

        s = menus.spec("controls.tool_chord", "Tool keys chord", "The modifier keys held with a tool's key when Tool keys is Chord.",
                       settings::Type::Choice, static_cast<int>(Chord::CtrlShift));
        s.choices = {{"Ctrl+Shift", static_cast<int>(Chord::CtrlShift)},
                     {"Alt+Shift", static_cast<int>(Chord::AltShift)},
                     {"Ctrl+Alt", static_cast<int>(Chord::CtrlAlt)}};
        s.onChange = modeChanged;
        settings::add(s);

        menus.menuKey("controls.dbg_key", toolInfo(Tool::DebugOverlay).label,
                      "Cycles the debug overlay pages: performance, target, info, boxes (F5 > Tools has the same).",
                      toolInfo(Tool::DebugOverlay).defaultKey);
        menus.menuKey("controls.perf_key", toolInfo(Tool::PerfLog).label,
                      "Starts and stops the performance log (a CSV of frame times next to sa.ini).", toolInfo(Tool::PerfLog).defaultKey);
    }

    void install()
    {
        // toolkeys [state | request <id>]: the mode, the keys as the player presses them, and how many requests (F5 > Tools, the pad chord) each tool took
        ps2control::addCommand("toolkeys", [](const std::string &args, ps2control::Reply reply) {
            if (args.rfind("request ", 0) == 0)
            {
                const std::string id = args.substr(8);
                for (int i = 0; i < kToolCount; ++i)
                    if (id == toolInfo(static_cast<Tool>(i)).id)
                    {
                        startTool(static_cast<Tool>(i));
                        return reply("ok");
                    }
                return reply("error unknown tool");
            }
            std::string out = "ok mode=" + std::to_string(static_cast<int>(toolMode())) + " chord=" + std::to_string(static_cast<int>(chord()));
            for (int i = 0; i < kToolCount; ++i)
                out += std::string(" ") + toolInfo(static_cast<Tool>(i)).id + "=" + toolKeyLabel(static_cast<Tool>(i)) + "/" + std::to_string(g_fired[i].load());
            reply(out);
        });
        // the performance overlay's F3 / F4 tests came from this table's keys (ps2_perf.cpp) before
        ps2perf::setKeyTest([](bool perfLog) { return pressed(perfLog ? Tool::PerfLog : Tool::DebugOverlay); });
    }
}
