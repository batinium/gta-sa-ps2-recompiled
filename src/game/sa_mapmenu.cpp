// [sa] The pause menu's map screen with the mouse, keyboard, gamepad and touch. See sa_mapmenu.h.
#include "game/sa_ramview.h"
#include "game/sa_mapmenu.h"
#include "game/sa_addr.h" // the map screen's guest addresses
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "core/input/picture_mouse.h"
#include "game/sa_controls.h"
#include "platform/platform.h"
#include "render/presenter.h"
#include "runtime/ps2_control.h"
#include "runtime/ps2_memory.h" // PS2_RAM_SIZE / PS2_RAM_MASK

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace gtasa::mapmenu
{
    namespace
    {
        // the map screen's state in guest RAM (SLUS_209.46 v1.03): kMapActive (u32, 1 while the zoomed map after Cross on the
        // Map page is up), kMapZoom, kMapOriginX / Y, kMapCursorX / Y (+-3000, y up), kTargetBlip (src/game/sa_addr.h)
        using namespace ::gtasa::addr::byfile::mapmenu;
        // CRadar::ms_RadarTrace: 175 blips of 0x28 bytes, position at +8, sprite u8 at +0x24 (41 = waypoint), flags u8 at +0x25
        using ::gtasa::addr::kRadarTrace;
        constexpr uint32_t kTraceSize = 0x28u, kTraceCount = 175u;
        using ::gtasa::addr::kMenuActive;
        constexpr uint16_t PAD_R1 = 0x0800u, PAD_R2 = 0x0200u, PAD_L2 = 0x0100u, PAD_CIRCLE = 0x2000u, PAD_CROSS = 0x4000u;
        constexpr uint16_t PAD_START = 0x0008u, PAD_TRIANGLE = 0x1000u;
        using ::gtasa::addr::kMenuPage;
        constexpr uint8_t kMapPage = 5u;
        constexpr uint32_t kRamSize = PS2_RAM_SIZE; // [sa] was a fixed 32 MB
        // a world unit on the screen: x_picture = origin + world * zoom / 3000 (fitted on hidden runs, within 3 px)
        constexpr float kWorldPerZoom = 3000.0f;
        // picture pixels between the pointer and the crosshair after a click (measured over 3 zooms x 5 spots: none; the view
        // re-centres a little toward the crosshair afterwards, which moves the crosshair on the screen, not on the map)
        constexpr float kOffX = 0.0f, kOffY = 0.0f;

        const bool g_off = sa_env::off("SA_MAPMENU");
        // [sa] The crosshair follows the pointer while dragging. Set this to 1 to pan the map under a moving crosshair instead.
        const bool g_dragPan = sa_env::is1("SA_MAPMENU_DRAG_PAN");
        // [sa] one wheel notch steps the zoom by this share of its range (500 .. 1100, kMapZoom), written at once: it held L2 for
        // 5 polls before, which the game's zoom ramp turned into 0-14 of 600 (SA_MAPMENU_WHEEL_STEP=0: that old hold; percent, 1..50)
        constexpr float kZoomMin = 500.0f, kZoomMax = 1100.0f;
        const int g_wheelStepPct = sa_env::intClamped("SA_MAPMENU_WHEEL_STEP", 10, 0, 50);

        float rdf(const uint8_t *ram, uint32_t a)
        {
            float v;
            std::memcpy(&v, ram + a, 4);
            return v;
        }
        uint32_t rdu(const uint8_t *ram, uint32_t a)
        {
            uint32_t v;
            std::memcpy(&v, ram + a, 4);
            return v;
        }
        void wrf(uint8_t *ram, uint32_t a, float v) { std::memcpy(ram + a, &v, 4); }

        using core::picturemouse::Pointer; // the mouse in the game's 640 x 448 picture
        // hidden runs: `mapmouse X Y B` (-1: the real mouse)
        std::atomic<int> g_injOn{0}, g_injX{0}, g_injY{0}, g_injButtons{0};

        // the map key: open the menu, then its zoomed map (Cross on the Map page); close it with Start
        struct Hotkey
        {
            enum Step { Idle, Opening, Closing } step = Idle;
            int polls = 0;
            bool held = false, opened = false; // the menu on screen is one this key opened
        } g_key;

        gtasa::RamPtr g_ram; // game/sa_ramview.h // the guest RAM, as the last apply() saw it (the test command `mapcursor`)

        struct State
        {
            int wheelHold = 0, wheelDir = 0; // polls left holding L2 (+1) / R2 (-1) after a wheel notch
            bool wheelPrev[2] = {false, false};
            bool down = false, moved = false; // left button down on the map / it travelled
            float downX = 0, downY = 0, startCx = 0, startCy = 0;
            bool prevLeft = false, prevMiddle = false;
            int middleHold = 0;
            int circleWait = 0, circlePulses = 0, circlePhase = 0; // queued Circle presses for a click
            uint32_t polls = 0, clicks = 0, drags = 0;
            float lastWorldX = 0, lastWorldY = 0;
        } g_s;

        bool markerSet(const uint8_t *ram) { return rdu(ram, kTargetBlip) != 0u; }
    }

    Pointer pointer()
    {
        Pointer p;
        if (g_injOn.load(std::memory_order_relaxed))
        {
            p.valid = true;
            p.x = static_cast<float>(g_injX.load(std::memory_order_relaxed));
            p.y = static_cast<float>(g_injY.load(std::memory_order_relaxed));
            p.buttons = g_injButtons.load(std::memory_order_relaxed);
            return p;
        }
        // the 4:3 picture of a menu inside the game's frame, as the presenter places it
        return core::picturemouse::mouseInPicture(present::displayAspect(false), present::displayAspect(true));
    }

    bool waypoint(const uint8_t *ram, float &x, float &y)
    {
        if (!ram)
            return false;
        for (uint32_t i = 0; i < kTraceCount; ++i)
        {
            const uint32_t t = kRadarTrace + i * kTraceSize;
            if ((ram[t + 0x25] & 0x02u) && ram[t + 0x24] == 41u)
            {
                x = rdf(ram, t + 8);
                y = rdf(ram, t + 12);
                return std::isfinite(x) && std::isfinite(y) && std::fabs(x) < 4000.0f && std::fabs(y) < 4000.0f;
            }
        }
        return false;
    }

    void hotkey(const uint8_t *ram, uint16_t &btns, bool held, bool canOpen)
    {
        Hotkey &k = g_key;
        const bool edge = held && !k.held;
        k.held = held;
        if (g_off || !ram)
            return;
        const bool menu = ram[kMenuActive] != 0, map = menu && rdu(ram, kMapActive) != 0u;
        if (k.step == Hotkey::Idle)
        {
            if (!menu)
                k.opened = false;
            if (edge && (menu ? map || k.opened : canOpen))
            {
                k.step = menu ? Hotkey::Closing : Hotkey::Opening;
                k.polls = 0;
            }
        }
        if (k.step == Hotkey::Idle)
            return;
        auto press = [&](uint16_t mask) { btns = static_cast<uint16_t>(btns & ~mask); };
        const int t = k.polls++;
        if (k.step == Hotkey::Opening)
        {
            if (!menu)
            {
                if (t < 3)
                    press(PAD_START);
                else if (t > 90) // the game would not pause
                    k.step = Hotkey::Idle;
                return;
            }
            k.opened = true;
            if ((map && t >= 10) || ram[kMenuPage] != kMapPage || t > 150) // up (the flag is stale at first), or the player went elsewhere
                k.step = Hotkey::Idle;
            else if (t >= 10 && (t - 10) % 12 < 3) // Cross until the zoomed map is up (not at once: the menu is still coming in)
                press(PAD_CROSS);
        }
        else
        {
            if (!menu || t > 90)
                k.step = Hotkey::Idle;
            else if (t < 3 || (t >= 45 && t < 48))
                press(PAD_START);
            else if (t >= 30 && t < 33) // Start did not close it: back out of the zoomed map first
                press(PAD_TRIANGLE);
        }
    }

    bool apply(uint8_t *ram, uint16_t &btns, float &lx, float &ly, bool (*keyDown)(int))
    {
        (void)lx;
        (void)ly;
        State &s = g_s;
        g_ram = ram;
        if (g_off || !ram || !keyDown || ram[kMenuActive] == 0 || rdu(ram, kMapActive) == 0u)
        {
            s.down = s.moved = s.prevLeft = false;
            s.circlePulses = s.circleWait = s.wheelHold = 0;
            return false;
        }
        ++s.polls;
        auto press = [&](bool down, uint16_t mask) {
            if (down)
                btns = static_cast<uint16_t>(btns & ~mask);
        };
        // ---- keyboard: Q / E (the "cycle weapon / look" keys) and the wheel zoom, Ctrl or C the marker, B the blip menu
        const bool wheelUp = keyDown(platform::KEY_WHEEL_UP), wheelDown = keyDown(platform::KEY_WHEEL_DOWN);
        if ((wheelUp && !s.wheelPrev[0]) || (wheelDown && !s.wheelPrev[1])) // a notch holds the trigger for a few polls
        {
            if (g_wheelStepPct > 0)
            {
                const float z = rdf(ram, kMapZoom);
                if (std::isfinite(z) && z > 100.0f && z < 4000.0f)
                    wrf(ram, kMapZoom, std::clamp(z + (wheelUp ? 1.0f : -1.0f) * (kZoomMax - kZoomMin) * float(g_wheelStepPct) / 100.0f,
                                                  kZoomMin, kZoomMax));
            }
            else
            {
                s.wheelHold = 5;
                s.wheelDir = wheelUp ? 1 : -1;
            }
        }
        s.wheelPrev[0] = wheelUp;
        s.wheelPrev[1] = wheelDown;
        bool zin = keyDown(platform::KEY_Q) || keyDown(platform::KEY_PAGE_UP), zout = keyDown(platform::KEY_E) || keyDown(platform::KEY_PAGE_DOWN);
        if (s.wheelHold > 0)
        {
            --s.wheelHold;
            (s.wheelDir > 0 ? zin : zout) = true;
        }
        press(zin, PAD_L2);
        press(zout, PAD_R2);
        press(keyDown(platform::KEY_LEFT_CONTROL) || keyDown(platform::KEY_RIGHT_CONTROL) || keyDown(platform::KEY_C), PAD_CIRCLE);
        press(keyDown(platform::KEY_B), PAD_R1);

        // ---- mouse
        const Pointer p = pointer();
        const bool left = p.valid && (p.buttons & 1), right = p.valid && (p.buttons & 2), middle = p.valid && (p.buttons & 4);
        press(right, PAD_R1);
        if (middle && !s.prevMiddle)
            s.middleHold = 3;
        s.prevMiddle = middle;
        if (s.middleHold > 0)
        {
            --s.middleHold;
            press(true, PAD_CROSS); // the legend
        }
        const float zoom = std::clamp(rdf(ram, kMapZoom), 200.0f, 3000.0f);
        const float ox = rdf(ram, kMapOriginX), oy = rdf(ram, kMapOriginY);
        float cx = rdf(ram, kMapCursorX), cy = rdf(ram, kMapCursorY);
        const float perPx = kWorldPerZoom / zoom; // world units per picture pixel
        if (!std::isfinite(cx) || !std::isfinite(cy) || !std::isfinite(ox) || !std::isfinite(oy))
            return true;
        if (left && !s.prevLeft && p.valid && s.circlePulses == 0 && s.circleWait == 0)
        {
            s.down = true;
            s.moved = false;
            s.downX = p.x;
            s.downY = p.y;
            s.startCx = cx;
            s.startCy = cy;
        }
        if (s.down && left)
        {
            const float dx = p.x - s.downX, dy = p.y - s.downY;
            if (!s.moved && std::fabs(dx) + std::fabs(dy) > 5.0f)
                s.moved = true;
            if (s.moved && g_dragPan) // the old behaviour: the map follows the pointer, the crosshair goes the other way
            {
                wrf(ram, kMapCursorX, std::clamp(s.startCx - dx * perPx, -2990.0f, 2990.0f));
                wrf(ram, kMapCursorY, std::clamp(s.startCy + dy * perPx, -2990.0f, 2990.0f));
            }
            else if (s.moved && p.valid) // use the current map origin, as for a click; the game can scroll the view while dragging
            {
                wrf(ram, kMapCursorX, std::clamp((p.x - ox - kOffX) * perPx, -2990.0f, 2990.0f));
                wrf(ram, kMapCursorY, std::clamp((oy - p.y + kOffY) * perPx, -2990.0f, 2990.0f));
            }
        }
        if (s.down && !left)
        {
            s.down = false;
            if (!s.moved && s.prevLeft)
            {
                // click: the crosshair to the pointer, then Circle. With a marker already set Circle takes it away (the game's
                // toggle): on the marker that is all, elsewhere a second press sets it at the pointer.
                float wx = std::clamp((s.downX - ox - kOffX) * perPx, -2990.0f, 2990.0f);
                float wy = std::clamp((oy - s.downY + kOffY) * perPx, -2990.0f, 2990.0f);
                float mx = 0, my = 0;
                bool onMarker = false;
                if (markerSet(ram) && waypoint(ram, mx, my))
                    onMarker = std::fabs(mx - wx) < 14.0f * perPx && std::fabs(my - wy) < 14.0f * perPx;
                wrf(ram, kMapCursorX, wx);
                wrf(ram, kMapCursorY, wy);
                s.lastWorldX = wx;
                s.lastWorldY = wy;
                s.circleWait = 3;
                s.circlePulses = !markerSet(ram) ? 1 : (onMarker ? 1 : 2);
                s.circlePhase = 0;
                ++s.clicks;
            }
            else if (s.moved)
                ++s.drags;
            s.moved = false;
        }
        s.prevLeft = left;
        // ---- the queued Circle presses of a click: 3 polls down, 3 up (the game needs a clean edge each time)
        if (s.circleWait > 0)
            --s.circleWait;
        else if (s.circlePulses > 0)
        {
            if (s.circlePhase < 3)
                press(true, PAD_CIRCLE);
            if (++s.circlePhase >= 6)
            {
                s.circlePhase = 0;
                --s.circlePulses;
            }
        }
        // a touch is a mouse for the platform (a finger = the left button), so a tap and a drag came through the code above
        return true;
    }

    void install()
    {
        ps2control::addCommand("mapmouse", [](const std::string &args, ps2control::Reply reply) {
            int x = 0, y = 0, b = 0;
            const int n = std::sscanf(args.c_str(), "%d %d %d", &x, &y, &b);
            if (n < 2)
            {
                g_injOn = 0;
                return reply("ok pointer: the real mouse");
            }
            g_injX = x;
            g_injY = y;
            g_injButtons = n >= 3 ? b : 0;
            g_injOn = 1;
            reply("ok");
        });
        // mapcursor X Y: the crosshair to a world position (hidden runs: pokes do not run while a menu is up)
        ps2control::addCommand("mapcursor", [](const std::string &args, ps2control::Reply reply) {
            float x = 0, y = 0;
            if (std::sscanf(args.c_str(), "%f %f", &x, &y) != 2 || !g_ram || rdu(g_ram, kMapActive) == 0u)
                return reply("error usage: mapcursor X Y (the zoomed map screen must be up)");
            wrf(g_ram, kMapCursorX, std::clamp(x, -2990.0f, 2990.0f));
            wrf(g_ram, kMapCursorY, std::clamp(y, -2990.0f, 2990.0f));
            reply("ok");
        });
        ps2control::addCommand("map", [](const std::string &, ps2control::Reply reply) {
            const State &s = g_s;
            char buf[200];
            std::snprintf(buf, sizeof(buf), "ok polls=%u clicks=%u drags=%u last=%.1f,%.1f off=%d", s.polls, s.clicks, s.drags, s.lastWorldX,
                          s.lastWorldY, g_off ? 1 : 0);
            reply(buf);
        });
    }
}
