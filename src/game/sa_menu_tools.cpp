// [sa] The Tools tab of the unified menu (F5 > Tools, docs/UX_MENUS.md section 4): every port tool as a row, so a pad or a phone reaches
// what the tool keys do without a chord - Report a problem, Capture now, Screenshot, Record video, Debug overlay, Performance log -
// each with the key it has now ("Ctrl+Shift+F9", "F9", "" with no key), and the three choices that decide those keys (Tool keys,
// the chord, the pad chord). Plain rows of the page builder (sa_menu_tabs.h); the actions go through the tool-key dispatcher
// (toolkeys::startTool), so a tool starts exactly as if its key had been pressed.
#include "game/sa_menu_tabs.h"

#include "game/sa_diag.h"
#include "game/sa_keymap.h"
#include "game/sa_keymap_view.h"
#include "game/sa_modkeys.h"
#include "game/sa_record.h"
#include "game/sa_toolkeys.h"
#include "settings/settings.h"

namespace gtasa::menu
{
    namespace
    {
        using toolkeys::Tool;
        std::function<void()> g_closeMenu;

        // a row that steps a Choice setting with Left / Right (Enter steps it too)
        Row settingChoiceRow(const char *label, const char *key, const char *help)
        {
            Row r;
            r.kind = Row::Adjust;
            r.label = label;
            r.help = help;
            const settings::Spec *s = settings::byKey(key);
            if (!s || s->choices.empty())
            {
                r.kind = Row::Info;
                r.value = "not available";
                return r;
            }
            const int v = settings::value(key);
            size_t at = 0;
            for (size_t i = 0; i < s->choices.size(); ++i)
                if (s->choices[i].value == v)
                    at = i;
            const size_t n = s->choices.size();
            r.value = s->choices[at].label;
            if (const size_t paren = r.value.find(" ("); paren != std::string::npos)
                r.value.resize(paren); // "Chord (Ctrl+Shift + key)": the row has room for the word; the help names the keys
            const std::string k = key;
            auto step = [k, at, n, s](int dir) { settings::set(k, s->choices[(at + n + (dir < 0 ? n - 1 : 1)) % n].value); };
            r.left = [step] { step(-1); };
            r.right = [step] { step(+1); };
            r.enter = r.right;
            return r;
        }

        // an action row of a tool: the key it has now is the value
        Row toolRow(Tool t, const char *label, const char *help, bool closeFirst, std::string value = "")
        {
            Row r;
            r.kind = Row::Item;
            r.label = label;
            r.help = help;
            r.value = value.empty() ? toolkeys::toolKeyLabel(t) : std::move(value);
            r.enter = [t, closeFirst] {
                if (closeFirst && g_closeMenu)
                    g_closeMenu(); // the picture should show the game, not this menu
                toolkeys::startTool(t);
            };
            return r;
        }
    }

    void setToolsCloseHook(std::function<void()> closeMenu) { g_closeMenu = std::move(closeMenu); }

    void toolsRows(std::vector<Row> &rows)
    {
        {
            Row r;
            r.kind = Row::Item;
            r.label = "Report a problem";
            r.value = toolkeys::toolKeyLabel(Tool::Report);
            r.help = "The report page: capture, what happened, a zip to send, the plugin health and the run log.";
            r.enter = [] {
                if (g_closeMenu)
                    g_closeMenu();
                diag::openPage(true);
            };
            rows.push_back(std::move(r));
        }
        rows.push_back(toolRow(Tool::BugCapture, "Capture now",
                               "Saves the recent frames and game state to captures/.", false));
        rows.push_back(toolRow(Tool::Screenshot, "Screenshot", "Saves the picture as shown, without this menu, to the screenshots folder.", true));
        {
            const std::string st = record::statusText();
            const bool on = st.rfind("not recording", 0) != 0;
            rows.push_back(toolRow(Tool::Record, on ? "Stop recording" : "Record video",
                                   "Starts or stops the video of the window and the sound (an MP4 in recordings/). Shows the time while it runs.", !on,
                                   on ? st : std::string()));
        }
        rows.push_back(toolRow(Tool::DebugOverlay, "Debug overlay", "Cycles the debug overlay: performance, target, info, boxes, off.", false));
        rows.push_back(toolRow(Tool::PerfLog, "Performance log", "Starts and stops a log of frame times.", false));
        rows.push_back(settingChoiceRow("Tool keys", "controls.tool_keys",
                                 "Chord: Ctrl+Shift plus the key. Off: this menu only."));
        rows.push_back(settingChoiceRow("Tool keys chord", "controls.tool_chord", "The modifier keys held with a tool's key when Tool keys is Chord."));
        rows.push_back(settingChoiceRow("Pad menu chord", "controls.pad_menu_chord",
                                 "Hold Select, press Start. Select + R3 captures."));
        {
            Row r;
            r.kind = Row::Sub;
            r.label = "Keys";
            r.value = modkeys::homeValue();
            r.page = kModsKeys;
            r.help = "All tool and mod keys. Red marks a clash.";
            rows.push_back(std::move(r));
        }
        if (keymap::pageOn())
        {
            Row r;
            r.kind = Row::Item;
            r.label = "Keyboard map";
            r.help = "A picture of the keyboard: every key tinted by its owner (controls, menus, tools, mods) and which are free.";
            r.enter = [] {
                if (g_closeMenu)
                    g_closeMenu();
                keymap::view::openFromTrainer("tools");
            };
            rows.push_back(std::move(r));
        }
    }
}
