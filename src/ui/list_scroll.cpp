// See list_scroll.h. Plain C++, no Dear ImGui.
#include "ui/list_scroll.h"

#include <algorithm>
#include <cmath>

namespace ui::list
{
    void Layout::clear()
    {
        count_ = 0;
        uniformH_ = 0.0f;
        ends_.clear();
        explicit_ = false;
    }

    void Layout::uniform(int n, float h)
    {
        clear();
        count_ = std::max(0, n);
        uniformH_ = std::max(0.0f, h);
    }

    void Layout::makeExplicit()
    {
        if (explicit_)
            return;
        ends_.resize(static_cast<size_t>(count_));
        for (int i = 0; i < count_; ++i)
            ends_[static_cast<size_t>(i)] = uniformH_ * static_cast<float>(i + 1);
        explicit_ = true;
    }

    int Layout::add(float h)
    {
        const float t = total();
        makeExplicit();
        ends_.push_back(t + std::max(0.0f, h));
        return count_++;
    }

    float Layout::top(int i) const
    {
        if (i <= 0 || count_ == 0)
            return 0.0f;
        i = std::min(i, count_);
        return explicit_ ? ends_[static_cast<size_t>(i - 1)] : uniformH_ * static_cast<float>(i);
    }

    float Layout::bottom(int i) const
    {
        if (count_ == 0)
            return 0.0f;
        i = std::clamp(i, 0, count_ - 1);
        return explicit_ ? ends_[static_cast<size_t>(i)] : uniformH_ * static_cast<float>(i + 1);
    }

    float Layout::total() const
    {
        if (count_ == 0)
            return 0.0f;
        return explicit_ ? ends_.back() : uniformH_ * static_cast<float>(count_);
    }

    int Layout::indexAt(float y) const
    {
        if (count_ == 0 || y < 0.0f || y >= total())
            return -1;
        if (!explicit_)
            return uniformH_ > 0.0f ? std::min(count_ - 1, static_cast<int>(y / uniformH_)) : -1;
        return static_cast<int>(std::upper_bound(ends_.begin(), ends_.end(), y) - ends_.begin());
    }

    ListView::ListView(const touchmenu::Rect &view, const Layout &layout, float &off) : view_(view), layout_(layout), off_(&off)
    {
        clamp();
    }

    float ListView::maxOffset() const { return std::max(0.0f, contentH() - viewH()); }

    void ListView::clamp() { *off_ = std::clamp(*off_, 0.0f, maxOffset()); }

    void ListView::setOffset(float px)
    {
        *off_ = px;
        clamp();
    }

    void ListView::scrollBy(float px) { setOffset(*off_ + px); }

    int ListView::itemAt(float x, float y) const
    {
        if (!view_.contains(x, y))
            return -1;
        return layout_.indexAt(y - view_.y0 + *off_);
    }

    void ListView::visible(int &first, int &last) const
    {
        if (layout_.size() == 0)
        {
            first = 0; // an empty range: `for (i = first; i <= last; ++i)` runs zero times
            last = -1;
            return;
        }
        first = layout_.indexAt(std::max(0.0f, *off_));
        last = layout_.indexAt(std::min(contentH() - 0.01f, *off_ + viewH() - 0.01f));
        if (first < 0)
            first = 0;
        if (last < 0)
            last = layout_.size() - 1;
    }

    int ListView::firstIndex() const
    {
        if (layout_.size() == 0)
            return 0;
        const int i = layout_.indexAt(std::max(0.0f, *off_ + 0.5f));
        if (i < 0)
            return 0;
        return layout_.top(i) + 0.5f < *off_ ? std::min(i + 1, layout_.size() - 1) : i; // a row cut at the top is not "the top row"
    }

    void ListView::ensureVisible(int first, int last, float margin)
    {
        if (layout_.size() == 0)
            return;
        first = std::clamp(first, 0, layout_.size() - 1);
        last = std::clamp(last, first, layout_.size() - 1);
        const float t = layout_.top(first) - margin, b = layout_.bottom(last) + margin;
        if (b - t >= viewH()) // taller than the window: the top of the first
            setOffset(layout_.top(first));
        else if (t < *off_)
            setOffset(t);
        else if (b > *off_ + viewH())
            setOffset(b - viewH());
        else
            clamp();
    }

    void ListView::thumb(float &first, float &shown, float &total) const
    {
        first = *off_;
        shown = viewH();
        total = contentH();
    }

    bool ListView::drag(touchmenu::Gesture &g, const touchmenu::Rect &region)
    {
        if (!region.contains(g.downX(), g.downY()))
            return false;
        const float px = g.takePixels();
        if (px == 0.0f)
            return false;
        const float before = *off_;
        scrollBy(px);
        return *off_ != before;
    }

    bool ListView::dragBar(touchmenu::Gesture &g, float width, float pages, float outside)
    {
        const touchmenu::Rect edge{view_.x1 - width, view_.y0, view_.x1 + outside, view_.y1};
        if (!scrolls() || contentH() < viewH() * pages || !edge.contains(g.downX(), g.downY()))
            return false;
        if (!g.held())
        {
            g.stopFling(); // the bar stays where it was let go
            return false;
        }
        scrollBy(-g.takePixels() * contentH() / viewH()); // the finger down by a tenth of the window: a tenth of the list
        return true;
    }

    bool ListView::wheel(float notches, float step, float x, float y)
    {
        if (notches == 0.0f || !view_.contains(x, y))
            return false;
        const float before = *off_;
        scrollBy(notches * step);
        return *off_ != before;
    }

    bool dragX(touchmenu::Gesture &g, const touchmenu::Rect &region, float content, float viewW, float &off)
    {
        if (!region.contains(g.downX(), g.downY()))
            return false;
        const float px = g.takePixelsX();
        if (px == 0.0f)
            return false;
        const float before = off;
        off = std::clamp(off + px, 0.0f, std::max(0.0f, content - viewW));
        return off != before;
    }

    void ensureVisibleX(float l, float r, float content, float viewW, float &off)
    {
        if (l < off)
            off = l;
        if (r > off + viewW)
            off = r - viewW;
        off = std::clamp(off, 0.0f, std::max(0.0f, content - viewW));
    }
}
