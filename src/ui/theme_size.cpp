// See theme_size.h.
#include "ui/theme_size.h"

#include <algorithm>
#include <cmath>

namespace ui::theme
{
    float referenceBody(const SizeInput &in)
    {
        const float h = std::max(1.0f, in.viewH), mm = std::max(1.0f, in.dpi) / 25.4f;
        return in.touchDevice ? std::max(2.25f * mm, h / 60.0f) : std::max(15.0f, h / 58.0f);
    }

    Sizes chooseSizes(const SizeInput &in)
    {
        Sizes s;
        const float h = std::max(1.0f, in.viewH), px = in.px > 0.0f ? in.px : 1.0f;
        if (in.scalePct >= 50 && in.scalePct <= 300)
            s.scale = static_cast<float>(in.scalePct) / 100.0f;
        const float body = std::clamp(referenceBody(in) * s.scale, 8.0f, std::max(8.0f, h / 13.0f));
        auto rnd = [&](float v) { return std::max(px, std::round(v / px) * px); };
        s.body = rnd(body);
        s.small = rnd(body * 0.86f);
        s.title = rnd(body * 1.25f);
        return s;
    }
}
