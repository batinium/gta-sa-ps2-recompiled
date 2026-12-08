// [sa] See pad_nav.h.
#include "ui/pad_nav.h"

#include "platform/platform.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "util/clock.h"
#include "util/settings_rows.h"

#include "imgui.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>

namespace ui::padnav
{
    namespace
    {
        Tracker g_tracker;
        std::atomic<unsigned> g_hold{0}, g_press{0};
        unsigned g_injected = 0;

        unsigned parseActs(const std::string &args)
        {
            unsigned m = 0;
            size_t pos = 0;
            while (pos < args.size())
            {
                while (pos < args.size() && args[pos] == ' ')
                    ++pos;
                size_t e = args.find(' ', pos);
                if (e == std::string::npos)
                    e = args.size();
                const std::string w = args.substr(pos, e - pos);
                for (int a = 0; a < kActCount; ++a)
                    if (w == actWord(static_cast<Act>(a)))
                        m |= bit(static_cast<Act>(a));
                pos = e;
            }
            return m;
        }
    }

    bool navOn() { return settings::value("ui.pad_nav") != 0; }
    Tracker &tracker() { return g_tracker; }
    unsigned injected() { return g_injected; }

    Raw readPlatform()
    {
        Raw r;
        if (ps2control::hiddenMode() || !platform::gamepadConnected())
            return r; // a hidden run has no physical input: only the injected acts count
        for (int b = 0; b < platform::GAMEPAD_BUTTON_COUNT; ++b)
            if (platform::gamepadButton(static_cast<platform::GamepadButton>(b)))
                r.buttons |= 1u << b;
        r.lx = platform::gamepadAxis(platform::AXIS_LEFT_X);
        r.ly = platform::gamepadAxis(platform::AXIS_LEFT_Y);
        r.lt = platform::gamepadAxis(platform::AXIS_LEFT_TRIGGER);
        r.rt = platform::gamepadAxis(platform::AXIS_RIGHT_TRIGGER);
        return r;
    }

    void readFrame()
    {
        g_injected = g_hold.load() | g_press.exchange(0);
        const double t = sa_clock::nowSeconds();
        g_tracker.update(held(readPlatform()) | g_injected, t);
    }

    void feedImGui()
    {
        if (!navOn())
            return;
        ImGuiIO &io = ImGui::GetIO();
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
        struct Map
        {
            Act act;
            ImGuiKey key;
        };
        static const Map kMap[] = {{Up, ImGuiKey_GamepadDpadUp},     {Down, ImGuiKey_GamepadDpadDown}, {Left, ImGuiKey_GamepadDpadLeft},
                                   {Right, ImGuiKey_GamepadDpadRight}, {Accept, ImGuiKey_GamepadFaceDown}, {More, ImGuiKey_GamepadFaceUp}};
        for (const Map &m : kMap)
            io.AddKeyEvent(m.key, g_tracker.down(m.act));
    }

    void feedImGuiOff()
    {
        ImGuiIO &io = ImGui::GetIO();
        if (!(io.ConfigFlags & ImGuiConfigFlags_NavEnableGamepad))
            return;
        io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableGamepad;
        for (ImGuiKey k : {ImGuiKey_GamepadDpadUp, ImGuiKey_GamepadDpadDown, ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadFaceDown, ImGuiKey_GamepadFaceUp})
            io.AddKeyEvent(k, false);
    }

    std::string actsText(unsigned acts)
    {
        std::string out;
        for (int a = 0; a < kActCount; ++a)
            if (acts & bit(static_cast<Act>(a)))
                out += (out.empty() ? "" : ",") + std::string(actWord(static_cast<Act>(a)));
        return out.empty() ? "none" : out;
    }

    void registerSettings()
    {
        const settings::Rows pad{"Controllers", "Menus"};
        pad.toggle("ui.pad_nav", "Pad menu buttons",
                   "One set of pad buttons for every menu.",
                   1, "SA_PAD_NAV");
    }

    void install()
    {
        ps2control::addCommand("padnav", [](const std::string &args, ps2control::Reply reply) {
            std::string verb = args, rest;
            if (const size_t sp = args.find(' '); sp != std::string::npos)
                verb = args.substr(0, sp), rest = args.substr(sp + 1);
            if (verb == "press")
                g_press.fetch_or(parseActs(rest));
            else if (verb == "hold")
                g_hold = parseActs(rest);
            else if (verb == "none")
                g_hold = 0;
            else if (!verb.empty() && verb != "state")
                return reply("error usage: padnav [state | press <acts> | hold <acts> | none]");
            char b[200];
            std::snprintf(b, sizeof b, "ok enabled=%d held=%s", navOn() ? 1 : 0, actsText(g_tracker.now).c_str());
            reply(b);
        });
    }
}
