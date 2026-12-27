// See touch_controller.h.
#include "platform/touch/touch_controller.h"

#include <algorithm>
#include <cmath>

namespace touch
{
    Controller::Controller()
    {
        std::fill(std::begin(m_hold), std::end(m_hold), static_cast<int>(HOLD_NONE));
    }

    void Controller::setSchema(const Schema *schema)
    {
        m_schema = schema;
        m_pressed.assign(schema ? schema->controls.size() : 0, 0u);
        m_topFinger.assign(schema ? schema->top.size() : 0, -1);
        if (schema)
            m_edits.fit(*schema);
        m_latched = 0;
        releaseAll();
        relayout();
    }

    void Controller::relayout()
    {
        if (m_schema && m_haveScreen)
            m_layout.compute(*m_schema, m_screen, m_edits);
    }

    void Controller::setScreen(const Screen &s)
    {
        const Screen &o = m_screen;
        if (m_haveScreen && o == s)
            return;
        const bool handChanged = m_haveScreen && o.leftHanded != s.leftHanded;
        // a new shape (a fold opened, the screen turned, split screen): nothing stays held where a control was
        const bool shapeChanged = m_haveScreen && (o.w != s.w || o.h != s.h);
        m_screen = s;
        m_haveScreen = true;
        if (handChanged || shapeChanged)
            releaseAll();
        relayout();
    }

    void Controller::setEdits(const Edits &edits)
    {
        m_edits = edits;
        if (m_schema)
            m_edits.fit(*m_schema);
        for (size_t i = 0; i < m_edits.controls.size(); ++i)
            if (m_edits.controls[i].off && mustStay(static_cast<int>(i)))
                m_edits.controls[i].off = false; // hidden in a saved layout: from an older version, or edited by hand
        relayout();
    }

    void Controller::setOffsets(const std::vector<float> &offsets)
    {
        Edits e;
        if (m_schema)
            e.fit(*m_schema);
        for (size_t g = 0; g < e.groups.size() && 2 * g + 1 < offsets.size(); ++g)
        {
            e.groups[g].dx = offsets[2 * g];
            e.groups[g].dy = offsets[2 * g + 1];
        }
        setEdits(e);
    }

    std::vector<float> Controller::offsets() const
    {
        std::vector<float> o;
        for (const Adjust &a : m_edits.groups)
        {
            o.push_back(a.dx);
            o.push_back(a.dy);
        }
        return o;
    }

    void Controller::setOptions(const Options &o)
    {
        const bool wasVisible = visible(), changed = m_opt.extras != o.extras;
        if (o.dotsShow && o.mode != m_opt.mode) // the setting was changed: it counts, whatever the hide button did before
        {
            m_forced = m_forced && o.mode != Mode::Off;
            m_shown = m_shown || o.mode != Mode::Off;
        }
        m_opt = o;
        if (wasVisible && !visible())
            releaseAll();
        if (changed)
        {
            dropExtras();
            m_screen.extras = o.extras;
            relayout();
            if (m_schema)
                releaseControlsNotIn(m_ctx); // a disabled composite releases buttons and axes immediately
        }
        for (int i = 0; m_schema && i < static_cast<int>(m_schema->controls.size()) && i < 64; ++i)
            if (m_schema->controls[i].extra == static_cast<int>(Extra::AcceleratorLock))
                m_layout.away = on(Extra::AcceleratorLock) ? m_layout.away & ~(1ull << i) : m_layout.away | 1ull << i;
    }

    // ---- [stories] the extras (touch_layout.h Extra) ----

    bool Controller::fingerOn(int hold) const
    {
        for (int f = 0; f < kMaxFingers; ++f)
            if (m_fingerUsed[f] && m_hold[f] == hold)
                return true;
        return false;
    }

    void Controller::letGo(int control)
    {
        m_latched &= ~(1ull << control);
        if (!fingerOn(control))
            m_pressed[control] = 0;
    }

    // Nothing of the extras stays held: a menu, a scene, a changed setting. The other "latch" controls are not theirs.
    void Controller::dropExtras()
    {
        for (int i = 0; m_schema && m_latched && i < static_cast<int>(m_schema->controls.size()) && i < 64; ++i)
            if (m_schema->controls[i].extra >= 0 && tapHeld(i))
                letGo(i);
        m_gestures.reset();
        std::fill(std::begin(m_other), std::end(m_other), false);
        m_fire = false;
        m_pulse = 0;
    }

    void Controller::gesture(unsigned events)
    {
        if (events & Gestures::FireOn)
            m_fire = m_playing && on(Extra::DoubleTapFire);
        if (events & Gestures::FireOff)
            m_fire = false;
        if (!(events & Gestures::TwoFingerTap) || !m_playing || !on(Extra::TwoFingerAim) || !onFoot())
            return;
        for (size_t i = 0; i < m_schema->controls.size(); ++i) // the AIM button, as a tap on it
        {
            const ControlSpec &k = m_schema->controls[i];
            if (k.latch && k.bits == BIT_R1 && m_layout.shownIn(static_cast<int>(i), m_ctx))
                return press(static_cast<int>(i), 0.0f, 0.0f);
        }
    }

