// [sa] See sa_touch.h.
#include "game/sa_touch.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "game/sa_debugcap.h"
#include "game/sa_diag.h"
#include "game/sa_keymap_view.h"
#include "game/sa_controls.h"
#include "game/sa_modmgr.h"
#include "game/sa_trainer.h"
#include "platform/platform.h"
#include "platform/touch/touch.h"
#include "render/presenter.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "util/settings_rows.h"
#include "ui/overlay_exit.h"
#include "ui/settings_menu.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <sstream>
#include <string>

namespace gtasa::touchui
{
    namespace
    {
        // The page's rows mirror the controls' own settings (the player's touch_controls.json, shared with the layout
        // editor and Android's launcher): applyAll's start-up call is not theirs to take, only the menu's changes.
        bool g_live = false;

        void change(void (*edit)(touch::Settings &, int), int v)
        {
            if (!g_live)
                return;
            touch::Settings s = touch::settings();
            edit(s, v);
            touch::setSettings(s);
        }

        // a row that shows and edits one field of the controls' settings: `read` gives the field, `edit` sets it (change())
        void addBound(settings::Spec s, std::function<int()> read, void (*edit)(touch::Settings &, int))
        {
            s.read = std::move(read);
            s.onChange = [edit](int v) { change(edit, v); };
            settings::add(std::move(s));
        }

        // "@CROSS", "@CROSS+10,-5" (UI coordinates), "@top:pause" or "0.25 0.8" (fractions of the window) -> fractions
        bool target(std::istringstream &in, float &fx, float &fy)
        {
            std::string a;
            if (!(in >> a))
                return false;
            float w = 0.0f, h = 0.0f;
            touch::screenSize(w, h);
            if (a[0] == '@')
            {
                if (w <= 0.0f || h <= 0.0f)
                    return false;
                std::string id = a.substr(1);
                float dx = 0.0f, dy = 0.0f;
                if (const size_t plus = id.find_first_of("+-", 1); plus != std::string::npos && id.find(',') != std::string::npos)
                {
                    std::sscanf(id.c_str() + plus, "%f,%f", &dx, &dy);
                    id = id.substr(0, plus);
                }
                float x = 0.0f, y = 0.0f;
                const bool ok = id == "debug" ? touch::debugButtonCenter(x, y)
                                : id.rfind("top:", 0) == 0 ? touch::topButtonCenter(id.substr(4), x, y) : touch::controlCenter(id, x, y);
                if (!ok)
                    return false;
                fx = (x + dx) / w;
                fy = (y + dy) / h;
                return true;
            }
            fx = std::strtof(a.c_str(), nullptr);
            return static_cast<bool>(in >> fy);
        }
    }

