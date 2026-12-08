// The F3 Target page's pick (src/game/sa_targetpick.h) and the overlay sync math (src/game/sa_overlaymath.h), headless.
// Built and run by tools/overlaymath_check.py. The scene of the user's F9 (lto15): the third-person camera 5 m behind and 2 m
// above CJ, a traffic light beside the camera whose box (the arm over the road) holds the camera.
#include "game/sa_overlaymath.h"
#include "game/sa_targetpick.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace gtasa;

namespace
{
    int g_fails = 0;
    void check(bool ok, const char *what)
    {
        std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
        if (!ok)
            ++g_fails;
    }
    bool near(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) <= eps; }

    const float kX[3] = {1, 0, 0}, kY[3] = {0, 1, 0}, kZ[3] = {0, 0, 1};
    const float *const kAxes[3] = {kX, kY, kZ};

    // a box of half size h at p, against the ray from the origin along +y
    targetpick::Cand cand(int kind, float px, float py, float pz, float hx, float hy, float hz)
    {
        const float o[3] = {0, 0, 0}, d[3] = {0, 1, 0}, p[3] = {px, py, pz}, lo[3] = {-hx, -hy, -hz}, hi[3] = {hx, hy, hz};
        targetpick::Cand c;
        c.kind = kind;
        c.hit = overlaymath::rayBoxHit(o, d, p, kAxes, lo, hi, 0.0f);
        c.depth = overlaymath::depthOn(o, d, p);
        c.onPicture = py > 0.2f;
        if (c.onPicture) // a 90 deg wide view: x / y on the picture
            c.sx = 0.5f + 0.5f * px / py, c.sy = 0.5f - 0.5f * pz / py * (16.0f / 9.0f);
        return c;
    }
}

