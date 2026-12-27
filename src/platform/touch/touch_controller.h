// The touch controls' state machine: fingers in (down / move / up, any number at once), a virtual PS2 pad, camera drags
// and top-row requests out. Plain C++ like touch_layout.h, so tests/touch drives it on this computer exactly as SDL's
// finger events do on a phone or tablet.
//
// A finger holds one thing from its touch-down until it lifts: a top-row button, a control (it may slide to a neighbour:
// Square to Cross, Gas to Brake; the D-pad follows the finger), the stick (re-centred under the thumb wherever it lands
// on the stick's free half), a camera drag (the other free half), a group being moved (the layout editor), or nothing -
// then the touch is not ours and the platform hands it to the UI as a click.
#pragma once

#include "platform/input_router.h"
#include "platform/touch/touch.h"
#include "platform/touch/touch_gestures.h"
#include "platform/touch/touch_layout.h"

#include <cstdint>
#include <vector>

namespace touch
{
    // Mode (touch.h): Auto shows the controls unless a real gamepad is in use (and, on a desktop, only once the
    // touchscreen was touched).
    struct Options
    {
        Mode mode = Mode::Auto;
        float opacity = 0.65f;
        float topOpacity = 1.0f; // the top row's
        bool haptics = true;
        bool touchPrimary = false; // a phone / tablet: the top row is always there (no F2 key)
        bool look = true;          // a drag on a free part of the screen turns the camera (contexts with "look")
        // The camera drag: degrees of turn per centimetre of finger travel (the same on every screen and at every frame
        // rate), what one output count turns the camera by (the game's mouse look: radians per count), smoothing (a time
        // constant, 0 = none), the vertical sense, and a fling (the camera keeps turning a moment after a quick flick).
        float lookDegPerCm = 20.0f;
        float lookRadPerCount = 0.0025f;
        float lookSmooth = 0.0f; // seconds
        bool lookInvertY = false;
        bool lookFling = false;
        bool stickFloating = false; // false: the stick stays where the layout puts it; true: its base is re-centred under the thumb
        float stickDeadZone = 0.08f; // of the stick's travel: a resting thumb sends nothing
        uint32_t extras = 0;           // [stories] extraBit: what is on of what the game's layout offers
        uint64_t remap = kRemapNone;   // [stories] what each button presses while playing (menus keep the plain pad)
        bool dotsShow = true;          // [shared] the hide button shows the controls whatever hid them (SA_TOUCH_HIDE_OLD=1: false)
    };

    class Controller
    {
    public:
        static constexpr int kMaxFingers = 10;

        void setSchema(const Schema *schema);
        // Lays out again when the screen, the hand or the editor's moves changed.
        void setScreen(const Screen &screen);
        // [sa] TOUCHICONS: on foot, whether the get-in button has a use; false hides it unless it is held or AIM is
        void setEnterWanted(bool wanted);
        // [bully] false: the controls that a tap holds ("latch") are plain buttons from the next press on (GameState::holdStays)
        void setLatching(bool on) { m_latching = on; }
        // [bully] The controls marked "weapon", the same way: gone while there is nothing in hand to use (GameState::weaponInHand)
        void setWeaponWanted(bool wanted);
        void setEdits(const Edits &edits);
        const Edits &edits() const { return m_edits; }
        void setOffsets(const std::vector<float> &offsets); // 2 per group, units (the groups' moves only)
        std::vector<float> offsets() const;
        void setOptions(const Options &o);
        const Options &options() const { return m_opt; }

        // The game's state: the controls context (Schema::contexts index), whether the game is being played (a free touch
        // turns the camera / starts the stick then), whether a game runs at all (the graphics test has none: the stick
        // works there), a real gamepad.
        void setContext(int ctx);
        int context() const { return m_ctx; }
        void setPlaying(bool playing, bool game);
        void setRealGamepad(bool connected);
        // [shared] KBMPHONE: a keyboard or mouse is the way of playing now (platform::keyboardMouseActive): Auto hides the
        // controls as for a pad. A finger down clears it at once.
        void setKeyboardMouse(bool inUse);