    void Controller::setContext(int ctx)
    {
        if (!m_schema || ctx < 0 || ctx >= static_cast<int>(m_schema->contexts.size()) || ctx == m_ctx)
            return;
        if (always())
            m_pulse = 0; // the scene is over: its tap is no button of the next context
        m_ctx = ctx;
        m_alwaysTouch = false;
        releaseControlsNotIn(ctx);
    }

    void Controller::setPlaying(bool playing, bool game)
    {
        m_playing = playing;
        m_game = game;
        if (m_opt.extras && (!playing || m_scene))
            dropExtras();
    }

    // a flag that may hide the controls (a real pad, a keyboard / mouse in use): what they held is let go when they hide
    void Controller::setHider(bool &flag, bool on)
    {
        if (on == flag)
            return;
        const bool wasVisible = visible();
        flag = on;
        if (wasVisible && !visible())
        {
            releaseControls(); // not the top row's fingers: a tap on it that began before is still one
            stopLook();
        }
    }

    void Controller::setRealGamepad(bool connected)
    {
        if (connected && !m_realPad && m_forced) // a pad was picked up: Auto hides the controls again
        {
            m_forced = false;
            if (!visible())
            {
                releaseControls();
                stopLook();
            }
        }
        if (!connected && m_realPad && m_opt.dotsShow) // unplugged or out of battery: nobody is left without controls
            m_shown = true;
        setHider(m_realPad, connected);
    }
    void Controller::setKeyboardMouse(bool inUse) { setHider(m_kbMouse, inUse); }

    bool Controller::visible() const
    {
        if (m_editing)
            return true;
        if (always() && (m_alwaysTouch || (m_opt.touchPrimary && !m_realPad && !m_kbMouse)))
            return true;
        return wanted();
    }

    bool Controller::wanted() const
    {
        if (m_forced)
            return true;
        switch (m_opt.mode)
        {
        case Mode::On: return true;
        case Mode::Off: return false;
        default: return !m_realPad && !m_kbMouse && (m_opt.touchPrimary || m_touchSeen);
        }
    }

    bool Controller::topRowShown() const
    {
        return !m_editing && m_schema && (m_opt.touchPrimary || m_touchSeen || m_opt.mode == Mode::On);
    }

    bool Controller::debugButton(float &cx, float &cy, float &r) const
    {
        if (!debugButtonShown() || m_layout.d <= 0.0f)
            return false;
        r = m_layout.debugR;
        cx = m_layout.debugX;
        cy = m_layout.debugY;
        return true;
    }

    bool Controller::topHeld(int b) const
    {
        return b >= 0 && b < static_cast<int>(m_topFinger.size()) && m_topFinger[b] >= 0;
    }

    bool Controller::ownsFinger(uint64_t finger) const
    {
        for (int s = 0; s < kMaxFingers; ++s)
            if (m_fingerUsed[s] && m_fingerId[s] == finger)
                return m_hold[s] != HOLD_NONE;
        return false;
    }

    int Controller::slotOf(uint64_t finger, bool create)
    {
        for (int s = 0; s < kMaxFingers; ++s)
            if (m_fingerUsed[s] && m_fingerId[s] == finger)
                return s;
        if (!create)
            return -1;
        for (int s = 0; s < kMaxFingers; ++s)
            if (!m_fingerUsed[s])
            {
                m_fingerUsed[s] = true;
                m_fingerId[s] = finger;
                m_hold[s] = HOLD_NONE;
                return s;
            }
        return -1;
    }

    // ------------------------------------------------------------------------------------------------------ touches

    bool Controller::down(uint64_t finger, float x, float y)
    {
        if (!m_schema || !m_haveScreen)
            return false;
        const bool wasOn = buttonsOn();
        m_kbMouse = false; // [shared] KBMPHONE: a finger on the screen: the controls are back, this touch is already theirs
        // [shared] a finger that is down already goes down again: its lift was lost (the system took it); what it held is let go first, or
        // the stick would stay pushed with no finger on it
        if (const int held = slotOf(finger, false); held >= 0)
            up(finger, m_lastX[held], m_lastY[held]);
        const int s = slotOf(finger, true);
        if (s < 0 || !land(s, finger, x, y))
            return false;
        if (m_hold[s] == HOLD_TOP)
            m_topWasOn = m_opt.dotsShow ? wasOn : m_shown;
        m_other[s] = gestures() && !m_editing && m_hold[s] != HOLD_LOOK;
        if (m_other[s])
            m_gestures.otherDown();
        return true;
    }

