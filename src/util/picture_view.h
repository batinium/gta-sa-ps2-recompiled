// [core] What a host overlay needs to stand over something in the game's world: a camera's view and where a point of the world is in its
// picture, and the two recorded game frames around the picture on screen (the game thread is ahead of it) with their blend. No game's own
// addresses. San Andreas: sa_camview.h, sa_overlaysync.h; Bully: net_places.cpp. Checked by tools/overlaymath_check.py.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numeric>

namespace sa_view
{
    struct View
    {
        float right[3], fwd[3], up[3], pos[3];
        float tanH = 0.7f, tanV = 0.5f;
        int mode = 0;
        bool ok = false;
    };

    // world point p in the camera frame of `v` (any view with float right / fwd / up / pos [3]: View, sa_popspawn's):
    // r = p - pos, x along right, y along fwd (the depth), z along up
    template <class V>
    inline void toCamera(const V &v, const float p[3], float r[3], float &x, float &y, float &z)
    {
        r[0] = p[0] - v.pos[0], r[1] = p[1] - v.pos[1], r[2] = p[2] - v.pos[2];
        x = r[0] * v.right[0] + r[1] * v.right[1] + r[2] * v.right[2];
        y = r[0] * v.fwd[0] + r[1] * v.fwd[1] + r[2] * v.fwd[2];
        z = r[0] * v.up[0] + r[1] * v.up[1] + r[2] * v.up[2];
    }

    // a world point on the picture (0..1, y down); false when it is behind (or within 0.2 of) the camera
    inline bool project(const View &v, const float p[3], float &sx, float &sy)
    {
        float r[3], x, y, z;
        toCamera(v, p, r, x, y, z);
        if (y < 0.2f)
            return false;
        sx = 0.5f + 0.5f * (x / y) / v.tanH;
        sy = 0.5f - 0.5f * (z / y) / v.tanV;
        return true;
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