        // [stories] The extras (touch_layout.h Extra). The time of what comes next, in seconds: taps are told from holds by it.
        void setTime(double now) { m_now = now; }
        void setWeaponBox(const Box &box) { m_weaponBox = box; } // where the game's HUD shows the weapon (not valid: nowhere)
        // The game takes no buttons just now (a scene): what a tap holds is let go, unless it is an ordinary "latch" control
        void setScene(bool scene) { m_scene = scene; }

        // Fingers (ids are the platform's, mapped to slots here). True from down(): the touch is the overlay's.
        bool down(uint64_t finger, float x, float y);
        void move(uint64_t finger, float x, float y);
        void up(uint64_t finger, float x, float y);
        void lost(uint64_t finger); // the system took it away (a call, the notification shade): what it held is let go, nothing is tapped
        void releaseAll(); // the app went to the background, a gamepad took over
        bool ownsFinger(uint64_t finger) const;

        // Outputs
        input::VirtualPad pad() const;
        // Once per host frame, `dt` seconds after the last: the camera drag's smoothing and fling advance.
        void tick(float dt);
        // The camera drag since the last call, in counts (Options::lookRadPerCount each; down / right positive).
        bool takeLook(float &dx, float &dy);
        std::vector<TopAction> takeActions();
        int takeBuzz(); // presses since the last call (haptics)

        // What is shown
        bool visible() const;     // the controls (not the top row) are drawn and take touches
        bool topRowShown() const; // the top-centre row is drawn and takes touches
        bool hidden() const { return !m_shown; }
        // [shared] The buttons are there for the player, a scene's Skip aside: switched on (or brought back with the hide button) and not
        // hidden with it. What the hide button's next tap does follows from it.
        bool buttonsOn() const { return wanted() && m_shown; }
        bool forced() const { return m_forced; } // brought back over the setting, a keyboard or a pad: until a pad comes or the next tap
        bool drawn() const { return visible() && (m_shown || always()); } // ... and the player's hide button did not take them away
        bool always() const { return m_schema && m_ctx < static_cast<int>(m_schema->contexts.size()) && m_schema->contexts[m_ctx].always; }
        void setTouchSeen() { m_touchSeen = true; }
        const Layout &layout() const { return m_layout; }
        uint32_t held(int control) const { return control >= 0 && control < static_cast<int>(m_pressed.size()) ? m_pressed[control] : 0; }
        bool topHeld(int b) const;
        // [sa] The Debug button (docs/DEBUGGING.md): a small round button in the top-left corner of the safe area, there only
        // while it is switched on (Settings > Expert > Debug button) and the top row is. A tap is TopAction::Debug.
        void setDebugButton(bool on) { m_debugShown = on; }
        bool debugButtonShown() const { return m_debugShown && topRowShown(); }
        bool debugButton(float &cx, float &cy, float &r) const; // where it is (false: not shown)
        bool debugHeld() const { return m_debugFinger >= 0; }
        bool tapHeld(int control) const { return control >= 0 && control < 64 && (m_latched >> control & 1u); } // held with no finger on it
        bool stickHeld() const { return m_stickFinger >= 0; }
        float stickCx() const { return m_stickCx; }
        float stickCy() const { return m_stickCy; }
        float stickX() const { return m_stickX; }
        float stickY() const { return m_stickY; }

        // [stories] Extra::LookStick: a finger holds the camera's stick; its middle and where it points
        bool lookStickHeld() const { return m_lookStick >= 0 && m_hold[m_lookStick] == HOLD_LOOK && on(Extra::LookStick); }
        float lookStickCx() const { return m_lookCx; }
        float lookStickCy() const { return m_lookCy; }
        float lookStickX() const { return lookStickHeld() ? m_lookStickX : 0.0f; }
        float lookStickY() const { return lookStickHeld() ? m_lookStickY : 0.0f; }

