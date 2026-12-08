// [sa] What the F3 Target page inspects (sa_dbgoverlay.cpp), header-only so tools/tests/overlaymath_test.cpp checks it headless.
// Before, the nearest box the crosshair's ray met won, from the camera on. The third-person camera looks over CJ's shoulder:
// an object between the camera and CJ, or one whose box holds the camera (a traffic light: its box spans the road with the
// arm), was met at distance 0, so the page showed it, boxed around the whole view, wherever the crosshair pointed (user's
// F9, lto15). Now, in order:
//   1. the player's lock-on target (the aim button locked on a ped or car),
//   2. the ray from CJ's depth on: a box that holds the camera or ends before CJ is skipped; peds and vehicles before objects
//      (an object's box is its collision's bounding box: a lamp post's arm reaches over the people under it),
//   3. else the ped or vehicle nearest to the crosshair on the picture, within `radius` (a share of the picture height).
// SA_INSPECT_PICK=0: the old rule (the nearest box from the camera, nothing else).
#pragma once

#include "game/sa_overlaymath.h"

#include <cmath>
#include <vector>

namespace gtasa::targetpick
{
    enum Kind
    {
        kPed = 0,
        kVeh = 1,
        kObj = 2
    };
    struct Cand
    {
        int kind = kPed;
        overlaymath::BoxHit hit;  // the crosshair's ray against its box
        bool lock = false;        // the player's lock-on target
        bool onPicture = false;   // its centre is in front of the camera: sx, sy (0..1, y down)
        float sx = 0.0f, sy = 0.0f;
        float depth = 0.0f;       // of its centre along the ray
    };
    struct Rules
    {
        bool fixed = true;          // false: the old rule
        float tNear = 0.0f;         // CJ's depth along the ray (0: none, a first-person view)
        float cx = 0.5f, cy = 0.5f; // the crosshair on the picture
        float aspect = 16.0f / 9.0f; // picture width / height
        float radius = 0.08f;       // rule 3, a share of the picture height
    };
    struct Pick
    {
        int index = -1;
        const char *how = "";
        float t = 0.0f;
    };

    inline Pick pickTarget(const std::vector<Cand> &c, const Rules &r)
    {
        Pick p;
        if (!r.fixed)
        {
            float best = 1e9f;
            for (size_t i = 0; i < c.size(); ++i)
                if (c[i].hit.hit && c[i].hit.tIn < best)
                    best = c[i].hit.tIn, p.index = static_cast<int>(i), p.t = best, p.how = "crosshair";
            return p;
        }
        for (size_t i = 0; i < c.size(); ++i)
            if (c[i].lock && c[i].kind != kObj)
            {
                p.index = static_cast<int>(i), p.how = "lock-on", p.t = c[i].depth;
                return p;
            }
        for (int pass = 0; pass < 2 && p.index < 0; ++pass) // pass 0: peds and vehicles, pass 1: objects
        {
            float best = 1e9f;
            for (size_t i = 0; i < c.size(); ++i)
            {
                const Cand &e = c[i];
                if ((pass == 0) == (e.kind == kObj) || !e.hit.hit || e.hit.inside || e.hit.tOut < r.tNear)
                    continue;
                const float t = std::max(e.hit.tIn, r.tNear);
                if (t < best)
                    best = t, p.index = static_cast<int>(i), p.t = t, p.how = "crosshair";
            }
        }
        if (p.index >= 0)
            return p;
        float best = r.radius;
        for (size_t i = 0; i < c.size(); ++i)
        {
            const Cand &e = c[i];
            if (e.kind == kObj || !e.onPicture || e.depth < r.tNear)
                continue;
            const float dx = (e.sx - r.cx) * r.aspect, dy = e.sy - r.cy, d = std::sqrt(dx * dx + dy * dy);
            if (d < best)
                best = d, p.index = static_cast<int>(i), p.t = e.depth, p.how = "nearest to the crosshair";
        }
        return p;
    }
}
