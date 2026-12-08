// [sa] See sa_padchord.h.
#include "game/sa_padchord.h"

#include "game/sa_glyphs.h"
#include "game/sa_toolkeys.h"
#include "game/sa_trainer.h"
#include "platform/input_router.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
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
        std::atomic<int> g_opens{0}, g_captures{0};
        bool g_told = false;

        // [sa] PADCHORD2: the choices of the two chord buttons (controls.pad_chord_hold / _open): index -> PS2 report mask / glyph
        struct ChordButton { uint16_t mask; glyphs::Button glyph; };
        const ChordButton kChordButtons[] = {
            {0x0001u, glyphs::Button::Select}, {0x0008u, glyphs::Button::Start}, {0x0002u, glyphs::Button::L3}, {0x0004u, glyphs::Button::R3},
            {0x0400u, glyphs::Button::L1},     {0x0800u, glyphs::Button::R1},    {0x0100u, glyphs::Button::L2}, {0x0200u, glyphs::Button::R2},
        };
        const ChordButton &chordButton(const char *key, int fallback)
        {
            const int v = settings::value(key);
            return kChordButtons[v >= 0 && v < 8 ? v : fallback];
        }

        bool isPadDevice(glyphs::Device d)
        {
            return d == glyphs::Device::PlayStation || d == glyphs::Device::Xbox || d == glyphs::Device::Nintendo;
        }
        // a pad the player sees: the chord text is told once when a pad has been used (the glyph layer knows)
        void tellOnce()
        {
            if (g_told || !isPadDevice(glyphs::active()))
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
        const glyphs::Device d = isPadDevice(glyphs::active()) ? glyphs::active() : glyphs::Device::Xbox; // a keyboard / touch player: the usual pad names
        return "hold " + glyphs::name(chordButton("controls.pad_chord_hold", 0).glyph, d) + ", press " +
               glyphs::name(chordButton("controls.pad_chord_open", 1).glyph, d);
    }

    void apply(uint16_t &btns)
    {
        btns = static_cast<uint16_t>(btns & ~static_cast<uint16_t>(g_sim.load()));
        // no layer while a menu has the pad: the F5 menu (its own Select), F2 / the pages (they block the game's input)
        const bool allowed = !trainer::panelOpen() && !ps2control::gameInputBlocked() && !ui::settingsMenuBlocksInput();
        g_layer.setMasks(chordButton("controls.pad_chord_hold", 0).mask, chordButton("controls.pad_chord_open", 1).mask, 0x0004u);
        const Out o = g_layer.step(btns, sa_clock::nowSeconds(), chordMode(), allowed);
        if (o.open)
        {
            g_byChord = true;
            ++g_opens;
            input::request(input::Request::Trainer);
        }
        if (o.capture)
        {
            ++g_captures;
            toolkeys::startTool(toolkeys::Tool::BugCapture);
        }
        if (chordMode() != Mode::Off)
            tellOnce();
    }

    void registerSettings()
    {
        const settings::Rows pad{"Controllers", "Menus"};
        pad.choice("controls.pad_menu_chord", "Open the menus with the pad",
                   "Hold Select and press Start to open the F5 menu.",
                   {{"Hold + press", 1}, {"Off", 0}}, 1, "SA_PAD_CHORD");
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
                   "The button that then opens the F5 menu.",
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
            std::snprintf(b, sizeof b, "ok mode=%d opens=%d captures=%d bychord=%d text=%s", static_cast<int>(chordMode()), g_opens.load(), g_captures.load(),
                          g_byChord.load() ? 1 : 0, chordText().c_str());
            reply(b);
        });
    }
}
