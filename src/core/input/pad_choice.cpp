// See pad_choice.h.
#include "core/input/pad_choice.h"

#include "platform/pad_assign.h"
#include "platform/platform.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "ui/gametext.h"
#include "util/settings_rows.h"
#include "util/str.h" // sa_util string helpers

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <vector>

namespace core::padchoice
{
    namespace
    {
        constexpr int kRows = 4;                        // controllers shown (a phone's virtual one, a pad, its twin, one more)
        constexpr const char *kState = "controls.pad_choices"; // settings file state line: padassign::Rules text

        std::atomic<bool> g_ready{false};  // the saved choices were read (before: applyAll's onChange calls are ignored)
        std::atomic<bool> g_dirty{false};  // changed since the last save (any thread sets it, frame() saves)
        std::mutex g_mutex;
        std::string g_rowsShown;           // main thread: the names the rows' choices were made for

        const char *const kRoleWords[] = {"Auto", "Player 1", "Player 2", "Ignored"};
#if defined(__ANDROID__)
        constexpr bool kPhone = true;
#else
        constexpr bool kPhone = false;
#endif

        std::string rowKey(int i) { return "controls.pad_slot" + std::to_string(i + 1); }

        // the choices as they are now, changed, applied and marked for saving
        bool applyRole(const std::string &id, padassign::Role role)
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            padassign::Rules rules;
            std::string error;
            if (!padassign::Rules::parse(platform::gamepadChoices(), rules, error))
                return false;
            rules.set(id, role);
            const bool ok = platform::setGamepadChoices(rules.format());
            if (ok)
            {
                g_dirty = true;
                std::fprintf(stderr, "[pads] %s -> %s (%s)\n", id.c_str(), padassign::roleName(role), rules.format().c_str());
            }
            return ok;
        }

        std::string deviceLabel(const platform::GamepadDevice &d)
        {
            std::string n = d.name.empty() ? std::string("Controller") : d.name;
            if (n.size() > 28)
                n = n.substr(0, 27) + "...";
            return n;
        }

        // "Gamepad X1: Auto (player 1 now)" ... for row i's four choices. The menu's row shows what stands before ": ",
        // so a phone puts the role there and the controller's name in the row's label.
        std::vector<settings::Choice> rowChoices(const platform::GamepadDevice &d)
        {
            std::vector<settings::Choice> c;
            const std::string n = deviceLabel(d);
            for (int v = 0; v < 4; ++v)
            {
                std::string text = n + ": " + kRoleWords[v];
                if (v == 0)
                    text += d.player ? " (player " + std::to_string(d.player) + " now)" : " (not used now)";
                if (kPhone)
                    text = std::string(kRoleWords[v]) + (v == 0 && d.player ? " (P" + std::to_string(d.player) + ")" : "") + ": " + n;
                c.push_back({text, v});
            }
            return c;
        }

        std::string playersSummary()
        {
            const std::vector<platform::GamepadDevice> list = platform::gamepadDevices();
            std::string p1 = kPhone ? TR_NOOP("on-screen controls") : TR_NOOP("touch / keyboard"), p2 = "none";
            int ignored = 0;
            for (const platform::GamepadDevice &d : list)
            {
                if (d.player == 1)
                    p1 = deviceLabel(d);
                else if (d.player == 2)
                    p2 = deviceLabel(d);
                ignored += d.rule == static_cast<int>(padassign::Role::Ignore);
            }
            return ui::gametext::tagged("Player 1: {0}. Player 2: {1}.", {p1, p2}) + (ignored ? " " + ui::gametext::tagged("Ignored: {0}.", {std::to_string(ignored)}) : "");
        }

