// [sa] Small 3D float helpers on plain float[3] (header-only, standard C++): THE distance between two points (cleanup F1:
// was written out in sa_aimbar, sa_moddraw, sa_pedpose, sa_trainer_world, sa_dbgoverlay). The sums run x, y, z in that
// order, as every copy did (same float rounding).
#pragma once

#include <cmath>

namespace sa_util
{
    // the squared distance between points a and b
    inline float dist3Sq(const float a[3], const float b[3])
    {
        return (a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]);
    }

    // the distance between points a and b
    inline float dist3(const float a[3], const float b[3]) { return std::sqrt(dist3Sq(a, b)); }
}
