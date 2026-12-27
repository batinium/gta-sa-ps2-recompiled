// See touch_gestures.h.
#include "platform/touch/touch_gestures.h"

#include <algorithm>
#include <cmath>

namespace touch
{
    void Gestures::reset() { *this = Gestures{}; }

    void Gestures::otherDown()
    {
        ++m_others;
        m_twoOk = false;
    }

    void Gestures::otherUp() { m_others = std::max(0, m_others - 1); }

    int Gestures::find(int finger) const
    {
        for (int i = 0; i < m_count; ++i)
            if (m_fingers[i].id == finger)
                return i;
        return -1;
    }

    unsigned Gestures::down(int finger, float x, float y, double now, float u)
    {
        if (m_count >= kMax)
            return m_twoOk = false, 0u;
        m_fingers[m_count++] = Finger{finger, x, y, 0.0f, now};
        const bool afterTap = m_tap;
        m_tap = false;
        if (m_count > 1)
        {
            m_two = true;
            m_twoOk = m_twoOk && m_count == 2 && m_others == 0 && m_fire < 0 && now - m_first <= kTwoS;
            return 0u;
        }
        m_first = now;
        m_two = false;
        m_twoOk = m_others == 0;
        if (!afterTap || now - m_tapAt > kGapS || std::hypot(x - m_tapX, y - m_tapY) > kNear * u)
            return 0u;
        m_fire = finger;
        m_fireAt = now;
        return FireOn;
    }

    unsigned Gestures::move(int finger, float x, float y, double now, float u)
    {
        const int i = find(finger);
        if (i < 0)
            return 0u;
        Finger &f = m_fingers[i];
        f.far = std::max(f.far, std::hypot(x - f.x, y - f.y));
        if (f.far <= kSlop * u)
            return 0u;
        m_twoOk = false;
        if (finger != m_fire || now - m_fireAt > kConfirmS)
            return 0u;
        m_fire = -1;
        return FireOff;
    }

    unsigned Gestures::up(int finger, float x, float y, double now, float u)
    {
        const int i = find(finger);
        if (i < 0)
            return 0u;
        const bool fired = finger == m_fire;
        move(finger, x, y, now, u); // the lift's own place counts
        const Finger f = m_fingers[i];
        unsigned events = 0u;
        if (fired)
        {
            m_fire = -1;
            events |= FireOff;
        }
        else if (m_count == 1 && !m_two && now - f.at <= kTapS && f.far <= kSlop * u)
        {
            m_tap = true;
            m_tapAt = now;
            m_tapX = f.x;
            m_tapY = f.y;
        }
        std::copy(m_fingers + i + 1, m_fingers + m_count, m_fingers + i);
        if (--m_count == 0)
        {
            if (m_two && m_twoOk && now - m_first <= kTwoS)
                events |= TwoFingerTap;
            m_two = m_twoOk = false;
        }
        return events;
    }

    int Gestures::swipe(float dx, float dy, float u)
    {
        constexpr float kDecide = 12.0f, kSwipe = 30.0f; // layout units
        const float ax = std::fabs(dx), ay = std::fabs(dy);
        if (std::hypot(dx, dy) < kDecide * u)
            return 0;
        if (ay > ax)
            return 2;
        return ax < kSwipe * u ? 0 : dx > 0.0f ? 1 : -1;
    }
}
