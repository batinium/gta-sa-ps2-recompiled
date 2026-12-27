// See touch_command.h.
#include "core/input/touch_command.h"

#include "platform/platform.h"
#include "platform/touch/touch.h"
#include "platform/touch/touch_layout.h"
#include "platform/touch/touch_slots.h"
#include "runtime/ps2_control.h"

#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <string>

namespace core::touchcmd
{
    namespace
    {
        // "@CROSS", "@CROSS+10,-5" (UI coordinates), "@top:settings" or "0.25 0.8" (fractions of the window) -> fractions
        bool fingerPlace(std::istringstream &in, float &fx, float &fy)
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

        bool changeExtra(bool remap, const std::string &from, const std::string &to)
        {
            touch::Settings s = touch::settings();
            const uint32_t offered = touch::offeredExtras();
            if (remap)
            {
                if (!(offered & touch::extraBit(touch::Extra::Remap)))
                    return false;
                touch::json::Value one = touch::json::Value::makeObject();
                one.set(from, touch::json::Value::makeString(to));
                const uint64_t change = touch::readRemap(one);
                for (int i : touch::kRemapButtons)
                    if (from != "off" && touch::remapped(change, i) != i)
                        s.remap = touch::withRemap(s.remap, i, touch::remapped(change, i));
                if (from == "off")
                    s.remap = touch::kRemapNone;
                touch::setSettings(s);
                return true;
            }
            for (int e = 0; e < static_cast<int>(touch::Extra::Count); ++e)
                if (from == touch::extraId(static_cast<touch::Extra>(e)) && (offered >> e & 1u))
                {
                    s.extras = (s.extras & ~(1u << e)) | (to != "off" ? 1u << e : 0u);
                    touch::setSettings(s);
                    return true;
                }
            return false;
        }
    }

    void install()
    {
        // touch                              state: mode, shown, context, the pad it sends, layout size
        // touch on|off|auto                  the mode for this run (not saved)
        // touch down|move|up|cancel <finger> <target>   a synthetic touch through SDL (SDL_EVENT_FINGER_*)
        //     target: "@CROSS", "@STICK+60,0" (UI coordinates from the control's middle), "@top:settings", or "fx fy" (0..1)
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
        // touch select <CONTROL> | whole on|off | size <pct> | fade <pct> (opacity) | snap on|off | reset | onoff | undo   the editor's selection
        // touch page contexts|more|layouts|off   the editor's sheet
        // touch extra <id> on|off            one of the extras of the game's layout (touch_layout.h Extra)
        // touch remap <BUTTON> <BUTTON> | off   what an on-screen button presses, where the game's layout offers it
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
                if (!(in >> finger) || !fingerPlace(in, fx, fy))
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
            if (verb == "extra" || verb == "remap")
            {
                std::string from, to;
                in >> from >> to;
                if (!changeExtra(verb == "remap", from, to))
                    return reply("error not offered by this game's layout, or unknown");
                return reply("ok " + touch::state());
            }
            if (verb == "fade" || verb == "select" || verb == "whole" || verb == "size" || verb == "snap" || verb == "reset" || verb == "onoff" || verb == "undo" || verb == "page")
            {
                std::string v;
                in >> v;
                if (!touch::editorCommand(verb, v))
                    return reply("error not editing, or an unknown control");
                return reply("ok " + touch::state());
            }
            reply("error usage: touch [on|off|auto|down|move|up|cancel|edit|context|hand|scale|opacity|look|style|layout|screen|viewport|fold|select|whole|size|snap|reset|onoff|undo|page]");
        });
    }
}