int main()
{
    std::printf("rayBox\n");
    {
        const float o[3] = {0, 0, 0}, d[3] = {0, 1, 0}, p[3] = {0, 10, 0}, lo[3] = {-1, -1, -1}, hi[3] = {1, 1, 1};
        overlaymath::BoxHit h = overlaymath::rayBoxHit(o, d, p, kAxes, lo, hi, 0.0f);
        check(h.hit && !h.inside && near(h.tIn, 9.0f) && near(h.tOut, 11.0f), "a box ahead: enters at 9, leaves at 11");
        const float p2[3] = {0, 0.5f, 0};
        h = overlaymath::rayBoxHit(o, d, p2, kAxes, lo, hi, 0.0f);
        check(h.hit && h.inside && near(h.tIn, 0.0f), "the ray starts inside: inside, tIn 0");
        const float p3[3] = {3, 10, 0};
        check(!overlaymath::rayBoxHit(o, d, p3, kAxes, lo, hi, 0.0f).hit, "a box beside the ray: no hit");
        check(overlaymath::rayBoxHit(o, d, p3, kAxes, lo, hi, 2.1f).hit, "the margin grows the box");
        const float r[3] = {0.70710678f, 0.70710678f, 0}, f[3] = {-0.70710678f, 0.70710678f, 0};
        const float *const rot[3] = {r, f, kZ};
        const float plo[3] = {-0.2f, -0.2f, -1}, phi[3] = {0.2f, 0.2f, 1}, p4[3] = {0.25f, 10, 0};
        check(overlaymath::rayBoxHit(o, d, p4, rot, plo, phi, 0.0f).hit, "a box turned 45 deg: its corner reaches the ray");
    }

    std::printf("targetpick (the user's F9 scene)\n");
    {
        targetpick::Rules r;
        r.tNear = 4.5f; // CJ 5 m along the ray
        std::vector<targetpick::Cand> c;
        c.push_back(cand(targetpick::kObj, 1.5f, 1.0f, 0.0f, 6.0f, 2.0f, 3.0f)); // the traffic light: its box holds the camera
        c.push_back(cand(targetpick::kObj, 0.0f, 2.5f, 0.0f, 0.3f, 0.3f, 0.3f)); // a small object between the camera and CJ
        targetpick::Pick p = targetpick::pickTarget(c, r);
        check(p.index < 0, "only those two: nothing (before: the traffic light at distance 0)");
        r.fixed = false;
        p = targetpick::pickTarget(c, r);
        check(p.index == 0 && near(p.t, 0.0f), "SA_INSPECT_PICK=0: the old rule picks the traffic light at 0");
        r.fixed = true;
        c.push_back(cand(targetpick::kPed, 0.1f, 15.0f, 0.0f, 0.35f, 0.3f, 0.9f));   // a ped up the road, on the ray
        c.push_back(cand(targetpick::kObj, 0.0f, 12.0f, 0.0f, 0.5f, 0.5f, 3.0f));    // a lamp post in front of it
        p = targetpick::pickTarget(c, r);
        check(p.index == 2 && std::string(p.how) == "crosshair", "the ped on the ray, before the nearer lamp post (peds and vehicles first)");
        c[2].hit.hit = false; // the ped steps off the ray
        p = targetpick::pickTarget(c, r);
        check(p.index == 3, "then the lamp post");
        c.push_back(cand(targetpick::kVeh, 2.0f, 30.0f, 0.0f, 1.0f, 2.3f, 0.8f)); // a car a little right of the crosshair
        p = targetpick::pickTarget(c, r);
        check(p.index == 3, "an object on the ray beats a car beside it");
        c[3].hit.hit = false;
        p = targetpick::pickTarget(c, r);
        check((p.index == 2 || p.index == 4) && std::string(p.how) == "nearest to the crosshair", "nothing on the ray: the nearest ped / car on the picture");
        c[2].onPicture = false;
        p = targetpick::pickTarget(c, r);
        check(p.index == 4, "the car (the ped off the picture)");
        r.radius = 0.01f;
        p = targetpick::pickTarget(c, r);
        check(p.index < 0, "outside the radius: nothing");
        c[1].lock = true; // a lock-on target that is an object (the game never locks on one): ignored
        c[4].lock = true;
        p = targetpick::pickTarget(c, r);
        check(p.index == 4 && std::string(p.how) == "lock-on", "the lock-on target first");
        c.push_back(cand(targetpick::kPed, 0.0f, 2.0f, 0.0f, 0.35f, 0.3f, 0.9f)); // a ped between the camera and CJ
        c[4].lock = false;
        r.radius = 0.08f;
        p = targetpick::pickTarget(c, r);
        check(p.index != 5, "a ped between the camera and CJ is not picked");
    }

    std::printf("bracket\n");
    {
        const int64_t s[4] = {1000, 2000, 3000, 4000};
        overlaymath::Bracket b = overlaymath::bracket(s, 4, 2500);
        check(b.ok && b.a == 1 && b.b == 2 && near(b.alpha, 0.5f), "between two frames: alpha 0.5");
        b = overlaymath::bracket(s, 4, 3000);
        check(b.ok && b.a == 2 && b.b == 2, "on a frame: that frame");
        b = overlaymath::bracket(s, 4, 4000);
        check(b.ok && b.a == 3 && b.b == 3, "the newest frame");
        check(!overlaymath::bracket(s, 4, 999).ok, "older than the ring: not ok (the live read)");
        check(!overlaymath::bracket(s, 4, 4001).ok, "newer than the newest: not ok");
        check(!overlaymath::bracket(s, 4, 0).ok, "no stamp: not ok");
        check(!overlaymath::bracket(s, 0, 1000).ok, "nothing recorded: not ok");
    }

    std::printf("blend\n");
    {
        overlaymath::Rows a, b;
        a.m[3][0] = 0, b.m[3][0] = 2;
        const float c = 0.0995f, s = 0.995f; // b turned about 5.7 deg
        b.m[0][0] = s, b.m[0][1] = c, b.m[1][0] = -c, b.m[1][1] = s;
        overlaymath::Rows m = overlaymath::blend(a, b, 0.25f);
        check(near(m.m[3][0], 0.5f), "position a quarter of the way");
        check(near(m.m[0][0] * m.m[0][0] + m.m[0][1] * m.m[0][1] + m.m[0][2] * m.m[0][2], 1.0f, 1e-3f), "axes stay unit length");
        check(m.m[0][1] > 0.0f && m.m[0][1] < c, "the axis turns part of the way");
        b.m[3][0] = 50;
        m = overlaymath::blend(a, b, 0.25f);
        check(near(m.m[3][0], 50.0f), "a teleport (50 m): the new frame, not blended");
        b.m[3][0] = 2, b.m[1][0] = 0, b.m[1][1] = -1;
        m = overlaymath::blend(a, b, 0.25f);
        check(near(m.m[1][1], -1.0f), "a camera cut (forward turned round): the new frame");
        check(near(overlaymath::blend(a, a, 1.0f).m[1][1], 1.0f), "alpha 1: b");
    }
    std::printf(g_fails ? "FAILED %d\n" : "all ok\n", g_fails);
    return g_fails ? 1 : 0;
}
