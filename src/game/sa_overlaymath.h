// [sa] Pure math of the host overlays anchored to the world (F3 Target / Boxes pages, the aim health bar), header-only standard
// C++ so tools/tests/overlaymath_test.cpp checks it headless (tools/overlaymath_check.py):
// - rayBox: a ray against an entity's box in the entity's own axes, with where it enters / leaves and whether the ray starts
//   inside (the camera inside a traffic light's box: before, that was a hit at distance 0 and the Target page showed it);
// - bracket / blend (util/picture_view.h): the two recorded game frames around the game time the picture shows (the frame interpolation shows a
//   blend of the previous game frame and the newest one) and the blend of two matrices (sa_overlaysync.h).
#pragma once

#include "util/picture_view.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace gtasa::overlaymath
{
    // where the ray o + t d (t >= 0) meets the box lo..hi (grown by margin) placed at pos with the axes ax[0..2] (rows of the
    // entity's matrix: right, forward, up): tIn / tOut along the ray, inside = o lies in the box (then tIn = 0)
    struct BoxHit
    {
        bool hit = false, inside = false;
        float tIn = 0.0f, tOut = 0.0f;
    };
    inline BoxHit rayBoxHit(const float o[3], const float d[3], const float pos[3], const float *const ax[3], const float lo[3], const float hi[3],
                         float margin)
    {
        BoxHit h;
        const float rel[3] = {o[0] - pos[0], o[1] - pos[1], o[2] - pos[2]};
        float t0 = 0.0f, t1 = 1e9f;
        bool inside = true;
        for (int i = 0; i < 3; ++i)
        {
            const float oi = rel[0] * ax[i][0] + rel[1] * ax[i][1] + rel[2] * ax[i][2];
            const float di = d[0] * ax[i][0] + d[1] * ax[i][1] + d[2] * ax[i][2];
            const float l = lo[i] - margin, u = hi[i] + margin;
            inside = inside && oi >= l && oi <= u;
            if (std::fabs(di) < 1e-6f)
            {
                if (oi < l || oi > u)
                    return h;
                continue;
            }
            float a = (l - oi) / di, b = (u - oi) / di;
            if (a > b)
                std::swap(a, b);
            t0 = std::max(t0, a);
            t1 = std::min(t1, b);
            if (t0 > t1)
                return h;
        }
        h.hit = true;
        h.inside = inside;
        h.tIn = t0;
        h.tOut = t1;
        return h;
    }

    // the depth along the unit ray d from o of the point p (where p is nearest to the ray)
    inline float depthOn(const float o[3], const float d[3], const float p[3])
    {
        return (p[0] - o[0]) * d[0] + (p[1] - o[1]) * d[1] + (p[2] - o[2]) * d[2];
    }

    // the two recorded frames around the picture's time and the blend of two matrices: shared with Bully's overlays
    using sa_view::Bracket, sa_view::bracket, sa_view::Rows, sa_view::dotRows, sa_view::apart, sa_view::blend;
}
