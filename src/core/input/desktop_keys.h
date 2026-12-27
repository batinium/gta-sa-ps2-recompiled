// Desktop defaults for a standard PS2 pad. Keep secondary shortcuts behind explicit bindings.
#pragma once

#include "core/input/modern_keys.h"
#include "core/input/pad_lock.h"
#include "runtime/ps2_control.h"
#include "runtime/ps2_pad.h"
#include "settings/settings_layout.h"
#include "util/settings_rows.h"

#include <atomic>
#include <string>

namespace core::desktopkeys
{
    enum Index { Forward, Back, Left, Right, Cross, Up, Down, Start, DLeft, DRight, Circle, Square, Triangle,
                 Select, L1, R1, L2, R2, L3, R3, CameraUp, CameraDown, CameraLeft, CameraRight };
    struct Binding
    {
        const char *name, *label;
        int initial;
        uint16_t mask;
        int alternate = 0;
        std::atomic<int> current{initial};
    };
    using namespace core::padlock;
    namespace defaults = core::input::modern;
    inline Binding bindings[] = {
        {"controls.k_forward", "Move forward", defaults::forward, 0},
        {"controls.k_back", "Move back", defaults::back, 0},
        {"controls.k_left", "Move left", defaults::left, 0},
        {"controls.k_right", "Move right", defaults::right, 0},
        {".cross", "Confirm (Cross)", platform::KEY_LEFT_SHIFT, kCross},
        {".up", "D-pad up", platform::KEY_UP, kUp},
        {".down", "D-pad down", platform::KEY_DOWN, kDown},
        {".start", "Start / pause", platform::KEY_ENTER, kStart},
        {".left", "D-pad left", platform::KEY_LEFT, kLeft},
        {".right", "D-pad right", platform::KEY_RIGHT, kRight},
        {".circle", "Circle", platform::KEY_LEFT_CONTROL, kCircle, platform::KEY_MOUSE_LEFT},
        {".square", "Square", platform::KEY_SPACE, kSquare},
        {".triangle", "Triangle", platform::KEY_F, kTri},
        {".select", "Select", platform::KEY_BACKSPACE, kSelect},
        {".l1", "L1", platform::KEY_Q, kL1},
        {".r1", "R1", platform::KEY_E, kR1, platform::KEY_MOUSE_RIGHT},
        {".l2", "L2", platform::KEY_ONE, kL2, platform::KEY_Z},
        {".r2", "R2", platform::KEY_THREE, kR2, platform::KEY_X},
        {".l3", "Left stick press", platform::KEY_C, 2},
        {".r3", "Right stick press", platform::KEY_V, 4},
        {".rs_up", "Right stick up", defaults::cameraUp, 0},
        {".rs_down", "Right stick down", defaults::cameraDown, 0},
        {".rs_left", "Right stick left", defaults::cameraLeft, 0},
        {".rs_right", "Right stick right", defaults::cameraRight, 0},
    };

    static_assert(std::size(bindings) == CameraRight + 1);

    inline bool mapDesktopPad(uint16_t &buttons, float &lx, float &ly, float &rx, float &ry)
    {
        if (ps2control::gameInputBlocked())
        {
            buttons = 0xffff;
            lx = ly = rx = ry = 0;
            return true;
        }
        using namespace platform;
        // A secondary shortcut is available only while no explicit row owns it.
        const auto available = [](int key) {
            for (const auto &binding : bindings)
                if (binding.current.load() == key)
                    return false;
            return true;
        };
        const auto held = [&](const Binding &b) {
            const int key = b.current.load();
            if (!key || ((key == KEY_ENTER || key == KEY_KP_ENTER) && (ps2control::keyDown(KEY_LEFT_ALT) || ps2control::keyDown(KEY_RIGHT_ALT))))
                return false;
            return ps2control::keyDown(key) ||
                   (key == KEY_ENTER && ps2control::keyDown(KEY_KP_ENTER) && available(KEY_KP_ENTER)) ||
                   (key == KEY_LEFT_SHIFT && ps2control::keyDown(KEY_RIGHT_SHIFT) && available(KEY_RIGHT_SHIFT)) ||
                   (key == KEY_LEFT_CONTROL && ps2control::keyDown(KEY_RIGHT_CONTROL) && available(KEY_RIGHT_CONTROL)) ||
                   (key == KEY_LEFT_ALT && ps2control::keyDown(KEY_RIGHT_ALT) && available(KEY_RIGHT_ALT)) ||
                   (key == b.initial && b.alternate && ps2control::keyDown(b.alternate) && available(b.alternate));
        };
        for (const auto &b : bindings)
            if (b.mask && held(b))
                buttons &= ~b.mask;
        const auto axis = [&](float &value, size_t i) {
            const int direction = int(held(bindings[i + 1])) - int(held(bindings[i]));
            if (direction)
                value = float(direction);
        };
        axis(ly, Forward);
        axis(lx, Left);
        axis(ry, CameraUp);
        axis(rx, CameraLeft);
        return true;
    }

    inline void install(std::vector<settings::layout::GameRow> &rows, const char *id)
    {
        for (auto &b : bindings)
        {
            const bool movement = !b.mask;
            const settings::Rows page{"Controls", movement ? "Movement keys" : "Action keys"};
            const std::string name = b.name[0] == '.' ? std::string(id) + b.name : b.name;
            auto spec = page.spec(name.c_str(), b.label, "Choose a key for this game.", settings::Type::Key, b.initial);
            spec.optional = true;
            spec.group = "keys";
            spec.onChange = [&b](int key) { b.current = key; };
            settings::add(std::move(spec));
            if (b.name[0] == '.')
                rows.push_back({name, page.page, page.section});
        }
        PSPadBackend::setKeyboardMapper(&mapDesktopPad);
    }
}
