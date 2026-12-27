// See stats_bar_core.h.
#include "ui/stats_bar_core.h"

#include "ui/gametext.h"
#include "util/strfmt.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace ui::statsbar
{
    namespace
    {
        constexpr int kKeep = 20; // updates (ten seconds) an unused digit's room stays

        enum Field
        {
            Fps,
            Real,
            Frame,
            Worst,
            Gpu,
            Hz,
        };

        Level rateLevel(const Numbers &n)
        {
            if (n.wanted <= 0.0 || n.fps < 1.0) // (no picture at all: a movie, a load)
                return Level::Plain;
            return n.fps < n.wanted * 0.6 ? Level::Bad : n.fps < n.wanted * 0.85 ? Level::Low : Level::Plain;
        }
    }

    void Line::number(int field, double v, bool tenths, const std::string &before, const std::string &after, bool joined, Level level)
    {
        Piece p;
        p.before = before, p.after = after, p.joined = joined, p.level = level;
        p.value = sa_str::fmt(tenths ? "%.1f" : "%.0f", std::max(0.0, v));
        const int whole = static_cast<int>(p.value.find('.') == std::string::npos ? p.value.size() : p.value.find('.'));
        Room &r = m_room[field];
        const int need = std::max(whole, tenths ? 1 : 2);
        r.idle = need < r.digits ? r.idle + 1 : 0;
        if (need > r.digits || r.idle > kKeep)
            r.digits = need, r.idle = 0;
        p.digits = r.digits;
        m_pieces.push_back(std::move(p));
    }

    const std::vector<Piece> &Line::update(const Numbers &n, bool detailed)
    {
        using ui::gametext::tr;
        m_pieces.clear();
        const Level now = rateLevel(n), before = std::exchange(m_rate, now);
        number(Fps, n.fps, false, "", "fps", false, std::min(now, before));
        if (!detailed)
            return m_pieces;
        const auto word = [&](std::string value, Level level = Level::Plain) {
            Piece p;
            p.value = std::move(value), p.level = level;
            m_pieces.push_back(std::move(p));
        };
        if (n.realFps > 0.0)
        {
            number(Real, n.realFps, false, "", tr("real"), true);
            word(n.maker + sa_str::fmt(" FG %dx", n.times));
        }
        else if (n.paused)
            word(tr("FG paused: low frame rate"), Level::Low);
        if ((n.realFps > 0.0 || n.paused) && n.screenHz > 0.0)
            number(Hz, n.screenHz, false, "", "Hz");
        if (n.frameMs > 0.0)
        {
            number(Frame, n.frameMs, true, "", "ms");
            if (n.worstMs > 0.0)
                number(Worst, n.worstMs, true, "max", "", true);
        }
        if (n.gpuMs >= 0.0)
            number(Gpu, n.gpuMs, true, "GPU", "ms");
        if (n.heat >= 0)
            word(n.heat == 0 ? tr("cool") : n.heat == 1 ? tr("warm") : n.heat == 2 ? tr("hot") : tr("too hot"),
                 n.heat >= 3 ? Level::Bad : n.heat == 2 ? Level::Low : Level::Plain);
        if (n.battery >= 0)
        {
            word(sa_str::fmt("%d", n.battery), n.battery <= 10 ? Level::Bad : n.battery <= 20 ? Level::Low : Level::Plain);
            m_pieces.back().after = "%", m_pieces.back().battery = std::min(n.battery, 100);
        }
        return m_pieces;
    }

    std::string Line::text() const
    {
        std::string out;
        for (const Piece &p : m_pieces)
        {
            out += out.empty() ? "" : p.joined ? " " : " | ";
            out += p.battery >= 0 ? "battery " : p.before.empty() ? "" : p.before + " ";
            out += p.value;
            out += p.after.empty() ? "" : p.after == "%" ? "%" : " " + p.after;
            out += p.level == Level::Bad ? " (red)" : p.level == Level::Low ? " (amber)" : "";
        }
        return out;
    }

    double wantedRate(int cap, double screenHz)
    {
        if (cap > 0)
            return cap;
        return screenHz > 0.0 ? std::min(screenHz, 60.0) : 60.0;
    }

    float stripTextSize(float viewHeight, float mm, float pixel, bool touchDevice, int size)
    {
        const float medium = touchDevice ? std::max(2.0f * mm, viewHeight / 60.0f) : std::max(13.0f, viewHeight * 0.016f);
        const float wanted = medium * (size == Small ? 0.8f : size == Large ? 1.4f : 1.0f);
        const float px = std::max(pixel, 0.01f);
        return std::max(px, std::round(std::max(wanted, 10.0f) / px) * px);
    }

    Rect Placer::place(int corner, float w, float h, const Rect &area, const Taken &taken)
    {
        const auto at = [&](int c) {
            const bool bottom = c == BottomLeft || c == BottomRight;
            const float l = c == TopCentre ? std::round(0.5f * (area.l + area.r - w)) : c == TopRight || c == BottomRight ? area.r - w : area.l;
            const float t = bottom ? area.b - h : area.t;
            return Rect{l, t, l + w, t + h};
        };
        const auto isFree = [&](const Rect &r) { return !taken || !taken(r); };
        const auto down = [&](Rect r, float end, Rect &out) { // the first free place below
            for (const float step = std::max(1.0f, h * 0.5f); r.b <= end; r = r.moved(0.0f, step))
                if (isFree(r))
                    return out = r, true;
            return false;
        };
        if (corner != m_corner)
            m_corner = m_spot = corner;
        m_fits = true;
        if (m_spot != Off && m_spot != TopCentre && isFree(at(m_spot)))
            return at(m_spot);
        Rect found;
        if ((m_spot == TopCentre || corner == TopCentre) && down(at(TopCentre), area.t + (area.b - area.t) * 0.25f, found))
            return m_spot = TopCentre, found; // under the buttons of the top row
        static constexpr int kNext[6][4] = {{},
                                            {TopLeft, TopRight, BottomLeft, BottomRight},
                                            {TopRight, TopLeft, BottomRight, BottomLeft},
                                            {BottomLeft, BottomRight, TopLeft, TopRight},
                                            {BottomRight, BottomLeft, TopRight, TopLeft},
                                            {TopLeft, TopRight, BottomLeft, BottomRight}};
        for (const int c : kNext[std::clamp(corner, 0, 5)])
            if (c != Off && isFree(at(c)))
                return at(m_spot = c);
        m_spot = Off;
        if (down(at(TopRight), area.b, found))
            return found;
        const auto along = [&](int c) { // a gap between the buttons, from this corner to the other end of its edge
            const float step = std::max(1.0f, h * 0.5f) * (at(c).l > area.l ? -1.0f : 1.0f);
            for (Rect r = at(c); r.l >= area.l && r.r <= area.r; r = r.moved(step, 0.0f))
                if (isFree(r))
                    return found = r, true;
            return false;
        };
        const bool low = corner == BottomLeft || corner == BottomRight, left = corner == TopLeft || corner == BottomLeft;
        if (along(low ? (left ? BottomLeft : BottomRight) : left ? TopLeft : TopRight) || along(low ? (left ? TopLeft : TopRight) : left ? BottomLeft : BottomRight))
            return found;
        m_fits = false;
        return at(corner); // nothing is free: where the player put it
    }

    void setTimes(Numbers &n, double longestMs)
    {
        const double rate = n.realFps > 0.0 ? n.realFps : n.fps;
        n.frameMs = rate > 0.0 ? 1000.0 / rate : 0.0;
        n.worstMs = rate > 0.0 ? std::max(longestMs, n.frameMs) : 0.0;
    }

    void Meter::start(uint64_t count, double now)
    {
        m_first = m_last = count;
        m_since = m_lastAt = now;
        m_worst = 0.0;
    }

    void Meter::frame(uint64_t count, double now)
    {
        if (count == m_last)
            return;
        m_worst = std::max(m_worst, (now - m_lastAt) * 1000.0 / static_cast<double>(count - m_last));
        m_last = count, m_lastAt = now;
    }

    void Meter::take(double now, Numbers &into)
    {
        const double seconds = now - m_since, pictures = static_cast<double>(m_last - m_first);
        into.fps = seconds > 0.0 ? pictures / seconds : 0.0;
        into.frameMs = pictures > 0.0 ? seconds * 1000.0 / pictures : 0.0;
        into.worstMs = m_worst;
        m_first = m_last, m_since = now, m_worst = 0.0;
    }
}