    void registerSettings()
    {
        const std::string page = "Touch controls";
        const settings::Rows controls{page, "On-screen controls"}, cameraDrag{page, "Camera drag"}, menus{page, "Menus"},
            layout{page, "Layout"};
        settings::Spec s = controls.spec("touch.mode", "On-screen controls",
                                         "On-screen controls. Auto shows them on phones and touch screens.",
                                         settings::Type::Choice);
        s.choices = {{"Auto", 0}, {"Always on", 1}, {"Off", 2}};
        addBound(s, [] { return static_cast<int>(touch::settings().mode); },
                 [](touch::Settings &t, int x) { t.mode = static_cast<touch::Mode>(x); });

        s = controls.spec("touch.hand", "Layout",
                          "Right-handed: the stick on the left, the buttons on the right. Left-handed: mirrored.",
                          settings::Type::Choice);
        s.choices = {{"Right-handed", 0}, {"Left-handed", 1}};
        addBound(s, [] { return touch::settings().leftHanded ? 1 : 0; },
                 [](touch::Settings &t, int x) { t.leftHanded = x != 0; });

        s = controls.spec("touch.scale", "Size",
                          "The buttons' size (100 % is the same size under the thumb on every screen).",
                          settings::Type::Integer, 100);
        s.min = 70;
        s.max = 140;
        s.format = "%d %%";
        addBound(s, [] { return touch::settings().scale; }, [](touch::Settings &t, int x) { t.scale = x; });

        s = controls.spec("touch.opacity", "Opacity", "How solid the buttons are drawn.", settings::Type::Integer, 65);
        s.min = 30;
        s.max = 100;
        s.format = "%d %%";
        addBound(s, [] { return touch::settings().opacity; }, [](touch::Settings &t, int x) { t.opacity = x; });

        s = controls.spec("touch.haptics", "Vibrate on press",
                          "A short vibration when a button is pressed (phones and tablets that can).",
                          settings::Type::Toggle, 1);
        addBound(s, [] { return touch::settings().haptics ? 1 : 0; },
                 [](touch::Settings &t, int x) { t.haptics = x != 0; });

        s = controls.spec("touch.look", "Drag to look around",
                          "Drag an empty part of the screen to turn the camera.",
                          settings::Type::Toggle, 1);
        addBound(s, [] { return touch::settings().look ? 1 : 0; }, [](touch::Settings &t, int x) { t.look = x != 0; });

        s = cameraDrag.spec("touch.look_sens", "Camera sensitivity",
                            "How far the camera turns when you drag.",
                            settings::Type::Integer, 8);
        s.min = 1;
        s.max = 20;
        s.format = "%d";
        addBound(s, [] { return touch::settings().lookSens; }, [](touch::Settings &t, int x) { t.lookSens = x; });

        s = cameraDrag.spec("touch.look_smooth", "Camera smoothing",
                            "Smooths camera drags. Off follows your finger at once.",
                            settings::Type::Integer, 0);
        s.min = 0;
        s.max = 10;
        s.format = "%d";
        addBound(s, [] { return touch::settings().lookSmooth; }, [](touch::Settings &t, int x) { t.lookSmooth = x; });

        s = cameraDrag.spec("touch.look_invert", "Invert up / down", "On: a drag up looks down.",
                            settings::Type::Toggle, 0);
        addBound(s, [] { return touch::settings().lookInvert ? 1 : 0; },
                 [](touch::Settings &t, int x) { t.lookInvert = x != 0; });

        s = cameraDrag.spec("touch.look_fling", "Fling",
                            "On: a quick flick keeps the camera turning for a moment after the finger lifts (a touch "
                            "stops it).",
                            settings::Type::Toggle, 0);
        addBound(s, [] { return touch::settings().lookFling ? 1 : 0; },
                 [](touch::Settings &t, int x) { t.lookFling = x != 0; });

        s = controls.spec("touch.stick_float", "Floating stick",
                          "The stick moves to where your thumb lands.",
                          settings::Type::Toggle, 0);
        addBound(s, [] { return touch::settings().stickFloat ? 1 : 0; },
                 [](touch::Settings &t, int x) { t.stickFloat = x != 0; });

        // [sa] TOUCHCAM: a plain sa.ini setting (the camera is the game's, not the controls' layout); read by sa_controls.cpp
        s = cameraDrag.spec("touch.cam_follow", "Camera follows the player",
                            "The camera swings behind you while walking, as on the PS2.",
                            settings::Type::Toggle, 0, "SA_TOUCH_CAM_FOLLOW");
        settings::add(s);

        s = controls.spec("touch.style", "Style",
                          "The look of the touch buttons.",
                          settings::Type::Choice, 0);
        s.choices = {{"Neon", 0}, {"Minimal", 1}, {"Outline", 2}}; // [sa] TOUCHNEON: 0 was "Classic"
        addBound(s, [] { return touch::settings().style; }, [](touch::Settings &t, int x) { t.style = x; });

        menus.choice("touch.menus", "Touch-friendly menus",
                     "Bigger rows and buttons in menus. Auto turns it on for touch screens.",
                     {{"Auto", 0}, {"Always", 1}, {"Off", 2}}, 0);

        s = layout.spec("touch.edit", "Edit layout",
                        "Move, resize and hide the touch buttons. Changes are saved at once.",
                        settings::Type::Action);
        s.button = "Edit";
        s.onChange = [](int) {
            ui::closeSettingsMenu();
            touch::setEditing(true);
        };
        settings::add(s);

        s = layout.spec("touch.reset", "Reset layout",
                        "Every button back to its place and size on this screen shape, size and opacity to their "
                        "defaults.",
                        settings::Type::Action);
        s.button = "Reset";
        s.confirm = true;
        s.onChange = [](int) { touch::resetLayout(); };
        settings::add(s);

        s = layout.spec("touch.layout", "Load layout",
                        "Pick a ready layout or one you saved.",
                        settings::Type::Choice);
        for (int i = 0; i < touch::layoutCount(); ++i)
            s.choices.push_back({touch::layoutName(i), i});
        s.defaultValue = 0;
        s.read = [] { return std::max(0, touch::currentLayout()); };
        s.onChange = [](int v) {
            if (g_live && v != touch::currentLayout())
                touch::loadLayout(v);
        };
        settings::add(s);
    }

    void start(const std::filesystem::path &dataDir, bool keep)
    {
        const std::u8string u = dataDir.u8string(); // UTF-8 on every platform
        touch::setDataDir(std::string(u.begin(), u.end()));
        if (keep)
            touch::keepFile();
        if (const std::string err = touch::layoutError(); !err.empty())
            std::fprintf(stderr, "[touch] %s\n", err.c_str());
    }

