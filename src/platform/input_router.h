// The one place where input that is not a physical keyboard, mouse or gamepad joins the game's (docs/PLATFORM_RULES.md):
// a virtual PS2 pad (the on-screen touch controls on every platform, src/platform/touch/), camera drags as mouse counts,
// and one-shot requests for our own menus (the settings menu, the trainer) from buttons that have no key on a phone.
//
// The platform layer merges the virtual pad with the real gamepad in its input snapshot (a button held on either, the
// stick tilted further), so the game sees one gamepad and every binding / glyph / menu works unchanged. Sources write,
// the platform and the game read; any thread (atomics, one small lock).
#pragma once

#include "platform/platform.h"

#include <cstdint>

namespace input
{
    // Bits of VirtualPad::buttons: 1 << platform::GamepadButton (0..13); L2 / R2 travel as the trigger axes.
    struct VirtualPad
    {
        bool on = false;                       // a source is shown and takes touches (the pad counts as connected)
        uint32_t buttons = 0;                  // 1 << platform::GamepadButton
        float axes[platform::AXIS_COUNT] = {}; // as platform::gamepadAxis: sticks -1..1 (down / right +), triggers 0..1
    };

    enum class Source : int
    {
        Touch,       // the touch-controls core (src/platform/touch)
        LegacyTouch, // Android's retired Java overlay, kept as a fallback (android/.../TouchControls.java)
        Count,
    };

    void setVirtualPad(Source source, const VirtualPad &pad);
    // Every source merged (a button held on any, the axis furthest from rest).
    VirtualPad virtualPad();
    // The merged pad through the controller bindings (setVirtualPadBindings): each PS2 button the sources send as its
    // default gamepad source (Cross as South...) becomes the source bound to that PS2 button. Identity until set.
    // Index and mask bits: GamepadButton 0..13, 14 the left trigger (L2), 15 the right (R2); a mask of 0 is unbound.
    void setVirtualPadBindings(const uint32_t map[16]);
    VirtualPad virtualPadBound();
    // The pad came from synthetic touches (the control channel's `touch` command): hidden test runs, which ignore the
    // physical pad, read it anyway (game/sa_controls.cpp).
    void setVirtualPadInjected(bool injected);
    bool virtualPadInjected();

    // Camera drags, in mouse counts: added by a source, taken by the camera (one consumer). True when any was pending.
    void addLook(float dx, float dy);
    bool takeLook(float &dx, float &dy);

    // One-shot requests from on-screen buttons (no F2 / F5 key on a phone): true once per request.
    enum class Request : int
    {
        SettingsMenu, // open / close the settings menu (ui/settings_menu.cpp)
        Trainer,      // open / close the trainer (game/sa_trainer.cpp)
        Multiplayer,  // open / close the Multiplayer page (game/sa_multiplayer_page.cpp)
        Debug,        // the Debug button (docs/DEBUGGING.md): save a debug capture (game/sa_debugcap.cpp)
        QuickSave,    // [stories] as the quick save and the quick load key (games/stories/common/stories_quicksave.cpp)
        QuickLoad,
        FastForward,  // [stories] fast forward on or off
        Count,
    };
    void request(Request r);
    bool takeRequest(Request r);
}
