// [sa] Pure math of the host overlays anchored to the world (F3 Target / Boxes pages, the aim health bar), header-only standard
// C++ so tools/tests/overlaymath_test.cpp checks it headless (tools/overlaymath_check.py):
// - rayBox: a ray against an entity's box in the entity's own axes, with where it enters / leaves and whether the ray starts
//   inside (the camera inside a traffic light's box: before, that was a hit at distance 0 and the Target page showed it);
// - bracket / blend: the two recorded game frames around the game time the picture shows (the frame interpolation shows a
//   blend of the previous game frame and the newest one) and the blend of two matrices (sa_overlaysync.h).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numeric>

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

    // The two recorded frames around `shown` in stamps[0..n) (ascending game times): a, b and the blend alpha (0 = a, 1 = b).
    // shown on a frame: a = b = that frame. ok = false when shown is 0 (unknown) or outside the recorded span.
    struct Bracket
    {
        bool ok = false;
        int a = -1, b = -1;
        float alpha = 1.0f;
    };
    inline Bracket bracket(const int64_t *stamps, int n, int64_t shown)
    {
        Bracket r;
        if (shown <= 0 || n <= 0 || shown < stamps[0] || shown > stamps[n - 1])
            return r;
        const int64_t *it = std::upper_bound(stamps, stamps + n, shown); // the first frame after shown
        const int b = static_cast<int>(it - stamps), a = b - 1;            // a: the last frame at or before shown (a >= 0)
        r.ok = true;
        if (stamps[a] == shown || b >= n)
        {
            r.a = r.b = a;
            return r;
        }
        r.a = a;
        r.b = b;
        r.alpha = static_cast<float>(double(shown - stamps[a]) / double(stamps[b] - stamps[a]));
        return r;
    }

    // a matrix as overlays use it: rows right, forward, up, position
    struct Rows
    {
        float m[4][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {0, 0, 0}};
    };

    // the dot product of two rows, and the distance between two points
    inline float dotRows(const float a[3], const float b[3]) { return std::inner_product(a, a + 3, b, 0.0f); }
    inline float apart(const float a[3], const float b[3])
    {
        const float d[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
        return std::sqrt(dotRows(d, d));
    }

    // a and b blended by t (0 = a): positions linearly, the axes linearly and then made unit length again (a frame apart they
    // turn by a few degrees at most). A jump (a teleport, a camera cut: the positions more than `cut` apart or an axis turned
    // by more than ~45 deg) is not blended: b, as the frame interpolation draws a cut as recorded.
    inline Rows blend(const Rows &a, const Rows &b, float t, float cut = 8.0f)
    {
        if (t >= 1.0f || apart(a.m[3], b.m[3]) > cut)
            return b;
        for (int r = 0; r < 3; ++r)
            if (dotRows(a.m[r], b.m[r]) < 0.7f * std::sqrt(dotRows(a.m[r], a.m[r]) * dotRows(b.m[r], b.m[r])))
                return b;
        if (t <= 0.0f)
            return a;
        Rows o;
        for (int r = 0; r < 4; ++r)
        {
            const float la = r < 3 ? std::sqrt(dotRows(a.m[r], a.m[r])) : 1.0f, lb = r < 3 ? std::sqrt(dotRows(b.m[r], b.m[r])) : 1.0f;
            for (int k = 0; k < 3; ++k)
                o.m[r][k] = a.m[r][k] + (b.m[r][k] - a.m[r][k]) * t;
            const float len = dotRows(o.m[r], o.m[r]);
            if (r < 3 && len > 1e-12f) // keep the blended length (a scaled matrix stays scaled)
            {
                const float want = la + (lb - la) * t, s = want / std::sqrt(len);
                for (int k = 0; k < 3; ++k)
                    o.m[r][k] *= s;
            }
        }
        return o;
    }
}