    bool Controller::land(int s, uint64_t finger, float x, float y)
    {
        auto notOurs = [&] {
            m_fingerUsed[s] = false;
            m_hold[s] = HOLD_NONE;
            return false;
        };
        if (m_editing)
            return editDown(s, x, y) || notOurs();
        {
            float dx = 0.0f, dy = 0.0f, dr = 0.0f;
            if (debugButton(dx, dy, dr) && std::hypot(x - dx, y - dy) <= dr * 1.4f) // a little more than it is drawn
            {
                m_hold[s] = HOLD_DEBUG;
                m_debugFinger = s;
                ++m_buzz;
                return true;
            }
        }
        const int top = topRowShown() ? m_layout.topHit(x, y, m_ctx) : -1;
        if (top >= 0)
        {
            m_hold[s] = HOLD_TOP;
            m_topFinger[top] = s;
            ++m_buzz;
            return true;
        }
        if (always() && !m_alwaysTouch)
        {
            const bool before = drawn();
            m_alwaysTouch = true;
            if (!before) // this touch only brings the button: it was not there to be aimed at
            {
                m_hold[s] = HOLD_SPENT;
                return true;
            }
        }
        if (!drawn())
            return notOurs();
        const int i = m_layout.hit(x, y, m_ctx);
        if (i >= 0)
        {
            m_hold[s] = i;
            press(i, x, y);
            ++m_buzz;
            return true;
        }
        if (always() && m_playing)
        {
            m_hold[s] = HOLD_SPENT; // beside it: nothing, and no click for the game either
            return true;
        }
        const ContextSpec &c = m_schema->contexts[m_ctx];
        if (const Box &b = m_weaponBox; b.valid && m_playing && on(Extra::WeaponSwipe) && onFoot())
            if (const float m = Gestures::kSlop * m_screen.u; x >= b.l - m && x <= b.r + m && y >= b.t - m && y <= b.b + m)
            {
                m_hold[s] = HOLD_WEAPON;
                m_lastX[s] = x; // stays where it landed
                m_lastY[s] = y;
                return true;
            }
        const bool stickHalf = (m_layout.stickSide() == 0) == (x < m_screen.w / 2.0f);
        if (stickHalf && m_stickFinger < 0 && c.stick && (m_playing || !m_game))
        {
            m_stickFinger = s;
            m_hold[s] = HOLD_STICK;
            m_stickX = m_stickY = 0.0f;
            if (m_opt.stickFloating) // opt-in: the stick, re-centred under the thumb
            {
                m_stickCx = x;
                m_stickCy = y;
                return true;
            }
            // fixed (default): the base stays where the layout puts it; a thumb on or near the ring takes the knob
            int k = -1;
            for (size_t i = 0; i < m_layout.controls.size(); ++i)
                if (m_layout.controls[i].shape == Shape::Stick && m_layout.shownIn(static_cast<int>(i), m_ctx))
                    k = static_cast<int>(i);
            if (k < 0 || std::hypot(x - m_layout.controls[k].cx, y - m_layout.controls[k].cy) > m_layout.controls[k].r + m_layout.slop() * 2.0f)
            {
                m_stickFinger = -1;
                return notOurs();
            }
            m_stickCx = m_layout.controls[k].cx;
            m_stickCy = m_layout.controls[k].cy;
            move(finger, x, y); // the knob goes where the thumb is
            return true;
        }
        if (m_playing && (c.flick || (!stickHalf && c.look && m_opt.look)))
        {
            look(s, x, y);
            if (gestures() && !c.flick)
                gesture(m_gestures.down(s, x, y, m_now, m_screen.u));
            return true;
        }
        return notOurs();
    }

    void Controller::look(int s, float x, float y)
    {
        if (on(Extra::LookStick) && !lookStickHeld() && !flicks())
        {
            m_lookStick = s;
            m_lookCx = x;
            m_lookCy = y;
            m_lookStickX = m_lookStickY = 0.0f;
        }
        m_hold[s] = HOLD_LOOK;
        m_lastX[s] = x;
        m_lastY[s] = y;
        m_lookLive[s] = false;
        m_lookTravel[s] = 0.0f;
        m_flingX = m_flingY = 0.0f; // a finger on the screen stops a fling
    }

    float Controller::stickRadius() const
    {
        float r = 56.0f * m_layout.d;
        for (const Placed &k : m_layout.controls)
            if (k.shape == Shape::Stick)
                r = k.r;
        return r;
    }

    void Controller::stickTo(float x, float y, bool follows, float &cx, float &cy, float &outX, float &outY) const
    {
        float dx = x - cx, dy = y - cy;
        const float max = stickRadius() * 0.75f, len = std::hypot(dx, dy);
        if (len > max) // past the travel: full deflection that way (floating: the centre follows the thumb)
        {
            if (follows)
            {
                cx = x - dx / len * max;
                cy = y - dy / len * max;
            }
            dx = dx / len * max;
            dy = dy / len * max;
        }
        // a small dead zone (a resting thumb sends nothing), the rest scaled to the full range
        const float mag = std::min(1.0f, len / max), dz = std::clamp(m_opt.stickDeadZone, 0.0f, 0.5f);
        const float out = mag <= dz ? 0.0f : (mag - dz) / (1.0f - dz);
        outX = mag > 0.0f ? dx / max / mag * out : 0.0f;
        outY = mag > 0.0f ? dy / max / mag * out : 0.0f;
    }

