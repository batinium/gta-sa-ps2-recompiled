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
    };

    class Controller
    {
    public:
        static constexpr int kMaxFingers = 10;

        void setSchema(const Schema *schema);
        // Lays out again when the screen, the hand or the editor's moves changed.
        void setScreen(const Screen &screen);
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

        // Fingers (ids are the platform's, mapped to slots here). True from down(): the touch is the overlay's.
        bool down(uint64_t finger, float x, float y);
        void move(uint64_t finger, float x, float y);
        void up(uint64_t finger, float x, float y);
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
        bool stickHeld() const { return m_stickFinger >= 0; }
        float stickCx() const { return m_stickCx; }
        float stickCy() const { return m_stickCy; }
        float stickX() const { return m_stickX; }
        float stickY() const { return m_stickY; }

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
        void selectNone() { m_editGroup = m_editControl = -1; }
        void select(int control); // as a tap on it
        // The selection's size (1 = as laid out): set, or scaled by a factor (both clamped to 0.5..2).
        float selectionSize() const;
        void setSelectionSize(float size);
        void resetSelection();       // the selection back home, at its laid-out size
        bool takeOffsetsChanged();   // the edits changed (a drag or pinch ended, a size step): to save

    private:
        enum Hold : int
        {
            HOLD_NONE = -1,
            HOLD_STICK = -2,
            HOLD_LOOK = -3,
            HOLD_TOP = -4,
            HOLD_EDIT = -5,
            HOLD_PINCH = -6, // the second finger of a pinch (the editor)
            HOLD_DEBUG = -7, // the Debug button
        };
        int slotOf(uint64_t finger, bool create);
        void relayout();
        void press(int i, float x, float y);
        void releaseControlsNotIn(int ctx);
        void releaseControls();
        bool editDown(int slot, float x, float y);
        void normalizeOffsets();
        Adjust &selected();
        int lookFingers() const;

        const Schema *m_schema = nullptr;
        Layout m_layout;
        Screen m_screen;
        bool m_haveScreen = false;
        Edits m_edits;
        Options m_opt;
        int m_ctx = 0;
        bool m_playing = false, m_game = false, m_realPad = false, m_shown = true, m_touchSeen = false;

        uint64_t m_fingerId[kMaxFingers] = {};
        bool m_fingerUsed[kMaxFingers] = {};
        int m_hold[kMaxFingers];
        float m_lastX[kMaxFingers] = {}, m_lastY[kMaxFingers] = {};
        std::vector<uint32_t> m_pressed;
        uint64_t m_latched = 0; // latch controls held by a tap, a bit per index
        std::vector<int> m_topFinger;
        bool m_debugShown = false;
        int m_debugFinger = -1;

        int m_stickFinger = -1;
        float m_stickCx = 0.0f, m_stickCy = 0.0f, m_stickX = 0.0f, m_stickY = 0.0f;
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
