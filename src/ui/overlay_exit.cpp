// See overlay_exit.h.
#include "ui/overlay_exit.h"
#include "ui/pad_nav.h"
#include "ui/menu_touch.h"

#include "platform/platform.h"
#include "runtime/ps2_control.h"

#include "imgui.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <mutex>

namespace ui::overlay
{
    namespace
    {
        Keys g_keys;
        bool g_prevBack = false, g_prevStart = false;
        ButtonEdge g_backspace;
        std::mutex g_mutex;
        bool g_injBack = false, g_injStart = false, g_injEsc = false; // from the control channel, taken at the next frame
        bool g_hold = false;
        bool g_touchOwned = false; // setTouchOwned
        std::chrono::steady_clock::time_point g_holdSince;
        std::vector<Info> g_all;

        bool anyHeld()
        {
            for (int k = 1; k < platform::KEY_COUNT; ++k)
                if (platform::keyDown(k))
                    return true;
            if (platform::gamepadConnected())
                for (int b = 0; b < platform::GAMEPAD_BUTTON_COUNT; ++b)
                    if (platform::gamepadButton(static_cast<platform::GamepadButton>(b)))
                        return true;
            return platform::mouseDown(platform::MOUSE_LEFT) || platform::mouseDown(platform::MOUSE_RIGHT);
        }
    }

    void frame()
    {
        const bool hidden = ps2control::hiddenMode(); // a hidden run has no physical input: only the injected presses count
        padnav::readFrame(!g_touchOwned); // [sa] the pad as the shared menu acts (ui/pad_nav.h): every screen reads this tracker
        const bool backNow = padnav::tracker().down(padnav::Back);
        const bool startNow = padnav::tracker().down(padnav::Close);
        Keys k;
        k.back = backNow && !g_prevBack;
        k.start = startNow && !g_prevStart;
        k.esc = !hidden && (platform::keyPressed(platform::KEY_ESCAPE));
        k.esc = k.esc || ps2control::keyPressed(platform::KEY_ESCAPE);
        k.backspace = g_backspace.read((!hidden && platform::keyDown(platform::KEY_BACKSPACE)) || ps2control::keyDown(platform::KEY_BACKSPACE));
        g_prevBack = backNow;
        g_prevStart = startNow;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            k.back = k.back || g_injBack;
            k.start = k.start || g_injStart;
            k.esc = k.esc || g_injEsc;
            g_injBack = g_injStart = g_injEsc = false;
        }
        g_keys = k;
        if (g_hold && !hidden && (!anyHeld() || std::chrono::steady_clock::now() - g_holdSince > std::chrono::seconds(2)))
            g_hold = false; // let go, or a button that stays down is not the game's to wait for
        if (g_hold && hidden)
            g_hold = false;
    }

    const Keys &keys() { return g_keys; }
    void swallow() { g_keys = Keys(); }
    void setTouchOwned(bool on) { g_touchOwned = on; }
    bool touchOwned() { return g_touchOwned; }
    void closed()
    {
        swallow(); // the press was this overlay's: what lies under it is drawn again at once and must not take it too
        if (g_touchOwned) // [sa] the game had its input all along
            return;
        g_hold = true;
        g_holdSince = std::chrono::steady_clock::now();
    }
    bool holdsInput() { return g_hold; }

    void declare(Info info)
    {
        for (Info &i : g_all)
            if (i.id == info.id)
            {
                i = std::move(info);
                return;
            }
        g_all.push_back(std::move(info));
    }
    const std::vector<Info> &all() { return g_all; }

    void install()
    {
        ps2control::addCommand("overlay", [](const std::string &args, ps2control::Reply reply) {
            std::string verb = args, rest;
            if (const size_t sp = args.find(' '); sp != std::string::npos)
                verb = args.substr(0, sp), rest = args.substr(sp + 1);
            if (verb == "list")
            {
                std::string out = "ok";
                for (const Info &i : g_all)
                    out += " " + i.id + "=" + (i.isOpen && i.isOpen() ? "1" : "0");
                return reply(out);
            }
            if (verb == "state")
            {
                std::string out = "ok open=";
                bool any = false;
                for (const Info &i : g_all)
                    if (i.isOpen && i.isOpen())
                        out += (any ? "," : "") + i.id, any = true;
                if (!any)
                    out += "none";
                float fx = 0.0f, fy = 0.0f;
                char buf[64] = "";
                if (touchmenu::lastCloseButton(fx, fy))
                    std::snprintf(buf, sizeof buf, " xclose=%.4f,%.4f", fx, fy);
                return reply(out + buf);
            }
            if (verb == "press")
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                if (rest == "b")
                    g_injBack = true;
                else if (rest == "start")
                    g_injStart = true;
                else if (rest == "esc")
                    g_injEsc = true;
                else
                    return reply("error usage: overlay press b|start|esc");
                return reply("ok");
            }
            if (verb == "open" || verb == "close")
            {
                for (const Info &i : g_all)
                    if (i.id == rest)
                    {
                        if (verb == "open" && i.open)
                            i.open();
                        else if (verb == "close" && i.close)
                            i.close();
                        return reply("ok");
                    }
                return reply("error unknown overlay");
            }
            reply("error usage: overlay list|state|open <id>|close <id>|press b|start|esc");
        });
    }
}
