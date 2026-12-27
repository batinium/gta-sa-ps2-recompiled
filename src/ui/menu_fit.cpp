// See menu_fit.h.
#include "ui/menu_fit.h"

#include <algorithm>
#include <cmath>

namespace ui::menufit
{
    Sizes sizes(Style st)
    {
        Sizes z;
        z.helpLines = 2; // one place for the help: two lines, whole sentences (the help card, when on, has the rest)
        if (st == Style::Compact)
        {
            z.row = 1.45f;
            z.pad = 0.55f;
            z.head = 2.3f;
            z.foot = 1.5f;
        }
        return z;
    }

    float touchTarget(float unit, float safeW, float safeH)
    {
        const float nominal = std::max(40.0f, 32.0f * std::max(0.0f, unit));
        // Like the touch controls, fit against the safe area. Keep at least three quarters of the
        // normal target so the arrows and switches remain practical to tap.
        const float fit = std::clamp(std::min(safeW, safeH) / std::max(1.0f, unit * 340.0f), 0.75f, 1.0f);
        return std::max(40.0f, nominal * fit);
    }

    namespace
    {
        // the content's width between lo and hi (not measured yet: hi), never more than 95 % of the safe width
        float fitIn(float need, float lo, float hi, float availW)
        {
            const float w = need > 0.0f ? std::clamp(std::round(need), std::round(lo), std::round(hi)) : std::round(hi);
            return std::min(w, availW * 0.95f);
        }
    } // namespace

    float pageWidth(float need, float fs, bool touch, float availW)
    {
        return fitIn(need, fs * (touch ? 18.0f : 15.0f), fs * (touch ? 27.0f : 24.0f), availW);
    }

    float settingsWidth(float need, float fs, bool touch, float availW, bool fit)
    {
        return fitIn(fit ? need : 0.0f, fs * (touch ? 20.0f : 18.0f), fs * (touch ? 32.0f : 30.0f), availW);
    }

    void Need::begin(const std::string &key)
    {
        if (key == key_)
            return;
        key_ = key;
        w_ = 0.0f;
    }
    void Need::add(float w) { w_ = std::max(w_, w); }
    Need &trainerNeed()
    {
        static Need n;
        return n;
    }

    Stack stackRows(const StackIn &in)
    {
        Stack s;
        const float rowH = std::max(1.0f, in.rowH);
        const float fixed = in.headH + in.footH + in.pad * 0.5f;
        const int most = std::max(1, std::min(in.maxRows, in.rows));
        const int want = std::max(1, std::min(in.minRows, most));
        auto fit = [&](float help) { return static_cast<int>(std::floor((in.room - fixed - help) / rowH + 1e-4f)); };
        s.helpH = std::max(in.helpWant, in.helpMin);
        if (fit(s.helpH) < want) // the help block gives the rows their room, down to one line
            s.helpH = std::max(in.helpMin, std::min(s.helpH, in.room - fixed - rowH * static_cast<float>(want)));
        s.shown = std::clamp(fit(s.helpH), 1, most);
        s.h = fixed + rowH * static_cast<float>(s.shown) + s.helpH;
        return s;
    }

    Stack stackRows(const StackIn &in, const std::vector<float> &heights)
    {
        if (heights.empty())
            return stackRows(in);
        Stack s;
        const int most = std::max(1, std::min({in.maxRows, in.rows, static_cast<int>(heights.size())}));
        const int want = std::max(1, std::min(in.minRows, most));
        auto height = [&](int n) {
            float h = 0.0f;
            for (int i = 0; i < n; ++i)
                h += std::max(1.0f, heights[static_cast<size_t>(i)]);
            return h;
        };
        const float fixed = in.headH + in.footH + in.pad * 0.5f;
        s.helpH = std::max(in.helpMin, std::min(std::max(in.helpWant, in.helpMin), in.room - fixed - height(want)));
        s.shown = 1;
        while (s.shown < most && fixed + s.helpH + height(s.shown + 1) <= in.room)
            ++s.shown;
        s.h = fixed + s.helpH + std::min(height(s.shown), std::max(0.0f, in.room - fixed - s.helpH));
        return s;
    }

    Box placeFor(const Screen &s, float fs, bool sheet)
    {
        Box b;
        const float availW = s.x1 - s.x0, availH = s.y1 - s.y0;
        b.x0 = s.x0 + availW * 0.025f;
        b.x1 = s.x1;
        b.y0 = s.y0;
        b.y1 = s.y1;
        const float margin = std::round(fs * 0.3f);
        if (s.responsive && s.touch && (!sheet || availH <= availW * 1.1f) && availH > 0.0f)
        {
            b.place = Place::Wide;
            b.x0 = s.x0 + margin;
            b.x1 = s.x1 - margin;
            b.y0 = std::clamp(std::max(s.y0 + margin, s.vpY0 + s.topInset), s.y0, s.y1);
            b.y1 = std::max(b.y0, s.y1 - margin);
            return b;
        }
        if (!(sheet && s.touch && availH > availW * 1.1f))
            return b;
        b.place = Place::Bottom;
        b.x0 = s.x0 + margin;
        b.x1 = s.x1 - margin;
        const float lo = s.y1 - availH * 0.72f, hi = s.y1 - availH * 0.40f;
        const float top = std::max(s.picY1 + margin, s.vpY0 + s.topInset);
        b.y0 = std::round(std::clamp(top, lo, hi));
        b.y1 = s.y1 - margin;
        // Preserve the picture where possible. On a short safe area, give the sheet room for five rows,
        // a header, a possible chip strip, and compact footer/help before covering more of the picture.
        if (s.responsive)
        {
            const float row = std::max(fs * 1.45f, s.target);
            const float desired = row * 7.0f + fs * 3.0f;
            const float first = std::max(s.y0 + margin, s.vpY0 + s.topInset);
            b.y0 = std::min(b.y1, std::max(first, std::min(b.y0, b.y1 - desired)));
        }
        return b;
    }
    const char *placeName(Place p) { return p == Place::Full ? "full" : p == Place::Wide ? "wide" : p == Place::Bottom ? "bottom" : "left"; }

    float freeCentreNdc(const Box &b, float panelX1, float picX0, float picX1)
    {
        if (b.place != Place::Left || picX1 <= picX0)
            return 0.0f;
        const float pr = std::clamp((panelX1 - picX0) / (picX1 - picX0), 0.0f, 0.8f); // the panel covers 0..pr of the picture
        return pr; // the free part's middle, (pr + 1) / 2, in NDC (2 x - 1)
    }
}
