// [sa] The geometry of the game's static entities (buildings, dummies) read from guest RAM: THE world matrix rows of an entity,
// the world box of a collision model's bounding box, a collision triangle in world space. Shared by sa_foliage (grass under
// pavement) and sa_lodcheck (drawn houses without ground); both had their own copies. Every reader takes the RAM base the
// caller holds (the live RAM: gtasa::trainer::guestRam(), or the game thread's rdram) and reads through sa_guest::rd32Masked.
#pragma once

#include "game/sa_guest.h"
#include "runtime/ps2_big_angle.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace sa_entgeom
{
    // the four rows (right, forward, up, position) of the matrix at `mat` (guest address, 0x10 bytes a row, 3 floats used)
    inline void matrixRows(const uint8_t *ram, uint32_t mat, float m[4][3])
    {
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 3; ++c)
                m[r][c] = sa_guest::asFloat(sa_guest::rd32Masked(ram, mat + 0x10u * static_cast<uint32_t>(r) + 4u * static_cast<uint32_t>(c)));
    }

    // the world matrix rows of an entity: its matrix (+0x14), else the simple transform (position +4, heading +0x10)
    inline bool entityRows(const uint8_t *ram, uint32_t ent, float m[4][3])
    {
        const uint32_t mat = sa_guest::rd32Masked(ram, ent + 0x14);
        if (mat && sa_guest::inRam(mat, 0x40))
        {
            matrixRows(ram, mat, m);
            return true;
        }
        const auto f = [&](uint32_t a) { return sa_guest::asFloat(sa_guest::rd32Masked(ram, a)); };
        const float h = f(ent + 0x10), cs = ps2AngleCos(h), sn = ps2AngleSin(h);
        const float rows[4][3] = {{cs, sn, 0}, {-sn, cs, 0}, {0, 0, 1}, {f(ent + 4), f(ent + 8), f(ent + 0xC)}};
        std::memcpy(m, rows, sizeof(rows));
        return true;
    }

    // the world box of the CColModel `cm` bounding box (min +0 / max +0xC, 8 corners) under the entity rows m
    inline void cornerBox(const uint8_t *ram, uint32_t cm, const float m[4][3], float lo[3], float hi[3])
    {
        const auto f = [&](uint32_t a) { return sa_guest::asFloat(sa_guest::rd32Masked(ram, a)); };
        for (int a = 0; a < 3; ++a)
        {
            lo[a] = 1e9f;
            hi[a] = -1e9f;
        }
        for (int k = 0; k < 8; ++k)
        {
            const float cx = f(cm + ((k & 1) ? 0x0C : 0x00)), cy = f(cm + ((k & 2) ? 0x10 : 0x04)), cz = f(cm + ((k & 4) ? 0x14 : 0x08));
            for (int a = 0; a < 3; ++a)
            {
                const float w = cx * m[0][a] + cy * m[1][a] + cz * m[2][a] + m[3][a];
                lo[a] = std::min(lo[a], w);
                hi[a] = std::max(hi[a], w);
            }
        }
    }

    // collision triangle t (8 bytes: three u16 vertex indices, the surface at +6) of a model with the vertex array `verts`
    // (int16 x3 in 1/128) in world space under the entity rows m: the corners' x, y, z (zeros when an address is outside RAM)
    inline void colTriWorld(const uint8_t *ram, uint32_t tris, uint32_t verts, uint32_t t, const float m[4][3], float x[3], float y[3], float z[3])
    {
        const uint32_t tp = tris + 8u * t;
        for (int v = 0; v < 3; ++v)
        {
            uint16_t vi = 0;
            int16_t q[3] = {0, 0, 0};
            if (sa_guest::inRam(tp, 8))
                std::memcpy(&vi, ram + tp + 2u * static_cast<uint32_t>(v), 2);
            if (sa_guest::inRam(verts + 6u * vi, 6))
                std::memcpy(q, ram + verts + 6u * vi, 6);
            const float px = q[0] / 128.0f, py = q[1] / 128.0f, pz = q[2] / 128.0f;
            x[v] = px * m[0][0] + py * m[1][0] + pz * m[2][0] + m[3][0];
            y[v] = px * m[0][1] + py * m[1][1] + pz * m[2][1] + m[3][1];
            z[v] = px * m[0][2] + py * m[1][2] + pz * m[2][2] + m[3][2];
        }
    }
}
