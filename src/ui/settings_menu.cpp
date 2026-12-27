// See settings_menu.h.
//
// [sa] The settings menu is a keyboard-and-mouse panel in the same family as the F5 trainer (game/sa_trainer_menu.inc):
// a list on the left of the screen, a title bar with a breadcrumb, rows with a pill switch / value / chevron, one help
// block and a footer with the key hints. The first level lists the pages, the second the page's settings. Everything is
// drawn on the foreground draw list from the registry (settings/settings.h); there are no Dear ImGui widgets, so the
// panel's size depends on the viewport only and nothing moves under a resting mouse.
//
//   Up / Down      move (wraps; holding repeats), PageUp / PageDown jump
//   Left / Right   change the highlighted value (switch, choice, number); on a key binding: the first / second slot
//   Enter          open a page, switch, cycle a choice, press a button, start binding a key
//   Backspace      back one level; from the first level it closes the menu.  Esc and the menu key close it too
//   Mouse          hover selects, click does what Enter does (left half of a value: previous, right half: next),
//                  right click goes back (clears a key binding), wheel scrolls
//   Gamepad        D-pad and A / B, as above
// The game keeps running (and drawing) behind the panel; it only stops receiving input while the panel is open.
#include "ui/settings_menu.h"
#include "ui/gametext.h" // [sa] the menus' language: texts are looked up where they are measured / drawn
#include "ui/help_card.h" // [sa] the help block's "more" and the help card (shared with F5)
#include "ui/key_repeat.h" // the key tracker's edges and auto-repeat
#include "ui/list_scroll.h"
#include "ui/menu_host.h" // what is a game's own: its other menus, its rows on the first page
#include "ui/menu_fit.h" // [sa] Compact rows, the bottom sheet (docs/UX_MENUS.md)
#include "ui/menu_touch.h"
#include "ui/overlay_exit.h"
#include "ui/pad_nav.h"
#include "ui/prompts.h"
#include "ui/prompts_menus.h"
#include "ui/settings_search_view.h" // [shared] the search over every page
#include "ui/stats_bar.h"
#include "ui/theme.h"


#include "platform/input_devices.h" // a computer with a touch screen
#include "platform/platform.h"
#include "platform/second_screen.h" // [sa] the menus on a second screen
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "settings/settings_layout.h" // [sa] F2 categories (docs/UX_MENUS.md)
#include "util/env.h"

#include "imgui.h"

#include "platform/input_router.h" // the touch controls' settings button
#include "platform/touch/touch.h"  // [exit] the layout editor owns the input too

