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

    Box placeFor(const Screen &s, float fs, bool sheet)
    {
        Box b;
        const float availW = s.x1 - s.x0, availH = s.y1 - s.y0;
        b.x0 = s.x0 + availW * 0.025f;
        b.x1 = s.x1;
        b.y0 = s.y0;
        b.y1 = s.y1;
        if (!(sheet && s.touch && availH > availW * 1.1f))
            return b;
        b.place = Place::Bottom;
        const float margin = std::round(fs * 0.3f);
        b.x0 = s.x0 + margin;
        b.x1 = s.x1 - margin;
        const float lo = s.y1 - availH * 0.72f, hi = s.y1 - availH * 0.40f;
        const float top = std::max(s.picY1 + margin, s.vpY0 + s.topInset);
        b.y0 = std::round(std::clamp(top, lo, hi));
        b.y1 = s.y1 - margin;
        return b;
    }
    const char *placeName(Place p) { return p == Place::Bottom ? "bottom" : "left"; }

    float freeCentreNdc(const Box &b, float panelX1, float picX0, float picX1)
    {
        if (b.place == Place::Bottom || picX1 <= picX0)
            return 0.0f;
        const float pr = std::clamp((panelX1 - picX0) / (picX1 - picX0), 0.0f, 0.8f); // the panel covers 0..pr of the picture
        return pr; // the free part's middle, (pr + 1) / 2, in NDC (2 x - 1)
    }
}