    void Controller::move(uint64_t finger, float x, float y)
    {
        const int s = slotOf(finger, false);
        if (s < 0 || !m_schema)
            return;
        const int h = m_hold[s];
        if (h == HOLD_WEAPON)
        {
            const int way = Gestures::swipe(x - m_lastX[s], y - m_lastY[s], m_screen.u);
            if (way == 2 && m_opt.look && m_schema->contexts[m_ctx].look)
                look(s, x, y); // up or down: a camera drag after all
            else if (way == 1 || way == -1)
            {
                m_hold[s] = HOLD_SPENT; // once per touch
                m_pulse = way > 0 ? BIT_R2 : BIT_L2;
                m_pulseEnd = m_now + 0.09; // a few frames of the game, one press for it
            }
            return;
        }
        if (h == HOLD_LOOK)
            gesture(m_gestures.move(s, x, y, m_now, m_screen.u));
        m_lastX[s] = h == HOLD_LOOK ? m_lastX[s] : x;
        m_lastY[s] = h == HOLD_LOOK ? m_lastY[s] : y;
        if (h == HOLD_EDIT || h == HOLD_PINCH)
        {
            if (m_editGroup < 0 && m_editControl < 0)
                return;
            Adjust &a = selected();
            if (m_pinchA >= 0 && m_pinchB >= 0) // two fingers: the selection's size follows their distance
            {
                const float dist = std::hypot(m_lastX[m_pinchA] - m_lastX[m_pinchB], m_lastY[m_pinchA] - m_lastY[m_pinchB]);
                if (m_pinchDist > 1.0f)
                {
                    float size = std::clamp(m_pinchSize * dist / m_pinchDist, 0.5f, 2.0f);
                    if (m_snap)
                        size = std::round(size * 20.0f) / 20.0f; // 5 % steps
                    a.size = size;
                }
            }
            else if (h == HOLD_EDIT)
            {
                float dx = (x - m_editDownX) / m_layout.d, dy = (y - m_editDownY) / m_layout.d;
                if (std::hypot(dx, dy) * m_layout.d > m_layout.slop())
                    m_editDragging = true;
                if (!m_editDragging)
                    return;
                float nx = m_editStart.dx + dx, ny = m_editStart.dy + dy;
                if (m_snap)
                {
                    nx = std::round(nx / kSnap) * kSnap;
                    ny = std::round(ny / kSnap) * kSnap;
                }
                a.dx = nx;
                a.dy = ny;
            }
            relayout();
        }
        else if (h == HOLD_STICK)
        {
            if (!m_opt.stickFloating) // fixed: the base follows the layout (a relayout, the editor), never the thumb
                for (const Placed &k : m_layout.controls)
                    if (k.shape == Shape::Stick)
                    {
                        m_stickCx = k.cx;
                        m_stickCy = k.cy;
                    }
            stickTo(x, y, m_opt.stickFloating, m_stickCx, m_stickCy, m_stickX, m_stickY);
        }
        else if (h == HOLD_LOOK && on(Extra::LookStick) && !flicks())
        {
            m_lastX[s] = x;
            m_lastY[s] = y;
            if (lookStickHeld() && s == m_lookStick)
                stickTo(x, y, true, m_lookCx, m_lookCy, m_lookStickX, m_lookStickY);
        }
        else if (h == HOLD_LOOK)
        {
            const float dx = x - m_lastX[s], dy = y - m_lastY[s];
            m_lastX[s] = x;
            m_lastY[s] = y;
            if (!m_lookLive[s])
            {
                // a touch slop of half a millimetre: a finger that lands and rests does not nudge the camera
                const float len = std::hypot(dx, dy), slop = 2.7f * std::max(0.01f, m_screen.u);
                m_lookTravel[s] += len;
                if (m_lookTravel[s] < slop)
                    return;
                m_lookLive[s] = true;
                // the part of this move past the slop turns the camera (no lost travel on a quick first move)
                const float keep = len > 0.0f ? std::min(1.0f, (m_lookTravel[s] - slop) / len) : 0.0f;
                m_lookRawX += dx * keep;
                m_lookRawY += dy * keep;
                m_lookTickX += dx * keep;
                m_lookTickY += dy * keep;
                return;
            }
            m_lookRawX += dx;
            m_lookRawY += dy;
            m_lookTickX += dx;
            m_lookTickY += dy;
        }
        else if (h >= 0)
        {
            const ControlSpec &k = m_schema->controls[h];
            if (k.shape == Shape::Dpad)
            {
                press(h, x, y);
                return;
            }
            if (k.latch || tapHolds(k))
                return;
            // a finger slides from one button to its neighbour (Square to Cross, Gas to Brake)
            const int now = m_layout.hit(x, y, m_ctx);
            if (now >= 0 && now != h && m_schema->controls[now].shape != Shape::Dpad && !m_schema->controls[now].latch && !tapHolds(m_schema->controls[now]))
            {
                m_pressed[h] = 0;
                m_hold[s] = now;
                press(now, x, y);
                ++m_buzz;
            }
        }
    }

    void Controller::lost(uint64_t finger)
    {
        const int s = slotOf(finger, false);
        if (s < 0)
            return;
        const bool button = m_hold[s] == HOLD_TOP || m_hold[s] == HOLD_DEBUG; // pressed where the finger is let go: nowhere
        up(finger, button ? -1.0e6f : m_lastX[s], button ? -1.0e6f : m_lastY[s]);
    }