    // [exit] Once, on a device whose primary input is touch: where the settings and the layout editor are. Kept in sa.ini's state
    // (never in a test run unless SA_TOUCH_HINT=1 asks).
    static void firstRunHint()
    {
        static int frames = 0;
        static bool done = false;
        const bool forced = sa_env::is1("SA_TOUCH_HINT"); // a test, or a desktop player who wants to see it
        if (done || (!touch::touchPrimary() && !forced))
            return;
        if (ps2control::hiddenMode() && !forced)
        {
            done = true;
            return;
        }
        if (!forced && !settings::state("touch.hint_seen").empty())
        {
            done = true;
            return;
        }
        const controls::Context c = controls::context();
        if (c == controls::Context::Menu || ps2control::gameInputBlocked() || touch::editing())
            return;
        if (++frames < 600) // about ten seconds of play first
            return;
        done = true;
        trainer::notify("Tap the gear at the top for settings. Edit layout moves the buttons.");
        std::fprintf(stderr, "[touch] first-run hint shown\n");
        if (!forced)
            settings::setState({{"touch.hint_seen", "1"}});
    }

    void frame()
    {
        if (!g_live)
        {
            g_live = true;      // applyAll is behind us: the menu's changes are the player's
            settings::refresh(); // the page shows the controls' own values
        }
        using controls::Context;
        // [exit] the layout editor leaves with Escape, B / Circle or Start as well as its Done button (no function keys on a tablet)
        if (touch::editing() && ui::overlay::keys().any())
        {
            touch::setEditing(false);
            ui::overlay::closed();
        }
        firstRunHint();
        controls::setTouchDragLook(touch::settings().look); // [sa] TOUCHCAM: the pad poll reads it there
        touch::GameState g;
        g.game = true;
        switch (controls::context())
        {
        case Context::Car: g.context = touch::GameContext::Car; break;
        case Context::Bike: g.context = touch::GameContext::Bike; break;
        case Context::Boat: g.context = touch::GameContext::Boat; break;
        case Context::Aircraft: g.context = touch::GameContext::Aircraft; break;
        case Context::Menu: g.context = touch::GameContext::Menu; break;
        default: g.context = touch::GameContext::OnFoot; break;
        }
        g.settingsMenu = ui::settingsMenuOpen();
        // the trainer, Mod Bay or CLEO list: their rows take the fingers (no stick / camera drag under them), the menu buttons show
        g.trainer = trainer::panelOpen() || modmgr::isOpen() || diag::pageOpen() || keymap::view::pageIsOpen(); // [exit] the report page too: its X is a tap
        g.inputBlocked = ps2control::gameInputBlocked() || debugcap::popupOpen(); // [sa] the Debug capture window takes the fingers
        g.pictureAspect = present::displayAspect(true);
        // the mouse look's radians per count (sa_controls: 0.0005 x Mouse sensitivity): the drag turns by its own setting
        g.lookRadPerCount = 0.0005f * static_cast<float>(std::clamp(settings::value("controls.mouse_sens"), 1, 20));
        touch::setGameState(g);
    }