        // `pads` reply: ok n=<devices> choices=<text> | <index> <p1|p2|-> <rule> <id> | ...
        std::string padListText()
        {
            const std::vector<platform::GamepadDevice> list = platform::gamepadDevices();
            std::string out = "ok n=" + std::to_string(list.size()) + " count=" + std::to_string(platform::gamepadCount()) +
                              " choices=" + platform::gamepadChoices();
            for (size_t i = 0; i < list.size(); ++i)
            {
                const platform::GamepadDevice &d = list[i];
                out += " | " + std::to_string(i) + " " + (d.player == 1 ? "p1" : d.player == 2 ? "p2" : "-") + " " +
                       padassign::roleName(static_cast<padassign::Role>(d.rule)) + " " + d.id;
            }
            return out;
        }
    }

    void registerSettings()
    {
        using settings::Type;
        const settings::Rows rows{"Controllers", "Which controller"};
        for (int i = 0; i < kRows; ++i)
        {
            settings::Spec s = rows.spec(rowKey(i), "Controller " + std::to_string(i + 1),
                                         "What this controller plays. Ignored skips a built-in or virtual pad.",
                                         Type::Choice, 0);
            s.transient = true; // kept in the state line controls.pad_choices, by controller (not by place in this list)
            s.choices = {{"Auto", 0}, {"Player 1", 1}, {"Player 2", 2}, {"Ignored", 3}};
            s.read = [i] {
                const std::vector<platform::GamepadDevice> list = platform::gamepadDevices();
                return i < static_cast<int>(list.size()) ? list[i].rule : 0;
            };
            s.onChange = [i](int v) {
                if (!g_ready.load())
                    return; // settings::applyAll at start: nothing chosen in this row yet
                const std::vector<platform::GamepadDevice> list = platform::gamepadDevices();
                if (i < static_cast<int>(list.size()) && v >= 0 && v <= 3)
                    applyRole(list[i].id, static_cast<padassign::Role>(v));
            };
            s.locked = [i] { return i >= static_cast<int>(platform::gamepadDevices().size()); };
            s.lockedNote = "No controller here: connect one (each one connected gets a row, in the order they came).";
            s.helpExtra = [i] {
                const std::vector<platform::GamepadDevice> list = platform::gamepadDevices();
                if (i >= static_cast<int>(list.size()))
                    return std::string();
                const platform::GamepadDevice &d = list[i];
                return (d.player ? ui::gametext::tagged("This one: {0}, plays player {1}.", {d.id, std::to_string(d.player)})
                                 : ui::gametext::tagged(kPhone ? "This one: {0}, not read (press a button on it)." : "This one: {0}, not read.", {d.id})) +
                       " " + playersSummary();
            };
            settings::add(s);
        }
        settings::Spec f = rows.spec("controls.pad_forget", "Forget controller choices",
                                     kPhone ? "Every controller back to Auto: the pad pressed last plays player 1, another one you pressed player 2."
                                            : "Every controller back to Auto: the first connected plays player 1, the next player 2.",
                                     Type::Action);
        f.button = "Forget";
        f.onChange = [](int) {
            std::lock_guard<std::mutex> lock(g_mutex);
            if (platform::setGamepadChoices(""))
                g_dirty = true;
        };
        settings::add(f);
    }

    void frame()
    {
        if (!g_ready.load())
        {
            const std::string saved = settings::state(kState);
            if (!saved.empty() && !platform::setGamepadChoices(saved))
                std::fprintf(stderr, "[pads] settings file %s: not read (%s)\n", kState, saved.c_str());
            g_ready = true;
        }
        if (g_dirty.exchange(false))
            settings::setState({{kState, platform::gamepadChoices()}});
        // the rows' choices name the controllers connected now
        const std::vector<platform::GamepadDevice> list = platform::gamepadDevices();
        std::string shown;
        for (const platform::GamepadDevice &d : list)
            shown += d.id + "/" + std::to_string(d.player) + "/" + std::to_string(d.rule) + ";"; // a choice can move another row's
        if (shown != g_rowsShown)
        {
            g_rowsShown = shown;
            for (int i = 0; i < kRows; ++i)
            {
                const bool here = i < static_cast<int>(list.size());
                if (here)
                    settings::setChoices(rowKey(i), rowChoices(list[i]));
                else
                    settings::setChoices(rowKey(i), {{"Auto", 0}, {"Player 1", 1}, {"Player 2", 2}, {"Ignored", 3}});
                if (kPhone)
                    settings::setLabel(rowKey(i), here ? deviceLabel(list[i]) : "Controller " + std::to_string(i + 1));
            }
            settings::refresh();
        }
    }

    void install()
    {
        // pads -> ok n=<devices> count=<pads read> choices=<text> | <i> <p1|p2|-> <rule> <id> ...
        // pads set <i> p1|p2|ignore|auto | pads forget | pads choices <text>   (applied at the next frame; saved unless a
        // hidden run keeps the settings file)
        // pads test <hex buttons> | off: a stand-in controller holding these buttons (hidden runs see no real one; bits of platform::GamepadButton)
        ps2control::addCommand("pads", [](const std::string &args, ps2control::Reply reply) {
            std::string verb, rest;
            sa_util::splitVerb(args, verb, rest);
            if (verb.empty() || verb == "list")
                return reply(padListText());
            if (verb == "test")
            {
                platform::setTestGamepad(rest != "off", "Test controller", static_cast<uint32_t>(std::strtoul(rest.c_str(), nullptr, 16)), nullptr);
                return reply("ok");
            }
            if (verb == "forget")
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                platform::setGamepadChoices("");
                g_dirty = true;
                return reply("ok");
            }
            if (verb == "choices")
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                if (!platform::setGamepadChoices(rest))
                    return reply("error not valid controller choices (1;<id>=p1|p2|ignore;...)");
                g_dirty = true;
                return reply("ok");
            }
            if (verb == "set")
            {
                std::string index, role;
                sa_util::splitVerb(rest, index, role);
                padassign::Role r = padassign::Role::Auto;
                const std::vector<platform::GamepadDevice> list = platform::gamepadDevices();
                const long i = sa_util::wholeNumberOr(index, -1);
                if (i < 0 || i >= static_cast<long>(list.size()))
                    return reply("error no controller " + index + " (pads lists them)");
                if (!padassign::roleFrom(role, r))
                    return reply("error role is p1, p2, ignore or auto");
                return reply(applyRole(list[static_cast<size_t>(i)].id, r) ? "ok" : "error");
            }
            reply("error usage: pads [list | set <n> p1|p2|ignore|auto | forget | choices <text> | test <hex buttons>|off]");
        });
    }
}