    void Controller::up(uint64_t finger, float x, float y)
    {
        const int s = slotOf(finger, false);
        if (s < 0)
            return;
        const int h = m_hold[s];
        m_hold[s] = HOLD_NONE;
        m_fingerUsed[s] = false;
        if (m_other[s])
            m_gestures.otherUp();
        m_other[s] = false;
        if (h == HOLD_LOOK)
            gesture(m_gestures.up(s, x, y, m_now, m_screen.u));
        if (h == HOLD_EDIT || h == HOLD_PINCH)
        {
            const bool pinch = m_pinchA >= 0 && m_pinchB >= 0;
            if (s == m_pinchA || s == m_pinchB)
            {
                // the other finger of a pinch keeps the selection, a new drag starts from where it is
                const int other = s == m_pinchA ? m_pinchB : m_pinchA;
                m_pinchA = m_pinchB = -1;
                if (other >= 0 && m_fingerUsed[other])
                {
                    m_hold[other] = HOLD_EDIT;
                    m_editDownX = m_lastX[other];
                    m_editDownY = m_lastY[other];
                    if (m_editGroup >= 0 || m_editControl >= 0)
                        m_editStart = selected();
                    m_editDragging = false;
                }
            }
            if (m_editGroup >= 0 || m_editControl >= 0)
            {
                if (m_editDragging || pinch)
                {
                    normalizeOffsets();
                    m_offsetsChanged = true;
                }
            }
            m_editDragging = false;
            return;
        }
        if (h == HOLD_LOOK && m_opt.lookFling && !flicks() && lookFingers() == 0)
        {
            // a quick flick keeps the camera turning for a moment (2 cm/s or faster)
            const float cm = std::max(0.01f, m_screen.u) * 135.0f / 2.54f;
            if (std::hypot(m_lookVelX, m_lookVelY) > 2.0f * cm)
            {
                m_flingX = m_lookVelX;
                m_flingY = m_lookVelY;
            }
        }
        if (h == HOLD_STICK)
        {
            m_stickFinger = -1;
            m_stickX = m_stickY = 0.0f;
        }
        else if (h == HOLD_DEBUG)
        {
            m_debugFinger = -1;
            float dx = 0.0f, dy = 0.0f, dr = 0.0f;
            if (debugButton(dx, dy, dr) && std::hypot(x - dx, y - dy) <= dr * 1.4f) // let go on it: a tap
                m_actions.push_back(TopAction::Debug);
        }
        else if (h == HOLD_TOP)
        {
            for (size_t t = 0; t < m_topFinger.size(); ++t)
                if (m_topFinger[t] == s)
                {
                    m_topFinger[t] = -1;
                    if (m_layout.topHit(x, y, m_ctx) != static_cast<int>(t))
                        continue; // slid off: no tap
                    const TopAction a = m_schema->top[t].action;
                    if (a == TopAction::ToggleControls)
                    {
                        m_shown = !m_topWasOn;
                        m_forced = m_opt.dotsShow && m_shown && (m_forced || !wanted()); // hidden by the setting, a keyboard or a pad: back all the same
                        if (!m_shown)
                            releaseControls();
                    }
                    else if (a != TopAction::None)
                        m_actions.push_back(a);
                }
        }
        else if (h >= 0)
        {
            if (const ControlSpec &k = m_schema->controls[h]; k.extra == static_cast<int>(Extra::LookLatch) && on(Extra::LookLatch) && h < 64 && !fingerOn(h))
            {
                bool other = false; // the other look button is held: looking behind, not a tap
                for (uint32_t b : m_pressed)
                    other = other || (b & k.until);
                if (m_lookTap >= 0.0 && m_now - m_lookTap < 0.25 && !other && m_playing)
                    m_latched |= 1ull << h; // a quick tap: it stays held
            }
            if (!(m_latched >> h & 1u)) // [bully] also a "latch" one that was pressed as a plain button
                m_pressed[h] = 0;
        }
    }

    void Controller::press(int i, float x, float y)
    {
        const ControlSpec &k = m_schema->controls[i];
        if (always()) // a short tap must not fall between two frames of a scene that is loading
        {
            m_pulse = k.bits;
            m_pulseEnd = m_now + 0.25;
        }
        for (int j = 0; m_latched && j < static_cast<int>(m_schema->controls.size()) && j < 64; ++j)
            if (j != i && tapHeld(j) && (m_schema->controls[j].until & k.bits)) // the brake and the lock on the accelerator
                letGo(j);
        if (k.extra == static_cast<int>(Extra::LookLatch))
        {
            m_lookTap = tapHeld(i) ? -1.0 : m_now;
            m_latched &= ~(1ull << i);
        }
        if (k.shape == Shape::Dpad)
            m_pressed[i] = m_layout.dpadBits(i, x, y);
        else if (tapHolds(k))
        {
            m_latched ^= 1ull << i; // a tap holds it, the next lets go
            m_pressed[i] = (m_latched >> i & 1u) ? k.bits : 0u;
        }
        else
            m_pressed[i] = k.bits;
    }

    void Controller::setEnterWanted(bool wanted)
    {
        if (!m_schema)
            return;
        const int i = m_schema->control("TRIANGLE");
        if (i < 0 || i >= 64)
            return;
        bool keep = wanted;
        for (size_t c = 0; !keep && c < m_pressed.size(); ++c) // held, or aiming (the melee moves are aim + Triangle)
            keep = (m_pressed[c] & BIT_R1) != 0 || (static_cast<int>(c) == i && m_pressed[c]);
        for (int f = 0; !keep && f < kMaxFingers; ++f)
            keep = m_hold[f] == i;
        const uint64_t bit = 1ull << i;
        m_layout.away = keep ? m_layout.away & ~bit : m_layout.away | bit;
    }

