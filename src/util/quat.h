// [bully] A rotation as a quaternion (x, y, z, w) and as the games' matrix rows (header-only, standard C++). Moved here from San Andreas'
// sa_net_world.h, unchanged: Bully's multiplayer sends its bicycles the same way.
#pragma once

#include <cmath>

namespace sa_util
{
    // a rotation <-> the matrix's right, forward and up rows
    inline void matrixToQuat(const float r[3][3], float q[4])
    {
        // r[row][axis]; the largest of the four is taken as the divisor, so it is never near 0
        const float t[4] = {r[0][0] - r[1][1] - r[2][2], r[1][1] - r[0][0] - r[2][2], r[2][2] - r[0][0] - r[1][1], r[0][0] + r[1][1] + r[2][2]};
        int k = 0;
        for (int i = 1; i < 4; ++i)
            if (t[i] > t[k])
                k = i;
        const float big = std::sqrt(std::fmax(0.0f, t[k] + 1.0f)) * 0.5f, d = big > 0 ? 0.25f / big : 0.0f;
        const float s01 = r[0][1] + r[1][0], s02 = r[0][2] + r[2][0], s12 = r[1][2] + r[2][1];
        const float d12 = r[1][2] - r[2][1], d20 = r[2][0] - r[0][2], d01 = r[0][1] - r[1][0];
        const float all[4][4] = {{big, s01 * d, s02 * d, d12 * d}, {s01 * d, big, s12 * d, d20 * d}, {s02 * d, s12 * d, big, d01 * d}, {d12 * d, d20 * d, d01 * d, big}};
        for (int i = 0; i < 4; ++i)
            q[i] = all[k][i];
    }
    inline void quatToMatrix(const float q[4], float r[3][3])
    {
        const float x = q[0], y = q[1], z = q[2], w = q[3];
        const float m[3][3] = {{1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w)},
                               {2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w)},
                               {2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y)}};
        for (int i = 0; i < 9; ++i)
            r[i / 3][i % 3] = m[i / 3][i % 3];
    }
}
