// See menu_touch.h. The plain C++ half: the gesture and the row rules (no Dear ImGui; tests/touch_menus builds it alone).
#include "ui/menu_touch.h"

#include <algorithm>
#include <cmath>

namespace ui::touchmenu
{
    namespace
    {
        constexpr double kTapTime = 0.8;     // s: a finger held longer is not a tap (a mouse click may be long)
        constexpr float kFlingMin = 40.0f;   // x slop per second: slower than this at the let-go, no fling
        constexpr float kFlingMax = 600.0f;  // x slop per second
        constexpr float kFlingStop = 6.0f;   // x slop per second: the fling has run out
        constexpr float kFlingDecay = 5.0f;  // 1 / s
    }

    void Gesture::reset()
    {
        *this = Gesture();
    }

    void Gesture::update(bool down, float x, float y, double t, float slop, bool touch)
    {
        pressed_ = tapped_ = false;
        const float dt = lastT_ > 0.0 ? static_cast<float>(std::max(0.0, t - lastT_)) : 0.0f;
        slop = std::max(1.0f, slop);
        if (down && !down_)
        {
            down_ = pressed_ = true;
            dragging_ = false;
            touch_ = touch;
            x0_ = x;
            y0_ = y;
            lastY_ = y;
            lastX_ = x;
            acc_ = accX_ = 0.0f; // a new touch starts with nothing pending
            t0_ = t;
            vel_ = 0.0f;
            fling_ = 0.0f; // a finger on a flung list stops it
        }
        else if (down && down_)
        {
            float dy = y - lastY_, dx = x - lastX_;
            if (!dragging_ && (std::fabs(x - x0_) > slop || std::fabs(y - y0_) > slop))
            {
                dragging_ = true;
                dy = y - y0_; // the list follows the finger from where it went down
                dx = x - x0_;
            }
            lastX_ = x;
            if (dragging_)
            {
                acc_ -= dy;
                accX_ -= dx;
                if (dt > 0.0f)
                    vel_ = 0.6f * vel_ + 0.4f * (-dy / dt);
            }
            lastY_ = y;
        }
        else if (!down && down_)
        {
            down_ = false;
            if (!dragging_ && x > kNowhere && !(touch_ && t - t0_ > kTapTime)) // (no place: the system took the finger away)
                tapped_ = true;
            if (false && dragging_ && std::fabs(vel_) > kFlingMin * slop) // [sa] no inertia: a drag stops where the finger stops
                fling_ = std::clamp(vel_, -kFlingMax * slop, kFlingMax * slop);
            dragging_ = false;
        }
        else if (fling_ != 0.0f && dt > 0.0f)
        {
            acc_ += fling_ * dt;
            fling_ *= std::exp(-kFlingDecay * dt);
            if (std::fabs(fling_) < kFlingStop * slop)
                fling_ = 0.0f;
        }
        lastT_ = t;
    }

    int Gesture::takeRows(float rowH)
    {
        if (rowH <= 0.0f)
            return 0;
        const int n = static_cast<int>(acc_ / rowH); // toward zero: the rest waits for more
        acc_ -= static_cast<float>(n) * rowH;
        return n;
    }

    float Gesture::takePixels()
    {
        const float v = acc_;
        acc_ = 0.0f;
        return v;
    }

    float Gesture::takePixelsX()
    {
        const float v = accX_;
        accX_ = 0.0f;
        return v;
    }

    RowRects layoutRow(Kind kind, float x0, float y0, float x1, float y1, float fs, float target, float valueW, bool controls, bool go)
    {
        RowRects r;
        r.row = {x0, y0, x1, y1};
        const float h = y1 - y0;
        const float sq = std::max(std::min(h, fs * 2.4f), target); // an arrow / Go: a touch target at least, not wider for a tall (wrapped) row
        const float gap = fs * 0.25f;
        float right = x1;
        auto take = [&](float w) {
            Rect q{right - w, y0, right, y1};
            right -= w + gap;
            return q;
        };
        switch (kind)
        {
        case Kind::Toggle:
            // the switch is always there; with its controls shown (touch) it is wider than a touch target
            r.sw = take(controls ? std::max(fs * 2.4f, sq * 1.3f) : fs * 2.4f);
            break;
        case Kind::ToggleGo:
            r.sw = take(controls ? std::max(fs * 2.4f, sq * 1.3f) : fs * 2.4f);
            r.go = take(controls ? sq : fs * 1.2f); // the chevron, left of the switch
            break;
        case Kind::Value:
        case Kind::ValueAction:
            if (kind == Kind::ValueAction && go)
                r.go = take(std::max(sq, fs * 2.6f));
            if (controls)
            {
                r.right = take(sq);
                r.value = take(std::max(valueW + fs * 0.4f, fs * 2.0f));
                r.left = take(sq);
            }
            else
                r.value = take(valueW);
            break;
        case Kind::Sub:
            r.go = take(controls ? sq : fs * 1.2f); // the chevron
            if (valueW > 0.0f)
                r.value = take(valueW);
            break;
        case Kind::Action:
        case Kind::Key:
            if (go)
                r.go = take(std::max(sq, fs * 2.6f));
            if (valueW > 0.0f)
                r.value = take(valueW);
            break;
        case Kind::Info:
            if (valueW > 0.0f)
                r.value = take(valueW);
            break;
        }
        r.labelRight = right;
        return r;
    }

    Part hit(const RowRects &r, Kind kind, float x, float y)
    {
        if (!r.row.contains(x, y))
            return Part::None;
        auto in = [&](const Rect &q) { return !q.empty() && x >= q.x0 && x < q.x1; }; // the whole row's height
        if ((kind == Kind::Value || kind == Kind::ValueAction) && in(r.left))
            return Part::Left;
        if ((kind == Kind::Value || kind == Kind::ValueAction) && in(r.right))
            return Part::Right;
        if ((kind == Kind::Toggle || kind == Kind::ToggleGo) && in(r.sw))
            return Part::Switch;
        if (in(r.go))
            return Part::Go;
        return Part::Row;
    }

    Do decide(Kind kind, Part part, bool selected)
    {
        switch (part)
        {
        case Part::None: return Do::Nothing;
        case Part::Left: return kind == Kind::Value || kind == Kind::ValueAction ? Do::Left : Do::Select;
        case Part::Right: return kind == Kind::Value || kind == Kind::ValueAction ? Do::Right : Do::Select;
        case Part::Switch: return kind == Kind::Toggle || kind == Kind::ToggleGo ? Do::Toggle : Do::Select;
        case Part::Go:
            if (kind == Kind::Sub || kind == Kind::ToggleGo || kind == Kind::Action || kind == Kind::ValueAction || kind == Kind::Key)
                return Do::Activate;
            return Do::Select;
        case Part::Row:
            if (kind == Kind::Sub || kind == Kind::ToggleGo)
                return Do::Activate;
            if (kind == Kind::Action || kind == Kind::ValueAction || kind == Kind::Key)
                return selected ? Do::Activate : Do::Select;
            return Do::Select; // a value or a switch never changes from its label
        }
        return Do::Nothing;
    }
}
