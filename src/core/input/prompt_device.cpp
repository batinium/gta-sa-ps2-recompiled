// [sa] See prompt_device.h. Moved out of San Andreas' sa_glyphs.cpp (core migration step 5): the setting, Auto and the names.
#include "core/input/prompt_device.h"

#include "core/host.h"
#include "platform/input_router.h" // the touch controls' share of the pad (frame)
#include "platform/platform.h"
#include "platform/touch/touch.h" // the on-screen controls (Device::Touch: pressCount, touchPrimary)
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "util/settings_rows.h"

#include <atomic>
#include <cmath>

namespace core::prompts
{
    namespace
    {
        std::atomic<bool> g_simPad{false}; // glyphs sim pad: one frame of "a gamepad button" (tests; hidden runs have no pad)
        std::atomic<int> g_last{static_cast<int>(Device::Keyboard)}; // Auto: the device used last

        Device setting()
        {
            switch (settings::value("controls.prompts"))
            {
            case SetPlayStation: return Device::PlayStation;
            case SetXbox: return Device::Xbox;
            case SetNintendo: return Device::Nintendo;
            case SetKeyboard: return Device::Keyboard;
            case SetTouch: return Device::Touch;
            default: return static_cast<Device>(g_last.load(std::memory_order_relaxed));
            }
        }
    }

    // dup-ok: a switch over the prompt Device enum, not the other enum-name tables
    const char *deviceName(Device d)
    {
        switch (d)
        {
        case Device::Keyboard: return "keyboard";
        case Device::PlayStation: return "playstation";
        case Device::Xbox: return "xbox";
        case Device::Nintendo: return "nintendo";
        case Device::Touch: return "touch";
        }
        return "?";
    }

    // dup-ok: the active prompt device; the trainer / tuning / touch active() are other state
    Device active()
    {
        if (symbolsOnly())
            return Device::PlayStation;
        return setting();
    }

    bool symbolsOnly()
    {
        static const bool off = sa_env::off("SA_GLYPHS"); // on first use: San Andreas' static initialisers ask it too
        return off;
    }

    bool originalIcons() { return symbolsOnly() || settings::value("controls.prompts") == SetPlayStation; }

    // dup-ok: the name of this module's enum / profile; the other name() functions are of other types
    std::string name(Button b, Device d)
    {
        if (d == Device::Touch)
        {
            // The on-screen controls are drawn as the PlayStation symbols (neon rings, L1 / R1 tabs: touch_overlay.cpp), no
            // word (GAS, BRAKE ...) is on them any more, so the prompt names the symbol the player sees. Only the top row's
            // buttons are words (the game says which).
            std::string word = core::host::promptTouchWord(b);
            return word.empty() ? padName(b, Device::PlayStation) : word;
        }
        if (d != Device::Keyboard)
            return padName(b, d);
        return core::host::promptKeyName(b);
    }

    bool padPrompts()
    {
        return !symbolsOnly() && active() != Device::Keyboard;
    }

    Device lastDevice() { return static_cast<Device>(g_last.load()); }
    void setLast(Device d) { g_last = static_cast<int>(d); }
    void simulatePad() { g_simPad = true; }

    void registerSettings()
    {
        settings::Rows{"Keyboard & mouse", "Button prompts"}.choice(
            "controls.prompts", "Button prompts",
            "Automatic shows our own icons for an Xbox, Nintendo or PlayStation gamepad, your keys' names on a keyboard and the disc's icons "
            "on touch. Original PS2 icons are always the disc's, which a keyboard does not have.",
            {{"Automatic", SetAuto}, {"Original PS2 icons", SetPlayStation}, {"Xbox", SetXbox}, {"Nintendo", SetNintendo},
             {"Keyboard & mouse", SetKeyboard}, {"Touch controls", SetTouch}},
            SetAuto, "SA_PROMPTS");
    }

    void frame()
    {
        const float mouse = platform::takeRealMouseActivity(); // every frame: drains what this frame's events added
        // A controller plugged in (or taken out) and a touch screen with no press yet are a device change too: the
        // prompts must not wait for the first button press to stop naming keys. The count is real controllers only
        // (gamepadConnected() also counts the on-screen touch pad).
        static int padsSeen = -1;
        const int pads = platform::gamepadCount();
        if (pads != padsSeen)
        {
            const bool first = padsSeen < 0;
            const int before = padsSeen;
            padsSeen = pads;
            const Device now = static_cast<Device>(g_last.load(std::memory_order_relaxed));
            if (pads > 0 && pads > before)
            {
                if (settings::value("controls.pad_roles") != 1)
                    g_last.store(static_cast<int>(padDevice()), std::memory_order_relaxed);
            }
            else if (pads == 0 && (first || now == Device::PlayStation || now == Device::Xbox || now == Device::Nintendo))
                g_last.store(static_cast<int>(touch::touchPrimary() ? Device::Touch : Device::Keyboard), std::memory_order_relaxed);
        }
        // a press on the on-screen touch controls: the touch prompts
        static uint64_t touchSeen = touch::pressCount();
        if (const uint64_t n = touch::pressCount(); n != touchSeen)
        {
            touchSeen = n;
            g_last.store(static_cast<int>(Device::Touch), std::memory_order_relaxed);
            return;
        }
        // a gamepad button, a stick or trigger well off centre: the gamepad (player 1's: platform::gamepadButton is
        // empty when the pad plays player 2). The touch controls' share of the merged pad is not a gamepad's.
        bool pad = g_simPad.exchange(false);
        if (platform::gamepadConnected())
        {
            const input::VirtualPad vp = input::virtualPad();
            for (int b = 0; b < platform::GAMEPAD_BUTTON_COUNT && !pad; ++b)
                pad = platform::gamepadButton(static_cast<platform::GamepadButton>(b)) && !(vp.buttons >> b & 1u);
            for (int a = 0; a < platform::AXIS_COUNT && !pad; ++a)
                pad = std::fabs(platform::gamepadAxis(static_cast<platform::GamepadAxis>(a))) > 0.5f && std::fabs(vp.axes[a]) < 0.5f;
        }
        if (pad)
        {
            g_last.store(static_cast<int>(padDevice()), std::memory_order_relaxed);
            return;
        }
        bool keys = mouse > 2.0f;
        for (int k = platform::KEY_SPACE; k <= platform::KEY_WHEEL_DOWN && !keys; ++k)
            // [shared] An unclaimed finger also holds KEY_MOUSE_LEFT for menus. Real left clicks already
            // count through takeRealMouseActivity(), so the merged button cannot identify the device.
            if (k != platform::KEY_MOUSE_LEFT)
                keys = ps2control::keyDown(k);
        if (keys)
            g_last.store(static_cast<int>(Device::Keyboard), std::memory_order_relaxed);
    }
}