    void Controller::setWeaponWanted(bool wanted)
    {
        for (int i = 0; m_schema && i < static_cast<int>(m_schema->controls.size()) && i < 64; ++i)
        {
            if (!m_schema->controls[i].weapon)
                continue;
            bool keep = wanted || m_pressed[i]; // the last egg is thrown while the finger is still down
            for (int f = 0; !keep && f < kMaxFingers; ++f)
                keep = m_hold[f] == i;
            const uint64_t bit = 1ull << i;
            m_layout.away = keep ? m_layout.away & ~bit : m_layout.away | bit;
        }
    }

    void Controller::releaseControlsNotIn(int ctx)
    {
        const ContextSpec &c = m_schema->contexts[ctx];
        for (int s = 0; s < kMaxFingers; ++s)
        {
            const int h = m_hold[s];
            if (h >= 0 && !m_layout.shownIn(h, ctx))
                m_hold[s] = HOLD_NONE; // the finger stays down, holding nothing
            if (h == HOLD_WEAPON && !onFoot())
                m_hold[s] = HOLD_NONE;
            if ((h == HOLD_STICK && !c.stick) || (h == HOLD_LOOK && !c.look && !c.flick))
            {
                m_hold[s] = HOLD_NONE;
                if (h == HOLD_STICK)
                {
                    m_stickFinger = -1;
                    m_stickX = m_stickY = 0.0f;
                }
            }
        }
        for (size_t i = 0; i < m_pressed.size(); ++i)
            if (!m_layout.shownIn(static_cast<int>(i), ctx))
            {
                m_pressed[i] = 0;
                m_latched &= ~(1ull << i); // AIM lets go when CJ gets into a car or a menu opens
            }
        if (!c.look)
            dropExtras();
    }

    void Controller::releaseControls()
    {
        for (int s = 0; s < kMaxFingers; ++s)
            if (m_hold[s] != HOLD_TOP && m_hold[s] != HOLD_DEBUG && m_hold[s] != HOLD_NONE)
                m_hold[s] = HOLD_NONE;
        std::fill(m_pressed.begin(), m_pressed.end(), 0u);
        m_latched = 0;
        dropExtras();
        m_stickFinger = -1;
        m_stickX = m_stickY = 0.0f;
    }

    void Controller::releaseAll()
    {
        releaseControls();
        for (int s = 0; s < kMaxFingers; ++s)
        {
            m_hold[s] = HOLD_NONE;
            m_fingerUsed[s] = false;
        }
        std::fill(m_topFinger.begin(), m_topFinger.end(), -1);
        m_debugFinger = -1;
        m_editGroup = m_editControl = -1;
        m_pinchA = m_pinchB = -1;
        m_editDragging = false;
        stopLook();
    }

    void Controller::stopLook()
    {
        m_lookRawX = m_lookRawY = m_lookTickX = m_lookTickY = 0.0f;
        m_lookVelX = m_lookVelY = m_flingX = m_flingY = 0.0f;
    }

    // ------------------------------------------------------------------------------------------------------ outputs

    input::VirtualPad Controller::pad() const
    {
        input::VirtualPad p;
        p.on = visible() && !m_editing;
        if (!p.on)
            return p;
        uint32_t bits = 0, fixed = 0;
        int heldY = 0;
        bool axisHeld = false;
        for (size_t i = 0; i < m_pressed.size(); ++i)
        {
            const ControlSpec &k = m_schema->controls[i];
            (k.remap ? bits : fixed) |= m_pressed[i];
            if (k.stickY && fingerOn(static_cast<int>(i)))
            {
                heldY += k.stickY;
                axisHeld = true;
            }
        }
        for (size_t t = 0; t < m_topFinger.size(); ++t)
            if (m_topFinger[t] >= 0)
                bits |= m_schema->top[t].hold;
        if (m_schema && m_schema->contexts[m_ctx].stick)
            bits = remapBits(m_opt.remap, bits);
        bits |= fixed; // named composites keep their meaning; ordinary buttons still use the player's remap
        bits |= (m_fire ? static_cast<uint32_t>(BIT_CIRCLE) : 0u) | m_pulse; // the gestures' own: the game's real buttons
        p.buttons = bits & ((1u << platform::GAMEPAD_BUTTON_COUNT) - 1u);
        p.axes[platform::AXIS_LEFT_X] = m_stickX;
        p.axes[platform::AXIS_LEFT_Y] = axisHeld ? static_cast<float>(std::clamp(heldY, -1, 1)) : m_stickY;
        p.axes[platform::AXIS_RIGHT_X] = lookStickX();
        p.axes[platform::AXIS_RIGHT_Y] = lookStickY() * (m_opt.lookInvertY ? -1.0f : 1.0f);
        p.axes[platform::AXIS_LEFT_TRIGGER] = (bits & BIT_L2) ? 1.0f : 0.0f;
        p.axes[platform::AXIS_RIGHT_TRIGGER] = (bits & BIT_R2) ? 1.0f : 0.0f;
        return p;
    }

    int Controller::lookFingers() const
    {
        int n = 0;
        for (int s = 0; s < kMaxFingers; ++s)
            n += m_fingerUsed[s] && m_hold[s] == HOLD_LOOK;
        return n;
    }

