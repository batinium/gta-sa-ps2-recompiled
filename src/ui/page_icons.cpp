// See page_icons.h.
#include "ui/page_icons.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <iterator>

namespace ui::pageicons
{
    namespace
    {
        // Strokes on a grid of 24: l open and z closed line through points, o circle (centre, radius), a arc (centre, radius, from, sweep in degrees)
        struct Icon
        {
            const char *key, *strokes;
        };
        constexpr Icon kIcons[] = {
            // a cog
            {"settings", "o 12 12 3 o 12 12 7 l 19.3 12 21.6 12 l 17.16 17.16 18.79 18.79 l 12 19.3 12 21.6 l 6.84 17.16 5.21 18.79 l 4.7 12 2.4 12 l 6.84 6.84 5.21 5.21 l 12 4.7 12 2.4 l 17.16 6.84 18.79 5.21"},
            // sliders
            {"trainer", "l 3 5.5 13.2 5.5 l 17.8 5.5 21 5.5 o 15.5 5.5 2.3 l 3 12 5.7 12 l 10.3 12 21 12 o 8 12 2.3 l 3 18.5 11.7 18.5 l 16.3 18.5 21 18.5 o 14 18.5 2.3"},
            // two people
            {"multiplayer", "o 9 8 3.6 a 9 20.5 6.5 180 180 l 2.5 20.5 15.5 20.5 a 15.2 8 3.4 285 150 a 14.7 20.5 6.5 296 64 l 18.6 20.5 21.2 20.5"},
            // a cup
            {"achievements", "z 7 3.5 17 3.5 17 9.5 14.5 12.8 9.5 12.8 7 9.5 l 7 5.5 3.5 5.5 3.5 8.2 7.2 10.2 l 17 5.5 20.5 5.5 20.5 8.2 16.8 10.2 "
                             "l 12 12.8 12 17.5 l 8.5 20.5 15.5 20.5 l 9.5 17.5 14.5 17.5"},
            // a floppy disk
            {"quicksave", "z 4.5 4.5 16 4.5 19.5 8 19.5 19.5 4.5 19.5 l 8 4.5 8 9 15 9 15 4.5 l 7.5 19.5 7.5 14 16.5 14 16.5 19.5"},
            // an arrow back round to where it was
            {"quickload", "a 12 12.5 7.8 215 275 l 4.6 3.6 5.4 8.3 10.2 7.8"},
            // a camera
            {"screenshot", "z 3 8 7.5 8 9.5 5 14.5 5 16.5 8 21 8 21 19.5 3 19.5 o 12 13.5 3.6"},
            {"fastforward", "z 3.5 5.5 11.5 12 3.5 18.5 z 12.5 5.5 20.5 12 12.5 18.5"},
        };
    }

    bool draw(ImDrawList *dl, const char *key, float cx, float cy, float size, ImU32 col)
    {
        const auto *icon = std::find_if(std::begin(kIcons), std::end(kIcons), [key](const Icon &i) { return key && !std::strcmp(i.key, key); });
        if (icon == std::end(kIcons))
            return false;
        const float k = size / 24.0f, thick = std::max(1.5f, 1.9f * k), degree = 3.14159265f / 180.0f;
        const auto at = [&](float x, float y) { return ImVec2(cx + (x - 12.0f) * k, cy + (y - 12.0f) * k); };
        for (const char *s = icon->strokes; *s;)
        {
            const char kind = *s++;
            float v[16];
            int n = 0;
            for (char *end = nullptr; n < 16; s = end)
            {
                const float value = std::strtof(s, &end);
                if (end == s)
                    break;
                v[n++] = value;
            }
            while (*s == ' ')
                ++s;
            if (kind == 'o')
                dl->AddCircle(at(v[0], v[1]), v[2] * k, col, 0, thick);
            else if (kind == 'a')
                dl->PathArcTo(at(v[0], v[1]), v[2] * k, v[3] * degree, (v[3] + v[4]) * degree);
            else
                for (int i = 0; i + 1 < n; i += 2)
                    dl->PathLineTo(at(v[i], v[i + 1]));
            if (kind != 'o')
                dl->PathStroke(col, kind == 'z' ? ImDrawFlags_Closed : ImDrawFlags_None, thick);
        }
        return true;
    }
}
