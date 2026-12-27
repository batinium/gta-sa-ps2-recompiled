// See sa_keymap_view.h.
#include "game/sa_keymap_view.h"

#include "game/sa_keymap.h"
#include "platform/platform.h"
#include "platform/key_name.h" // keyFollowsLayout
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "game/sa_padchord.h"
#include "game/sa_trainer.h"
#include "settings/settings_layout.h"
#include "util/env.h"
#include "ui/menu_touch.h"
#include "ui/overlay_exit.h"
#include "ui/pad_nav.h"
#include "ui/prompts.h"
#include "ui/settings_menu.h"
#include "ui/theme.h"
#include "util/str.h"

#include "imgui.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <map>
#include <mutex>

namespace gtasa::keymap::view
{
    namespace
    {
        namespace tm = ui::touchmenu;
        namespace th = ui::theme;

        std::atomic<bool> g_open{false};
        bool g_fromMenu = false; // opened from F2: closing goes back there
        std::string g_returnTab; // opened from F5 (Settings or Tools tab): closing opens that tab again
        View g_view = View::Picture; // the view asked for (effectiveView() says what fits)
        int g_sel = platform::KEY_F9; // the selected key (a platform::Key)
        int g_row = 0;           // list view: the selected row
        float g_scroll = 0.0f;   // list view: pixels scrolled
        Snapshot g_snap;
        double g_snapAt = -10.0;

        // the control channel's requests, taken by the next frame
        std::atomic<int> g_cmdOpen{0}, g_cmdView{0}, g_cmdSel{0}; // open: 1 open 2 close; view: a View + 1; sel: a key
        std::mutex g_stateMu;
        std::string g_state = "closed";
        std::string g_cmdSelSetting; // `keymap select <setting>`: an Actions / Pad row (under g_stateMu)

        // [sa] CONTROLS PAGE: rebinding state. capture: a Key setting waits for the next key, mouse button or wheel notch (armed once every
        // input was let go: the Enter / click that started it); pick: a key was chosen in the picture and the Actions list says which
        // action gets it.
        std::string g_capSetting;
        bool g_capArmed = false;
        int g_pendingKey = 0;
        View g_viewBeforePick = View::Picture;
        std::string g_msg; // the last change / refusal, shown in the status line for a few seconds
        double g_msgUntil = 0.0;
        struct ListState
        {
            int row = 0;
            float scroll = 0.0f;
        };
        ListState g_act, g_padList;
        tm::Rect g_cancelRect{0, 0, 0, 0}; // the status line's Cancel button (the click on it is not a binding)

        // ---- colours: one per owner ----
        ImU32 ownerColor(Owner o)
        {
            switch (o)
            {
            case Owner::Game: return th::rgba(59, 130, 196);
            case Owner::Menu: return th::rgba(224, 136, 58);
            case Owner::Tool: return th::rgba(47, 174, 155);
            case Owner::Mod: return th::rgba(155, 107, 209);
            case Owner::Free: break;
            }
            return th::palette().control;
        }

        const KeyInfo *infoOf(int key)
        {
            for (const KeyInfo &k : g_snap.keys)
                if (k.key == key)
                    return &k;
            return nullptr;
        }
        bool chordOnly(const KeyInfo &k) // the tint comes from a chord tool alone: a plain press reaches nobody
        {
            // [sa] the drawing follows the mode in force: in Chord mode every tool key is a chord (F3 / F4 as F8 / F12), whatever a use says
            const bool chordMode = g_snap.in.mode == ToolMode::Chord;
            for (const Use &u : k.uses)
                if (!(u.owner == Owner::Tool && (u.chord || chordMode)))
                    return false;
            return !k.uses.empty();
        }
        bool hasMod(const KeyInfo &k)
        {
            for (const Use &u : k.uses)
                if (u.owner == Owner::Mod)
                    return true;
            return false;
        }

        // ---- the list view's rows: grouped by owner, one per use ----
        struct ListRow
        {
            bool heading = false;
            Owner owner = Owner::Free;
            int key = 0;
            std::string title, text, tag, setting; // setting: the key setting this use is bound by (Enter rebinds it); "" for a fixed key
        };
        std::vector<ListRow> ownerRows()
        {
            std::vector<ListRow> rows;
            for (Owner o : {Owner::Menu, Owner::Tool, Owner::Game, Owner::Mod})
            {
                std::vector<ListRow> part;
                for (const KeyInfo &k : g_snap.keys)
                    for (const Use &u : k.uses)
                    {
                        if (u.owner != o || u.modifier)
                            continue;
                        ListRow r;
                        r.owner = o;
                        r.key = k.key;
                        r.title = keyLabel(k.key);
                        if (o == Owner::Tool && u.chord)
                            r.title = g_snap.in.chord + "+" + r.title;
                        r.setting = u.setting;
                        r.text = o == Owner::Mod ? u.mod + "  -  " + sa_util::leafName(u.file) : u.what;
                        r.tag = k.clash && o == Owner::Mod ? "clash" : o == Owner::Mod ? (u.exact ? "seen" : "guess") : "";
                        part.push_back(std::move(r));
                    }
                if (part.empty())
                    continue;
                ListRow h;
                h.heading = true;
                h.owner = o;
                h.title = ownerTitle(o);
                rows.push_back(std::move(h));
                for (ListRow &r : part)
                    rows.push_back(std::move(r));
            }
            return rows;
        }
        std::string freeKeysText()
        {
            std::string s;
            for (const Cell &c : pictureLayout())
            {
                if (c.key >= platform::KEY_MOUSE_LEFT)
                    continue;
                const KeyInfo *k = infoOf(c.key);
                if (!k || k->uses.empty())
                    s += (s.empty() ? "" : "  ") + keyLabel(c.key);
            }
            return s;
        }

        // ---- input ----
        struct Rep
        {
            bool prev = false;
            double next = 0.0;
        };
        bool repeat(Rep &r, bool now, double t)
        {
            bool fire = false;
            if (now && !r.prev)
                fire = true, r.next = t + 0.38;
            else if (now && t >= r.next)
                fire = true, r.next = t + 0.075;
            r.prev = now;
            return fire;
        }

        void reloadOwners(bool force)
        {
            const double t = ImGui::GetTime();
            if (!force && t - g_snapAt < 0.5)
                return;
            g_snapAt = t;
            g_snap = currentOwners(false);
        }

        void publishState(const std::string &s)
        {
            std::lock_guard<std::mutex> l(g_stateMu);
            g_state = s;
        }

        int rowCount(const std::vector<ListRow> &rows)
        {
            return static_cast<int>(rows.size());
        }
        // the next selectable row from `i` in direction `dir` (headings are skipped); i itself when there is none
        int stepRow(const std::vector<ListRow> &rows, int i, int dir)
        {
            for (int j = i + dir; j >= 0 && j < rowCount(rows); j += dir)
                if (!rows[static_cast<size_t>(j)].heading)
                    return j;
            return i;
        }
        int firstRow(const std::vector<ListRow> &rows)
        {
            return stepRow(rows, -1, 1) == -1 ? 0 : stepRow(rows, -1, 1);
        }
        int rowOfKey(const std::vector<ListRow> &rows, int key)
        {
            for (int j = 0; j < rowCount(rows); ++j)
                if (!rows[static_cast<size_t>(j)].heading && rows[static_cast<size_t>(j)].key == key)
                    return j;
            return -1;
        }