    void Controller::tick(float dt)
    {
        dt = std::clamp(dt, 0.0f, 0.25f);
        if (m_pulse && m_now >= m_pulseEnd)
            m_pulse = 0;
        // the finger's speed (for a fling): this tick's travel, smoothed over about 50 ms
        if (dt > 0.0f)
        {
            const float a = 1.0f - std::exp(-dt / 0.05f);
            m_lookVelX += (m_lookTickX / dt - m_lookVelX) * a;
            m_lookVelY += (m_lookTickY / dt - m_lookVelY) * a;
        }
        if (lookFingers() == 0 && m_flingX == 0.0f && m_flingY == 0.0f)
            m_lookVelX = m_lookVelY = 0.0f;
        m_lookTickX = m_lookTickY = 0.0f;
        // finger travel to turn: all of it, or (smoothing) the part an exponential with that time constant lets through
        // this tick - exact for any dt, so 30 and 120 frames a second end on the same turn
        float takeX = m_lookRawX, takeY = m_lookRawY;
        const bool flick = flicks(); // a push, not a turn: at once, the same way and as far for every player
        if (m_opt.lookSmooth > 0.0f && !flick)
        {
            const float a = 1.0f - std::exp(-dt / m_opt.lookSmooth);
            takeX *= a;
            takeY *= a;
            if (std::fabs(m_lookRawX - takeX) < 0.01f && std::fabs(m_lookRawY - takeY) < 0.01f && lookFingers() == 0)
                takeX = m_lookRawX, takeY = m_lookRawY; // the last crumbs
        }
        m_lookRawX -= takeX;
        m_lookRawY -= takeY;
        // a fling: the speed decays exponentially (time constant 0.2 s); the travel of this tick integrated exactly
        if (m_flingX != 0.0f || m_flingY != 0.0f)
        {
            constexpr float tau = 0.2f;
            const float k = std::exp(-dt / tau);
            takeX += m_flingX * tau * (1.0f - k);
            takeY += m_flingY * tau * (1.0f - k);
            m_flingX *= k;
            m_flingY *= k;
            const float cm = std::max(0.01f, m_screen.u) * 135.0f / 2.54f;
            if (std::hypot(m_flingX, m_flingY) < 0.5f * cm)
                m_flingX = m_flingY = 0.0f;
        }
        // UI coordinates -> centimetres -> degrees -> counts
        const float cmPerCoord = 2.54f / (std::max(0.01f, m_screen.u) * 135.0f);
        const float countsPerCoord = cmPerCoord * (flick ? Options{}.lookDegPerCm : m_opt.lookDegPerCm) * 0.017453293f / std::max(1e-6f, m_opt.lookRadPerCount);
        m_lookX += takeX * countsPerCoord;
        m_lookY += takeY * countsPerCoord * (m_opt.lookInvertY && !flick ? -1.0f : 1.0f);
    }

    bool Controller::takeLook(float &dx, float &dy)
    {
        dx = m_lookX;
        dy = m_lookY;
        m_lookX = m_lookY = 0.0f;
        return dx != 0.0f || dy != 0.0f;
    }

    std::vector<TopAction> Controller::takeActions()
    {
        std::vector<TopAction> out;
        out.swap(m_actions);
        return out;
    }

    int Controller::takeBuzz()
    {
        const int n = m_opt.haptics ? m_buzz : 0;
        m_buzz = 0;
        return n;
    }

    // ------------------------------------------------------------------------------------------------------ the editor

    void Controller::setEditing(bool on)
    {
        if (on == m_editing)
            return;
        releaseAll();
        m_editing = on;
        m_layout.showOff = on;
        m_editGroup = m_editControl = -1;
        m_pinchA = m_pinchB = -1;
        m_editDragging = false;
    }

    Adjust &Controller::selected(Edits &e)
    {
        if (editsGroup())
            return e.groups[std::max(0, m_editGroup)];
        const int top = editTop();
        return top >= 0 ? e.tops[top] : e.controls[m_editControl];
    }

    void Controller::select(int control)
    {
        if (!m_schema || control < 0 || control >= static_cast<int>(m_schema->controls.size() + m_schema->top.size()))
            return selectNone();
        m_editControl = control;
        m_editGroup = editTop() >= 0 ? -1 : m_schema->controls[control].group;
    }

    bool Controller::editHeld() const
    {
        return fingerOn(HOLD_EDIT);
    }

    bool Controller::selectionChanged() const
    {
        return (m_editGroup >= 0 || m_editControl >= 0) && !const_cast<Controller *>(this)->selected().isDefault();
    }

    float Controller::selectionSize() const
    {
        return m_editGroup < 0 && m_editControl < 0 ? 1.0f : const_cast<Controller *>(this)->selected().size;
    }

    Box Controller::editBox() const
    {
        if (m_editGroup < 0 && m_editControl < 0)
            return Box{};
        return editsGroup() ? m_layout.groupBox(m_editGroup, 1u << m_ctx) : m_layout.controlBox(m_editControl);
    }

    std::string Controller::editName() const
    {
        if (m_editGroup < 0 && m_editControl < 0)
            return "";
        if (editsGroup())
            return m_schema->groups[m_editGroup].name;
        const int top = editTop();
        if (top < 0)
            return m_schema->controls[m_editControl].id;
        switch (m_schema->top[top].action)
        {
        case TopAction::ToggleControls: return "Hide buttons";
        case TopAction::SettingsMenu: return "Settings";
        case TopAction::Trainer: return "Trainer";
        case TopAction::Multiplayer: return "Multiplayer";
        case TopAction::QuickSave: return "Quick save";
        case TopAction::QuickLoad: return "Quick load";
        case TopAction::FastForward: return "Fast forward";
        default: return m_schema->top[top].id;
        }
    }

