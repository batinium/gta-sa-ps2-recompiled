// [sa] Tool keys, the decisions without any game or platform state (docs/UX_MENUS.md section 3, docs/MODS.md "Mod keys"):
// which key presses start a port tool (screenshot F8, bug capture F9, record F12, report page F10, debug overlay F3,
// performance log F4) in each mode, and which keys a mod script must not see. Header only, standard library plus the key
// codes of platform/platform.h, so tests/toolkeys builds it alone (tools/toolkeys_check.py).
#pragma once

#include "platform/platform.h"

#include <cstddef>
#include <string>

namespace gtasa::toolkeys
{
    // controls.tool_keys (SA_TOOL_KEYS): how the tools' keys are read.
    enum class Mode
    {
        Off = 0,   // no direct tool keys at all: the tools are reached from F5 only
        Chord = 1, // Ctrl+Shift (controls.tool_chord) + the tool's key; the plain F-key is the mods' (new installs)
        Plain = 2, // the tool's key alone (the old behaviour, kept for an sa.ini from before defaults.version 5)
    };

    // controls.tool_chord: the modifiers a Chord press needs
    enum class Chord
    {
        CtrlShift = 0, // default: avoids Alt+F4 on Windows
        AltShift = 1,
        CtrlAlt = 2,
    };

    enum class Tool
    {
        Screenshot,
        BugCapture,
        Record,
        Report,
        DebugOverlay,
        PerfLog,
        Count,
    };
    constexpr int kToolCount = static_cast<int>(Tool::Count);

    struct ToolInfo
    {
        Tool tool;
        const char *id;      // the command / log name
        const char *label;   // what the F2 / F5 rows and the Mod keys page call it
        const char *setting; // the sa.ini key holding its key
        int defaultKey;      // the key a player who never chose one has
    };

    // THE table of tools: the settings registration, the dispatcher, the Mod keys page and the docs read it.
    inline const ToolInfo &toolInfo(Tool t)
    {
        static const ToolInfo table[kToolCount] = {
            {Tool::Screenshot, "screenshot", "Screenshot", "controls.screenshot_key", platform::KEY_F8},
            {Tool::BugCapture, "bugshot", "Bug capture", "controls.bugshot_key", platform::KEY_F9},
            {Tool::Record, "record", "Record video", "controls.record_key", platform::KEY_F12},
            {Tool::Report, "report", "Report a problem", "controls.report_key", platform::KEY_F10},
            {Tool::DebugOverlay, "debug", "Debug overlay", "controls.dbg_key", platform::KEY_F3},
            {Tool::PerfLog, "perf", "Performance log (CSV)", "controls.perf_key", platform::KEY_F4},
        };
        return table[static_cast<int>(t)];
    }

    struct Mods
    {
        bool ctrl = false, shift = false, alt = false;
    };

    inline Mode toolModeFrom(int v) { return v == 0 ? Mode::Off : v == 2 ? Mode::Plain : Mode::Chord; }
    inline Chord chordFrom(int v) { return v == 1 ? Chord::AltShift : v == 2 ? Chord::CtrlAlt : Chord::CtrlShift; }

    // the chord's modifiers are all down (others may be down too)
    inline bool chordHeld(Chord c, const Mods &m)
    {
        switch (c)
        {
        case Chord::AltShift: return m.alt && m.shift;
        case Chord::CtrlAlt: return m.ctrl && m.alt;
        case Chord::CtrlShift: break;
        }
        return m.ctrl && m.shift;
    }

    // A press (the key went down this frame; `bound` = the tool has a key) starts the tool in this mode?
    inline bool fires(Mode mode, Chord chord, const Mods &m, bool bound, bool keyEdge)
    {
        if (!bound || !keyEdge)
            return false;
        switch (mode)
        {
        case Mode::Off: return false;
        case Mode::Plain: return true;
        case Mode::Chord: break;
        }
        return chordHeld(chord, m);
    }

    // `key` is the key of one tool, and a mod script must not see it now: Chord mode with the chord held (the press belongs to the
    // tool, so a mod on plain F9 is not woken by the bug capture). Plain mode: both react, as they always did (the Mod keys page
    // marks the clash). Off: the key is the mods'.
    inline bool swallowedForMods(Mode mode, Chord chord, const Mods &m, int key, const int *toolKeys, size_t n)
    {
        if (mode != Mode::Chord || key <= 0 || !chordHeld(chord, m))
            return false;
        for (size_t i = 0; i < n; ++i)
            if (toolKeys[i] == key)
                return true;
        return false;
    }

    // Keys that belong to the port in every mode and never reach a mod script: Esc (pause / back), the settings menu key (F2) and
    // the trainer menu's key and Insert. `menuKey` is controls.menu_key, `trainerKey` controls.trainer_key.
    inline bool portKey(int key, int menuKey, int trainerKey = platform::KEY_F5)
    {
        return key > 0 && (key == platform::KEY_ESCAPE || key == menuKey || key == trainerKey || key == platform::KEY_INSERT);
    }

    inline const char *chordName(Chord c)
    {
        switch (c)
        {
        case Chord::AltShift: return "Alt+Shift";
        case Chord::CtrlAlt: return "Ctrl+Alt";
        case Chord::CtrlShift: break;
        }
        return "Ctrl+Shift";
    }

    // A key's name as the player presses it in this mode: "F9", "Ctrl+Shift+F9", "" in Off mode or without a key.
    inline std::string chordLabel(Mode mode, Chord chord, const std::string &keyName)
    {
        if (mode == Mode::Off || keyName.empty())
            return "";
        return mode == Mode::Chord ? std::string(chordName(chord)) + "+" + keyName : keyName;
    }
}