        // The layout editor: a touch on a control selects it (and its group); a drag moves the selection - the whole group,
        // or the one control (setEditWhole(false)); two fingers pinch its size. Nothing reaches the game. Moves snap to
        // a grid of kSnap units when snapping is on.
        static constexpr float kSnap = 8.0f;
        void setEditing(bool on);
        bool editing() const { return m_editing; }
        int editGroup() const { return m_editGroup; }
        int editControl() const { return m_editControl; }
        bool editWhole() const { return m_editWhole; }
        void setEditWhole(bool whole) { m_editWhole = whole; }
        void setSnap(bool on) { m_snap = on; }
        bool snap() const { return m_snap; }
        bool editDragging() const { return m_editDragging; }
        bool editPinching() const { return m_pinchA >= 0; }
        bool editHeld() const; // a finger is on the picked control
        bool selectionChanged() const; // the selection was moved, resized or switched off
        void selectNone() { m_editGroup = m_editControl = -1; }
        void select(int control); // as a tap on it
        // The selection's size (1 = as laid out): set, or scaled by a factor (both clamped to 0.5..2).
        float selectionSize() const;
        // The picked control is past the schema's controls: a top button (the index after them), -1 else.
        int editTop() const { return m_schema && m_editControl >= static_cast<int>(m_schema->controls.size()) ? m_editControl - static_cast<int>(m_schema->controls.size()) : -1; }
        bool editsGroup() const { return m_editControl < 0 || (m_editWhole && m_editGroup >= 0); } // what a change goes to
        Box editBox() const;         // the selection's place (not valid: nothing picked)
        std::string editName() const;
        // The picked button switched off or on. False: refused, Start and the gear cannot both go (nothing would open a menu).
        bool selectionOff() const;
        bool toggleSelection();
        bool mustStay(int control) const; // [shared] a control of an "always" context (the Skip button) cannot be switched off
        void setSelectionSize(float size);
        float selectionOpacity() const; // [stories] of the Opacity setting (Adjust::opacity)
        void setSelectionOpacity(float opacity);
        void resetSelection();       // the selection back home, at its laid-out size
        bool takeOffsetsChanged();   // the edits changed (a drag or pinch ended, a size step): to save

    private:
        void setHider(bool &flag, bool on); // setRealGamepad / setKeyboardMouse
        bool wanted() const;                // the setting, a pad and a keyboard let the controls be there, or the player asked for them
        enum Hold : int
        {
            HOLD_NONE = -1,
            HOLD_STICK = -2,
            HOLD_LOOK = -3,
            HOLD_TOP = -4,
            HOLD_EDIT = -5,
            HOLD_PINCH = -6, // the second finger of a pinch (the editor)
            HOLD_DEBUG = -7, // the Debug button
            HOLD_WEAPON = -8, // [stories] on the weapon in the HUD: a swipe changes it
            HOLD_SPENT = -9,  // [stories] a swipe that is done: the finger does nothing more
        };
        int slotOf(uint64_t finger, bool create);
        bool land(int s, uint64_t finger, float x, float y); // down() for a finger that has its slot
        void look(int s, float x, float y);                  // the finger turns the camera from here
        float stickRadius() const;                           // of the layout's stick; the camera's is as large
        void stickTo(float x, float y, bool follows, float &cx, float &cy, float &outX, float &outY) const; // where a stick with that middle points
        // the extras
        bool on(Extra e) const { return (m_opt.extras & extraBit(e)) != 0; }
        bool gestures() const { return on(Extra::DoubleTapFire) || on(Extra::TwoFingerAim); }
        bool onFoot() const { return m_schema && m_schema->contexts[m_ctx].id == "on_foot"; }
        bool tapHolds(const ControlSpec &k) const { return (k.latch && m_latching) || (k.extra == static_cast<int>(Extra::SprintToggle) && on(Extra::SprintToggle) && onFoot()); }
        bool fingerOn(int hold) const; // a control's index or a HOLD_*
        void letGo(int control); // of what a tap holds there
        void dropExtras();
        void gesture(unsigned events);
        void relayout();
        void press(int i, float x, float y);
        void releaseControlsNotIn(int ctx);
        void releaseControls();
        void stopLook(); // the camera's drag and its fling end
        bool editDown(int slot, float x, float y);
        void normalizeOffsets();
        Adjust &selected(Edits &e);
        Adjust &selected() { return selected(m_edits); }
        int lookFingers() const;
        bool flicks() const { return m_schema && m_ctx < static_cast<int>(m_schema->contexts.size()) && m_schema->contexts[m_ctx].flick; }