    bool Controller::selectionOff() const
    {
        if (m_editControl < 0)
            return false;
        const int top = editTop();
        return top >= 0 ? m_edits.tops[top].off : m_edits.controls[m_editControl].off;
    }

    bool Controller::mustStay(int control) const
    {
        for (int c = 0; m_schema && control >= 0 && control < static_cast<int>(m_schema->controls.size()) && c < static_cast<int>(m_schema->contexts.size()); ++c)
            if (m_schema->contexts[static_cast<size_t>(c)].always && c < 32 && (m_schema->controls[static_cast<size_t>(control)].when >> c & 1u))
                return true;
        return false;
    }

    bool Controller::toggleSelection()
    {
        if (m_editControl < 0)
            return false;
        const int top = editTop(), start = m_schema->control("START"), gear = m_schema->topButton("settings");
        const bool off = !selectionOff();
        if (off && mustStay(m_editControl))
            return false;
        if (off && start >= 0 && gear >= 0 && ((top == gear && m_edits.controls[start].off) || (m_editControl == start && m_edits.tops[gear].off)))
            return false;
        (top >= 0 ? m_edits.tops[top] : m_edits.controls[m_editControl]).off = off;
        if (off && top >= 0 && m_schema->top[top].action == TopAction::ToggleControls)
            m_shown = true; // hidden controls could not come back
        relayout();
        m_offsetsChanged = true;
        return true;
    }

    void Controller::setSelectionSize(float size)
    {
        if (m_editGroup < 0 && m_editControl < 0)
            return;
        selected().size = std::clamp(std::round(size * 100.0f) / 100.0f, 0.5f, 2.0f);
        relayout();
        normalizeOffsets();
        m_offsetsChanged = true;
    }

    float Controller::selectionOpacity() const
    {
        return m_editGroup < 0 && m_editControl < 0 ? 1.0f : const_cast<Controller *>(this)->selected().opacity;
    }

    void Controller::setSelectionOpacity(float opacity)
    {
        if (m_editGroup < 0 && m_editControl < 0)
            return;
        selected().opacity = std::clamp(std::round(opacity * 100.0f) / 100.0f, kOpacityMin, kOpacityMax);
        m_offsetsChanged = true;
    }

    void Controller::resetSelection()
    {
        if (m_editGroup < 0 && m_editControl < 0)
            return;
        selected() = Adjust{};
        relayout();
        m_offsetsChanged = true;
    }

    bool Controller::editDown(int s, float x, float y)
    {
        // a second finger while one holds the selection: a pinch
        if (m_editGroup >= 0 || m_editControl >= 0)
            for (int o = 0; o < kMaxFingers; ++o)
                if (o != s && m_fingerUsed[o] && m_hold[o] == HOLD_EDIT && m_pinchA < 0)
                {
                    m_pinchA = o;
                    m_pinchB = s;
                    m_hold[s] = HOLD_PINCH;
                    m_lastX[s] = x;
                    m_lastY[s] = y;
                    m_pinchDist = std::hypot(m_lastX[o] - x, m_lastY[o] - y);
                    m_pinchSize = selected().size;
                    m_editDragging = false;
                    return true;
                }
        const int top = m_layout.topHit(x, y);
        int i = top >= 0 ? static_cast<int>(m_schema->controls.size()) + top : m_layout.hit(x, y, m_ctx);
        if (i < 0)
            for (size_t k = 0; k < m_layout.controls.size(); ++k) // the stick's resting place
            {
                const Placed &p = m_layout.controls[k];
                if (p.shape == Shape::Stick && m_layout.shownIn(static_cast<int>(k), m_ctx) && std::hypot(x - p.cx, y - p.cy) <= p.r)
                    i = static_cast<int>(k);
            }
        if (i < 0)
            return false;
        select(i);
        m_hold[s] = HOLD_EDIT;
        m_lastX[s] = x;
        m_lastY[s] = y;
        m_editDownX = x;
        m_editDownY = y;
        m_editStart = selected();
        m_editDragging = false;
        ++m_buzz;
        return true;
    }

    void Controller::normalizeOffsets()
    {
        // what the clamps left of the selection's move (dragged past an edge: it stays at the edge, the move with it)
        if (m_editGroup < 0 && m_editControl < 0)
            return;
        Adjust &a = selected();
        Edits homeEdits = m_edits;
        Adjust &h = selected(homeEdits);
        h.dx = h.dy = 0.0f;
        Layout home;
        home.compute(*m_schema, m_screen, homeEdits);
        Box ab, bb;
        if (editsGroup())
        {
            ab = home.groupBox(m_editGroup, 0);
            bb = m_layout.groupBox(m_editGroup, 0);
        }
        else
        {
            ab = home.controlBox(m_editControl);
            bb = m_layout.controlBox(m_editControl);
        }
        if (!ab.valid || !bb.valid)
            return;
        a.dx = std::round((bb.l - ab.l) / m_layout.d * 100.0f) / 100.0f;
        a.dy = std::round((bb.t - ab.t) / m_layout.d * 100.0f) / 100.0f;
        relayout();
    }

    bool Controller::takeOffsetsChanged()
    {
        const bool c = m_offsetsChanged;
        m_offsetsChanged = false;
        return c;
    }
}
