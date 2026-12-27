// [sa] Sine and cosine of an angle that no host float can hold. The PS2's numbers have no infinity and no NaN: exponent 255 is a number
// like any other, up to 6.8e38, and a division by zero gives the largest one. The games do reach their sine with it: acosf of a number a
// little above 1 divides 0 by 0 (a placement or a matrix with a rounding error), and the angle made of that is +-6.8e38. On the PS2 the
// sine of it is a number between -1 and 1; the host reads the same bits as NaN, and everything computed from it goes to +-6.8e38 again.
// Tested by tests/big_angle/check.cpp (tools/big_angle_check.py).
#pragma once

#include <bit>
#include <cmath>
#include <cstdint>

// The PS2's reading of a float's bits.
inline double ps2AngleNumber(float x)
{
    const uint32_t bits = std::bit_cast<uint32_t>(x), exponent = (bits >> 23) & 0xFFu;
    if (exponent != 0xFFu)
        return x;
    const double mantissa = 1.0 + static_cast<double>(bits & 0x7FFFFFu) / 8388608.0;
    return std::ldexp((bits >> 31) ? -mantissa : mantissa, 128);
}

// 2^22 and up, the numbers of exponent 255 included: quarter turns no longer fit the float arithmetic of __ieee754_rem_pio2f's fast way.
inline bool ps2AngleIsBig(float x)
{
    return (std::bit_cast<uint32_t>(x) & 0x7FFFFFFFu) >= 0x4A800000u;
}

// x = n quarter turns + rest, |rest| <= pi / 4; n is only right modulo 4, which is all that a caller of __ieee754_rem_pio2f uses.
inline int32_t ps2ReduceBigAngle(float x, float &rest)
{
    constexpr double kHalfPi = 1.57079632679489661923;
    const double number = ps2AngleNumber(x); // the host's double sine reduces any angle exactly
    const double angle = std::atan2(std::sin(number), std::cos(number));
    const int32_t n = static_cast<int32_t>(std::nearbyint(angle / kHalfPi));
    rest = static_cast<float>(angle - n * kHalfPi);
    return n;
}

// For host code that reads a heading out of the game's memory.
inline float ps2AngleSin(float x) { return ps2AngleIsBig(x) ? static_cast<float>(std::sin(ps2AngleNumber(x))) : std::sin(x); }
inline float ps2AngleCos(float x) { return ps2AngleIsBig(x) ? static_cast<float>(std::cos(ps2AngleNumber(x))) : std::cos(x); }