    void install(PS2Runtime &)
    {
        ui::overlay::declare({"touch_editor", [] { return touch::editing(); }, [] { touch::setEditing(true); }, [] { touch::setEditing(false); }, nullptr});
        // touch                              state: mode, shown, context, the pad it sends, layout size
        // touch on|off|auto                  the mode for this run (not saved)
        // touch down|move|up|cancel <finger> <target>   a synthetic touch through SDL (SDL_EVENT_FINGER_*)
        //     target: "@CROSS", "@STICK+60,0" (UI coordinates from the control's middle), "@top:pause", or "fx fy" (0..1)
        // touch edit on|off                  the layout editor
        // touch context <id>                 the context the editor shows (on_foot, car, aircraft, menu...)
        // touch hand left|right, touch scale <70..140>, touch opacity <30..100>   (saved unless a test run)
        // touch look on|off|<1..20>          drag to look around, its speed
        // touch look smooth <0..10> | invert on|off | fling on|off
        // touch style neon|minimal|outline (classic = neon)
        // touch layout <0..6> [save]         load (or save into Custom 1-3 = 4..6) a named layout
        // touch screen <w> <h> [ppi]         a hidden run's window resized (UI coordinates), the screen's density (tests)
        // touch viewport <w> <h>            the window resized live, hidden or not, as a phone turned (SA_TEST_VIEWPORT_SCRIPT="390x844@5;844x390@10": on a timetable)
        // touch fold off|v|h [angle]         a fold to keep clear, as a foldable's hinge reports it (tests)
        // touch select <CONTROL> | whole on|off | size <pct> | snap on|off | reset   the editor's selection
        ps2control::addCommand("touch", [](const std::string &args, ps2control::Reply reply) {
            std::istringstream in(args);
            std::string verb;
            in >> verb;
            if (verb.empty())
                return reply("ok " + touch::state());
            if (verb == "on" || verb == "off" || verb == "auto")
            {
                touch::setModeOverride(verb == "on" ? 1 : verb == "off" ? 2 : 0);
                return reply("ok " + touch::state());
            }
            if (verb == "down" || verb == "move" || verb == "up" || verb == "cancel")
            {
                unsigned long long finger = 0;
                float fx = 0.0f, fy = 0.0f;
                if (!(in >> finger) || !target(in, fx, fy))
                    return reply("error usage: touch " + verb + " <finger> <@CONTROL[+dx,dy] | @top:<id> | fx fy>");
                const int phase = verb == "down" ? 0 : verb == "move" ? 1 : verb == "up" ? 2 : 3;
                platform::injectTouch(phase, finger, fx, fy);
                char buf[96];
                std::snprintf(buf, sizeof buf, "ok %s %llu %.4f %.4f", verb.c_str(), finger, fx, fy);
                return reply(buf);
            }
            if (verb == "edit")
            {
                std::string v;
                in >> v;
                touch::setEditing(v != "off");
                return reply("ok " + touch::state());
            }
            if (verb == "context")
            {
                std::string id;
                in >> id;
                return reply(touch::setEditorContext(id) ? "ok" : "error unknown context");
            }
            if (verb == "look") // touch look on|off|<speed 1..20>|smooth n|invert on|off|fling on|off
            {
                std::string v, w;
                in >> v;
                touch::Settings s = touch::settings();
                if (v == "on" || v == "off")
                    s.look = v == "on";
                else if (v == "smooth" && in >> w)
                    s.lookSmooth = std::atoi(w.c_str());
                else if (v == "invert" && in >> w)
                    s.lookInvert = w == "on";
                else if (v == "fling" && in >> w)
                    s.lookFling = w == "on";
                else
                    s.lookSens = std::atoi(v.c_str());
                touch::setSettings(s);
                return reply("ok " + touch::state());
            }
            if (verb == "hand" || verb == "scale" || verb == "opacity")
            {
                std::string v;
                in >> v;
                touch::Settings s = touch::settings();
                if (verb == "hand")
                    s.leftHanded = v == "left";
                else if (verb == "scale")
                    s.scale = std::atoi(v.c_str());
                else
                    s.opacity = std::atoi(v.c_str());
                touch::setSettings(s);
                return reply("ok " + touch::state());
            }
            if (verb == "style")
            {
                std::string v;
                in >> v;
                touch::Settings s = touch::settings();
                s.style = v == "minimal" ? 1 : v == "outline" ? 2 : 0;
                touch::setSettings(s);
                return reply("ok " + touch::state());
            }
            if (verb == "layout")
            {
                int i = -1;
                std::string op;
                in >> i >> op;
                const bool ok = op == "save" ? touch::saveLayout(i) : touch::loadLayout(i);
                return reply(ok ? "ok " + touch::state() : "error no such layout (or an empty Custom slot)");
            }
            if (verb == "screen")
            {
                int w = 0, h = 0;
                float ppi = 0.0f;
                in >> w >> h;
                if (in >> ppi)
                    touch::setPpiOverride(ppi);
                if (!platform::windowHidden() || w < 64 || h < 64)
                    return reply("error usage: touch screen <w> <h> [ppi] (a hidden run only)");
                platform::setWindowShown(false, 0, 0, w, h, false);
                return reply("ok resized");
            }
            if (verb == "viewport") // touch viewport <w> <h>: the window resized live (hidden or not), as a phone turned
            {
                int w = 0, h = 0;
                in >> w >> h;
                if (w < 64 || h < 64)
                    return reply("error usage: touch viewport <w> <h>");
                platform::requestWindowSize(w, h);
                return reply("ok viewport requested");
            }
            if (verb == "fold")
            {
                std::string v;
                float angle = 180.0f;
                in >> v >> angle;
                touch::setFoldOverride(v == "v" ? 1 : v == "h" ? 2 : v == "off" ? 0 : -1, angle);
                return reply("ok " + touch::state());
            }
            if (verb == "select" || verb == "whole" || verb == "size" || verb == "snap" || verb == "reset")
            {
                std::string v;
                in >> v;
                if (!touch::editorCommand(verb, v))
                    return reply("error not editing, or an unknown control");
                return reply("ok " + touch::state());
            }
            reply("error usage: touch [on|off|auto|down|move|up|cancel|edit|context|hand|scale|opacity|look|style|layout|screen|viewport|fold|select|whole|size|snap|reset]");
        });
    }
}
