// Gestures on the camera's half of the touch controls (touch_layout.h Extra, off unless a game's layout offers them): the timing alone, in plain
// C++ without fingers' owners, so tests/touch checks it. The controller feeds it the fingers that turn the camera ("camera fingers") and tells
// it about every other one.
//
// - Double-tap: a short tap (up within kTapS, moved less than kSlop), then a finger down within kGapS of the lift and kNear of the tap: FireOn
//   until it lifts (FireOff). When that finger moves past the slop within kConfirmS it was a drag after a tap: FireOff at once. Later it may
//   drag, aiming while it fires.
// - Two-finger tap: two camera fingers down and up within kTwoS of the first one's landing, neither moved past the slop, no third, and no finger
//   on a control from the first landing to the last lift: TwoFingerTap when the last one lifts.
#pragma once

#include <cstdint>

namespace touch
{
    class Gestures
    {
    public:
        enum Event : unsigned
        {
            FireOn = 1,
            FireOff = 2,
            TwoFingerTap = 4,
        };
        static constexpr double kTapS = 0.2, kGapS = 0.25, kTwoS = 0.3, kConfirmS = 0.15;
        static constexpr float kSlop = 10.0f, kNear = 34.0f; // layout units (1/135 inch): about 2 and 6.5 mm

        void reset();
        // A finger on something else: a control, the stick, the weapon.
        void otherDown();
        void otherUp();
        // Camera fingers; `u`: coordinates per layout unit. The events that came of it.
        unsigned down(int finger, float x, float y, double now, float u);
        unsigned move(int finger, float x, float y, double now, float u);
        unsigned up(int finger, float x, float y, double now, float u);

        // A swipe over the weapon in the HUD, from where the finger landed: +1 right, -1 left, 2 clearly up or down first (a camera drag then), 0 not yet.
        static int swipe(float dx, float dy, float u);

    private:
        struct Finger
        {
            int id = -1;
            float x = 0.0f, y = 0.0f, far = 0.0f; // where it landed, the furthest it has been from there
            double at = 0.0;
        };
        static constexpr int kMax = 3;
        int find(int finger) const;

        Finger m_fingers[kMax];
        int m_count = 0, m_others = 0;
        double m_first = 0.0;                          // when the first of the fingers now down landed
        bool m_two = false, m_twoOk = false;           // there was a second one; it may still be a two-finger tap
        bool m_tap = false;                            // the last thing was a short tap
        double m_tapAt = 0.0;
        float m_tapX = 0.0f, m_tapY = 0.0f;
        int m_fire = -1;                               // the finger that fires
        double m_fireAt = 0.0;
    };
}
