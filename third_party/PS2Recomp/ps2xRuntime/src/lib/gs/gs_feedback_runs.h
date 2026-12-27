// [stories] Draws that sample their own render target (gs_hw.cpp execute). A draw call reads one copy of the target, taken before it; on
// the GS each sprite sees what the ones before it wrote. One call and one copy per sprite is always right, but each copy moves the whole
// picture and interrupts the render pass (Liberty City's full-screen self-copy in 20 strips: 20 copies a frame). Sprites that neither read
// nor write a pixel an earlier one of the run wrote can share a copy: runLength says how many, with the arithmetic of gs_draw.hlsl.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace feedbackruns
{
    struct Axis
    {
        float scale = 1.0f;       // target pixels per PS2 pixel
        float centre = 0.5f;      // gsPixelCentreOffset()
        float origin = 0.0f;      // where the texture starts in the target, PS2 pixels
        uint32_t size = 0;        // of the texture, texels
        uint32_t wrap = 0;        // GS WMS / WMT: 0 repeat, 1 clamp, 2 region clamp, 3 region repeat
        uint32_t mn = 0, mx = 0;  // the region
    };
    struct State
    {
        Axis x, y;
        bool texels = true; // S, T are texels (FST)
        bool linear = false;
        bool full = false;  // rtFull 1: read at the target's own resolution
    };

    struct Span // target pixels, both ends included
    {
        int lo = 0, hi = -1;
        bool meets(const Span &o) const { return lo <= o.hi && o.lo <= hi; }
    };
    struct Side // one axis of a sprite: position and texel at its two edges
    {
        float a = 0, b = 0, ta = 0, tb = 0; // a <= b
    };
    struct Sprite
    {
        Side x, y;
    };

    // how far a rasteriser may move an edge (it snaps to 1/256 pixel or 1/16 at the coarsest), and an interpolated coordinate be off
    constexpr double kSnap = 1.0 / 16.0, kTexel = 1.0 / 256.0;

    // the pixels whose centre is between the edges, the edges moved by da / db pixels
    inline Span covered(const Side &s, const Axis &ax, double da, double db)
    {
        const auto first = [&](double e, double d) { return static_cast<int>(std::ceil((e + ax.centre) * ax.scale - 0.5 + d)); };
        return {first(s.a, da), first(s.b, db) - 1};
    }

    // a texel after the wrap mode; false: the read may land anywhere in the texture
    inline bool wrapped(int &t, const Axis &ax)
    {
        const int size = static_cast<int>(ax.size);
        if (ax.wrap == 1u)
            t = std::clamp(t, 0, size - 1);
        else if (ax.wrap == 2u && ax.mn <= ax.mx)
            t = std::clamp(t, static_cast<int>(ax.mn), static_cast<int>(ax.mx));
        else if (ax.wrap != 0u || t < 0 || t >= size)
            return false;
        return true;
    }

    // the target pixels a read of the covered pixels `px` takes (fetchTexel, fetchRtFull); false: not known
    inline bool readBy(const Side &s, const Axis &ax, const State &st, const Span &px, Span &out)
    {
        if (!(s.b > s.a) || !(ax.scale > 0.0f) || !ax.size)
            return false;
        const auto texel = [&](int p) {
            const double g = (p + 0.5) / ax.scale - ax.centre;
            return s.ta + (static_cast<double>(s.tb) - s.ta) * (g - s.a) / (static_cast<double>(s.b) - s.a);
        };
        const double u0 = texel(px.lo), u1 = texel(px.hi);
        const double lo = std::min(u0, u1) - kTexel, hi = std::max(u0, u1) + kTexel;
        const auto pixel = [&](double u, int tap, bool upper, int &at) {
            if (st.full)
            {
                const double h = (u + ax.origin) * ax.scale;
                const int c = static_cast<int>(std::floor(st.linear ? h - 0.5 : h)) + tap;
                int t = static_cast<int>(std::floor((c + 0.5) / ax.scale - ax.origin));
                const int was = t;
                if (!wrapped(t, ax))
                    return false;
                const double e = t + static_cast<double>(ax.origin);
                const int first = static_cast<int>(std::ceil(e * ax.scale - 0.5)), last = static_cast<int>(std::ceil((e + 1.0) * ax.scale - 0.5)) - 1;
                at = t == was ? c : upper ? std::max(first, last) : first; // below 1x a texel may have no pixel of its own
                return true;
            }
            int t = static_cast<int>(std::floor(st.linear ? u - 0.5 : u)) + tap;
            if (!wrapped(t, ax))
                return false;
            at = static_cast<int>((t + static_cast<double>(ax.origin) + 0.5) * ax.scale);
            return true;
        };
        return pixel(lo, 0, false, out.lo) && pixel(hi, st.linear ? 1 : 0, true, out.hi);
    }

    // two triangles that are one upright rectangle with S following x and T following y
    template <class V>
    bool spriteOf(const V *v, const State &st, Sprite &out)
    {
        const float su = st.texels ? 1.0f : static_cast<float>(st.x.size), sv = st.texels ? 1.0f : static_cast<float>(st.y.size);
        if (!st.texels && v[0].q == 0.0f)
            return false;
        float x0 = v[0].x, x1 = x0, y0 = v[0].y, y1 = y0;
        for (int i = 1; i < 6; ++i)
        {
            x0 = std::min(x0, v[i].x), x1 = std::max(x1, v[i].x);
            y0 = std::min(y0, v[i].y), y1 = std::max(y1, v[i].y);
            if (!st.texels && v[i].q != v[0].q)
                return false;
        }
        if (!(x1 > x0) || !(y1 > y0))
            return false;
        bool have[4] = {};
        float s[2] = {}, t[2] = {};
        const auto same = [](float a, float b) { return std::fabs(a - b) <= 1.0f / 512.0f; };
        for (int k = 0; k < 6; k += 3)
        {
            unsigned corners = 0;
            for (int i = k; i < k + 3; ++i)
            {
                const int r = v[i].x == x1, b = v[i].y == y1;
                if ((!r && v[i].x != x0) || (!b && v[i].y != y0))
                    return false;
                const float q = st.texels ? 1.0f : v[i].q;
                const float ts = v[i].s / q * su, tt = v[i].t / q * sv;
                if ((have[r] && !same(s[r], ts)) || (have[2 + b] && !same(t[b], tt)))
                    return false;
                s[r] = ts, t[b] = tt, have[r] = have[2 + b] = true;
                corners |= 1u << (r + 2 * b);
            }
            if (corners != 7u && corners != 11u && corners != 13u && corners != 14u)
                return false; // a triangle without area
        }
        out = {{x0, x1, s[0], s[1]}, {y0, y1, t[0], t[1]}};
        return true;
    }

    // can `cur` keep away from what `prev` wrote on this axis?
    inline bool apart(const Side &prev, const Side &cur, const Axis &ax, const State &st)
    {
        if (!(prev.b <= cur.a || cur.b <= prev.a)) // both write there
            return false;
        const bool after = prev.b == cur.a, before = cur.b == prev.a;
        // a shared edge is snapped the same way for both, whichever way; other edges on their own
        for (const double d : {-kSnap, 0.0, kSnap})
        {
            const Span w = covered(prev, ax, before ? d : -kSnap, after ? d : kSnap);
            const Span p = covered(cur, ax, after ? d : -kSnap, before ? d : kSnap);
            Span r;
            if (w.hi < w.lo || p.hi < p.lo)
                continue;
            if (p.meets(w) || !readBy(cur, ax, st, p, r) || r.meets(w))
                return false;
        }
        return true;
    }

    // vertices from `first` on that one copy of the target serves (a multiple of 6, at least 6)
    template <class V>
    uint32_t runLength(const V *v, uint32_t count, const State &st, std::vector<Sprite> &seen)
    {
        constexpr size_t kMost = 128; // sprites compared with each other
        seen.clear();
        uint32_t n = 0;
        for (; n + 6u <= count && seen.size() < kMost; n += 6u)
        {
            Sprite s;
            if (!spriteOf(v + n, st, s))
                break;
            const bool free = std::all_of(seen.begin(), seen.end(), [&](const Sprite &p) { return apart(p.x, s.x, st.x, st) || apart(p.y, s.y, st.y, st); });
            if (!free)
                break;
            seen.push_back(s);
        }
        return std::max(n, 6u);
    }
}