        // ---- [sa] CONTROLS PAGE: rows over the settings registry (the rows F2 > Controls has; nothing is stored here) ----
        struct SRow
        {
            bool heading = false;
            std::string setting; // the registry key; "" for a heading and for the pad's reset row
            std::string title, value, tag;
            bool key = false;    // a Key setting: Enter waits for a key
            bool locked = false; // an environment variable or another setting decides it (the PS2 key layout)
        };
        bool settingLocked(const settings::Spec &s) { return settings::overridden(s.key) || (s.locked && s.locked()); }
        std::string settingValueText(const settings::Spec &s)
        {
            const int v = s.type == settings::Type::Key ? bindingNow(s) : settings::value(s.key);
            switch (s.type)
            {
            case settings::Type::Key: return v <= 0 ? "-" : keyLabel(v);
            case settings::Type::Toggle: return v ? "On" : "Off";
            case settings::Type::Choice:
                for (const settings::Choice &c : s.choices)
                    if (c.value == v)
                        return c.label;
                break;
            case settings::Type::Integer:
            {
                char buf[48];
                std::snprintf(buf, sizeof buf, s.format.c_str(), v);
                return buf;
            }
            default: break;
            }
            return std::to_string(v);
        }
        SRow settingRowOf(const settings::Spec &s)
        {
            SRow r;
            r.setting = s.key;
            r.key = s.type == settings::Type::Key;
            r.title = settings::layout::labelOf(s) + (s.hidden ? " (second key)" : "");
            r.value = settingValueText(s);
            r.locked = settingLocked(s);
            return r;
        }
        // every key setting grouped by its F2 section, then the mouse rows
        std::vector<SRow> actionRows()
        {
            std::vector<std::string> order;
            std::map<std::string, std::vector<SRow>> by;
            for (const settings::Spec &s : settings::all())
            {
                if (s.type != settings::Type::Key || s.transient)
                    continue;
                std::string sec = settings::layout::sectionOf(s);
                if (sec.empty())
                    sec = settings::layout::pageOf(s);
                if (!by.count(sec))
                    order.push_back(sec);
                by[sec].push_back(settingRowOf(s));
            }
            std::vector<SRow> rows;
            for (const std::string &sec : order)
            {
                SRow h;
                h.heading = true;
                h.title = sec;
                rows.push_back(std::move(h));
                for (SRow &r : by[sec])
                    rows.push_back(std::move(r));
            }
            static const char *const kMouse[] = {"controls.mouse_look", "controls.mouse_sens", "controls.mouse_invert_y", "controls.aim_mode",
                                                 "controls.auto_lock", "controls.mouse_driveby"};
            std::vector<SRow> mouse;
            for (const char *k : kMouse)
                if (const settings::Spec *sp = settings::byKey(k))
                    mouse.push_back(settingRowOf(*sp));
            if (!mouse.empty())
            {
                SRow h;
                h.heading = true;
                h.title = "Mouse";
                rows.push_back(std::move(h));
                for (SRow &r : mouse)
                    rows.push_back(std::move(r));
            }
            return rows;
        }
        bool isPadMapKey(const std::string &k) { return k.rfind("controls.padmap_", 0) == 0; }
        std::vector<SRow> padRows()
        {
            std::vector<SRow> rows;
            for (const settings::Spec &s : settings::all())
                if (isPadMapKey(s.key) && s.type == settings::Type::Choice)
                {
                    SRow r = settingRowOf(s);
                    r.tag = settings::value(s.key) != s.defaultValue ? "changed" : "";
                    rows.push_back(std::move(r));
                }
            SRow reset;
            reset.title = "Restore the pad's defaults";
            rows.push_back(std::move(reset));
            return rows;
        }
        int firstSelectable(const std::vector<SRow> &rows)
        {
            for (size_t i = 0; i < rows.size(); ++i)
                if (!rows[i].heading)
                    return static_cast<int>(i);
            return 0;
        }
        int stepSel(const std::vector<SRow> &rows, int i, int dir)
        {
            for (int j = i + dir; j >= 0 && j < static_cast<int>(rows.size()); j += dir)
                if (!rows[static_cast<size_t>(j)].heading)
                    return j;
            return i;
        }
        int rowOfSetting(const std::vector<SRow> &rows, const std::string &setting)
        {
            for (size_t i = 0; i < rows.size(); ++i)
                if (!rows[i].heading && rows[i].setting == setting)
                    return static_cast<int>(i);
            return -1;
        }

        void tellPlayer(const std::string &text)
        {
            g_msg = text;
            g_msgUntil = ImGui::GetTime() + 6.0;
            gtasa::trainer::notify(text);
        }
        // a change was made: the owners (the picture, the list) are read again at once
        void changed() { reloadOwners(true); }

        void stepRegistrySetting(const settings::Spec &s, int dir)
        {
            if (settingLocked(s))
            {
                tellPlayer(settings::layout::labelOf(s) + ": not available now");
                return;
            }
            const int v = settings::value(s.key);
            switch (s.type)
            {
            case settings::Type::Toggle: settings::set(s.key, v ? 0 : 1); break;
            case settings::Type::Choice:
            {
                int at = 0;
                for (size_t i = 0; i < s.choices.size(); ++i)
                    if (s.choices[i].value == v)
                        at = static_cast<int>(i);
                if (!s.choices.empty())
                    settings::set(s.key, s.choices[static_cast<size_t>(stepIndex(at, dir, static_cast<int>(s.choices.size())))].value);
                break;
            }
            case settings::Type::Integer:
                settings::set(s.key, std::clamp(v + std::max(1, (s.max - s.min) / 20) * (dir < 0 ? -1 : 1), s.min, s.max));
                break;
            default: return;
            }
            changed();
        }
        void startCapture(const std::string &setting)
        {
            const settings::Spec *s = settings::byKey(setting);
            if (!s || s->type != settings::Type::Key)
                return;
            if (settingLocked(*s))
            {
                tellPlayer(settings::layout::labelOf(*s) + ": not available now" + (s->lockedNote.empty() ? "" : " (" + s->lockedNote + ")"));
                return;
            }
            g_capSetting = setting;
            g_capArmed = false;
        }
        // THE binding: the settings menu's own rule (ui::rebindSetting): the keys of a group stay exclusive, a menu key refuses
        void bindNow(const std::string &setting, int key)
        {
            const settings::Spec *s = settings::byKey(setting);
            const std::string label = s ? settings::layout::labelOf(*s) : setting;
            const std::string why = ui::rebindSetting(setting, key);
            if (why.empty())
                tellPlayer(label + ": " + (key ? keyLabel(key) : std::string("cleared")));
            else
                tellPlayer("Not changed: " + why);
            changed();
        }
        void resetPad()
        {
            for (const settings::Spec &s : settings::all())
                if (isPadMapKey(s.key))
                    settings::set(s.key, s.defaultValue);
            tellPlayer("Pad buttons: defaults restored");
            changed();
        }
        void cancelPick()
        {
            if (g_pendingKey)
                g_view = g_viewBeforePick;
            g_pendingKey = 0;
        }
        void activateRow(const SRow &r)
        {
            if (r.heading)
                return;
            if (r.setting.empty())
                return resetPad();
            const settings::Spec *s = settings::byKey(r.setting);
            if (!s)
                return;
            if (s->type != settings::Type::Key)
                return stepRegistrySetting(*s, +1);
            if (g_pendingKey)
            {
                const int key = g_pendingKey;
                bindNow(r.setting, key);
                if (bindingNow(*s) == key) // done; a refusal keeps the pick open (another action can be chosen)
                    cancelPick();
                return;
            }
            startCapture(r.setting);
        }
        // Enter / a click on a key of the picture (or a row of the owner list without a setting): its first rebindable use waits for a new
        // key; a key with none is picked and the Actions list says which action takes it
        std::string rebindableUseOf(int key)
        {
            if (const KeyInfo *k = infoOf(key))
                for (const Use &u : k->uses)
                    if (!u.setting.empty() && settings::byKey(u.setting) && settings::byKey(u.setting)->type == settings::Type::Key)
                        return u.setting;
            return "";
        }
        void activateKey(int key)
        {
            const std::string setting = rebindableUseOf(key);
            if (!setting.empty())
                return startCapture(setting);
            g_pendingKey = key;
            g_viewBeforePick = g_view;
            g_view = View::Actions;
        }
        // the capture: every input let go first, then the next key / mouse button / wheel notch binds; Delete clears an optional one
        void captureNextKey(bool hidden, bool pointerOnCancel)
        {
            if (g_capSetting.empty())
                return;
            const settings::Spec *s = settings::byKey(g_capSetting);
            if (!s)
            {
                g_capSetting.clear();
                return;
            }
            auto down = [&](int k) { return (!hidden && platform::keyDown(k)) || ps2control::keyDown(k); };
            if (!g_capArmed)
            {
                bool any = false;
                for (int k = 1; k < platform::KEY_COUNT && !any; ++k)
                    any = down(k);
                g_capArmed = !any && !platform::mouseDown(platform::MOUSE_LEFT) && !platform::mouseDown(platform::MOUSE_RIGHT);
                return;
            }
            for (int k = 1; k < platform::KEY_COUNT; ++k)
            {
                if (!((!hidden && platform::keyPressed(k)) || ps2control::keyPressed(k)))
                    continue;
                if (k == platform::KEY_ESCAPE || (k == platform::KEY_MOUSE_LEFT && pointerOnCancel))
                    continue;
                const std::string setting = g_capSetting;
                g_capSetting.clear();
                bindNow(setting, k == platform::KEY_DELETE && s->optional ? 0 : k);
                return;
            }
        }

