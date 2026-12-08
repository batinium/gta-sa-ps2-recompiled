// [sa] The game camera's view for host overlays: the CCam in use (TheCamera +0x59 active index, CCams at +0x174 + 0x238 * i),
// its mode (+0x0C: 53 = aim weapon, 7 = sniper scope), field of view (+0xB4, degrees), vectors (front +0x190, source
// +0x19C, up +0x1B4; CCam::Process 0x201AC0) widened to the picture (sa_display.cpp: Hor+ / Vert+), and the world-to-screen
// projection with it. Cleanup stage 3: was a copy in sa_aimbar.cpp and sa_dbgoverlay.cpp.
#pragma once

#include "game/sa_addr.h"
#include "game/sa_display.h"
#include "game/sa_guest.h"

#include <cmath>
#include <cstdint>

namespace gtasa::camview
{
    struct View
    {
        float right[3], fwd[3], up[3], pos[3];
        float tanH = 0.7f, tanV = 0.5f;
        int mode = 0;
        bool ok = false;
    };

    // the view of the cam in use now (ok = false when its vectors are not finite)
    inline View readView()
    {
        using sa_guest::rd16s, sa_guest::rd8, sa_guest::rdf;
        View v{};
        const int active = rd8(addr::kTheCamera + 0x59u);
        const uint32_t cam = addr::kTheCamera + 0x174u + 0x238u * static_cast<uint32_t>(active <= 2 ? active : 0);
        v.mode = rd16s(cam + 0x0Cu);
        // dup-ok: the shared home of this read; sa_jitterrec record() (the camera matrix) and sa_carlogic (COL bounds) have
        // loops of the same token shape over other data, not copies of it
        for (uint32_t i = 0; i < 3; ++i)
        {
            v.fwd[i] = rdf(cam + 0x190u + 4u * i);
            v.pos[i] = rdf(cam + 0x19Cu + 4u * i);
            v.up[i] = rdf(cam + 0x1B4u + 4u * i);
        }
        v.right[0] = v.fwd[1] * v.up[2] - v.fwd[2] * v.up[1];
        v.right[1] = v.fwd[2] * v.up[0] - v.fwd[0] * v.up[2];
        v.right[2] = v.fwd[0] * v.up[1] - v.fwd[1] * v.up[0];
        float fov = rdf(cam + 0xB4u);
        if (!(fov > 5.0f && fov < 170.0f))
            fov = 70.0f;
        float aspect = rdf(addr::kDrawAspect);
        if (!(aspect > 0.5f && aspect < 8.0f))
            aspect = 4.0f / 3.0f;
        v.tanH = std::tan(fov * 0.5f * 3.14159265f / 180.0f);
        float sx = 1.0f, sy = 1.0f; // [sa] the view widened to the picture (sa_display.cpp: Hor+ / Vert+)
        display::viewScale(sx, sy);
        v.tanV = v.tanH / (aspect * sy);
        v.tanH *= sx;
        v.ok = std::isfinite(v.pos[0]) && std::isfinite(v.fwd[0]) && std::isfinite(v.right[0]) && std::isfinite(v.up[0]);
        return v;
    }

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

    // the crosshair on the picture (0..1): the third-person aim camera (mode 53) puts it right of and above the middle (the
    // game's own 0.53 / 0.40, measured on the picture), every other view in the middle (sa_aimbar, sa_dbgoverlay)
    inline void crosshair(const View &v, float &cx, float &cy)
    {
        cx = v.mode == 53 ? 0.53f : 0.5f;
        cy = v.mode == 53 ? 0.40f : 0.5f;
    }
}
