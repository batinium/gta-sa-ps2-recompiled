// [sa] See sa_padchord.h.
#include "game/sa_padchord.h"

#include "core/input/prompt_device.h"
#include "game/sa_quicksave.h"
#include "core/input/tool_keys.h"
#include "game/sa_trainer.h"
#include "platform/input_router.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "ui/gametext.h"
#include "ui/prompts_menus.h"
#include "ui/settings_menu.h"
#include "util/clock.h" // sa_clock::nowSeconds
#include "util/settings_rows.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>

namespace gtasa::padchord
{
    namespace
    {
        Layer g_layer;
        std::atomic<uint32_t> g_sim{0}; // report bits held by `padchord hold` (hidden runs)
        std::atomic<bool> g_byChord{false};
        std::atomic<int> g_opens{0}, g_captures{0}, g_saves{0};
        bool g_told = false;
        uint16_t g_dpad = 0; // game thread: heldWithDpad
        double g_dpadAsked = 0.0;

        // [sa] PADCHORD2: the choices of the two chord buttons (controls.pad_chord_hold / _open): index -> PS2 report mask / glyph
        struct ChordButton { uint16_t mask; core::prompts::Button glyph; };
        const ChordButton kChordButtons[] = {
            {0x0001u, core::prompts::Button::Select}, {0x0008u, core::prompts::Button::Start}, {0x0002u, core::prompts::Button::L3}, {0x0004u, core::prompts::Button::R3},
            {0x0400u, core::prompts::Button::L1},     {0x0800u, core::prompts::Button::R1},    {0x0100u, core::prompts::Button::L2}, {0x0200u, core::prompts::Button::R2},
        };
        const ChordButton &chordButton(const char *key, int fallback)
        {
            const int v = settings::value(key);
            return kChordButtons[v >= 0 && v < 8 ? v : fallback];
        }

        bool isPadDevice(core::prompts::Device d)
        {
            return d == core::prompts::Device::PlayStation || d == core::prompts::Device::Xbox || d == core::prompts::Device::Nintendo;
        }
        // a pad the player sees: the chord text is told once when a pad has been used (the glyph layer knows)
        void tellOnce()
        {
            if (g_told || !isPadDevice(core::prompts::active()) || !ui::prompts::trainerMenuOn())
                return;
            g_told = true;
            if (const std::string t = chordText(); !t.empty())
                trainer::showToast("Menu: " + t, 7.0f);
        }
    }

    Mode chordMode() { return settings::value("controls.pad_menu_chord") == 0 ? Mode::Off : Mode::BackStart; }
    bool openedByChord() { return g_byChord.load(); }
    void clearOpenedByChord() { g_byChord = false; }

    std::string chordText()
    {
        if (chordMode() == Mode::Off)
            return "";
        const core::prompts::Device d = isPadDevice(core::prompts::active()) ? core::prompts::active() : core::prompts::Device::Xbox; // a keyboard / touch player: the usual pad names
        return "hold " + core::prompts::name(chordButton("controls.pad_chord_hold", 0).glyph, d) + ", press " +
               core::prompts::name(chordButton("controls.pad_chord_open", 1).glyph, d);
    }

    uint16_t heldWithDpad()
    {
        g_dpadAsked = sa_clock::nowSeconds();
        return g_dpad;
    }
    std::string holdLabel()
    {
        const core::prompts::Device d = core::prompts::active();
        return core::prompts::name(chordButton("controls.pad_chord_hold", 0).glyph, isPadDevice(d) ? d : core::prompts::Device::Xbox);
    }

    void apply(uint16_t &btns)
    {
        btns = static_cast<uint16_t>(btns & ~static_cast<uint16_t>(g_sim.load()));
        // no layer while a menu has the pad: the F5 menu (its own Select), F2 / the pages (they block the game's input)
        const bool allowed = !trainer::panelOpen() && !ps2control::gameInputBlocked() && !ui::settingsMenuBlocksInput();
        g_layer.setMasks(chordButton("controls.pad_chord_hold", 0).mask, chordButton("controls.pad_chord_open", 1).mask, 0x0004u);
        g_layer.setDpad(g_dpadAsked > 0.0 && sa_clock::nowSeconds() - g_dpadAsked < 0.5);
        const Out o = g_layer.step(btns, sa_clock::nowSeconds(), chordMode(), allowed);
        g_dpad = o.dpad;
        if (o.open && ui::prompts::trainerMenuOn())
        {
            g_byChord = true;
            ++g_opens;
            input::request(input::Request::Trainer);
        }
        else if (o.open) // [sa] ui.trainer_menu off: the chord opens F2 instead (a pad has no other way to the settings, so none to switch the trainer back on)
        {
            ++g_opens;
            input::request(input::Request::SettingsMenu);
        }
        if (o.capture)
        {
            ++g_captures;
            core::toolkeys::startTool(core::toolkeys::Tool::BugCapture);
        }
        if (o.save && quicksave::inUse())
        {
            ++g_saves;
            quicksave::save();
        }
        if (chordMode() != Mode::Off)
            tellOnce();
    }

    void registerSettings()
    {
        const settings::Rows pad{"Controllers", "Menus"};
        {
            settings::Spec s = pad.spec("controls.pad_menu_chord", "Open the menus with the pad", "Hold Select and press Start to open the trainer menu. Select and L3 make a quick save.",
                                        settings::Type::Choice, 1, "SA_PAD_CHORD");
            s.choices = {{"Hold + press", 1}, {"Off", 0}};
            s.helpExtra = [] { return ui::prompts::trainerMenuOn() ? std::string() : std::string(TR_NOOP("The trainer menu is switched off (General > Interface): the chord opens the settings menu instead; Select + R3 still captures.")); };
            settings::add(std::move(s));
        }
        // in the order of the setting's values (0..7)
        static const char *const kButtonNames[] = {"Select (View, Create, Minus)", "Start (Menu, Options, Plus)", "L3 (left stick click)",
                                                   "R3 (right stick click)",       "L1 (left bumper)",            "R1 (right bumper)",
                                                   "L2 (left trigger)",            "R2 (right trigger)"};
        std::vector<settings::Choice> buttons;
        for (const char *name : kButtonNames)
            buttons.push_back({name, static_cast<int>(buttons.size())});
        pad.choice("controls.pad_chord_hold", "Menu chord: hold",
                   "The button you hold first.",
                   buttons, 0, "SA_PAD_CHORD_HOLD");
        pad.choice("controls.pad_chord_open", "Menu chord: then press",
                   "The button that then opens the trainer menu.",
                   buttons, 1, "SA_PAD_CHORD_OPEN");
    }

    void install()
    {
        ps2control::addCommand("padchord", [](const std::string &args, ps2control::Reply reply) {
            if (args.rfind("hold", 0) == 0)
            {
                g_sim = static_cast<uint32_t>(std::strtoul(args.c_str() + 4, nullptr, 16));
                return reply("ok");
            }
            if (args == "none")
            {
                g_sim = 0;
                return reply("ok");
            }
            char b[160];
            std::snprintf(b, sizeof b, "ok mode=%d opens=%d captures=%d saves=%d bychord=%d text=%s", static_cast<int>(chordMode()), g_opens.load(), g_captures.load(), g_saves.load(),
                          g_byChord.load() ? 1 : 0, chordText().c_str());
            reply(b);
        });
    }
}