        void drawLegend(ImDrawList *dl, float x, float y, float maxX, float fs, float &usedH) // dl null: measure only
        {
            const th::Palette &P = th::palette();
            struct Item
            {
                const char *label;
                Owner o;
                int style; // 0 solid, 1 chord (faint with a border), 2 free, 3 clash (red border)
            };
            const Item items[] = {{"Game control", Owner::Game, 0}, {"Port menu", Owner::Menu, 0}, {"Port tool", Owner::Tool, 0},
                                  {"Tool chord", Owner::Tool, 1}, {"Mod key", Owner::Mod, 0},       {"Free", Owner::Free, 2},
                                  {"Clash", Owner::Free, 3}};
            const float sq = fs * 0.95f, gap = fs * 0.5f;
            float cx = x, cy = y;
            for (const Item &it : items)
            {
                const float w = sq + gap * 0.5f + th::font()->CalcTextSizeA(fs, 1e9f, 0.0f, it.label).x;
                if (cx + w > maxX && cx > x)
                    cx = x, cy += sq + gap * 0.6f;
                const ImVec2 a(cx, cy), b(cx + sq, cy + sq);
                if (!dl)
                {
                    cx += w + gap;
                    continue;
                }
                if (it.style == 1)
                {
                    dl->AddRectFilled(a, b, th::withAlpha(ownerColor(it.o), 0.30f), 3.0f);
                    dl->AddRect(a, b, ownerColor(it.o), 3.0f, 0, 2.0f);
                }
                else if (it.style == 3)
                {
                    dl->AddRectFilled(a, b, P.control, 3.0f);
                    dl->AddRect(a, b, P.red, 3.0f, 0, 2.0f);
                }
                else
                    dl->AddRectFilled(a, b, it.style == 2 ? P.control : th::withAlpha(ownerColor(it.o), 0.85f), 3.0f);
                if (it.style == 2)
                    dl->AddRect(a, b, P.controlLine, 3.0f);
                dl->AddText(th::font(), fs, ImVec2(cx + sq + gap * 0.5f, cy), P.dim, it.label);
                cx += w + gap;
            }
            usedH = (cy - y) + sq;
        }

        std::string toolKeysLine()
        {
            const Inputs &in = g_snap.in;
            switch (in.mode)
            {
            case ToolMode::Chord: return "Tool keys: chord, " + in.chord + " + the tool's key";
            case ToolMode::Off: return "Tool keys: off (the menu's Tools page only)";
            case ToolMode::Plain: break;
            }
            return "Tool keys: plain F-keys";
        }

        // "Pad: hold View, press Menu opens the menu" ("" with the chord off)
        std::string padChordLine()
        {
            const std::string t = gtasa::padchord::chordText();
            return t.empty() ? std::string() : "Pad: " + t + " opens the menu";
        }

        tm::Gesture g_gesture;
        void closeNow()
        {
            if (!g_open.load())
                return;
            g_open = false;
            ui::overlay::closed();
            g_capSetting.clear();
            g_pendingKey = 0;
            if (g_fromMenu)
                ui::openSettingsMenu("Keyboard & mouse");
            else if (!g_returnTab.empty())
                gtasa::trainer::openTab(g_returnTab); // [sa] opened from F5: back to the tab it came from
            g_fromMenu = false;
            g_returnTab.clear();
            publishState("closed");
        }
    } // namespace

    bool pageIsOpen() { return g_open.load(); }

    void showPage(bool fromSettingsMenu)
    {
        if (!pageOn())
            return;
        if (fromSettingsMenu)
            ui::closeSettingsMenu();
        g_fromMenu = fromSettingsMenu;
        g_returnTab.clear();
        g_open = true;
    }
    void openFromTrainer(const std::string &tab)
    {
        if (!pageOn())
            return;
        g_fromMenu = false;
        g_returnTab = tab;
        g_open = true;
    }
    void closePage() { g_cmdOpen = 2; }

    std::string command(const std::string &verb, const std::string &rest)
    {
        if (verb == "open")
            return g_cmdOpen = 1, "ok";
        if (verb == "close")
            return g_cmdOpen = 2, "ok";
        if (verb == "view")
        {
            View v;
            if (!viewFromName(rest, v))
                return "error usage: keymap view picture|list|actions|pad";
            return g_cmdView = static_cast<int>(v) + 1, "ok";
        }
        if (verb == "bind") // `keymap bind <setting> <key|none>`: the page's rebinding, from the control channel (a hidden run has no mouse)
        {
            std::string setting, key;
            sa_util::splitVerb(rest, setting, key);
            const settings::Spec *sp = settings::byKey(setting);
            if (!sp || sp->type != settings::Type::Key)
                return "error unknown key setting: " + setting;
            int k = 0;
            if (sa_util::lower(sa_util::trim(key)) != "none")
            {
                for (const Cell &c : pictureLayout())
                    if (sa_util::lower(keyLabel(c.key)) == sa_util::lower(sa_util::trim(key)) || sa_util::lower(c.label) == sa_util::lower(sa_util::trim(key)))
                        k = c.key;
                if (!k)
                    return "error unknown key: " + key;
            }
            const std::string why = ui::rebindSetting(setting, k);
            return why.empty() ? "ok " + setting + "=" + std::to_string(settings::value(setting)) : "error " + why;
        }
        if (verb == "select")
        {
            if (settings::byKey(sa_util::trim(rest))) // an Actions / Pad row: that view opens on it
            {
                g_cmdView = static_cast<int>(isPadMapKey(sa_util::trim(rest)) ? View::Pad : View::Actions) + 1;
                std::lock_guard<std::mutex> l(g_stateMu);
                return g_cmdSelSetting = sa_util::trim(rest), "ok";
            }
            for (const Cell &c : pictureLayout())
                if (sa_util::lower(keyLabel(c.key)) == sa_util::lower(sa_util::trim(rest)) || sa_util::lower(c.label) == sa_util::lower(sa_util::trim(rest)))
                    return g_cmdSel = c.key, "ok";
            return "error unknown key: " + rest;
        }
        std::lock_guard<std::mutex> l(g_stateMu);
        return "ok " + g_state;
    }