#include <algorithm>
#include <array>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace ui
{
    namespace
    {
        bool g_open = false;
        bool g_releaseWait = false;  // closed, but the keys / buttons that closed it are still down
        int g_level = -1;            // -1: the list of pages, otherwise the index of the open page
        int g_searchOrigin = -1, g_returnLevel = -1, g_chosenLevel = -1;
        bool g_returnSearch = false;
        std::string g_searchChosen;
        bool topSearch() { return sa_env::flag("PS2X_SETTINGS_SEARCH_TOP", true); }
        int g_visitLevel = -2;       // the page g_groups (below) is for; -2: it is opened anew
        std::vector<int> g_sel;       // per level (index 0 = the page list, 1 + page = that page's settings)
        std::vector<float> g_top;    // the same: how far the list is scrolled, in pixels (ui/list_scroll.h)
        float g_lastFs = 0.0f, g_lastRowH = 1.0f; // the last frame's text size (a changed Menu size brings the selection back) and row height
        std::string g_capturing;     // the Key setting waiting for a key press
        bool g_captureArmed = false; // every key / button was let go since the capture started (the click that began it)
        bool g_mouseHold = false;    // a binding was just made: the menu ignores the mouse until everything is let go
        std::string g_confirming;    // the row waiting for its second Enter / click ("reset" or an Action's key)
        double g_confirmUntil = 0.0;
        float g_scrollTo = -1.0f;    // scrollSettingsMenu, at the next frame
        int g_slot = 0;              // a Key row with a second binding: which of the two the keys act on
        bool g_injClick = false;     // "menu click FX FY" (hidden runs have no mouse): one click at that point, as fractions
        bool g_injRight = false;
        float g_injX = 0.0f, g_injY = 0.0f;
        touchmenu::Gesture g_gesture; // a finger or the mouse over the panel: taps, drags (ui/menu_touch.h)
        bool g_follow = true;        // the list scrolls to the selection (keys moved it); a drag or the wheel scrolls freely
        std::string g_geoInfo;       // "menu state": where the rows and the selected row's controls were drawn (fractions)
        // [sa] phone layout 2026-11-29 (SA_MENU_ROWS_FIRST): the help card, the highlighted row's whole help over the rows, opened
        // by a tap / click on a help line that was cut (or Tab, Triangle); it scrolls when even it is too short
        helpcard::State g_helpCard; // ui/help_card.h, shared with F5

        using platform::keyName;

        // Keys the menu keys may not take: the menu's own (Escape, Enter, arrows, Q / E, Backspace, Space), the
        // modifiers and the mouse. Clashes with control bindings are the group's business (settings::Spec::group).
        bool bindable(int key)
        {
            using namespace platform;
            static constexpr int kTaken[] = {KEY_ESCAPE, KEY_ENTER, KEY_KP_ENTER, KEY_BACKSPACE, KEY_SPACE, KEY_Q, KEY_E};
            if (std::find(std::begin(kTaken), std::end(kTaken), key) != std::end(kTaken) || (key >= KEY_RIGHT && key <= KEY_UP) ||
                key >= KEY_LEFT_SHIFT)
                return false;
            return std::string(keyName(key)) != "?";
        }

        // A control binding takes any key, mouse button or wheel notch with a name but Escape (which cancels). Either
        // Shift / Ctrl / Alt is stored as the left one and Keypad Enter as Enter so bindings accept either side.
        int bindingKey(int key)
        {
            using namespace platform;
            switch (key)
            {
            case KEY_RIGHT_SHIFT: return KEY_LEFT_SHIFT;
            case KEY_RIGHT_CONTROL: return KEY_LEFT_CONTROL;
            case KEY_RIGHT_ALT: return KEY_LEFT_ALT;
            case KEY_KP_ENTER: return KEY_ENTER;
            default: return key == KEY_ESCAPE || std::string(keyName(key)) == "?" ? 0 : key;
            }
        }

        const settings::Spec *findSpec(const std::string &key)
        {
            for (const settings::Spec &s : settings::all())
                if (s.key == key)
                    return &s;
            return nullptr;
        }

        // Binds `key` to `s`, keeping the keys of its group exclusive: an optional setting that had it loses it, a
        // required one (the menu keys) refuses the change. A required key is exclusive across groups too (the driving
        // keys, a group of their own, may share the on-foot keys but not the menu keys). False (with the reason in
        // g_refusal) when refused.
        std::string g_refusal;
        std::string g_takenFrom; // the control the key belonged to until now
        bool bindKey(const settings::Spec &s, int key)
        {
            g_takenFrom.clear();
            if (key != 0 && !s.group.empty())
                for (const settings::Spec &o : settings::all())
                    if (&o != &s && o.type == settings::Type::Key && !o.group.empty() &&
                        (o.group == s.group || !o.optional || !s.optional) && settings::value(o.key) == key)
                    {
                        if (!o.optional || !s.optional) // a menu key never takes a control's key, nor gives its own
                        {
                            g_refusal = gametext::tagged("{0} is already \"{1}\" ({2}).", {keyName(key), settings::layout::labelOf(o), settings::layout::pageOf(o)});
                            return false;
                        }
                        settings::set(o.key, 0);
                        if (o.key != s.partner && s.key != o.partner)
                            g_takenFrom = settings::layout::labelOf(o);
                    }
            g_refusal.clear();
            return settings::set(s.key, key);
        }

        bool gamepadDown(platform::GamepadButton b) { return platform::gamepadConnected() && platform::gamepadButton(b); }

        bool anyInputHeld()
        {
            for (int k = 1; k < platform::KEY_COUNT; ++k)
                if (platform::keyDown(k))
                    return true;
            for (int b = 0; b < platform::GAMEPAD_BUTTON_COUNT; ++b)
                if (gamepadDown(static_cast<platform::GamepadButton>(b)))
                    return true;
            return platform::mouseDown(platform::MOUSE_LEFT) || platform::mouseDown(platform::MOUSE_RIGHT);
        }

        // this frame's keys (physical and injected over the control channel), with auto-repeat like the trainer's
        struct KeyState : KeyRepeat // now / prev / nextRepeat / t, edge, repeat (ui/key_repeat.h)
        {
            void begin()
            {
                t = ImGui::GetTime();
                for (int k = 0; k < 512; ++k)
                {
                    prev[k] = now[k];
                    now[k] = platform::keyDown(k) || ps2control::keyDown(k);
                }
                applyNumpad(); // [sa] the keypad is the arrow keys (ui/key_repeat.h)
                for (int k = 0; k < 512; ++k)
                    if (now[k] && !prev[k])
                        nextRepeat[k] = t + 0.38;
            }
        } g_keys;

        bool padPressed(ImGuiKey k, bool repeat) { return platform::gamepadConnected() && ImGui::IsKeyPressed(k, repeat); }

        void open()
        {
            settings::refresh();
            g_open = true;
            g_searchChosen.clear();
            overlay::swallow(); // [exit] the press that opened it is not its close
            g_capturing.clear();
            g_confirming.clear();
            g_refusal.clear();
            g_keys.begin(); // the key that opened the menu is down: not an Enter / Backspace of the menu's
            g_gesture.reset();
            g_follow = true;
            g_visitLevel = -2; // the page it opens on is opened anew: its groups fit the devices of now
            ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
        }

        void close()
        {
            g_open = false;
            search::leaveView();
            g_releaseWait = true; // the game would otherwise see Escape / B / Start held
            overlay::closed();
            g_capturing.clear();
            g_gesture.reset();
            g_helpCard.open = false;
            ImGui::GetIO().ConfigFlags &= ~ImGuiConfigFlags_NavEnableGamepad;
        }

        bool restartPending(const settings::Spec &s) { return s.apply == settings::Apply::Restart && settings::changedSinceStart(s.key); }

        // What the help block shows for a setting.
        std::string helpText(const settings::Spec &s)
        {
            std::string text = gametext::tr(s.help);
            if (s.helpExtra) // [sa]
                text += " " + gametext::trs(s.helpExtra());
            if (s.apply == settings::Apply::Restart)
                text += " " + gametext::tr("Applies the next time the game starts.");
            if (settings::overridden(s.key))
                text += " " + gametext::trf("Locked: the environment variable {0} sets it for this run; start the game without it to change it here.", {s.env});
            else if (s.locked && s.locked())
                text += " " + gametext::tr(s.lockedNote);
            if (s.type == settings::Type::Key)
                text += " " + gametext::trf(s.optional ? "{0}, then press a key, mouse button or wheel (Esc: cancel). Delete or right click: clear."
                                                       : "{0}, then press a key (Esc: cancel).", {gametext::trs(ui::prompts::confirmWord())});
            return text;
        }

        // ---- [sa] F2 categories (settings/settings_layout.h): the pages are the fixed categories, the sub-categories fold ----
        std::vector<std::string> menuPages()
        {
            std::vector<std::string> out;
            for (const std::string &c : settings::layout::categories())
                for (const settings::Spec &s : settings::all())
                    if (s.rowShown() && settings::layout::placeOf(s).cat == c)
                    {
                        out.push_back(c);
                        break;
                    }
            return out;
        }
        // ---- the groups that fit the devices at hand (settings::layout::Device) ----
        // A phone or tablet: the touch groups first, the keyboard's and mouse's once one was used, the gamepad's once one is there or was used.
        // A computer: the touch groups last, and only with a touch screen (or once a finger touched, or with the on-screen buttons on).
        // While a page is open its groups only get more, so nothing goes away under the player; "Show ... settings" (showAllSpec) shows every one.
        using settings::layout::Device;
        constexpr unsigned deviceBit(Device d) { return 1u << static_cast<unsigned>(d); }
        constexpr unsigned kEveryDevice = deviceBit(Device::Any) | deviceBit(Device::Touch) | deviceBit(Device::Keys) | deviceBit(Device::Pad);
        bool onPhone() { return theme::metrics().touchDevice || touch::touchPrimary(); }
        unsigned g_seen = 0;       // devices found or used in this run: they stay
        bool g_showAll = false;    // showAllSpec, for this run
        unsigned g_groups = 0;     // the devices whose groups the open page lists
        bool g_visitPhone = false; // the order of its groups
        std::string g_visitOpen;   // Customize screen: its first group, which starts open

        void sampleDevices()
        {
            static double next = 0.0; // the system is asked once a second
            if (platform::keyboardMouseActive())
                g_seen |= deviceBit(Device::Keys);
            if (platform::gamepadCount() > 0 || platform::lastGamepadUseNs() != 0)
                g_seen |= deviceBit(Device::Pad);
            if (touch::pressCount() > 0)
                g_seen |= deviceBit(Device::Touch);
            else if (const double now = ImGui::GetTime(); !(g_seen & deviceBit(Device::Touch)) && now >= next)
            {
                next = now + 1.0;
                if (platform::touchscreenPresent())
                    g_seen |= deviceBit(Device::Touch);
            }
        }
        unsigned devicesHere()
        {
            unsigned out = g_seen | deviceBit(Device::Any);
            if (onPhone() || touchmenu::touchMode() || touch::settings().mode == touch::Mode::On)
                out |= deviceBit(Device::Touch);
            if (!onPhone()) // a computer has a keyboard, and a pad's settings are for before it is plugged in too
                out |= deviceBit(Device::Keys) | deviceBit(Device::Pad);
            return out;
        }
        unsigned devicesNow() { return g_showAll ? kEveryDevice : devicesHere(); }
        // The open page's groups: chosen when it is opened; a device that comes later adds its groups at once, but not under a finger.
        void updateVisit()
        {
            static bool held = false;
            const bool down = touchmenu::pointer().down;
            if (g_visitLevel != g_level)
            {
                g_visitLevel = g_level;
                g_groups = devicesNow();
                g_visitPhone = onPhone();
                g_visitOpen.clear();
            }
            else if (!held && !down) // (the frame that lets go is the tap: its rows are the ones it aimed at)
                g_groups |= devicesNow();
            held = down;
        }
        bool deviceShown(const settings::layout::Place &p) { return (g_groups & deviceBit(settings::layout::deviceOf(p))) != 0; }
        int deviceOrder(Device d)
        {
            static constexpr int kPhone[] = {1, 0, 2, 3}, kComputer[] = {2, 3, 0, 1}; // Any, Touch, Keys, Pad
            return (g_visitPhone ? kPhone : kComputer)[static_cast<int>(d)];
        }

        // the settings of a category in menu order, each with the place that brings it here (hidden partners left out)
        struct Listed
        {
            const settings::Spec *spec;
            settings::layout::Place place;
        };
        std::vector<Listed> categoryRows(const std::string &cat)
        {
            std::vector<Listed> v;
            for (const settings::Spec &s : settings::all())
                if (s.rowShown())
                    for (settings::layout::Place &p : settings::layout::settingPlaces(s))
                        if (p.cat == cat)
                            v.push_back({&s, std::move(p)});
            std::stable_sort(v.begin(), v.end(), [](const Listed &a, const Listed &b) { return a.place.rank < b.place.rank; });
            return v;
        }
        // the live note of a page; a category shows the first note of the old pages its settings came from
        std::string menuPageNote(const std::string &page)
        {
            for (const settings::Spec &s : settings::all())
                if (settings::layout::placeOf(s).cat == page)
                    if (std::string n = settings::pageNote(s.page); !n.empty())
                        return n;
            return {};
        }
        std::map<std::string, bool> g_fold; // "category|sub-category" -> opened (absent: closed)
        bool foldOpen(const std::string &key, bool def)
        {
            const auto it = g_fold.find(key);
            return it == g_fold.end() ? def : it->second;
        }

        // Where the selection was when the list was drawn last, by the row's own name: a list that got other rows keeps it at its place
        // on the screen (without the selection in view: the top row).
        struct Anchor
        {
            int level = -2;
            int sel = 0, topIdx = 0;
            bool selSeen = false;
            std::string selId, topId;
        } g_anchor;

        // ---- the rows of a level ----
        struct MRow
        {
            enum Kind { Page, Header, Setting, Reset, Fold, Search, Performance } kind = Setting;
            std::string label;
            const settings::Spec *spec = nullptr;
            int page = -1;
            std::string foldKey; // Fold: "category|sub-category"
            bool open = false;   // Fold: its rows are listed
            int count = 0;       // Fold: how many rows it holds
            // the same row in another list (a group came or went above it)
            std::string id() const
            {
                return kind == Setting && spec ? spec->key : kind == Fold ? foldKey : std::to_string(static_cast<int>(kind)) + "|" + label;
            }
        };
        // The help a row shows (the help block, `menu rows`); headings have none.
        std::string mrowHelp(const MRow &r)
        {
            if (r.kind == MRow::Setting && r.spec)
                return helpText(*r.spec);
            if (r.kind == MRow::Performance)
                return gametext::tr("A small line that shows how many pictures you see each second. If buttons or the game's own display are in its place, it moves to the next free place.");
            if (r.kind == MRow::Search)
                return gametext::tr("Finds a setting on every page: type what you are looking for, in your own words.");
            if (r.kind == MRow::Page)
                return r.label == "Support" ? gametext::tr("For bug reports and testing. You do not need these to play.")
                       : r.label == "Customize screen" ? gametext::tr("What is on the screen: move, resize or hide the on-screen buttons and the parts of the HUD.")
                                            : gametext::trf("Opens the {0} settings.", {gametext::tr(r.label)});
            if (r.kind == MRow::Reset)
                return gametext::tr("Puts every setting of this page back to its default (buttons and presets are not touched).");
            if (r.kind == MRow::Fold)
                return (r.label == "Advanced"  ? gametext::tr("Rare, technical and testing settings of this page.")
                        : r.label == "Presets" ? gametext::tr("The presets of this page.")
                                               : gametext::trf("Settings of this page: {0}.", {gametext::tr(r.label)})) +
                       " " + (ui::prompts::device() == ui::prompts::Device::Touch
                                  ? gametext::tr("A tap opens and closes the group.")
                                  : gametext::trf("{0} or Right opens the group, Left closes it.", {gametext::trs(ui::prompts::confirmWord())}));
            return "";
        }

        // "Show ... settings" (its old name: Show all controls): the groups of devices that are not here, named by what is left out. No
        // setting of its own in the file: it lasts until the game is closed.
        const settings::Spec &showAllSpec()
        {
            static settings::Spec s = [] {
                settings::Spec e;
                e.key = "ui.show_all_controls";
                e.type = settings::Type::Toggle;
                e.help = "Lists the settings of every device here: on-screen buttons, keyboard, mouse and gamepad, also the ones that are not connected. Until you close the game.";
                return e;
            }();
            s.label = devicesHere() & deviceBit(Device::Touch) ? "Show keyboard and gamepad settings" : "Show touch settings";
            return s;
        }
        // An action that only opens a page of its own: a row like a page's (">", one tap), and nothing is "done"
        bool opensPage(const MRow &r) { return r.spec && r.spec->type == settings::Type::Action && r.spec->button == "Open"; }
        const settings::Spec &exitSpec()
        {
            static settings::Spec s = [] {
                const bool launcher = platform::exitKind() == platform::ExitKind::Launcher;
                settings::Spec e;
                e.key = "game.exit";
                e.label = launcher ? "Exit to launcher" : "Quit the game";
#if defined(SA_IOS)
                e.label = "Quit the game (reopen the app to return to the launcher)";
#endif
                e.button = launcher ? "Exit" : "Quit";
                e.type = settings::Type::Action;
                e.confirm = true;
                e.help = host::exitHelp(launcher);
                e.onChange = [](int) {
                    close();
                    platform::exitGame("settings menu");
                };
                return e;
            }();
            return s;
        }

        // [sa] A category's rows: its sub-categories (folds, unless each holds a single row), then Advanced (closed by default).
        std::vector<MRow> buildCategoryRows(const std::string &cat)
        {
            struct Sub
            {
                std::string name;
                std::vector<const settings::Spec *> specs;
                Device device = Device::Any;
            };
            std::vector<Sub> subs;
            Sub adv;
            adv.name = TR_NOOP("Advanced");
            int plain = 0;
            std::string advGroup; // the headings inside Advanced, when there are several
            bool advGroups = false, hidden = false;
            std::vector<std::string> advHeads;
            for (const Listed &row : categoryRows(cat))
            {
                const settings::layout::Place &pl = row.place;
                if (!deviceShown(pl))
                {
                    hidden = true;
                    continue;
                }
                if (pl.sub == "Advanced")
                {
                    adv.specs.push_back(row.spec);
                    advHeads.push_back(pl.group);
                    advGroups = advGroups || pl.group != advHeads.front();
                    continue;
                }
                ++plain;
                auto it = std::find_if(subs.begin(), subs.end(), [&](const Sub &x) { return x.name == pl.sub; });
                if (it == subs.end())
                    subs.push_back({pl.sub, {}, settings::layout::deviceOf(pl)}), it = subs.end() - 1;
                it->specs.push_back(row.spec);
            }
            std::stable_sort(subs.begin(), subs.end(), [](const Sub &a, const Sub &b) { return deviceOrder(a.device) < deviceOrder(b.device); });
            if (cat == "Customize screen" && g_visitOpen.empty() && !subs.empty())
                g_visitOpen = subs.front().name;
            const bool folds = subs.size() > 1 && plain > static_cast<int>(subs.size());
            std::vector<MRow> rows;
            auto addSpec = [&](const settings::Spec *s) {
                MRow r;
                r.kind = MRow::Setting;
                r.label = settings::layout::labelOf(*s);
                r.spec = s;
                rows.push_back(std::move(r));
            };
            auto addFold = [&](const std::string &name, int count, bool def) {
                MRow f;
                f.kind = MRow::Fold;
                f.foldKey = cat + "|" + name;
                f.open = foldOpen(f.foldKey, def);
                f.count = count;
                f.label = name;
                rows.push_back(std::move(f));
                return rows.back().open;
            };
            if (hidden || g_showAll) // the way to what is left out, first on every page that leaves something out: the groups come in below it
                addSpec(&showAllSpec());
            for (size_t i = 0; i < subs.size(); ++i)
            {
                // [sa] a sub-category that holds one row on this device (Frame generation without the GPU upscalers) needs no fold around it
                const bool single = subs[i].specs.size() == 1;
                if (folds && !single)
                {
                    if (!addFold(subs[i].name, static_cast<int>(subs[i].specs.size()), subs[i].name == g_visitOpen))
                        continue;
                }
                else if (subs.size() > 1 && !folds)
                {
                    MRow h;
                    h.kind = MRow::Header;
                    h.label = subs[i].name;
                    rows.push_back(std::move(h));
                }
                for (const settings::Spec *s : subs[i].specs)
                    addSpec(s);
            }
            if (!adv.specs.empty() && addFold("Advanced", static_cast<int>(adv.specs.size()), false))
            {
                for (size_t i = 0; i < adv.specs.size(); ++i)
                {
                    if (advGroups && (i == 0 || advHeads[i] != advGroup))
                    {
                        MRow h;
                        h.kind = MRow::Header;
                        h.label = advGroup = advHeads[i];
                        rows.push_back(std::move(h));
                    }
                    addSpec(adv.specs[i]);
                }
            }
            MRow reset;
            reset.kind = MRow::Reset;
            reset.label = "Reset this page to defaults";
            rows.push_back(std::move(reset));
            return rows;
        }

        std::vector<MRow> buildRows(const std::vector<std::string> &pages)
        {
            updateVisit();
            std::vector<MRow> rows;
            if (g_level < 0)
            {
                if (!topSearch())
                {
                    MRow find;
                    find.kind = MRow::Search;
                    find.label = "Search settings";
                    rows.push_back(std::move(find));
                }
                if (findSpec(statsbar::kCorner))
                {
                    MRow performance;
                    performance.kind = MRow::Performance;
                    performance.label = "Show FPS counter";
                    rows.push_back(std::move(performance));
                }
                const std::vector<const settings::Spec *> all = host::sessionRows();
                auto addSession = [&](const settings::Spec *q) {
                    MRow r;
                    r.kind = MRow::Setting;
                    r.label = q->label;
                    r.spec = q;
                    rows.push_back(std::move(r));
                };
                // playing together and the saves: right under the first page, in sight on a phone
                const std::array<std::string, 2> first = {"game.multiplayer_page", "game.saves_page"};
                for (size_t i = 0; i < pages.size(); ++i)
                {
                    MRow r;
                    r.kind = MRow::Page;
                    r.label = pages[i];
                    r.page = static_cast<int>(i);
                    rows.push_back(std::move(r));
                    if (i == 0)
                        for (const std::string &key : first)
                            for (const settings::Spec *q : all)
                                if (q->key == key)
                                    addSession(q);
                }
                MRow h;
                h.kind = MRow::Header;
                h.label = "Session";
                rows.push_back(std::move(h));
                for (const settings::Spec *q : all)
                    if (std::find(first.begin(), first.end(), q->key) == first.end())
                        addSession(q);
                addSession(&exitSpec());
                return rows;
            }
            return buildCategoryRows(pages[static_cast<size_t>(g_level)]);
        }
        bool selectable(const MRow &r) { return r.kind != MRow::Header; }

        const char *choiceLabel(const settings::Spec &s, int v)
        {
            for (const settings::Choice &c : s.choices)
                if (c.value == v)
                    return c.label.c_str();
            return "?";
        }

        // [sa] A choice written "Name: what it does" shows its name in the row (the help panel keeps the whole text).
        std::string shortChoice(const char *label)
        {
            std::string t = label;
            const size_t c = t.find(": ");
            return c == std::string::npos || c == 0 ? t : t.substr(0, c);
        }

        std::string valueText(const settings::Spec &s, int v)
        {
            switch (s.type)
            {
            case settings::Type::Toggle: return gametext::tr(v ? "On" : "Off");
            case settings::Type::Choice:
                if (s.displayValue) // [sa] V-sync: "Off (frame generation)"
                    if (const std::string t = s.displayValue(v); !t.empty())
                        return gametext::trs(t);
                return shortChoice(gametext::tr(choiceLabel(s, v)).c_str());
            case settings::Type::Integer:
            {
                char buf[48];
                std::snprintf(buf, sizeof buf, gametext::tr(s.format).c_str(), v); // a language may word the unit; tools/i18n.py check keeps its % the same
                return buf;
            }
            case settings::Type::Key:
                if (v == 0 && s.displayValue)
                    if (const std::string t = s.displayValue(v); !t.empty())
                        return gametext::trs(t);
                return v == 0 ? "-" : platform::keyName(v);
            case settings::Type::Action: return gametext::tr(s.button.empty() ? s.label : s.button);
            }
            return "";
        }

        // the whole name of a choice (the help panel's "Now / Default")
        std::string valueFull(const settings::Spec &s, int v)
        {
            if (s.type == settings::Type::Choice)
            {
                if (s.displayValue)
                    if (const std::string t = s.displayValue(v); !t.empty())
                        return gametext::trs(t);
                return gametext::tr(choiceLabel(s, v));
            }
            return valueText(s, v);
        }

        bool lockedByEnv(const settings::Spec &s) { return settings::overridden(s.key); }
        bool lockedBySetting(const settings::Spec &s) { return !lockedByEnv(s) && s.locked && s.locked(); }
        int shownValue(const settings::Spec &s) { return &s == &showAllSpec() ? (g_showAll ? 1 : 0) : lockedBySetting(s) ? (s.lockedValueFn ? s.lockedValueFn() : s.lockedValue) : settings::value(s.key); }

        using host::say;

        // A change of a setting from the menu: the same toast whatever started it (key, click, gamepad).
        void changeTo(const settings::Spec &s, int v)
        {
            if (&s == &showAllSpec())
            {
                g_showAll = v != 0;
                g_groups = devicesNow();
                return;
            }
            if (lockedByEnv(s))
            {
                say(gametext::tagged("{0}: set by {1} for this run", {settings::layout::labelOf(s), s.env}));
                return;
            }
            if (lockedBySetting(s))
            {
                say(gametext::tagged("{0}: not available with the current settings (see the help)", {settings::layout::labelOf(s)}));
                return;
            }
            if (!settings::set(s.key, v))
            {
                say(gametext::tagged("{0}: not changed", {settings::layout::labelOf(s)}));
                return;
            }
            // [sa] the value as the English menu shows it: the toast (and its log line) stay English, the screen shows the language
            const std::string value = [&] {
                const std::string t = s.type == settings::Type::Choice && s.displayValue ? s.displayValue(v) : std::string();
                return s.type == settings::Type::Choice ? (t.empty() ? shortChoice(choiceLabel(s, v)) : t)
                       : s.type == settings::Type::Toggle ? std::string(v ? "On" : "Off")
                       : s.type == settings::Type::Integer ? [&] { char buf[48]; std::snprintf(buf, sizeof buf, s.format.c_str(), v); return std::string(buf); }()
                                                           : valueText(s, v);
            }();
            say(restartPending(s) ? gametext::tagged("{0}: {1} (next start)", {settings::layout::labelOf(s), value})
                                  : gametext::tagged("{0}: {1}", {settings::layout::labelOf(s), value}));
        }

        // dir = +1 / -1: Right / Left, 0: Enter
        void stepValue(const settings::Spec &s, int dir)
        {
            const int v = shownValue(s);
            switch (s.type)
            {
            case settings::Type::Toggle:
                changeTo(s, v ? 0 : 1);
                break;
            case settings::Type::Choice:
            {
                if (s.choices.empty())
                    break;
                size_t i = 0;
                for (size_t k = 0; k < s.choices.size(); ++k)
                    if (s.choices[k].value == v)
                        i = k;
                const size_t n = s.choices.size();
                i = (i + n + (dir < 0 ? n - 1 : 1)) % n;
                changeTo(s, s.choices[i].value);
                break;
            }
            case settings::Type::Integer:
            {
                if (dir == 0)
                    break;
                const int step = s.max - s.min > 20 ? std::max(1, (s.max - s.min) / 20) : 1;
                changeTo(s, std::clamp(v + step * dir, s.min, s.max));
                break;
            }
            default: break;
            }
        }

        // Enter / click on a Key row: the slot (0 the row's own key, 1 its partner) starts waiting for a key.
        void beginCapture(const settings::Spec &row, int slot)
        {
            const settings::Spec *target = &row;
            if (slot == 1 && !row.partner.empty())
                if (const settings::Spec *p = findSpec(row.partner))
                    target = p;
            if (lockedByEnv(*target) || lockedBySetting(*target))
            {
                say(gametext::tagged("{0}: not available now", {settings::layout::labelOf(row)}));
                return;
            }
            g_capturing = target->key;
            g_captureArmed = false;
            g_refusal.clear();
        }

        // One bound key, or the capture of the next press for the Key setting that waits.
        void captureKeys()
        {
            const settings::Spec *s = findSpec(g_capturing);
            if (!s)
            {
                g_capturing.clear();
                return;
            }
            if (!g_captureArmed)
            {
                g_captureArmed = !anyInputHeld(); // the click / Enter that started it is let go first
                return;
            }
            if (platform::keyPressed(platform::KEY_ESCAPE) || ps2control::keyPressed(platform::KEY_ESCAPE) ||
                ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) || (padnav::navOn() && padnav::tracker().edge(padnav::Back)))
            {
                g_capturing.clear();
                return;
            }
            for (int k = 1; k < platform::KEY_COUNT; ++k)
            {
                if (!(platform::keyPressed(k) || ps2control::keyPressed(k)))
                    continue;
                const int key = s->optional ? bindingKey(k) : (bindable(k) ? k : 0);
                if (key == 0)
                    continue;
                const std::string label = settings::layout::labelOf(*s);
                if (bindKey(*s, key))
                    say(g_takenFrom.empty() ? gametext::tagged("{0}: {1}", {label, platform::keyName(key)})
                                            : gametext::tagged("{0}: {1}. {2} lost this key.", {label, platform::keyName(key), g_takenFrom}));
                else
                    say(gametext::tagged("Not changed: {0}", {gametext::plainText(g_refusal)}));
                g_capturing.clear();
                g_mouseHold = s->optional;
                break;
            }
        }

        void resetPage(const std::string &page)
        {
            for (const settings::Spec &s : settings::all())
                if (s.type != settings::Type::Action && !s.transient)
                    for (const settings::layout::Place &p : settings::layout::settingPlaces(s)) // (a row with two ways in belongs to both pages)
                        if (p.cat == page)
                        {
                            settings::reset(s.key);
                            break;
                        }
            say(gametext::tagged("{0}: defaults restored", {page}));
        }

        // ---- look: the shared theme (ui/theme.h), as the trainer, the Mod Bay and the CLEO list ----
        const ImGuiViewport *vp() { return ImGui::GetMainViewport(); }
        constexpr int kVisibleRows = 12;

        // [sa] A row's label: the size steps down a little (to 80 %), then a long one takes two lines of the row; only a label
        // that still does not fit ends in an ellipsis.
        void drawLabel(ImDrawList *dl, float x, float maxX, float ry, float rowH, ImU32 col, const std::string &label, float fs)
        {
            ImFont *font = theme::font();
            const float room = maxX - x;
            const std::string &shown = gametext::tr(label);
            auto wid = [&](float sz) { return font->CalcTextSizeA(sz, FLT_MAX, 0.0f, shown.c_str()).x; };
            auto lineH = [&](float sz) { return (font->GetFontBaked(sz)->Ascent - sz * 0.36f) * 2.0f; }; // as the rows' top()
            const float slack = std::max(1.0f, theme::metrics().px * 2.0f);
            float sz = theme::snap(fs);
            const float minSz = theme::snap(fs * 0.8f);
            while (sz > minSz && wid(sz) > room + slack)
                sz = theme::snap(sz - std::max(theme::metrics().px, fs * 0.04f));
            const float mid = ry + (rowH - 2.0f) * 0.5f;
            if (wid(sz) <= room + slack)
            {
                theme::text(dl, sz, x, mid - lineH(sz) * 0.5f, maxX, col, label);
                return;
            }
            const float two = theme::snap(fs * 0.68f);
            const float h = font->CalcTextSizeA(two, FLT_MAX, room, shown.c_str()).y;
            if (h <= rowH - 4.0f)
            {
                const float y = mid - h * 0.5f;
                theme::wrapped(dl, two, x, y, maxX, y + h + 1.0f, col, label);
                return;
            }
            theme::text(dl, two, x, mid - lineH(two) * 0.5f, maxX, col, label);
        }

        struct Geo
        {
            float fs, small, rowH, pad, w, headH, searchH, bodyH, helpH, footH, h, x0, y0, by;
            int shown;
        };
        // [sa] The help block's height follows the page: the highest help text of its rows (wrapped to the block's width) sets
        // it, so no help is cut where the screen has room; the list gives the lines back. Cached (the texts rarely change).
        struct HelpKey
        {
            int level = -2, nRows = -1;
            float small = 0, w = 0;
            bool side = false;
            double at = -1e9;
            float need = 0;
        } g_helpKey;
        float helpNeed(const std::vector<MRow> &rows, float small, float wrapW, bool side)
        {
            const double now = ImGui::GetTime();
            const int nRows = static_cast<int>(rows.size());
            if (g_helpKey.level == g_level && g_helpKey.nRows == nRows && g_helpKey.small == small && g_helpKey.w == wrapW &&
                g_helpKey.side == side && now - g_helpKey.at < 1.0)
                return g_helpKey.need;
            ImFont *font = theme::font();
            const float sz = small; // the size theme::fitSentences measures the line at
            float need = 0.0f;
            for (const MRow &r : rows)
            {
                if (r.kind != MRow::Setting || !r.spec)
                    continue;
                std::string t = helpText(*r.spec);
                if (side) // with the help panel beside, the line keeps the first sentence (theme::fitSentences)
                    t = t.substr(0, t.find(". ") == std::string::npos ? t.size() : t.find(". ") + 1);
                need = std::max(need, font->CalcTextSizeA(sz, FLT_MAX, wrapW, t.c_str()).y);
            }
            g_helpKey = {g_level, nRows, small, wrapW, side, now, need};
            return need;
        }

        float fitNeed(const std::vector<MRow> &rows, const Geo &g); // [sa] below: the page's content width (ui.menu_fit, SA_F2_FIT)
        Geo geometry(const std::vector<MRow> &rows)
        {
            const int nRows = static_cast<int>(rows.size());
            // [uipolish] sizes from the shared theme (ui/theme.h: the screen's physical size, ui.scale), placed in the
            // safe area (notches, rounded corners)
            const theme::Metrics &m = theme::metrics();
            Geo g;
            const bool touch = touchmenu::touchMode();
            const float availW = m.x1 - m.x0, availH = m.y1 - m.y0;
            g.fs = m.body;
            g.small = m.small;
            const bool side = theme::helpSideRoom(m.x0 + availW * 0.025f, m.x0 + availW * 0.025f + std::min(std::round(g.fs * (touch ? 32.0f : 30.0f)), availW * 0.95f));
            const menufit::Sizes fz = menufit::sizes(menufit::style()); // [sa] docs/UX_MENUS.md: Compact rows (ui.menu_fit)
            g.rowH = touchmenu::rowHeight(std::round(g.fs * fz.row)); // touch: a row is a touch target high
            g.pad = std::round(g.fs * fz.pad);
            g.headH = std::round(g.fs * fz.head);
            g.searchH = topSearch() ? search::barHeight(g.pad) : 0.0f;
            if (touch) // the back / close buttons
                g.headH = std::max(g.headH, std::round(touchmenu::targetSize() + 8.0f));
            // [sa] docs/UX_MENUS.md: as wide as the page's widest row (18-30 fs); SA_F2_FIT=0: 30 fs
            g.w = std::min(std::round(g.fs * (touch ? 32.0f : 30.0f)), availW * 0.95f);
            if (menufit::f2FitOn())
                g.w = menufit::settingsWidth(fitNeed(rows, g), menufit::widthUnit(g.fs), touch, availW, true);
            const menufit::Box sheet = menufit::placeNow(g.fs); // [sa] an upright phone: a bottom sheet under the picture (ui.menu_sheet)
            const bool bottom = sheet.place != menufit::Place::Left, full = sheet.place == menufit::Place::Full; // Full: the second screen, all of it
            if (full || (bottom && menufit::responsiveOn()))
                g.w = sheet.x1 - sheet.x0;
            const int helpLines = fz.helpLines;
            g.helpH = std::round(g.small * 1.25f * static_cast<float>(helpLines) + g.fs * 0.9f);
            {
                // [sa] taller when the page's longest help needs it (never more than a third of the screen)
                const float want = std::round(helpNeed(rows, g.small, g.w - g.pad * 2.0f, side) + g.fs * 0.9f);
                g.helpH = std::max(g.helpH, std::min(want, std::round(availH * 0.34f)));
            }
            g.footH = std::round(g.fs * fz.foot);
            if (touch && menufit::responsiveOn())
                g.footH = std::round(g.fs * 1.2f);
            // as many rows as fit on the screen (a phone shows fewer; the rest scrolls)
            float topFree = std::max(m.y0 + availH * 0.025f, vp()->Pos.y + touchmenu::topInset()); // below the touch top row
            // [sa] a help block of `lines` lines as drawn below (the text box is 0.8 fs shorter than the block), measured with the font
            const float lineH = theme::lineAdvance(g.small);
            auto block = [&](int lines) { return std::ceil(lineH * static_cast<float>(lines) + g.fs * 0.8f); };
            if (bottom)
            {
                topFree = sheet.y0;
                float cap = std::round(g.small * 1.25f * 3.0f + g.fs * 0.9f); // the sheet keeps its rows: three help lines at most
                if (menufit::rowsFirstOn()) // [sa] three real lines (the estimate was 0.6 px short and cut a three-line help)
                    cap = std::max(cap, block(3));
                g.helpH = std::min(g.helpH, cap);
            }
            const float lowest = bottom ? sheet.y1 : m.y1 - availH * 0.025f; // the lowest edge the panel may reach
            if (menufit::rowsFirstOn())
            {
                // [sa] phone layout 2026-11-29: the rows first. The help block gives way (to one line, the rest on the help card)
                // until about five rows fit, and the panel never runs off the screen (menufit::stackRows; Menu size 150 % on a
                // sideways phone had its footer under the bottom edge, at 100 % the help's 34 % left 2-3 rows).
                menufit::StackIn in;
                in.room = lowest - topFree;
                in.headH = g.headH + g.searchH, in.footH = g.footH, in.rowH = g.rowH, in.pad = g.pad;
                in.helpWant = g.helpH;
                in.helpMin = block(1);
                in.rows = nRows;
                in.maxRows = full ? nRows : kVisibleRows;
                const menufit::Stack st = menufit::stackRows(in);
                g.shown = st.shown;
                g.helpH = st.helpH;
            }
            else
            {
                const float room = lowest - topFree - g.headH - g.searchH - g.helpH - g.footH - g.pad * 0.5f;
                const int fit = std::max(3, static_cast<int>(room / g.rowH));
                g.shown = std::min(std::min(full ? fit : kVisibleRows, fit), std::max(1, nRows));
            }
            g.bodyH = g.rowH * static_cast<float>(g.shown) + g.pad * 0.5f;
            if (full) // a short page too
                g.bodyH = std::max(g.bodyH, lowest - topFree - g.headH - g.searchH - g.helpH - g.footH);
            g.h = g.headH + g.searchH + g.bodyH + g.helpH + g.footH;
            g.x0 = m.x0 + availW * 0.025f;
            g.y0 = std::max(topFree, m.y0 + std::max(std::min(availH * 0.05f, (availH - g.h) * 0.5f), (availH - g.h) * 0.25f));
            if (menufit::rowsFirstOn()) // [sa] the footer stays on the screen (the header too: it wins when nothing else fits)
                g.y0 = std::max(m.y0, std::min(g.y0, lowest - g.h));
            if (bottom)
            {
                g.x0 = sheet.x0;
                g.w = sheet.x1 - sheet.x0;
                g.y0 = sheet.y0;
            }
            g.by = g.y0 + g.headH + g.searchH + g.pad * 0.25f;
            return g;
        }

        search::Panel searchPanel(const Geo &g, const std::vector<std::string> &pages)
        {
            std::string crumb = gametext::tr("Pages");
            if (g_level >= 0 && g_level < static_cast<int>(pages.size()))
                crumb += "  \xE2\x80\xBA  " + gametext::tr(pages[static_cast<size_t>(g_level)]);
            return {g.x0, g.y0, g.w, g.h, g.headH, g.pad, crumb};
        }

        // ---- a row's controls (ui/menu_touch.h): what kind it is, where its arrows / switch / Go are ----
        touchmenu::Kind rowKind(const MRow &r)
        {
            using K = touchmenu::Kind;
            if (r.kind == MRow::Page || r.kind == MRow::Fold || r.kind == MRow::Search || r.kind == MRow::Performance || opensPage(r))
                return K::Sub;
            if (r.kind == MRow::Reset)
                return K::Action;
            if (r.kind != MRow::Setting || !r.spec)
                return K::Info;
            if (r.spec->readout) // [sa] a live number: nothing to change
                return K::Info;
            switch (r.spec->type)
            {
            case settings::Type::Toggle: return K::Toggle;
            case settings::Type::Choice:
            case settings::Type::Integer: return K::Value;
            case settings::Type::Key: return K::Key;
            case settings::Type::Action: return K::Action;
            }
            return K::Info;
        }

        // the text right of the label (the value; a button's word; "Tap again" while a confirmation waits)
        std::string rowValue(const MRow &r)
        {
            const std::string again = ui::prompts::confirmWord() + " again";
            if (r.kind == MRow::Fold) // [sa] how many rows it hides
                return r.open ? std::string() : std::to_string(r.count);
            if (r.kind == MRow::Page) // [uipolish2] no setting counts: they said nothing and clipped to "..."
                return "";
            if (r.kind == MRow::Reset)
                return g_confirming == "reset" ? again : "";
            if (r.kind != MRow::Setting || !r.spec)
                return "";
            const settings::Spec &s = *r.spec;
            if (s.readout)
                return s.readout();
            if (opensPage(r))
                return "";
            if (s.type == settings::Type::Action && g_confirming == s.key)
                return again;
            // [uipolish2] a button's word only when it has one of its own: the label again ("Start co-op now" twice) was cut to "St..."
            if (s.type == settings::Type::Action && s.button.empty())
                return "";
            std::string vt = valueText(s, shownValue(s));
            if (lockedByEnv(s))
                vt += "  (" + s.env + ")";
            return vt;
        }

        // The widest value a row shows (choices: the longest; numbers: min / max), so its arrows stay put.
        float valueWidth(const MRow &r, float fs)
        {
            ImFont *font = ImGui::GetFont();
            const touchmenu::Kind k = rowKind(r);
            const float size = theme::snap(k == touchmenu::Kind::Value ? fs : fs * 0.84f);
            auto w = [&](const std::string &t) { return t.empty() ? 0.0f : font->CalcTextSizeA(size, 1e9f, 0.0f, gametext::tr(t).c_str()).x; };
            float out = w(rowValue(r));
            if (r.spec && r.spec->type == settings::Type::Choice)
                for (const settings::Choice &c : r.spec->choices)
                    out = std::max(out, w(valueText(*r.spec, c.value)));
            else if (r.spec && r.spec->type == settings::Type::Integer)
                out = std::max({out, w(valueText(*r.spec, r.spec->min)), w(valueText(*r.spec, r.spec->max))});
            return out;
        }

        // the value column of the page (its widest choice / number): every row's arrows line up
        float g_valueCol = 0.0f;
        bool f2Fitted() { return menufit::f2FitOn(); }
        void measureValueColumn(const std::vector<MRow> &rows, const Geo &g)
        {
            g_valueCol = 0.0f;
            for (const MRow &r : rows)
                if (rowKind(r) == touchmenu::Kind::Value)
                    g_valueCol = std::max(g_valueCol, valueWidth(r, g.fs));
            g_valueCol = std::min(g_valueCol, g.w * (f2Fitted() ? 0.5f : 0.3f)); // [sa] a fitted page is narrower: its values keep their room
        }

        // the rows' window on the screen and the layout inside it (every row, headings too, one row high)
        const list::Layout &rowLayout(const Geo &g, int n)
        {
            static list::Layout l;
            l.uniform(n, g.rowH);
            return l;
        }

        touchmenu::RowRects rowRects(const MRow &r, float ry, const Geo &g, bool isSel)
        {
            const bool touch = touchmenu::touchMode();
            const touchmenu::Kind k = rowKind(r);
            const bool go = touch && isSel && (k == touchmenu::Kind::Action);
            return touchmenu::layoutRow(k, g.x0 + g.pad * 0.35f, ry, g.x0 + g.w - g.pad * 1.0f, ry + g.rowH - 2.0f, g.fs, touchmenu::targetSize(),
                                        k == touchmenu::Kind::Key ? 0.0f
                                        : k == touchmenu::Kind::Value ? std::max(g_valueCol, valueWidth(r, g.fs))
                                                                      : std::min(valueWidth(r, g.fs), g.w * (f2Fitted() ? 0.5f : 0.4f)), // [uipolish2] the label keeps its room
                                        touch || isSel, go);
        }

        // [sa] phone layout 2026-11-29 (SA_MENU_ROWS_FIRST): the help block of the highlighted row. A help too long for the block
        // (a short screen gives the block's lines to the rows) shows what fits and a "more" tag; a tap / click on the block (Tab,
        // Triangle) opens the help card with the whole text, so no help is out of reach with the help panel off.
        helpcard::Block helpLine(const Geo &g, const std::string &help, bool refusal, bool panelBeside)
        {
            const float hy = g.y0 + g.headH + g.searchH + g.bodyH;
            const touchmenu::Rect well{g.x0 + g.pad * 0.35f, hy + g.pad * 0.15f, g.x0 + g.w - g.pad * 0.35f, hy + g.helpH - g.pad * 0.15f};
            const touchmenu::Rect text{g.x0 + g.pad, hy + g.fs * 0.45f, g.x0 + g.w - g.pad, hy + g.helpH - g.fs * 0.35f};
            if (refusal) // short and red, shown as it is
            {
                helpcard::Block h;
                h.line = help, h.well = well, h.text = text;
                return h;
            }
            // the help panel beside has the whole text
            return helpcard::fitBlock(help, g.small, g.fs, well, text, !panelBeside && menufit::rowsFirstOn(), !topSearch());
        }
        // The help card: over the rows and the help block.
        helpcard::Card helpCard(const Geo &g, const std::string &help)
        {
            return helpcard::cardIn({g.x0 + g.pad * 0.35f, g.by, g.x0 + g.w - g.pad * 0.35f, g.y0 + g.headH + g.searchH + g.bodyH + g.helpH - g.pad * 0.15f}, g.small, g.pad, help);
        }

        // [sa] docs/UX_MENUS.md: the fitted F2's content width: the widest row (its label in one line, its controls with the page's
        // value column), a heading, and the header (title, key name, back / close). Kept per page (menufit::Need: only grows while
        // the page stays, so a value that changes does not make the menu jump).
        // [sa] ui_audit 2026-11-29: what else of the page the fitted width must hold, measured as it is drawn: the headings (small
        // capitals with letter spacing, theme::section; they were measured as plain text and lost their last letters), the
        // breadcrumb's page name with the page note (the "Pages" lead may still drop), and the footer's hints on one line (a hint
        // that did not fit was left out without a trace) beside the row counter.
        bool searchKeyFree(); // [shared] below: F opens the search
        float chromeNeed(const std::vector<MRow> &rows, const Geo &g)
        {
            ImFont *font = ImGui::GetFont();
            auto tw = [&](float size, const std::string &t) { return t.empty() ? 0.0f : font->CalcTextSizeA(size, 1e9f, 0.0f, gametext::tr(t).c_str()).x; };
            float need = 0.0f;
            int selectable_ = 0;
            for (const MRow &r : rows)
            {
                if (r.kind == MRow::Header) // section(x0 + pad, x0 + w - 0.9 pad)
                    need = std::max(need, g.pad * 1.9f + theme::sectionWidth(r.label) + g.fs * 0.3f);
                else
                    ++selectable_;
            }
            const std::vector<std::string> pages = menuPages();
            if (g_level >= 0 && g_level < static_cast<int>(pages.size()))
            {
                const std::string &page = pages[static_cast<size_t>(g_level)];
                const std::string note = menuPageNote(page);
                need = std::max(need, g.headH * 4.0f + g.fs * 0.9f + tw(g.small, page) + (note.empty() ? 0.0f : g.fs * 0.8f + tw(g.small, note)));
            }
            bool anyRestart = false;
            for (const settings::Spec &s : settings::all())
                anyRestart = anyRestart || restartPending(s);
            const float hints = ui::prompts::rowWidth(ui::prompts::items(ui::prompts::settingsFooter(g_level, false, anyRestart, searchKeyFree())), g.small);
            const std::string cnt = std::to_string(selectable_) + " / " + std::to_string(selectable_);
            if (hints > 0.0f) // (+ a little slack: the widths are summed from rounded glyph advances)
                need = std::max(need, g.pad * 2.0f + hints + g.fs + tw(g.small, cnt) + g.small * 0.5f);
            return need;
        }

        menufit::Need g_f2Need;
        float fitNeed(const std::vector<MRow> &rows, const Geo &g0)
        {
            g_f2Need.begin(std::to_string(g_level) + "/" + std::to_string(static_cast<int>(g0.fs)) + "/" + std::to_string(rows.size()));
            ImFont *font = ImGui::GetFont();
            auto tw = [&](float size, const std::string &t) { return t.empty() ? 0.0f : font->CalcTextSizeA(size, 1e9f, 0.0f, gametext::tr(t).c_str()).x; };
            Geo g = g0;
            g.x0 = 0.0f;
            g.w = 100000.0f; // the controls sit at the right: their room is what is left of the label
            const float keep = g_valueCol;
            g_valueCol = 0.0f; // the value column without the width cap
            for (const MRow &r : rows)
                if (rowKind(r) == touchmenu::Kind::Value)
                    g_valueCol = std::max(g_valueCol, valueWidth(r, g.fs));
            float need = g_valueCol * 2.0f; // the column may take half the page (measureValueColumn)
            for (const MRow &r : rows)
            {
                if (r.kind == MRow::Header)
                {
                    need = std::max(need, g.pad * 2.0f + tw(g.small, r.label) + g.fs);
                    continue;
                }
                float controls = 0.0f;
                if (rowKind(r) == touchmenu::Kind::Key)
                    controls = g.fs * (r.spec && !r.spec->partner.empty() ? 12.5f : 6.25f) + g.pad;
                else
                {
                    const touchmenu::RowRects rr = rowRects(r, 0.0f, g, true);
                    controls = g.w - (rr.labelRight - g.fs * 0.3f);
                }
                need = std::max(need, g.pad + 2.0f + tw(g.fs, gametext::tr(r.label) + " *") + controls + g.fs * 0.3f);
            }
            g_valueCol = keep;
            const float title = tw(theme::metrics().title, gametext::tr("SETTINGS")) + tw(g.small, platform::keyName(settings::value("controls.menu_key")));
            need = std::max(need, title + g.headH * 4.0f + g.fs * 1.5f);
            if (menufit::fitFullOn()) // [sa] ui_audit 2026-11-29 (SA_MENU_FIT_FULL=0: rows and title only, as UX2 shipped it)
                need = std::max(need, chromeNeed(rows, g));
            g_f2Need.add(need);
            return g_f2Need.value();
        }

        // ---- [shared] the search (ui/settings_search_view.h) ----
        std::vector<search::Row> searchRows()
        {
            std::vector<search::Row> out;
            for (const SettingsMenuRow &m : settingsMenuAllRows())
            {
                search::Row r;
                r.key = m.key, r.label = m.label, r.rare = m.advanced || m.cat == "Support";
                for (const std::string *part : {&m.cat, &m.sub, &m.group})
                    if (!part->empty())
                        r.path.push_back(*part);
                if (m.spec)
                {
                    r.help = m.spec->help;
                    for (const settings::Choice &c : m.spec->choices)
                        r.choices.push_back(c.label);
                }
                out.push_back(std::move(r));
            }
            return out;
        }
        search::Source searchSource()
        {
            return {searchRows,
                    [](const std::string &key) {
                        openSettingsMenuAt(key);
                        g_searchChosen = key;
                        g_chosenLevel = g_level;
                        g_gesture.reset();
                    },
                    [] { close(); }, showAllControlsKey(), showAllSpec().label};
        }
        void openSearch(const std::string &text, search::Focus focus = search::Focus::Auto)
        {
            if (!g_open)
                open();
            g_helpCard.open = false;
            g_searchOrigin = g_level;
            g_searchChosen.clear();
            search::openView(searchSource(), text, focus);
        }
        // F opens it from every page, unless the player gave that key to a menu or a tool.
        bool searchKeyFree()
        {
            const std::vector<settings::Spec> &all = settings::all();
            return std::none_of(all.begin(), all.end(), [](const settings::Spec &s) {
                return s.type == settings::Type::Key && s.key.size() > 4 && s.key.compare(s.key.size() - 4, 4, "_key") == 0 && settings::value(s.key) == platform::KEY_F;
            });
        }
        // `menu search [TEXT]` opens it and answers the results, `menu searchpick N` takes one, `menu searchstate`, `menu searchrows` (every
        // row as tools/settings_search_check.py --rows reads them). False: not one of these.
        bool searchCommand(const std::string &args, const ps2control::Reply &reply)
        {
            if (args == "search" || args.rfind("search ", 0) == 0)
            {
                const std::string text = args.size() > 7 ? args.substr(7) : "";
                openSearch(text);
                reply("ok " + search::resultsText(searchSource(), text));
            }
            else if (args.rfind("searchpick ", 0) == 0)
                search::pickResult(std::atoi(args.c_str() + 11)), reply("ok");
            else if (args == "searchstate")
                reply("ok " + search::viewState());
            else if (args == "searchrows")
            {
                const auto plain = [](std::string t) {
                    t = gametext::plainText(t);
                    std::replace_if(t.begin(), t.end(), [](char c) { return c == '\n' || c == '\t' || c == '\r'; }, ' ');
                    return t;
                };
                const auto joined = [&](const std::vector<std::string> &parts) {
                    std::string t;
                    for (const std::string &p : parts)
                        t += (t.empty() ? "" : "\x1f") + plain(p);
                    return t;
                };
                std::string out;
                for (const search::Row &r : searchRows())
                    out += r.key + "\t" + plain(r.label) + "\t" + plain(r.help) + "\t" + joined(r.choices) + "\t" + joined(r.path) + "\t" + (r.rare ? "1" : "0") + "\x1e";
                reply("ok " + out);
            }
            else
                return false;
            return true;
        }
    }

    namespace
    {
        // A group that was just opened: its rows come into the window, as many as fit, and its heading stays. A finger that comes down
        // again at once finds another row there, so the next tap counts only after a moment.
        std::string g_openedFold;
        double g_tapsFrom = 0.0;
        void showOpened(const std::vector<MRow> &rows, list::ListView lv)
        {
            const std::string key = std::exchange(g_openedFold, {});
            const auto at = key.empty() ? rows.end() : std::find_if(rows.begin(), rows.end(), [&](const MRow &r) { return r.kind == MRow::Fold && r.foldKey == key; });
            if (at == rows.end() || !at->open)
                return;
            const int first = static_cast<int>(at - rows.begin());
            int last = first;
            for (int left = at->count; left > 0 && last + 1 < static_cast<int>(rows.size()); ++last)
                left -= rows[static_cast<size_t>(last + 1)].kind == MRow::Setting ? 1 : 0; // (Advanced has headings between them)
            const float was = lv.offset();
            lv.ensureVisible(first, last);
            if (lv.offset() != was)
                g_tapsFrom = ImGui::GetTime() + 0.35;
        }
        void keepPlace(const std::vector<MRow> &rows, float rowH)
        {
            const size_t li = static_cast<size_t>(g_level + 1);
            if (g_anchor.level != g_level || li >= g_sel.size() || g_sel[li] != g_anchor.sel)
                return;
            auto find = [&](const std::string &id, int was) {
                if (was < static_cast<int>(rows.size()) && rows[static_cast<size_t>(was)].id() == id)
                    return was;
                const auto it = std::find_if(rows.begin(), rows.end(), [&](const MRow &r) { return r.id() == id; });
                return it == rows.end() ? -1 : static_cast<int>(it - rows.begin());
            };
            const int sel = find(g_anchor.selId, g_anchor.sel), top = find(g_anchor.topId, g_anchor.topIdx);
            if (g_anchor.selSeen && sel >= 0)
                g_top[li] += static_cast<float>(sel - g_anchor.sel) * rowH;
            else if (top >= 0)
                g_top[li] += static_cast<float>(top - g_anchor.topIdx) * rowH;
            if (sel >= 0)
                g_sel[li] = g_anchor.sel = sel;
            if (top >= 0)
                g_anchor.topIdx = top;
        }
        void rememberPlace(const std::vector<MRow> &rows, int first, int last)
        {
            const int sel = g_sel[static_cast<size_t>(g_level + 1)], n = static_cast<int>(rows.size());
            g_anchor = {};
            if (sel < 0 || sel >= n || first < 0 || first >= n)
                return;
            g_anchor = {g_level, sel, first, sel >= first && sel <= last, rows[static_cast<size_t>(sel)].id(), rows[static_cast<size_t>(first)].id()};
        }
    }

    bool settingsMenuOpen() { return g_open; }
    // dup-ok: the real one, tests/stories_saves has a stand-in of the same name
    bool pagesCovered() { return g_open || touch::editing(); }

    // [sa] CONTROLS PAGE: the one rebinding rule (F2's capture and the F5 Controls page, src/game/sa_keymap_view.cpp, both end here).
    std::string rebindSetting(const std::string &settingKey, int key)
    {
        const settings::Spec *s = findSpec(settingKey);
        if (!s || s->type != settings::Type::Key)
            return "not a key setting: " + settingKey;
        if (lockedByEnv(*s) || lockedBySetting(*s))
            return settings::layout::labelOf(*s) + ": not available now";
        int bound = 0;
        if (key != 0)
        {
            bound = s->optional ? bindingKey(key) : (bindable(key) ? key : 0);
            if (bound == 0)
                return std::string(keyName(key)) + " cannot be used for " + settings::layout::labelOf(*s) + ".";
        }
        else if (!s->optional)
            return settings::layout::labelOf(*s) + " cannot be cleared.";
        if (!bindKey(*s, bound))
            return gametext::plainText(g_refusal); // the control channel's answer stays English
        return "";
    }

    // dup-ok: the headless port-menu test provides its own window-free stand-in.
    void openSettingsMenu(const std::string &pageArg)
    {
        if (!g_open)
            open();
        g_searchChosen.clear();
        const std::vector<std::string> pages = menuPages();
        g_level = -1;
        // `menu expand PAGE` (tests, tools/ui_audit.py): the page with every sub-category and Advanced open, also of devices that are not here
        const bool expand = pageArg.rfind("expand ", 0) == 0;
        const std::string page = expand ? pageArg.substr(7) : pageArg;
        std::string name = page, sub;
        // [sa] a registered page name (`menu Keyboard & mouse`, tools) opens its category, and its sub-category
        if (const std::string cat = settings::layout::categoryForPage(page, sub); !cat.empty())
            name = cat;
        unsigned also = 0; // the devices it was asked for by name
        for (size_t i = 0; i < pages.size(); ++i)
            if (pages[i] == name)
            {
                g_level = static_cast<int>(i);
                if (!sub.empty())
                    g_fold[name + "|" + sub] = true;
                for (const Listed &row : categoryRows(name))
                {
                    if (expand)
                        g_fold[name + "|" + row.place.sub] = true;
                    if (expand || row.place.sub == sub)
                        also |= deviceBit(settings::layout::deviceOf(row.place));
                }
            }
        g_visitLevel = -2;
        updateVisit();
        g_groups |= also;
        g_anchor.level = -2;
    }

    const std::string &showAllControlsKey() { return showAllSpec().key; }

    std::vector<SettingsMenuRow> settingsMenuAllRows()
    {
        std::vector<SettingsMenuRow> out, second;
        const std::vector<std::string> pages = menuPages();
        for (const std::string &p : pages)
            out.push_back({"page:" + p, nullptr, p, "", "", "", false, false});
        std::vector<const settings::Spec *> session = host::sessionRows();
        session.push_back(&exitSpec());
        for (const settings::Spec *q : session)
            out.push_back({q->key, q, q->label, "", "", "", false, false});
        const unsigned now = devicesNow();
        if (g_showAll || (now & kEveryDevice) != kEveryDevice)
            out.push_back({showAllSpec().key, &showAllSpec(), showAllSpec().label, "Controls", "", "", false, false});
        for (const std::string &p : pages)
            for (Listed &row : categoryRows(p))
            {
                const bool home = settings::layout::placeOf(*row.spec).cat == p;
                const bool away = !(now & deviceBit(settings::layout::deviceOf(row.place)));
                (home ? out : second).push_back({row.spec->key, row.spec, settings::layout::labelOf(*row.spec), p, row.place.sub, row.place.group, away, row.place.sub == "Advanced"});
            }
        out.insert(out.end(), second.begin(), second.end());
        return out;
    }

    bool openSettingsMenuAt(const std::string &wanted)
    {
        const std::vector<std::string> pages = menuPages();
        if (wanted.rfind("page:", 0) == 0)
        {
            if (std::find(pages.begin(), pages.end(), wanted.substr(5)) == pages.end())
                return false;
            openSettingsMenu(wanted.substr(5));
            return true;
        }
        std::string key = wanted, cat; // cat "": a row of the first page
        for (const settings::Spec &s : settings::all())
            if (!wanted.empty() && s.partner == wanted) // a second key binding is in the first one's row
                key = s.key;
        settings::layout::Place place;
        if (const settings::Spec *s = findSpec(key))
        {
            if (!s->rowShown())
                return false;
            place = settings::layout::placeOf(*s);
            cat = place.cat;
        }
        else if (key == showAllSpec().key) // no setting of the registry: the menu's own row, where the most is left out
            cat = "Controls";
        openSettingsMenu(cat);
        if (!place.cat.empty())
        {
            if (g_level < 0)
                return false;
            g_groups |= deviceBit(settings::layout::deviceOf(place)); // a device that is not here: for this visit
            g_fold[cat + "|" + place.sub] = true;
        }
        const std::vector<MRow> rows = buildRows(pages);
        for (size_t i = 0; i < rows.size(); ++i)
            if (rows[i].kind == MRow::Setting && rows[i].spec && rows[i].spec->key == key)
            {
                if (g_sel.size() < pages.size() + 1)
                    g_sel.resize(pages.size() + 1, 0), g_top.resize(pages.size() + 1, 0.0f);
                g_sel[static_cast<size_t>(g_level + 1)] = static_cast<int>(i);
                g_slot = 0;
                g_follow = true;
                return true;
            }
        return key == showAllSpec().key; // nothing is left out: Controls as it is
    }

    void scrollSettingsMenu(float fraction) { g_scrollTo = std::clamp(fraction, 0.0f, 1.0f); }

    // dup-ok: the headless port-menu test provides its own window-free stand-in.
    void closeSettingsMenu()
    {
        if (g_open)
            close();
    }

    void suspendSettingsMenu(const std::string &row)
    {
        const search::ReturnRoute route = search::returnRoute(g_level, g_searchOrigin, g_chosenLevel, !g_searchChosen.empty() && g_searchChosen == row);
        g_returnSearch = route.search;
        g_returnLevel = route.level;
        closeSettingsMenu();
    }

    void resumeSettingsMenu()
    {
        const bool search = g_returnSearch;
        const int level = g_returnLevel;
        g_returnSearch = false;
        open();
        g_level = level;
        if (search)
            openSearch("");
    }

    void clickSettingsMenu(float fx, float fy, bool right)
    {
        g_injClick = true;
        g_injRight = right;
        g_injX = fx;
        g_injY = fy;
    }

    std::string settingsMenuState()
    {
        const std::vector<std::string> pages = menuPages();
        const size_t li = static_cast<size_t>(g_level + 1);
        char buf[200];
        std::snprintf(buf, sizeof buf, "open=%d page=%s sel=%d top=%d capturing=%s", g_open ? 1 : 0,
                      g_level < 0 || g_level >= static_cast<int>(pages.size()) ? "(list)" : pages[static_cast<size_t>(g_level)].c_str(),
                      li < g_sel.size() ? g_sel[li] : 0, li < g_top.size() ? static_cast<int>(g_top[li] / std::max(1.0f, g_lastRowH) + 0.5f) : 0, g_capturing.empty() ? "-" : g_capturing.c_str());
        std::string out = std::string(buf) + (g_open ? g_geoInfo + " " + theme::describe() : "");
        if (g_open && !g_anchor.selId.empty() && g_anchor.level == g_level && g_anchor.selId.find('|') == std::string::npos)
            out += " selkey=" + g_anchor.selId; // the selected setting
        float cx = 0.0f, cy = 0.0f;
        if (touchmenu::lastCloseButton(cx, cy)) // [uipolish] any menu's close button (tests tap it)
        {
            char xb[48];
            std::snprintf(xb, sizeof xb, " xclose=%.4f,%.4f", cx, cy);
            out += xb;
        }
        return out;
    }

    std::string settingsMenuRows()
    {
        const std::vector<std::string> pages = menuPages();
        if (pages.empty())
            return "";
        std::string out;
        const std::vector<MRow> rows = buildRows(pages);
        for (const MRow &r : rows)
        {
            const std::string help = mrowHelp(r);
            const char kc = r.kind == MRow::Header ? 'H' : r.kind == MRow::Page || r.kind == MRow::Performance ? 'P' : r.kind == MRow::Reset ? 'R' : r.kind == MRow::Fold ? 'F' : 'S';
            out += std::string(1, kc) + "\t" + r.label + "\t" + (r.kind == MRow::Header ? "" : rowValue(r)) + "\t" + std::to_string(help.size()) + "\x1e";
        }
        return out;
    }

    void installSettingsMenuCommand()
    {
        // menu <page>|row KEY|close|scroll <0..1> -> ok: the settings menu opened on a page (screenshots of it in hidden runs)
        ps2control::addCommand("menu", [](const std::string &args, ps2control::Reply reply) {
            if (searchCommand(args, reply)) // [shared]
                return;
            if (args == "close")
                closeSettingsMenu();
            else if (args.rfind("scroll ", 0) == 0)
                scrollSettingsMenu(static_cast<float>(std::atof(args.c_str() + 7)));
            else if (args.rfind("click ", 0) == 0) // [sa] click FX FY [right]: a mouse click at that point (fractions of the window)
            {
                float fx = 0.0f, fy = 0.0f;
                char side[8] = {};
                std::sscanf(args.c_str() + 6, "%f %f %7s", &fx, &fy, side);
                clickSettingsMenu(fx, fy, side[0] == 'r');
            }
            else if (args == "state")
                return reply("ok " + settingsMenuState());
            else if (args.rfind("row ", 0) == 0) // row KEY: the menu at that setting, as a search result opens it
                return reply(openSettingsMenuAt(args.substr(4)) ? "ok" : "error no such row now");
            else if (args == "rows") // [uipolish2] the page's rows with the length of their help text (tools/ui_audit.py)
                return reply("ok " + settingsMenuRows());
            else
                openSettingsMenu(args);
            reply("ok");
        });
    }

    // dup-ok: these are the real ones, tests/stories_saves has stand-ins of the same names
    bool settingsMenuBlocksInput() { return !ui::overlay::touchOwned() && (g_open || g_releaseWait || host::othersOpen() || ui::overlay::holdsInput() || touch::editing()); } // [sa] + the report page; [exit] + the keys of a close, held; [sa] not a menu worked by touch on the second screen
    bool settingsMenuWaitingForKey() { return (g_open && (!g_capturing.empty() || search::viewOpen())) || host::typing(); } // [sa] + typing in another page of the game's

    namespace
    {
        // [sa] the layout editor's leave hint (ui/prompts.h): Esc on a keyboard, B / Circle on a pad, nothing for a finger (it has Done)
        void drawEditorHints()
        {
            const std::vector<ui::prompts::Item> its = ui::prompts::items(ui::prompts::editorHints());
            if (its.empty())
                return;
            const theme::Metrics &m = theme::metrics();
            const float sz = theme::snap(m.small);
            float need = 0.0f;
            for (const ui::prompts::Item &it : its)
                need += ui::prompts::itemWidth(it, sz) + sz * 1.1f;
            const float pad = sz * 0.6f, w = std::min(need + pad * 2.0f, m.x1 - m.x0), h = sz * 1.32f + pad * 1.2f;
            float x = 0.0f, y = 0.0f;
            if (!touch::editorHintSpot(w, h, x, y)) // beside the editor's bar, off the controls
                return;
            ImDrawList *dl = ImGui::GetForegroundDrawList();
            dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), theme::withAlpha(theme::palette().panel, 0.88f), h * 0.3f);
            ui::prompts::draw(dl, x + pad, y + h * 0.5f, x + w - pad, sz, its, theme::palette().dim, 1);
        }
    }

    void drawSettingsMenu()
    {
        overlay::frame(); // [exit] Escape / B / Start of this frame, for every overlay below
        static bool declared = false;
        if (!declared)
        {
            declared = true;
            overlay::declare({"settings", [] { return g_open; }, [] { openSettingsMenu(""); }, [] { closeSettingsMenu(); },
                              [] { return g_open && g_level >= 0 ? (g_level = -1, true) : false; }});
            overlay::declare({"settings_search", [] { return search::viewOpen(); }, [] { openSearch(""); }, [] { search::leaveView(); }, nullptr});
        }
        host::drawOthers();
        platform::second::Scope there(host::onSecondScreen()); // [sa] the settings menu
        touch::setEditorOverlay(&drawEditorHints); // drawn by the touch controls, beside the editor's bar
        touch::setTranslator(&ui::gametext::trs);
        if (ps2control::hiddenMode() && !g_open) // a hidden run opens it only through openSettingsMenu
        {
            g_releaseWait = false; // no physical input to wait for
            return;
        }

        // the physical key, or one injected over the control channel (scripted checks; physical input to the game is
        // blocked while the menu is open, so ps2control::keyPressed alone would not close it)
        const int menuKeyCode = settings::value("controls.menu_key");
        const bool menuKey = g_capturing.empty() && !(search::viewOpen() && menuKeyCode < 256) && ( // a letter goes into the search
                                                        platform::keyPressed(menuKeyCode) || ps2control::keyPressed(menuKeyCode));
        // the touch controls' settings button, every platform ([stories] taken by the game in front only: one tap, one game)
        const bool touchMenu = !platform::windowHidden() && input::takeRequest(input::Request::SettingsMenu);
        if (menuKey || touchMenu)
        {
            if (search::viewOpen())
                search::leaveView();
            else
                g_open ? close() : open();
        }
        if (g_releaseWait && !anyInputHeld())
            g_releaseWait = false;
        if (g_mouseHold && !anyInputHeld()) // a mouse button was just bound: the mouse is the binding's until it is let go
            g_mouseHold = false;
        sampleDevices(); // closed too: a pad or keyboard used in the game counts
        if (!g_open)
            return;

        const std::vector<std::string> pages = menuPages();
        const int nPages = static_cast<int>(pages.size());
        if (nPages == 0)
            return;
        if (g_level >= nPages)
            g_level = -1;
        if (!g_searchChosen.empty() && g_level != g_chosenLevel)
            g_searchChosen.clear();
        if (g_sel.size() < static_cast<size_t>(nPages) + 1)
            g_sel.resize(static_cast<size_t>(nPages) + 1, 0), g_top.resize(static_cast<size_t>(nPages) + 1, 0.0f);
        if (g_confirming.size() && ImGui::GetTime() > g_confirmUntil)
            g_confirming.clear();
        g_keys.begin();
        std::vector<MRow> rows = buildRows(pages);
        Geo g = geometry(rows);
        if (search::viewOpen()) // results replace the rows on this same settings panel
            return search::drawView(searchPanel(g, pages));
        measureValueColumn(rows, g);
        keepPlace(rows, g.rowH);
        // keeps the selection on a selectable row and in view
        auto settle = [&](bool follow) {
            const int n = static_cast<int>(rows.size());
            int &sel = g_sel[static_cast<size_t>(g_level + 1)];
            float &top = g_top[static_cast<size_t>(g_level + 1)];
            sel = n ? std::clamp(sel, 0, n - 1) : 0;
            for (int i = sel; i < n && !selectable(rows[static_cast<size_t>(i)]); ++i)
                sel = i + 1;
            if (sel >= n)
            {
                sel = n - 1;
                while (sel > 0 && !selectable(rows[static_cast<size_t>(sel)]))
                    --sel;
            }
            if (follow)
            {
                int first = sel; // a heading right above the row stays in view
                if (first > 0 && rows[static_cast<size_t>(first - 1)].kind == MRow::Header)
                    --first;
                list::ListView(touchmenu::listWindow(g), rowLayout(g, n), top).ensureVisible(first, sel);
            }
            list::ListView(touchmenu::listWindow(g), rowLayout(g, n), top).clamp();
        };
        if (g.fs != g_lastFs) // Menu size changed (live): the pixel position means something else now
            g_follow = true;
        g_lastFs = g.fs;
        g_lastRowH = g.rowH;
        settle(g_follow);
        if (g_scrollTo >= 0.0f)
        {
            list::ListView lv(touchmenu::listWindow(g), rowLayout(g, static_cast<int>(rows.size())), g_top[static_cast<size_t>(g_level + 1)]);
            lv.setOffset(g_scrollTo * lv.maxOffset());
            g_scrollTo = -1.0f;
        }

        const ImGuiViewport *vp = ImGui::GetMainViewport();
        bool relayout = false; // the level changed under the loop

        if (!g_capturing.empty())
            captureKeys();
        else
        {
            // ---- keys, pad ----
            // [sa] the shared pad map (ui/pad_nav.h): the D-pad and the left stick move, Cross enters, Circle goes back, Triangle is the help
            // card, L2 / R2 page the list, L1 / R1 switch the page (below), Select goes to the page list. ui.pad_nav off: the old ImGui map.
            const bool pn = padnav::navOn();
            padnav::Tracker &pt = padnav::tracker();
            const bool keyboardUp = g_keys.repeat(platform::KEY_UP);
            const bool kUp = keyboardUp || (pn ? pt.repeat(padnav::Up) : padPressed(ImGuiKey_GamepadDpadUp, true));
            const bool kDown = g_keys.repeat(platform::KEY_DOWN) || (pn ? pt.repeat(padnav::Down) : padPressed(ImGuiKey_GamepadDpadDown, true));
            const bool kLeft = g_keys.repeat(platform::KEY_LEFT) || (pn ? pt.repeat(padnav::Left) : padPressed(ImGuiKey_GamepadDpadLeft, true));
            const bool kRight = g_keys.repeat(platform::KEY_RIGHT) || (pn ? pt.repeat(padnav::Right) : padPressed(ImGuiKey_GamepadDpadRight, true));
            const bool kPgUp = g_keys.edge(platform::KEY_PAGE_UP) || (pn ? pt.edge(padnav::PagePrev) : padPressed(ImGuiKey_GamepadL1, false));
            const bool kPgDn = g_keys.edge(platform::KEY_PAGE_DOWN) || (pn ? pt.edge(padnav::PageNext) : padPressed(ImGuiKey_GamepadR1, false));
            const bool kEnter = g_keys.edge(platform::KEY_ENTER) || g_keys.edge(platform::KEY_KP_ENTER) || (pn ? pt.edge(padnav::Accept) : padPressed(ImGuiKey_GamepadFaceDown, false));
            const bool kBack = g_keys.edge(platform::KEY_BACKSPACE) || (!pn && padPressed(ImGuiKey_GamepadFaceRight, false)) || overlay::keys().back; // [exit] + Circle (the tracker), a touch Circle, the control channel
            const bool kEsc = g_keys.edge(platform::KEY_ESCAPE) || overlay::keys().close(); // [exit] Esc, Start (the whole menu)
            const bool kDelete = g_keys.edge(platform::KEY_DELETE);
            const bool tab = g_keys.edge(platform::KEY_TAB);
            const bool shift = g_keys.now[platform::KEY_LEFT_SHIFT] || g_keys.now[platform::KEY_RIGHT_SHIFT];
            const bool kHelp = (tab && (!topSearch() || shift || g_helpCard.open)) ||
                               (pn ? pt.edge(padnav::More) : padPressed(ImGuiKey_GamepadFaceUp, false));

            const int n = static_cast<int>(rows.size());
            int &sel = g_sel[static_cast<size_t>(g_level + 1)];
            // The inline field precedes the first selectable row. Pad Up keeps its usual wrap.
            const bool firstRowUp = keyboardUp && sel >= 0 && sel < n &&
                                    std::none_of(rows.begin(), rows.begin() + sel, selectable);
            if (search::openFromKeyboard(topSearch(), g_helpCard.open || kEsc || kBack, tab, shift, firstRowUp))
                return openSearch("", search::Focus::Keyboard);
            float &top = g_top[static_cast<size_t>(g_level + 1)];
            // [sa] the highlighted row's help block and card as drawn this frame (phone layout, SA_MENU_ROWS_FIRST)
            const std::string selHelp = n && sel < n && g_refusal.empty() ? mrowHelp(rows[static_cast<size_t>(sel)]) : std::string();
            const helpcard::Block hline = helpLine(g, selHelp, false, theme::helpBoxFor(g.x0, g.y0, g.x0 + g.w, g.y0 + g.h).valid);
            const helpcard::Card hcard = helpCard(g, selHelp);
            const int hSel = sel;
            helpcard::onKey(g_helpCard, hline, kHelp);
            const bool kBackHelp = kBack && g_helpCard.open; // Back closes the card first
            auto move = [&](int dir) {
                if (!n)
                    return;
                for (int k = 0; k < n; ++k)
                {
                    sel = (sel + dir + n) % n;
                    if (selectable(rows[static_cast<size_t>(sel)]))
                        break;
                }
                g_slot = 0;
            };
            bool moved = false;
            if (kDown) move(+1), moved = true;
            if (kUp) move(-1), moved = true;
            if (kPgDn) sel = std::min(n - 1, sel + kVisibleRows), moved = true;
            if (kPgUp) sel = std::max(0, sel - kVisibleRows), moved = true;
            if (pn && g_level >= 0) // [sa] L1 / R1: the previous / next page of the list, Select: the page list
            {
                const int dir = (pt.edge(padnav::TabNext) ? 1 : 0) - (pt.edge(padnav::TabPrev) ? 1 : 0);
                if (dir != 0 && !pages.empty())
                {
                    g_level = std::clamp(g_level + dir, 0, static_cast<int>(pages.size()) - 1);
                    g_slot = 0;
                    relayout = true;
                }
                else if (pt.edge(padnav::Home))
                    g_level = -1, relayout = true;
            }

            // ---- what an activation does ----
            auto activate = [&](const MRow &r, int dir, float mouseX) {
                if (r.kind == MRow::Page)
                {
                    g_level = r.page;
                    g_slot = 0;
                    relayout = true;
                    return;
                }
                if (r.kind == MRow::Performance)
                {
                    if (dir >= 0)
                        openSettingsMenuAt(statsbar::kCorner), relayout = true;
                    return;
                }
                if (r.kind == MRow::Search)
                    return dir >= 0 ? openSearch("") : void();
                if (r.kind == MRow::Fold)
                {
                    const bool open = dir == 0 ? !r.open : dir > 0;
                    if (open && !r.open)
                        g_openedFold = r.foldKey;
                    g_fold[r.foldKey] = open;
                    return;
                }
                if (r.kind == MRow::Reset)
                {
                    if (g_confirming == "reset" && ImGui::GetTime() < g_confirmUntil)
                    {
                        g_confirming.clear();
                        resetPage(pages[static_cast<size_t>(g_level)]);
                    }
                    else
                    {
                        g_confirming = "reset";
                        g_confirmUntil = ImGui::GetTime() + 3.0;
                        say(gametext::tagged("{0} again to restore every setting of {1} (this page, its sub-categories and Advanced)",
                                             {ui::prompts::confirmWord(), pages[static_cast<size_t>(g_level)]}));
                    }
                    return;
                }
                if (!r.spec)
                    return;
                const settings::Spec &s = *r.spec;
                switch (s.type)
                {
                case settings::Type::Toggle:
                case settings::Type::Choice:
                    stepValue(s, dir);
                    break;
                case settings::Type::Integer:
                    stepValue(s, dir);
                    break;
                case settings::Type::Key:
                    if (dir == 0 || mouseX >= 0.0f)
                    {
                        const int slot = mouseX >= 0.0f && !s.partner.empty() ? (mouseX >= g.x0 + g.w - g.pad - g.fs * 6.25f ? 1 : 0) : g_slot;
                        beginCapture(s, slot);
                    }
                    else if (!s.partner.empty())
                        g_slot = dir < 0 ? 0 : 1;
                    break;
                case settings::Type::Action:
                {
                    if (lockedByEnv(s) || lockedBySetting(s))
                    {
                        say(gametext::tagged("{0}: not available now", {settings::layout::labelOf(s)}));
                        break;
                    }
                    if (s.confirm && !(g_confirming == s.key && ImGui::GetTime() < g_confirmUntil))
                    {
                        g_confirming = s.key;
                        g_confirmUntil = ImGui::GetTime() + 3.0;
                        say(ui::prompts::device() == ui::prompts::Device::Touch
                                ? gametext::tagged("{0}: tap again to confirm", {settings::layout::labelOf(s)})
                                : gametext::tagged("{0}: press {1} again to confirm", {settings::layout::labelOf(s), ui::prompts::confirmWord()}));
                        break;
                    }
                    g_confirming.clear();
                    if (s.readout)
                        break;
                    if (s.onChange)
                        s.onChange(0);
                    // a preset says what it set itself; a page or an editor has only opened, and what closed the menu shows itself
                    if (g_open && s.key.rfind("presets.", 0) != 0 && !opensPage(r) && s.button != "Edit" && s.button != "Show")
                        say(gametext::tagged("{0}: done", {settings::layout::labelOf(s)}));
                    break;
                }
                }
            };
            auto clearKey = [&](const MRow &r, int slot) {
                if (r.kind != MRow::Setting || !r.spec || r.spec->type != settings::Type::Key)
                    return;
                const settings::Spec *t = r.spec;
                if (slot == 1 && !r.spec->partner.empty())
                    if (const settings::Spec *p = findSpec(r.spec->partner))
                        t = p;
                if (t->optional && settings::set(t->key, 0))
                    say(gametext::tagged("{0}: cleared", {settings::layout::labelOf(*r.spec)}));
            };

            if (!relayout && searchKeyFree() && g_keys.edge(platform::KEY_F))
                return openSearch("", search::Focus::Keyboard);
            if (!relayout && pn && pt.edge(padnav::Alt))
                return openSearch("");
            const MRow *cur = n && sel < n ? &rows[static_cast<size_t>(sel)] : nullptr;
            if (cur && !relayout)
            {
                if (kLeft) activate(*cur, -1, -1.0f);
                if (kRight) activate(*cur, +1, -1.0f);
                if (kEnter) activate(*cur, 0, -1.0f);
                if (kDelete) clearKey(*cur, g_slot);
            }

            // ---- pointer: a finger or the mouse (ui/menu_touch.h). A drag scrolls, a tap selects; only a row's
            // arrows / switch change a value, an action runs on a second tap (the mouse: hover selects, so one click). ----
            touchmenu::Pointer p = touchmenu::pointer();
            bool rclick = !ps2control::hiddenMode() && ImGui::IsMouseClicked(ImGuiMouseButton_Right);
            bool injTap = false;
            if (g_injClick)
            {
                p.x = vp->Pos.x + g_injX * vp->Size.x;
                p.y = vp->Pos.y + g_injY * vp->Size.y;
                p.moved = true;
                p.touch = false;
                injTap = !g_injRight;
                rclick = g_injRight;
                g_injClick = false;
            }
            if (g_mouseHold)
                p.down = p.moved = rclick = false, p.wheel = 0.0f;
            touchmenu::feed(g_gesture, p);
            auto inPanel = [&](float x, float y) { return x >= g.x0 && x < g.x0 + g.w && y >= g.y0 && y < g.y0 + g.h; };
            auto rowAt = [&](float x, float y) {
                if (!inPanel(x, y) || y < g.by)
                    return -1;
                const int i = list::ListView(touchmenu::listWindow(g), rowLayout(g, n), top).itemAt(x, y);
                return i >= 0 && i < n && selectable(rows[static_cast<size_t>(i)]) ? i : -1;
            };
            if (!relayout)
            {
                // a drag scrolls the rows by pixels, the wheel by three rows; the selection stays where it is
                bool scrolled = false;
                if (g_helpCard.open) // [sa] the help card: a drag / the wheel scrolls its text, the rows under it stay
                    helpcard::scrollCard(hcard, g_helpCard, g_gesture, inPanel(p.x, p.y) ? p.wheel : 0.0f, g.small);
                else
                {
                    list::ListView lv(touchmenu::listWindow(g), rowLayout(g, n), top);
                    if (touchmenu::touchMode() && lv.dragBar(g_gesture, g.pad, 1.0f, touchmenu::barGrip(g.pad))) // a finger pulls the bar
                        scrolled = g_gesture.dragging();
                    else
                        scrolled = lv.drag(g_gesture, touchmenu::Rect{g.x0, g.by, g.x0 + g.w, g.y0 + g.h}); // a drag from the help well scrolls too
                    if (p.wheel != 0.0f && inPanel(p.x, p.y))
                        lv.scrollBy(-p.wheel * 3.0f * g.rowH), scrolled = true;
                }
                g_gesture.discardScroll();
                if (scrolled)
                    moved = false;
                if (!p.touch && p.moved && !g_gesture.dragging() && !g_helpCard.open) // the mouse's hover selects (a finger has none)
                    if (const int h = rowAt(p.x, p.y); h >= 0 && h != sel)
                        sel = h, g_slot = 0;
            }
            const bool tap = injTap || (g_gesture.tapped() && ImGui::GetTime() >= g_tapsFrom);
            const float tx = injTap ? p.x : g_gesture.downX(), ty = injTap ? p.y : g_gesture.downY();
            if (tap && !relayout && inPanel(tx, ty))
            {
                if (topSearch() && search::fieldContains(searchPanel(g, pages), tx, ty))
                    openSearch("", search::Focus::Field);
                else if (ty < g.y0 + g.headH)
                {
                    touchmenu::Rect backR, closeR;
                    touchmenu::headerRects(g.x0, g.y0, g.x0 + g.w, g.headH, g_level >= 0, backR, closeR);
                    if (closeR.contains(tx, ty))
                        close();
                    else if (g_level >= 0 && (backR.contains(tx, ty) || !p.touch)) // the mouse: anywhere on the header
                        g_level = -1, relayout = true;
                }
                else if (helpcard::onTap(g_helpCard, hline, tx, ty)) // [sa] a tap closes the card / opens it on a cut help line
                {
                }
                else if (const int h = rowAt(tx, ty); h >= 0)
                {
                    const MRow &r = rows[static_cast<size_t>(h)];
                    const bool wasSel = h == sel;
                    const touchmenu::Kind kind = rowKind(r);
                    const touchmenu::RowRects rr = rowRects(r, list::ListView(touchmenu::listWindow(g), rowLayout(g, n), top).itemTop(h), g, wasSel);
                    const touchmenu::Do d = touchmenu::decide(kind, touchmenu::hit(rr, kind, tx, ty), wasSel);
                    if (!wasSel)
                        sel = h, g_slot = 0;
                    switch (d)
                    {
                    case touchmenu::Do::Left: activate(r, -1, -1.0f); break;
                    case touchmenu::Do::Right: activate(r, +1, -1.0f); break;
                    case touchmenu::Do::Toggle: activate(r, 0, -1.0f); break;
                    case touchmenu::Do::Activate: activate(r, 0, kind == touchmenu::Kind::Key ? tx : -1.0f); break;
                    default: break;
                    }
                }
            }
            else if (rclick && !relayout && inPanel(p.x, p.y))
            {
                const int h = rowAt(p.x, p.y);
                if (h >= 0 && rows[static_cast<size_t>(h)].spec && rows[static_cast<size_t>(h)].spec->type == settings::Type::Key)
                    clearKey(rows[static_cast<size_t>(h)],
                             !rows[static_cast<size_t>(h)].spec->partner.empty() && p.x >= g.x0 + g.w - g.pad - g.fs * 6.25f ? 1 : 0);
                else if (g_level >= 0)
                    g_level = -1, relayout = true;
                else
                    close();
            }
            if (!g_open || search::viewOpen())
                return;
            if (kEsc && (overlay::keys().start || !topSearch()))
                close();
            else if (kBackHelp)
                g_helpCard.open = false;
            else if ((kBack || kEsc) && !relayout)
            {
                if (g_level >= 0)
                    g_level = -1, relayout = true;
                else
                    close();
            }
            if (!g_open)
                return;
            if (moved)
                settle(true);
            if (moved || relayout || sel != hSel) // [sa] the card belongs to its row
                g_helpCard.open = false;
        }
        // the level or a value may have changed: the selected row stays where it was tapped
        const size_t was = rows.size();
        if (!relayout)
            rememberPlace(rows, 0, static_cast<int>(rows.size()) - 1);
        rows = buildRows(pages);
        g = geometry(rows);
        measureValueColumn(rows, g);
        if (!relayout && rows.size() != was)
            keepPlace(rows, g.rowH);
        if (relayout)
            g_follow = true;
        settle(g_follow);
        g_follow = false;
        showOpened(rows, list::ListView(touchmenu::listWindow(g), rowLayout(g, static_cast<int>(rows.size())), g_top[static_cast<size_t>(g_level + 1)]));

        // ================= drawing =================
        const int n = static_cast<int>(rows.size());
        const int sel = g_sel[static_cast<size_t>(g_level + 1)];
        const list::ListView lview(touchmenu::listWindow(g), rowLayout(g, n), g_top[static_cast<size_t>(g_level + 1)]);
        int vFirst = 0, vLast = -1;
        lview.visible(vFirst, vLast);
        const int top_ = lview.firstIndex();
        rememberPlace(rows, top_, vLast);
        {
            // for "menu state" (tests): the rows' place and the selected row's controls, as fractions of the window
            const float W = std::max(1.0f, vp->Size.x), H = std::max(1.0f, vp->Size.y);
            char gb[400];
            int k = std::snprintf(gb, sizeof gb, " touch=%d n=%d shown=%d x0=%.4f w=%.4f by=%.4f rowh=%.4f head=%.4f,%.4f", touchmenu::touchMode() ? 1 : 0,
                                  n, g.shown, (g.x0 - vp->Pos.x) / W, g.w / W, (g.by - vp->Pos.y) / H, g.rowH / H, (g.y0 - vp->Pos.y) / H,
                                  g.headH / H);
            if (n && sel < n && sel >= vFirst && sel <= vLast && rows[static_cast<size_t>(sel)].kind != MRow::Header)
            {
                const touchmenu::RowRects rr = rowRects(rows[static_cast<size_t>(sel)], lview.itemTop(sel), g, true);
                auto cx = [&](const touchmenu::Rect &q) { return q.empty() ? -1.0f : (q.cx() - vp->Pos.x) / W; };
                k += std::snprintf(gb + k, sizeof gb - static_cast<size_t>(k), " sel_y=%.4f left=%.4f right=%.4f switch=%.4f go=%.4f label=%.4f",
                                   (rr.row.cy() - vp->Pos.y) / H, cx(rr.left), cx(rr.right), cx(rr.sw), cx(rr.go), (g.x0 + g.pad * 2.0f - vp->Pos.x) / W);
            }
            g_geoInfo = gb;
            std::snprintf(gb, sizeof gb, " ph=%.4f", g.h / H); // [sa] the panel's height (phone layout: it stays on the screen)
            g_geoInfo += gb;
        }
        ImDrawList *dl = ImGui::GetForegroundDrawList();
        ImFont *font = ImGui::GetFont();
        const float fs = g.fs, sm = g.small, rowH = g.rowH, pad = g.pad, w = g.w, x0 = g.x0, y0 = g.y0;
        const theme::Palette &P = theme::palette();
        const theme::Metrics &M = theme::metrics();
        const ImU32 amber = P.accent, text = P.text, dim = P.dim;
        // text centred on a line at cy (the font's own ascent: Inter and the fallback alike)
        auto top = [&](float cy, float size) { return cy - (font->GetFontBaked(size)->Ascent - size * 0.36f); };

        theme::panel(dl, x0, y0, x0 + w, y0 + g.h, g.headH, 0.94f);
        if (topSearch()) // [shared] search stays above every page's rows
            search::drawSearchBar(searchPanel(g, pages));
        // the back / close buttons (a finger has no Backspace or Esc), the title between them
        touchmenu::Rect backR, closeR;
        touchmenu::headerButtons(x0, y0, x0 + w, g.headH - 3.0f, g_level >= 0, amber, backR, closeR);
        const float hx = backR.empty() ? x0 + pad : backR.x1 + fs * 0.45f, hr = touchmenu::headerTextRight(closeR) - fs * 0.35f;
        const float titleCy = y0 + g.headH * 0.36f, crumbCy = y0 + g.headH * 0.72f; // the two header lines
        theme::bold(dl, M.title, hx, top(titleCy, M.title), amber, TR_NOOP("SETTINGS"));
        if (ui::prompts::device() == ui::prompts::Device::Keyboard) // [sa] a key name only where there are keys
        {
            std::string keyLabel = platform::keyName(settings::value("controls.menu_key"));
            const ImVec2 ks = font->CalcTextSizeA(sm, 1e9f, 0.0f, keyLabel.c_str());
            dl->AddText(font, sm, ImVec2(hr - ks.x, top(titleCy, sm)), P.faint, keyLabel.c_str());
        }
        std::string crumb = gametext::tr("Pages");
        if (g_level >= 0)
            crumb += "  \xE2\x80\xBA  " + gametext::tr(pages[static_cast<size_t>(g_level)]); // U+203A
        {
            // [sa] the page's live note (settings::setPageNote), right of the breadcrumb
            const std::string note = g_level >= 0 ? menuPageNote(pages[static_cast<size_t>(g_level)]) : std::string();
            // both on one line: the size steps down to 80 %, then the "Pages" lead is dropped
            auto wd = [&](const std::string &t, float z) { return t.empty() ? 0.0f : font->CalcTextSizeA(z, 1e9f, 0.0f, gametext::tr(t).c_str()).x; };
            const float gap = fs * 0.8f, avail = hr - hx;
            float csz = theme::snap(sm);
            const float cmin = theme::snap(sm * 0.8f);
            auto need = [&](float z) { return wd(crumb, z) + (note.empty() ? 0.0f : gap + wd(note, z)); };
            while (csz > cmin && need(csz) > avail)
                csz = theme::snap(csz - std::max(M.px, sm * 0.04f));
            if (need(csz) > avail && g_level >= 0)
                crumb = pages[static_cast<size_t>(g_level)];
            const float nw = note.empty() ? 0.0f : std::min(wd(note, csz), std::max(avail * 0.5f, avail - wd(crumb, csz) - gap));
            const float crumbEnd = note.empty() ? hr : hr - nw - gap;
            theme::text(dl, csz, hx, top(crumbCy, csz), crumbEnd, text, crumb);
            if (!note.empty())
                theme::text(dl, csz, hr - nw, top(crumbCy, csz), hr, P.accentHi, note, 1.0f);
        }

        const float rx0 = x0 + pad * 0.35f, rx1 = x0 + w - pad * 0.6f; // a row's box (the scrollbar right of it)
        dl->PushClipRect(ImVec2(x0, g.by), ImVec2(x0 + w, g.by + rowH * static_cast<float>(g.shown)), true); // rows slide under the edges
        for (int idx = vFirst; idx <= vLast && idx >= 0; ++idx)
        {
            const MRow &r = rows[static_cast<size_t>(idx)];
            const float ry = lview.itemTop(idx);
            const float cy = ry + (rowH - 2.0f) * 0.5f;
            if (r.kind == MRow::Header)
            {
                theme::section(dl, x0 + pad, rx1 - pad * 0.3f, ry, ry + rowH, r.label);
                continue;
            }
            const bool isSel = idx == sel;
            if (isSel)
                theme::selected(dl, rx0, ry, rx1, ry + rowH - 2.0f);
            else if (idx + 1 < n && idx + 1 != sel && rows[static_cast<size_t>(idx + 1)].kind != MRow::Header)
                theme::separator(dl, x0 + pad, rx1 - pad * 0.3f, ry + rowH - 1.0f);
            float right = x0 + w - pad;
            std::string label = gametext::tr(r.label);
            ImU32 labelCol = isSel ? P.textSel : text;
            const touchmenu::Kind kind = rowKind(r);
            bool locked = false, on = false;
            if (r.kind == MRow::Reset)
                labelCol = isSel ? P.textSel : dim;
            if (r.kind == MRow::Fold) // [sa] a sub-category: one sign, an arrow to the right (closed) or down (open); the ">" is a page's
            {
                labelCol = isSel ? P.textSel : (r.label == "Advanced" ? dim : amber);
                const touchmenu::RowRects fr = rowRects(r, ry, g, isSel);
                touchmenu::drawFold(x0 + pad + 2.0f, cy, r.open, labelCol, fs);
                if (!r.open) // how many rows it holds
                    theme::text(dl, fs * 0.84f, fr.labelRight, top(cy, fs * 0.84f), right, dim, rowValue(r), 1.0f);
                drawLabel(dl, x0 + pad + 2.0f + fs * 1.1f, fr.labelRight, ry, rowH, labelCol, label, fs);
                continue;
            }
            if (r.spec)
            {
                const settings::Spec &s = *r.spec;
                locked = lockedByEnv(s) || lockedBySetting(s);
                on = shownValue(s) != 0;
                if (locked)
                    labelCol = dim;
                if (restartPending(s))
                    label += " *";
            }
            if (kind == touchmenu::Kind::Key && r.spec)
            {
                const settings::Spec &s = *r.spec;
                const settings::Spec *second = s.partner.empty() ? nullptr : findSpec(s.partner);
                auto chip = [&](const settings::Spec &ks, float rx, bool slotSel) {
                    const bool cap = g_capturing == ks.key;
                    const std::string t = cap ? gametext::tr("press a key...") : valueText(ks, shownValue(ks)); // [uipolish2] the key really in use (the PS2 layout's fixed ones)
                    const float cw = fs * 6.0f, ch = std::min(rowH - 8.0f, fs * 1.6f);
                    const ImVec2 p0(rx - cw, cy - ch * 0.5f);
                    dl->AddRectFilled(p0, ImVec2(p0.x + cw, p0.y + ch), cap ? theme::withAlpha(amber, 0.28f) : P.control, fs * 0.28f);
                    dl->AddRect(p0, ImVec2(p0.x + cw, p0.y + ch), cap || (isSel && slotSel) ? amber : P.controlLine, fs * 0.28f, 0,
                                cap || (isSel && slotSel) ? 1.5f : 1.0f);
                    theme::text(dl, sm, p0.x + fs * 0.3f, top(cy, sm), p0.x + cw - fs * 0.3f, cap ? amber : (locked ? dim : text), t, 0.5f);
                };
                chip(second ? *second : s, right, g_slot == 1);
                if (second)
                {
                    chip(s, right - fs * 6.25f, g_slot == 0);
                    right -= fs * 12.5f;
                }
                else
                    right -= fs * 6.25f;
            }
            else
            {
                // arrows / switch / chevron / Go: the shared row controls (ui/menu_touch.h)
                const touchmenu::RowRects rr = rowRects(r, ry, g, isSel);
                const std::string vt = rowValue(r);
                ImU32 valueCol = text;
                if (r.spec && r.spec->readoutLevel) // [sa] a capacity row: amber near full, red when full
                    valueCol = r.spec->readoutLevel() >= 2 ? P.red : r.spec->readoutLevel() == 1 ? amber : text;
                touchmenu::drawControls(rr, kind, vt.c_str(), on, isSel, locked, amber, valueCol, fs);
                right = rr.labelRight - fs * 0.3f;
            }
            // the label, cut with an ellipsis where the controls begin
            drawLabel(dl, x0 + pad + 2.0f, std::max(x0 + pad + 20.0f, right), ry, rowH, labelCol, label, fs);
        }
        dl->PopClipRect();
        // where the list is (only when it scrolls)
        {
            float tf = 0.0f, ts = 0.0f, tt = 0.0f;
            lview.thumb(tf, ts, tt);
            theme::scrollbar(dl, x0 + w - pad * 0.25f, g.by + pad * 0.1f, g.by + g.bodyH - pad * 0.6f, tf, ts, tt, touchmenu::barWidth(pad));
        }

        // help block for the highlighted row
        const float hy = y0 + g.headH + g.searchH + g.bodyH;
        // a well of its own, slightly lighter than the list
        dl->AddRectFilled(ImVec2(x0 + pad * 0.35f, hy + pad * 0.15f), ImVec2(x0 + w - pad * 0.35f, hy + g.helpH - pad * 0.15f),
                          theme::withAlpha(P.surface, 0.9f), fs * 0.3f);
        std::string help = n && sel < n ? mrowHelp(rows[static_cast<size_t>(sel)]) : std::string();
        if (!g_refusal.empty())
            help = gametext::tr("Not changed: ") + gametext::tr(g_refusal);
        // [uipolish2] with the help panel beside (below) the menu the line keeps whole sentences and the panel the whole text
        const theme::HelpBox hb = theme::helpBoxFor(x0, y0, x0 + w, y0 + g.h);
        const helpcard::Block hl = helpLine(g, help, !g_refusal.empty(), hb.valid);
        // [sa] a cut one has "more" and the card (ui/help_card.h)
        helpcard::drawBlock(dl, hl, sm, g_refusal.empty() ? P.help : P.red);
        if (g_helpCard.open && hl.cut) // [sa] the help card over the rows: the row's name, the whole help, how to close it
            helpcard::drawCard(dl, helpCard(g, help), g_helpCard, sm, pad, fs, n && sel < n ? rows[static_cast<size_t>(sel)].label : std::string(), help);

        // footer: key hints (or the restart note) and the row counter
        const float fy = hy + g.helpH;
        bool anyRestart = false;
        for (const settings::Spec &s : settings::all())
            anyRestart = anyRestart || restartPending(s);
        // [sa] the button prompts of the device in use (ui/prompts.h): circled symbols on a pad, key caps, nothing on touch
        const std::vector<ui::prompts::Item> hintItems = ui::prompts::items(ui::prompts::settingsFooter(g_level, !g_capturing.empty(), anyRestart, searchKeyFree()));
        int index = 0, total = 0;
        for (int i = 0; i < n; ++i)
            if (selectable(rows[static_cast<size_t>(i)]))
            {
                ++total;
                if (i == sel)
                    index = total;
            }
        char cnt[32];
        std::snprintf(cnt, sizeof cnt, "%d / %d", index, total);
        const float fcy = fy + g.footH * 0.5f;
        const ImVec2 cs = font->CalcTextSizeA(sm, 1e9f, 0.0f, cnt);
        dl->AddText(font, sm, ImVec2(x0 + w - pad - cs.x, top(fcy, sm)), P.accentHi, cnt);
        // [sa] ui_audit 2026-11-29: hints too long for one line step down to 80 % (as the breadcrumb) before the last is left out
        const float hsz = menufit::fitFullOn() ? ui::prompts::fitSize(hintItems, sm, w - pad * 2.0f - cs.x - fs) : sm;
        ui::prompts::draw(dl, x0 + pad, fcy, x0 + w - pad - cs.x - fs, hsz, hintItems, !g_capturing.empty() || anyRestart ? amber : dim, 1);

        // [uipolish2] the help panel (ui.help_panel): the focused row's name in full, its long description, the value now
        // and the default; beside the menu, below it on a narrow window, nothing when there is no room
        {
            const float W = std::max(1.0f, vp->Size.x), H = std::max(1.0f, vp->Size.y);
            char hbuf[96];
            std::snprintf(hbuf, sizeof hbuf, " helpbox=%d,%.4f,%.4f,%.4f,%.4f", hb.valid ? 1 : 0, (hb.x0 - vp->Pos.x) / W, (hb.y0 - vp->Pos.y) / H,
                          (hb.x1 - vp->Pos.x) / W, (hb.y1 - vp->Pos.y) / H);
            g_geoInfo += hbuf;
            // [sa] the help block (phone layout): cut or whole, the card open, the block's place (tests tap it)
            std::snprintf(hbuf, sizeof hbuf, " helpcut=%d helpcard=%d helpwell=%.4f,%.4f,%.4f,%.4f", hl.cut ? 1 : 0, g_helpCard.open && hl.cut ? 1 : 0,
                          (hl.well.x0 - vp->Pos.x) / W, (hl.well.y0 - vp->Pos.y) / H, (hl.well.x1 - vp->Pos.x) / W, (hl.well.y1 - vp->Pos.y) / H);
            g_geoInfo += hbuf;
        }
        if (hb.valid)
        {
            std::string title, body;
            if (n && sel < n)
            {
                const MRow &r = rows[static_cast<size_t>(sel)];
                if (r.kind == MRow::Setting && r.spec)
                {
                    const settings::Spec &s = *r.spec;
                    title = gametext::trs(settings::layout::labelOf(s));
                    body = help;
                    if (s.type != settings::Type::Action && s.type != settings::Type::Key)
                        body += "\n\n" + gametext::tr("Now:") + " " + valueFull(s, shownValue(s)) + "   " + gametext::tr("Default:") + " " + valueFull(s, s.defaultValue);
                    if (s.type == settings::Type::Integer)
                        body += "   " + gametext::trf("Range: {0} to {1}", {valueText(s, s.min), valueText(s, s.max)});
                }
                else if (r.kind == MRow::Page)
                {
                    title = r.label;
                    body = help + "\n\n";
                    for (const settings::Spec &s : settings::all())
                        if (settings::layout::pageOf(s) == r.label && !s.hidden && s.type != settings::Type::Action)
                            body += gametext::trs(settings::layout::labelOf(s)) + "\n";
                }
                else
                {
                    title = r.label;
                    body = help;
                }
            }
            theme::helpPanel(dl, hb, title, body);
        }
    }
}
