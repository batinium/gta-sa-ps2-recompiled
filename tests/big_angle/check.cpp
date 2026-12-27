// The PS2's huge angles (runtime/ps2_big_angle.h): the sine and cosine the way 0x53B178 / 0x53AE48 put them together from the reduction,
// against values computed with 120 decimal digits of pi. The old reduction gives NaN for the last three.
#include "runtime/ps2_big_angle.h"

#include <cstdio>
#include <initializer_list>

namespace
{
    struct Row
    {
        uint32_t bits;
        double sine, cosine;
    };
    constexpr Row kRows[] = {
        {0x4A800000u, 0.97512939494170703, 0.22163633077774125},
        {0x4F000000u, -0.97131017579293921, 0.23781619457280337},
        {0x60000001u, 0.99859569935066550, -0.05297762960302439},
        {0x7F7FFFFFu, -0.52187652333365853, 0.85302103983030420},
        {0x7F800000u, 0.97486851628605864, 0.22278100447349308},
        {0x7FC00000u, 0.90114241445693521, -0.43352318146406560},
        {0x7FFFFFFFu, -0.89034330919420279, 0.45528978878634668},
    };
    int g_failed = 0;
    void check(uint32_t bits, const char *what, float got, double want)
    {
        const bool ok = std::fabs(static_cast<double>(got) - want) < 1e-6; // false for NaN
        if (!ok)
            std::printf("FAIL  %s of %08x: %.9g, not %.9g\n", what, bits, static_cast<double>(got), want);
        g_failed += !ok;
    }
}

int main()
{
    for (const Row &row : kRows)
        for (const uint32_t sign : {0u, 0x80000000u})
        {
            const uint32_t bits = row.bits | sign;
            const float x = std::bit_cast<float>(bits);
            float rest = 0.0f;
            const int32_t n = ps2ReduceBigAngle(x, rest);
            if (!ps2AngleIsBig(x) || !(std::fabs(rest) <= 0.7853983f))
                ++g_failed, std::printf("FAIL  %08x: rest %g\n", bits, static_cast<double>(rest));
            const float s = std::sin(rest), c = std::cos(rest);
            const float sines[4] = {s, c, -s, -c}, cosines[4] = {c, -s, -c, s};
            check(bits, "sine", sines[n & 3], sign ? -row.sine : row.sine);
            check(bits, "cosine", cosines[n & 3], row.cosine);
            check(bits, "host sine", ps2AngleSin(x), sign ? -row.sine : row.sine);
            check(bits, "host cosine", ps2AngleCos(x), row.cosine);
        }
    const float small[] = {0.0f, -1.5f, 100.0f, 4194303.75f};
    for (const float x : small)
        if (ps2AngleIsBig(x) || ps2AngleSin(x) != std::sin(x) || ps2AngleCos(x) != std::cos(x))
            ++g_failed, std::printf("FAIL  %g is not left to the host\n", static_cast<double>(x));
    std::printf("%s  big angles: %d failed\n", g_failed ? "FAIL" : "ok  ", g_failed);
    return g_failed != 0;
}
