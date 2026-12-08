// Fixture for tests/tools/test_helper_tools.py (not built).
#pragma once

#include <cstdint>
#include <string>

#define SA_ALPHA_BASE 0x007A8780u // fixture: the original model-info table

namespace gtasa::alpha
{
    class Alpha
    {
    public:
        explicit Alpha(int x);
        // Sums things up (the fixture's long function).
        int summary(const std::string &name, int count, float scale) const;

    private:
        int m_x = 0, m_y = 0, m_z = 0;
    };

    // Turns the alpha module on (SA_ALPHA=0 off).
    void install(bool on);
    template <typename T> T clampTo(T v, T lo, T hi) { return v < lo ? lo : (v > hi ? hi : v); }
}