    void registerSettings()
    {
        if (!pageOn())
            return;
        settings::Spec s;
        s.key = "controls.keymap_page";
        s.page = "Keyboard & mouse";
        s.section = "Menus";
        s.label = "Keyboard map";
        s.help = "See what every key does, including mod keys.";
        s.type = settings::Type::Action;
        s.button = "Show";
        s.onChange = [](int) { showPage(true); };
        settings::add(s);
    }

    void draw()
    {
        if (!pageOn())
            return;
        static bool declared = false;
        if (!declared)
        {
            declared = true;
            ui::overlay::declare({"keymap", [] { return g_open.load(); }, [] { g_cmdOpen = 1; }, [] { g_cmdOpen = 2; }, nullptr});
        }
        // requests of the control channel
        if (const int c = g_cmdOpen.exchange(0))
        {
            if (c == 1 && !g_open.load())
                g_fromMenu = false, g_open = true;
            else if (c == 2)
                closeNow();
        }
        static bool wasOpen = false;
        const bool isUp = g_open.load();
        if (isUp && !wasOpen)
        {
            ui::overlay::swallow(); // the press that opened it is not its close
            g_gesture.reset();
            reloadOwners(true);
        }
        wasOpen = isUp;
        if (!isUp || ui::pagesCovered())
            return;
        reloadOwners(false);
        if (const int v = g_cmdView.exchange(0))
            g_view = static_cast<View>(v - 1), cancelPick();
        if (const int k = g_cmdSel.exchange(0))
            g_sel = k;
        if (ui::overlay::keys().any())
        {
            if (!g_capSetting.empty() || g_pendingKey) // Esc / B while waiting for a key or an action: cancels that, the page stays
            {
                g_capSetting.clear();
                cancelPick();
                tellPlayer("Cancelled");
                return;
            }
            closeNow();
            wasOpen = false;
            return;
        }

        const th::Metrics &M = th::metrics();
        const th::Palette &P = th::palette();
        const bool touchy = tm::touchMode();
        const float fs = M.small, body = M.body;
        const float lineH = th::lineAdvance(fs);
        const float margin = std::max(8.0f, fs * 0.6f);
        const float topInset = tm::topInset();
        float px0 = M.x0 + margin, px1 = M.x1 - margin;
        const float py0 = std::max(M.y0, ImGui::GetMainViewport()->Pos.y + topInset) + margin, // topInset is from the screen's top
                     py1 = M.y1 - margin;
        const bool remap = controlsPageOn();
        if (g_view != View::Picture)
        {
            const float w = std::min(px1 - px0, 64.0f * fs);
            px0 = (px0 + px1 - w) * 0.5f, px1 = px0 + w;
        }
        const float pad = fs * 0.7f;
        const float ix0 = px0 + pad, ix1 = px1 - pad; // the content's edges

        // the picture needs keys big enough to read: else the list
        const float headH = std::max(body * 2.0f, touchy ? tm::targetSize() + 4.0f : 0.0f);
        const float statusH = std::max(lineH * 1.3f, touchy ? tm::targetSize() : 0.0f);
        const float chipsH = statusH; // the view chips (Picture, List, Actions, Controller) under the status line
        const std::string padLine = padChordLine(); // [sa] the pad's menu chord, under the tool keys line
        const float padLineH = padLine.empty() ? 0.0f : lineH * 1.15f;
        const float footH = lineH * 1.6f;
        float legendH = 0.0f;
        drawLegend(nullptr, ix0, 0.0f, ix1, fs, legendH); // measured the way it is drawn
        const float detailH = lineH * 6.4f;
        const float pictureH = (py1 - py0) - pad * 2 - headH - statusH - chipsH - padLineH - legendH - footH - detailH - fs * 1.2f;
        const float unit = std::min((ix1 - ix0) / layoutWidth(), pictureH / layoutHeight());
        const bool pictureFits = unit >= fs * 1.55f;
        const View view = effectiveView(g_view, pictureFits, remap);
        const bool listNow = view == View::List;
        const bool setView = view == View::Actions || view == View::Pad; // rows over the settings registry (the Controls page)

        // ---- input: this frame's moves ----
        const bool hidden = ps2control::hiddenMode();
        const double now = ImGui::GetTime();
        static Rep rl, rr, ru, rd, rpu, rpd;
        auto held = [&](int key) { return !hidden && platform::keyDown(key); };
        // [sa] the shared pad map (ui/pad_nav.h): D-pad or left stick move from key to key, L1 / R1 / L2 / R2 page the list, Square switches
        // picture and list; ui.pad_nav off: the page's own pad reading
        const bool pn = ui::padnav::navOn();
        ui::padnav::Tracker &pt = ui::padnav::tracker();
        const bool pad_ok = !hidden && platform::gamepadConnected() && !pn;
        const float sx = pad_ok ? platform::gamepadAxis(platform::AXIS_LEFT_X) : 0.0f, sy = pad_ok ? platform::gamepadAxis(platform::AXIS_LEFT_Y) : 0.0f;
        auto inj = [&](int key) { return ps2control::keyPressed(key); };
        const bool capturing = !g_capSetting.empty();
        const bool goL0 = repeat(rl, held(platform::KEY_LEFT) || (pad_ok && (platform::gamepadButton(platform::GAMEPAD_DPAD_LEFT) || sx < -0.6f)), now) || inj(platform::KEY_LEFT) || (pn && pt.repeat(ui::padnav::Left));
        const bool goR0 = repeat(rr, held(platform::KEY_RIGHT) || (pad_ok && (platform::gamepadButton(platform::GAMEPAD_DPAD_RIGHT) || sx > 0.6f)), now) || inj(platform::KEY_RIGHT) || (pn && pt.repeat(ui::padnav::Right));
        const bool goU0 = repeat(ru, held(platform::KEY_UP) || (pad_ok && (platform::gamepadButton(platform::GAMEPAD_DPAD_UP) || sy < -0.6f)), now) || inj(platform::KEY_UP) || (pn && pt.repeat(ui::padnav::Up));
        const bool goD0 = repeat(rd, held(platform::KEY_DOWN) || (pad_ok && (platform::gamepadButton(platform::GAMEPAD_DPAD_DOWN) || sy > 0.6f)), now) || inj(platform::KEY_DOWN) || (pn && pt.repeat(ui::padnav::Down));
        // [sa] with the Controls page (remap) L1 / R1 switch the view and only L2 / R2 page a list; without it L1 / R1 page too, as before
        const bool pgU0 = repeat(rpu, held(platform::KEY_PAGE_UP) || (pad_ok && platform::gamepadButton(platform::GAMEPAD_LEFT_SHOULDER)), now) || inj(platform::KEY_PAGE_UP) ||
                          (pn && ((!remap && pt.edge(ui::padnav::TabPrev)) || pt.edge(ui::padnav::PagePrev)));
        const bool pgD0 = repeat(rpd, held(platform::KEY_PAGE_DOWN) || (pad_ok && platform::gamepadButton(platform::GAMEPAD_RIGHT_SHOULDER)), now) || inj(platform::KEY_PAGE_DOWN) ||
                          (pn && ((!remap && pt.edge(ui::padnav::TabNext)) || pt.edge(ui::padnav::PageNext)));
        static bool prevWest = false, prevSouth = false;
        const bool west = !hidden && platform::gamepadConnected() && !pn && platform::gamepadButton(platform::GAMEPAD_WEST);
        const bool south = !hidden && platform::gamepadConnected() && !pn && platform::gamepadButton(platform::GAMEPAD_SOUTH);
        const bool shiftHeld = !hidden && (platform::keyDown(platform::KEY_LEFT_SHIFT) || platform::keyDown(platform::KEY_RIGHT_SHIFT));
        const bool toggle = (west && !prevWest) || (!hidden && platform::keyPressed(platform::KEY_TAB)) || inj(platform::KEY_TAB) || (pn && pt.edge(ui::padnav::Alt));
        // the view to step to: Tab / Square forward (Shift+Tab back), L1 / R1 on a pad (the Controls page only)
        int viewDir = toggle && !capturing ? (shiftHeld ? -1 : 1) : 0;
        if (remap && pn && !capturing && pt.edge(ui::padnav::TabPrev))
            viewDir = -1;
        if (remap && pn && !capturing && pt.edge(ui::padnav::TabNext))
            viewDir = 1;
        // [sa] CONTROLS PAGE: Enter / Cross rebinds or changes the selected row, Delete / Triangle clears it (nothing while a key is awaited:
        // those presses are the new binding)
        const bool enterNow = remap && !capturing &&
                              ((!hidden && (platform::keyPressed(platform::KEY_ENTER) || platform::keyPressed(platform::KEY_KP_ENTER))) || inj(platform::KEY_ENTER) ||
                               inj(platform::KEY_KP_ENTER) || (south && !prevSouth) || (pn && pt.edge(ui::padnav::Accept)));
        const bool clearNow = remap && !capturing && ((!hidden && platform::keyPressed(platform::KEY_DELETE)) || inj(platform::KEY_DELETE) || (pn && pt.edge(ui::padnav::More)));
        prevWest = west;
        prevSouth = south;
        const bool goL = goL0 && !capturing, goR = goR0 && !capturing, goU = goU0 && !capturing, goD = goD0 && !capturing;
        const bool pgU = pgU0 && !capturing, pgD = pgD0 && !capturing;

        std::string stateRow; // the selected Actions / Controller row, for `keymap state`
        tm::Gesture &gesture = g_gesture;
        tm::feed(gesture, tm::pointer());
        const tm::Pointer ptr = tm::pointer();
        captureNextKey(hidden, g_cancelRect.contains(ptr.x, ptr.y)); // [sa] CONTROLS PAGE: the awaited key binds (before anything else reads this frame's presses)

        // ---- the window ----
        ImGui::SetNextWindowPos(ImVec2(px0, py0), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(px1 - px0, py1 - py0), ImGuiCond_Always);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImGui::ColorConvertU32ToFloat4(th::withAlpha(P.panel, 0.96f)));
        ImGui::PushStyleColor(ImGuiCol_Border, ImGui::ColorConvertU32ToFloat4(P.controlLine));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        if (ImGui::Begin("##keymap", nullptr,
                         ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                             ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoNav))
        {
            ImDrawList *dl = ImGui::GetWindowDrawList();
            float y = py0 + pad;

            // header: the title, the page's own close button
            tm::Rect backR, closeR;
            tm::headerButtons(px0, py0 + pad * 0.5f, px1, headH, false, P.accent, backR, closeR);
            th::bold(dl, body, ix0, py0 + pad + (headH - body) * 0.5f - pad * 0.5f, P.accent, remap ? "CONTROLS" : "KEYBOARD MAP");
            if (gesture.tapped() && closeR.contains(gesture.downX(), gesture.downY()))
            {
                closeNow();
                wasOpen = false;
                ImGui::End();
                ImGui::PopStyleVar(3);
                ImGui::PopStyleColor(2);
                return;
            }
            y += headH;

            // status: the tool keys mode (or what the page waits for / the last change), with Cancel while a key is awaited
            const bool waiting = capturing || g_pendingKey != 0;
            g_cancelRect = tm::Rect{0, 0, 0, 0};
            std::string statusText = toolKeysLine();
            ImU32 statusCol = P.dim;
            if (capturing)
            {
                const settings::Spec *cs = settings::byKey(g_capSetting);
                statusText = "Press the new key, mouse button or wheel for " + (cs ? settings::layout::labelOf(*cs) : g_capSetting) +
                             (cs && cs->optional ? " (Delete clears)" : "");
                statusCol = P.accent;
            }
            else if (g_pendingKey)
            {
                statusText = "Choose the action that gets " + keyLabel(g_pendingKey) + " (Enter binds it)";
                statusCol = P.accent;
            }
            else if (ImGui::GetTime() < g_msgUntil && !g_msg.empty())
            {
                statusText = g_msg;
                statusCol = P.text;
            }
            float statusRight = ix1;
            if (waiting)
            {
                const float cw = th::font()->CalcTextSizeA(fs, 1e9f, 0.0f, "Cancel").x + fs * 1.6f;
                g_cancelRect = tm::Rect{ix1 - cw, y, ix1, y + statusH};
                dl->AddRectFilled(ImVec2(g_cancelRect.x0, g_cancelRect.y0), ImVec2(g_cancelRect.x1, g_cancelRect.y1), th::withAlpha(P.accent, 0.25f), 4.0f);
                dl->AddRect(ImVec2(g_cancelRect.x0, g_cancelRect.y0), ImVec2(g_cancelRect.x1, g_cancelRect.y1), th::withAlpha(P.accent, 0.7f), 4.0f);
                dl->AddText(th::font(), fs, ImVec2(g_cancelRect.x0 + fs * 0.8f, y + (statusH - fs) * 0.5f), P.text, "Cancel");
                statusRight = g_cancelRect.x0 - fs * 0.5f;
            }
            th::text(dl, fs, ix0, y + (statusH - fs) * 0.5f, statusRight, statusCol, statusText);
            const bool tapCancel = waiting && gesture.tapped() && g_cancelRect.contains(gesture.downX(), gesture.downY());
            y += statusH;

            // the view chips: Picture and List (the keyboard map), Actions and Controller (the rebinding rows)
            struct Chip
            {
                View v;
                const char *label;
            };
            std::vector<Chip> chips;
            if (pictureFits)
                chips.push_back({View::Picture, "Picture"});
            chips.push_back({View::List, "List"});
            if (remap)
                chips.insert(chips.end(), {{View::Actions, "Actions"}, {View::Pad, "Controller"}});
            if (chips.size() > 1)
            {
                const float gapC = fs * 0.4f;
                const float cwid = (ix1 - ix0 - gapC * static_cast<float>(chips.size() - 1)) / static_cast<float>(chips.size());
                for (size_t ci = 0; ci < chips.size(); ++ci)
                {
                    const float cx0 = ix0 + (cwid + gapC) * static_cast<float>(ci);
                    const tm::Rect cr{cx0, y + 1.0f, cx0 + cwid, y + chipsH - 1.0f};
                    const bool on = chips[ci].v == view;
                    dl->AddRectFilled(ImVec2(cr.x0, cr.y0), ImVec2(cr.x1, cr.y1), th::withAlpha(P.accent, on ? 0.35f : 0.10f), 4.0f);
                    dl->AddRect(ImVec2(cr.x0, cr.y0), ImVec2(cr.x1, cr.y1), th::withAlpha(P.accent, on ? 0.9f : 0.4f), 4.0f);
                    const float tw = th::font()->CalcTextSizeA(fs, 1e9f, 0.0f, chips[ci].label).x;
                    dl->AddText(th::font(), fs, ImVec2(cr.x0 + std::max(2.0f, (cwid - tw) * 0.5f), y + (chipsH - fs) * 0.5f), on ? P.text : P.dim, chips[ci].label);
                    if (!waiting && gesture.tapped() && cr.contains(gesture.downX(), gesture.downY()) && chips[ci].v != view)
                        g_view = chips[ci].v, viewDir = 0;
                }
            }
            y += chipsH;
            if (padLineH > 0.0f) // [sa] the pad's chord is not a key: it has its own line
            {
                th::text(dl, fs, ix0, y + (padLineH - fs) * 0.5f - fs * 0.15f, ix1, P.dim, padLine);
                y += padLineH;
            }

            // ---- legend ----
            float used = 0.0f;
            drawLegend(dl, ix0, y + fs * 0.2f, ix1, fs, used);
            y += legendH + fs * 0.6f;

            const float detailY = py1 - pad - footH - detailH;
            std::vector<ListRow> rows;
            if (listNow)
            {
                rows = ownerRows();
                if (g_row < 0 || g_row >= rowCount(rows) || rows[static_cast<size_t>(g_row)].heading)
                    g_row = std::max(0, rowOfKey(rows, g_sel) >= 0 ? rowOfKey(rows, g_sel) : firstRow(rows));
            }
            if (tapCancel)
            {
                g_capSetting.clear();
                cancelPick();
            }
            if (viewDir != 0)
            {
                const View nv = stepView(view, viewDir, pictureFits, remap);
                if (nv != view)
                {
                    g_view = nv;
                    if (nv != View::Actions && g_pendingKey)
                        cancelPick();
                    g_row = -1, g_scroll = 0.0f; // the owner list finds the selected key's row again
                }
            }
            std::string detHead, detRest; // the selected row's text of the Actions / Controller views
            ImU32 detTint = P.controlLine;

            if (setView)
            {
                // ---- [sa] CONTROLS PAGE: the Actions and Controller rows (the registry's rows, as F2 > Controls lists them) ----
                const bool padView = view == View::Pad;
                const std::vector<SRow> srows = padView ? padRows() : actionRows();
                ListState &st = padView ? g_padList : g_act;
                {
                    std::string want;
                    {
                        std::lock_guard<std::mutex> l(g_stateMu);
                        want.swap(g_cmdSelSetting);
                    }
                    if (!want.empty())
                        if (const int r = rowOfSetting(srows, want); r >= 0)
                            st.row = r;
                }
                const int n = static_cast<int>(srows.size());
                if (st.row < 0 || st.row >= n || srows[static_cast<size_t>(st.row)].heading)
                    st.row = firstSelectable(srows);
                const float areaY0 = y, areaY1 = detailY - fs * 0.4f, viewH = areaY1 - areaY0;
                const float rowH = std::max(lineH * 1.6f, touchy ? tm::targetSize() : 0.0f), headRowH = lineH * 1.5f;
                std::vector<float> ys;
                float total = 0.0f;
                for (const SRow &r : srows)
                    ys.push_back(total), total += r.heading ? headRowH : rowH;
                const int move = (goD ? 1 : 0) - (goU ? 1 : 0);
                if (move)
                    st.row = stepSel(srows, st.row, move);
                if (pgD || pgU)
                    for (int i = 0; i < 5; ++i)
                        st.row = stepSel(srows, st.row, pgD ? 1 : -1);
                if (n > 0)
                {
                    const SRow &cur = srows[static_cast<size_t>(st.row)];
                    const settings::Spec *sp = settings::byKey(cur.setting);
                    if ((goL || goR) && sp && !cur.key)
                        stepRegistrySetting(*sp, goR ? 1 : -1);
                    if (enterNow)
                        activateRow(cur);
                    if (clearNow && sp)
                    {
                        if (cur.key && sp->optional)
                            bindNow(cur.setting, 0);
                        else if (!cur.key && sp->type == settings::Type::Choice)
                            settings::set(sp->key, sp->defaultValue), changed();
                    }
                    const float top = ys[static_cast<size_t>(st.row)], bot = top + rowH;
                    if (move || pgD || pgU || viewDir != 0 || enterNow)
                    {
                        if (top < st.scroll)
                            st.scroll = std::max(0.0f, top - headRowH);
                        if (bot > st.scroll + viewH)
                            st.scroll = bot - viewH;
                    }
                }
                if (gesture.dragging() || gesture.flinging())
                    st.scroll += gesture.takePixels();
                if (ptr.wheel != 0.0f)
                    st.scroll -= ptr.wheel * rowH * 2.0f;
                st.scroll = std::clamp(st.scroll, 0.0f, std::max(0.0f, total - viewH));
                const float vw = std::min(fs * 9.0f, (ix1 - ix0) * 0.42f);
                dl->PushClipRect(ImVec2(ix0, areaY0), ImVec2(ix1, areaY1), true);
                for (size_t i = 0; i < srows.size(); ++i)
                {
                    const SRow &r = srows[i];
                    const float y0 = areaY0 + ys[i] - st.scroll, h = r.heading ? headRowH : rowH;
                    if (y0 + h < areaY0 || y0 > areaY1)
                        continue;
                    if (r.heading)
                    {
                        dl->AddRectFilled(ImVec2(ix0, y0 + h * 0.2f), ImVec2(ix0 + fs * 0.35f, y0 + h * 0.85f), ownerColor(padView ? Owner::Menu : Owner::Game), 2.0f);
                        th::bold(dl, fs, ix0 + fs * 0.8f, y0 + (h - fs) * 0.5f, P.text, r.title.c_str());
                        continue;
                    }
                    const bool sel = static_cast<int>(i) == st.row;
                    const bool capRow = capturing && r.setting == g_capSetting;
                    if (sel)
                        dl->AddRectFilled(ImVec2(ix0, y0), ImVec2(ix1, y0 + h), th::withAlpha(P.accent, 0.22f), 4.0f);
                    dl->AddRectFilled(ImVec2(ix0 + 1, y0 + 2), ImVec2(ix0 + 4, y0 + h - 2), ownerColor(padView ? Owner::Menu : Owner::Game));
                    const float tx = ix0 + fs * 0.8f;
                    const tm::Rect box{ix1 - vw - fs * 0.3f, y0 + h * 0.1f, ix1 - fs * 0.3f, y0 + h * 0.9f};
                    if (r.setting.empty()) // the pad's reset row: a button
                    {
                        dl->AddRect(ImVec2(tx, y0 + h * 0.1f), ImVec2(ix1 - fs * 0.3f, y0 + h * 0.9f), th::withAlpha(P.accent, 0.6f), 4.0f);
                        th::text(dl, fs, tx, y0 + (h - fs) * 0.5f, ix1 - fs * 0.6f, P.text, r.title, 0.5f);
                    }
                    else
                    {
                        const float tagW = r.tag.empty() ? 0.0f : th::font()->CalcTextSizeA(fs, 1e9f, 0.0f, r.tag.c_str()).x + fs * 0.6f;
                        th::text(dl, fs, tx, y0 + (h - fs) * 0.5f, box.x0 - tagW - fs * 0.3f, r.locked ? P.dim : P.text, r.title);
                        if (!r.tag.empty())
                            th::text(dl, fs, box.x0 - tagW, y0 + (h - fs) * 0.5f, box.x0 - fs * 0.3f, P.faint, r.tag, 1.0f);
                        dl->AddRectFilled(ImVec2(box.x0, box.y0), ImVec2(box.x1, box.y1), capRow ? th::withAlpha(P.accent, 0.30f) : P.control, 4.0f);
                        dl->AddRect(ImVec2(box.x0, box.y0), ImVec2(box.x1, box.y1), capRow ? P.accent : P.controlLine, 4.0f);
                        th::text(dl, fs, box.x0 + fs * 0.3f, y0 + (h - fs) * 0.5f, box.x1 - fs * 0.3f, capRow ? P.accent : r.locked ? P.dim : P.text,
                                 capRow ? std::string("press a key...") : r.value, 0.5f);
                    }
                    if (!waiting && gesture.tapped() && gesture.downX() >= ix0 && gesture.downX() < ix1 && gesture.downY() >= std::max(y0, areaY0) &&
                        gesture.downY() < std::min(y0 + h, areaY1))
                    {
                        const bool again = static_cast<int>(i) == st.row || box.contains(gesture.downX(), gesture.downY());
                        st.row = static_cast<int>(i);
                        if (again)
                            activateRow(r);
                    }
                }
                if (srows.empty())
                    th::text(dl, fs, ix0 + fs * 0.8f, areaY0 + fs, ix1, P.dim, "Nothing to show");
                dl->PopClipRect();
                if (n > 0)
                {
                    const SRow &cur = srows[static_cast<size_t>(std::clamp(st.row, 0, n - 1))];
                    const settings::Spec *sp = settings::byKey(cur.setting);
                    detHead = cur.setting.empty() ? cur.title : cur.title + ": " + cur.value;
                    detTint = ownerColor(padView ? Owner::Menu : Owner::Game);
                    if (sp)
                    {
                        detRest = sp->help;
                        if (cur.key)
                            detRest += std::string("\nEnter or a click: press a new key, mouse button or wheel.") + (sp->optional ? " Delete clears it." : "");
                        else
                            detRest += "\nEnter, Left or Right: change it.";
                        if (cur.locked)
                            detRest += "\n" + (settings::overridden(sp->key) ? std::string("An environment variable sets it for this run.") : sp->lockedNote);
                    }
                    else
                        detRest = "Puts every pad button back to Default.";
                    if (padView && !sa_env::defaultOn("SA_PADMAP"))
                        detRest += "\nThe pad remap is off for this run (SA_PADMAP=0).";
                }
            }
            else if (!listNow)
            {
                // ---- the picture ----
                const float gw = unit * layoutWidth();
                const float ox = ix0 + (ix1 - ix0 - gw) * 0.5f, oy = y + (detailY - y - unit * layoutHeight() - fs) * 0.5f;
                const float gap = std::max(2.0f, unit * 0.07f);
                if (goL || goR || goU || goD)
                    g_sel = neighbour(g_sel, goL ? Dir::Left : goR ? Dir::Right : goU ? Dir::Up : Dir::Down);
                for (const Cell &c : pictureLayout())
                {
                    const float x0 = ox + c.x * unit, y0 = oy + c.y * unit, x1 = x0 + c.w * unit - gap, y1 = y0 + c.h * unit - gap;
                    const KeyInfo *k = infoOf(c.key);
                    const Owner o = k ? k->tint : Owner::Free;
                    const bool chordy = k && chordOnly(*k);
                    const ImVec2 a(x0, y0), b(x1, y1);
                    if (o == Owner::Free)
                        dl->AddRectFilled(a, b, P.control, 4.0f);
                    else
                        dl->AddRectFilled(a, b, th::withAlpha(ownerColor(o), chordy ? 0.30f : 0.85f), 4.0f);
                    if (chordy)
                        dl->AddRect(a, b, ownerColor(o), 4.0f, 0, 2.0f);
                    else if (o == Owner::Free)
                        dl->AddRect(a, b, P.controlLine, 4.0f);
                    if (k && k->clash)
                        dl->AddRect(a, b, P.red, 4.0f, 0, 2.5f);
                    if (k && hasMod(*k) && o != Owner::Mod) // a mod uses it too: a purple corner
                    {
                        const float d = std::min(unit * 0.32f, fs * 0.7f);
                        dl->AddTriangleFilled(ImVec2(x1 - d, y0), ImVec2(x1, y0), ImVec2(x1, y0 + d), ownerColor(Owner::Mod));
                    }
                    if (c.key == g_sel)
                        dl->AddRect(ImVec2(x0 - 1, y0 - 1), ImVec2(x1 + 1, y1 + 1), P.textSel, 4.0f, 0, 2.5f);
                    // the label: the size that fits the key
                    const float lfs = std::min(fs, unit * 0.40f);
                    // [shared] KEYLAYOUT: a letter, digit or punctuation key shows what it types in the player's layout
                    const char *label = platform::keyFollowsLayout(c.key) ? platform::keyName(c.key) : c.label;
                    const ImVec2 ts = th::font()->CalcTextSizeA(lfs, 1e9f, 0.0f, label);
                    const float shown = std::min(ts.x, x1 - x0 - 2.0f);
                    const float lsz = ts.x > x1 - x0 - 2.0f ? lfs * (x1 - x0 - 2.0f) / ts.x : lfs;
                    dl->AddText(th::font(), lsz, ImVec2(x0 + (x1 - x0 - shown) * 0.5f, y0 + (y1 - y0 - lsz) * 0.5f), P.text, label);
                    if (!waiting && gesture.tapped() && gesture.downX() >= x0 && gesture.downX() < x1 && gesture.downY() >= y0 && gesture.downY() < y1)
                    {
                        const bool again = remap && c.key == g_sel; // a second click on the selected key rebinds it
                        g_sel = c.key;
                        if (again)
                            activateKey(c.key);
                    }
                }
                if (enterNow)
                    activateKey(g_sel);
                if (clearNow)
                    if (const std::string cs = rebindableUseOf(g_sel); !cs.empty() && settings::byKey(cs)->optional)
                        bindNow(cs, 0);
                // a used key the picture has no cell for (a rare binding): named once
                std::string extra;
                for (const KeyInfo &k : g_snap.keys)
                    if (!cellOf(k.key))
                        extra += (extra.empty() ? "" : "  ") + keyLabel(k.key);
                if (!extra.empty())
                    th::text(dl, fs, ix0, detailY - lineH * 1.1f, ix1, P.dim, "Also bound: " + extra);
            }
            else
            {
                // ---- the list ----
                const float areaY0 = y, areaY1 = detailY - fs * 0.4f;
                const bool wide = (ix1 - ix0) >= fs * 34.0f;
                const float rowH = wide ? lineH * 1.5f : lineH * 2.4f, headRowH = lineH * 1.5f;
                const float tapH = touchy ? std::max(rowH, tm::targetSize()) : rowH;
                const std::string freeText = freeKeysText();
                float total = 0.0f;
                std::vector<float> ys;
                for (const ListRow &r : rows)
                    ys.push_back(total), total += r.heading ? headRowH : tapH;
                const float freeY = total + fs * 0.4f;
                const float freeBoxH = freeText.empty() ? 0.0f : lineH * 3.2f;
                total += fs * 0.4f + freeBoxH;
                const float viewH = areaY1 - areaY0;
                // moves
                int move = (goD ? 1 : 0) - (goU ? 1 : 0);
                if (move)
                    g_row = stepRow(rows, g_row, move);
                if (pgD || pgU)
                    for (int i = 0; i < 5; ++i)
                        g_row = stepRow(rows, g_row, pgD ? 1 : -1);
                if (enterNow && !rows.empty())
                {
                    const ListRow &er = rows[static_cast<size_t>(g_row)];
                    if (!er.setting.empty() && settings::byKey(er.setting) && settings::byKey(er.setting)->type == settings::Type::Key)
                        startCapture(er.setting);
                    else
                        activateKey(er.key);
                }
                if (clearNow && !rows.empty())
                    if (const ListRow &cr = rows[static_cast<size_t>(g_row)]; !cr.setting.empty() && settings::byKey(cr.setting) && settings::byKey(cr.setting)->optional &&
                                                                              settings::byKey(cr.setting)->type == settings::Type::Key)
                        bindNow(cr.setting, 0);
                if (!rows.empty())
                {
                    g_sel = rows[static_cast<size_t>(g_row)].key;
                    const float top = ys[static_cast<size_t>(g_row)], bot = top + tapH;
                    if (move || pgD || pgU)
                    {
                        if (top < g_scroll)
                            g_scroll = rows[static_cast<size_t>(g_row)].heading ? top : std::max(0.0f, top - headRowH);
                        if (bot > g_scroll + viewH)
                            g_scroll = bot - viewH;
                    }
                }
                if (gesture.dragging() || gesture.flinging())
                    g_scroll += gesture.takePixels();
                if (ptr.wheel != 0.0f)
                    g_scroll -= ptr.wheel * tapH * 2.0f;
                g_scroll = std::clamp(g_scroll, 0.0f, std::max(0.0f, total - viewH));
                dl->PushClipRect(ImVec2(ix0, areaY0), ImVec2(ix1, areaY1), true);
                for (size_t i = 0; i < rows.size(); ++i)
                {
                    const ListRow &r = rows[i];
                    const float y0 = areaY0 + ys[i] - g_scroll, h = r.heading ? headRowH : tapH;
                    if (y0 + h < areaY0 || y0 > areaY1)
                        continue;
                    if (r.heading)
                    {
                        dl->AddRectFilled(ImVec2(ix0, y0 + h * 0.2f), ImVec2(ix0 + fs * 0.35f, y0 + h * 0.85f), ownerColor(r.owner), 2.0f);
                        th::bold(dl, fs, ix0 + fs * 0.8f, y0 + (h - fs) * 0.5f, P.text, r.title.c_str());
                        continue;
                    }
                    const bool sel = static_cast<int>(i) == g_row;
                    if (sel)
                        dl->AddRectFilled(ImVec2(ix0, y0), ImVec2(ix1, y0 + h), th::withAlpha(P.accent, 0.22f), 4.0f);
                    dl->AddRectFilled(ImVec2(ix0 + 1, y0 + 2), ImVec2(ix0 + 4, y0 + h - 2), ownerColor(r.owner));
                    const float tx = ix0 + fs * 0.8f;
                    if (wide)
                    {
                        const float nameW = fs * 9.5f, tagW = r.tag.empty() ? 0.0f : fs * 4.5f;
                        th::text(dl, fs, tx, y0 + (h - fs) * 0.5f, tx + nameW - fs * 0.4f, P.text, r.title);
                        th::text(dl, fs, tx + nameW, y0 + (h - fs) * 0.5f, ix1 - tagW - fs * 0.4f, P.dim, r.text);
                        if (!r.tag.empty())
                            th::text(dl, fs, ix1 - tagW, y0 + (h - fs) * 0.5f, ix1 - fs * 0.3f, r.tag == "clash" ? P.red : P.faint, r.tag);
                    }
                    else
                    {
                        th::text(dl, fs, tx, y0 + lineH * 0.15f, ix1 - fs * 5.0f, P.text, r.title);
                        if (!r.tag.empty())
                            th::text(dl, fs, ix1 - fs * 4.6f, y0 + lineH * 0.15f, ix1 - fs * 0.3f, r.tag == "clash" ? P.red : P.faint, r.tag, 1.0f);
                        th::text(dl, fs, tx, y0 + lineH * 1.2f, ix1 - fs * 0.3f, P.dim, r.text);
                    }
                    if (!waiting && gesture.tapped() && gesture.downX() >= ix0 && gesture.downX() < ix1 && gesture.downY() >= std::max(y0, areaY0) &&
                        gesture.downY() < std::min(y0 + h, areaY1))
                    {
                        const bool again = remap && static_cast<int>(i) == g_row; // a second tap on the selected row rebinds it
                        g_row = static_cast<int>(i), g_sel = r.key;
                        if (again)
                        {
                            if (!r.setting.empty())
                                startCapture(r.setting);
                            else
                                activateKey(r.key);
                        }
                    }
                }
                if (!freeText.empty())
                {
                    const float y0 = areaY0 + freeY - g_scroll;
                    if (y0 + freeBoxH > areaY0 && y0 < areaY1)
                    {
                        dl->AddRectFilled(ImVec2(ix0, y0 + 2), ImVec2(ix0 + fs * 0.35f, y0 + freeBoxH - 2), P.controlLine, 2.0f);
                        th::wrapped(dl, fs, ix0 + fs * 0.8f, y0, ix1, y0 + freeBoxH, P.dim, "Free keys (mods may use them): " + freeText);
                    }
                }
                dl->PopClipRect();
            }

            // ---- the selected key ----
            {
                dl->AddLine(ImVec2(ix0, detailY - fs * 0.3f), ImVec2(ix1, detailY - fs * 0.3f), P.separator);
                KeyInfo none;
                none.key = g_sel;
                const KeyInfo *k = infoOf(g_sel);
                std::string text = detailText(k ? *k : none, g_snap.in, [](int key) { return keyLabel(key); });
                if (remap && !setView) // [sa] what Enter does here
                {
                    const std::string us = rebindableUseOf(g_sel);
                    const settings::Spec *usp = us.empty() ? nullptr : settings::byKey(us);
                    text += usp ? "\nEnter or a second click: press a new key for \"" + settings::layout::labelOf(*usp) + "\"."
                                : "\nEnter or a second click: choose an action for this key.";
                }
                const size_t nl = text.find('\n');
                std::string head = text.substr(0, nl), rest = nl == std::string::npos ? std::string() : text.substr(nl + 1);
                ImU32 tint = k ? ownerColor(k->tint) : th::palette().controlLine;
                if (setView)
                    head = detHead, rest = detRest, tint = detTint, stateRow = detHead;
                dl->AddRectFilled(ImVec2(ix0, detailY), ImVec2(ix0 + fs * 0.35f, detailY + detailH - fs * 0.4f), tint, 2.0f);
                th::bold(dl, fs, ix0 + fs * 0.8f, detailY, P.text, th::ellipsize(head, fs, ix1 - ix0 - fs).c_str());
                if (!rest.empty())
                    th::wrapped(dl, fs, ix0 + fs * 0.8f, detailY + lineH * 1.2f, ix1, detailY + detailH, P.dim, rest);
            }

            // ---- footer: the buttons of the device in use ----
            {
                using ui::prompts::Act;
                using ui::prompts::Hint;
                std::vector<Hint> hints;
                if (waiting)
                {
                    hints.push_back({Act::Text, capturing ? "press the new key" : "choose an action", "", "", ""});
                    hints.push_back({Act::Back, "cancel", "Esc", "", ""});
                }
                else
                {
                    hints.push_back({Act::Text, "move", "Arrows", "D-pad: move", ""});
                    if (remap)
                    {
                        hints.push_back({Act::Confirm, setView ? "change" : "rebind", "", "", ""});
                        if (ix1 - ix0 >= fs * 30.0f) // a narrow page keeps the hints that fit (the clear key is in the detail text)
                            hints.push_back({Act::Triangle, "clear", "Delete", "", ""});
                    }
                    if (chips.size() > 1)
                        hints.push_back({Act::Square, remap ? "view" : listNow ? "picture" : "list", "Tab", "", ""});
                    hints.push_back({Act::Back, "close", "Esc", "", ""});
                }
                const std::vector<ui::prompts::Item> its = ui::prompts::items(hints);
                ui::prompts::draw(dl, ix0, py1 - pad - footH * 0.5f, ix1, fs, its, P.dim, 1);
            }
        }
        ImGui::End();
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor(2);

        // the state for `keymap state`
        {
            const KeyInfo *k = infoOf(g_sel);
            publishState(std::string("open=1 view=") + viewName(view) + " fits=" + (pictureFits ? "1" : "0") + " sel=" + keyLabel(g_sel) +
                     " owner=" + (k ? ownerName(k->tint) : "free") + " unit=" + std::to_string(static_cast<int>(unit)) +
                     " keys=" + std::to_string(g_snap.keys.size()) + " mode=" + toolModeName(g_snap.in.mode) + " remap=" + (remap ? "1" : "0") +
                     " cap=" + (capturing ? g_capSetting : "-") + " pick=" + (g_pendingKey ? keyLabel(g_pendingKey) : "-") + " row=" +
                     (setView ? stateRow : "-"));
        }
    }
}