        const Schema *m_schema = nullptr;
        Layout m_layout;
        Screen m_screen;
        bool m_haveScreen = false;
        Edits m_edits;
        Options m_opt;
        int m_ctx = 0;
        bool m_playing = false, m_game = false, m_realPad = false, m_kbMouse = false, m_shown = true, m_touchSeen = false;
        bool m_forced = false, m_topWasOn = false; // forced(); buttonsOn() when the finger on the top row came down

        uint64_t m_fingerId[kMaxFingers] = {};
        bool m_fingerUsed[kMaxFingers] = {};
        int m_hold[kMaxFingers];
        float m_lastX[kMaxFingers] = {}, m_lastY[kMaxFingers] = {};
        std::vector<uint32_t> m_pressed;
        uint64_t m_latched = 0; // latch controls held by a tap, a bit per index
        bool m_latching = true; // setLatching
        double m_now = 0.0;     // setTime
        bool m_scene = false;
        bool m_alwaysTouch = false; // a finger came down since the "always" context began
        Box m_weaponBox;
        Gestures m_gestures;
        bool m_other[kMaxFingers] = {}; // the gestures count it as a finger on something else
        bool m_fire = false;            // a double-tap holds Circle
        uint32_t m_pulse = 0;           // a swipe's button, pressed until m_pulseEnd
        double m_pulseEnd = 0.0, m_lookTap = -1.0; // when the look button now held went down (-1: that tap only lets go)
        std::vector<int> m_topFinger;
        bool m_debugShown = false;
        int m_debugFinger = -1;

        int m_stickFinger = -1;
        float m_stickCx = 0.0f, m_stickCy = 0.0f, m_stickX = 0.0f, m_stickY = 0.0f;
        int m_lookStick = -1; // the finger on the camera's stick (only while its hold is HOLD_LOOK)
        float m_lookCx = 0.0f, m_lookCy = 0.0f, m_lookStickX = 0.0f, m_lookStickY = 0.0f;
        bool m_lookLive[kMaxFingers] = {};   // past the touch slop: the finger turns the camera
        float m_lookTravel[kMaxFingers] = {};
        float m_lookRawX = 0.0f, m_lookRawY = 0.0f; // finger travel not yet turned into counts (UI coordinates)
        float m_lookTickX = 0.0f, m_lookTickY = 0.0f; // travel since the last tick (speed for the fling)
        float m_lookVelX = 0.0f, m_lookVelY = 0.0f;   // the finger's smoothed speed (UI coordinates / s)
        float m_flingX = 0.0f, m_flingY = 0.0f;       // the fling's speed (UI coordinates / s)
        float m_lookX = 0.0f, m_lookY = 0.0f;         // counts out
        std::vector<TopAction> m_actions;
        int m_buzz = 0;

        bool m_editing = false, m_offsetsChanged = false, m_editWhole = false, m_snap = true, m_editDragging = false;
        int m_editGroup = -1, m_editControl = -1;
        float m_editDownX = 0.0f, m_editDownY = 0.0f; // the drag's start
        Adjust m_editStart;                           // the selection's edit when the drag started
        int m_pinchA = -1, m_pinchB = -1;             // the two fingers of a pinch (slots)
        float m_pinchDist = 0.0f, m_pinchSize = 1.0f;

    public:
        Controller();
    };
}
