// Fixture for tests/tools/test_helper_tools.py (not built).
#include "game/sa_alpha.h"

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>

namespace gtasa::alpha
{
    namespace
    {
        constexpr uint32_t kRamSize = 0x10000000u;
        constexpr uint32_t kGp = 0x0066B0F0u, kClockHours = kGp + 0x6BCu; // CClock::ms_nGameClockHours
        constexpr uint32_t kPedHealth = 0x580u;
        uint8_t *g_ram = nullptr;

        // Is [a, a+n) inside guest RAM?
        bool inRam(uint32_t a, uint32_t n) { return a >= 0x00100000u && a < kRamSize && n <= kRamSize - a; }

        /* Reads a guest word (0 outside RAM). */
        uint32_t rd32(uint32_t a)
        {
            uint32_t v = 0;
            if (g_ram && !(a & 3u) && inRam(a, 4))
                std::memcpy(&v, g_ram + a, 4);
            return v;
        }

        std::string fmt(const char *f, ...)
        {
            char b[512];
            va_list ap;
            va_start(ap, f);
            std::vsnprintf(b, sizeof b, f, ap);
            va_end(ap);
            return b;
        }

        // Trims spaces and tabs at both ends.
        std::string trim(const std::string &s)
        {
            size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
            return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
        }
    }

    Alpha::Alpha(int x) : m_x(x), m_y{x + 1}
    {
        m_z = x * 2;
    }

    // The long one the clone test copies.
    int Alpha::summary(const std::string &name, int count, float scale) const
    {
        int total = 0;
        for (int i = 0; i < count; ++i)
        {
            if (i % 3 == 0)
                total += static_cast<int>(scale * i) + m_x;
            else if (i % 3 == 1)
                total -= static_cast<int>(scale / (i + 1)) - m_y;
            else
                total ^= (i << 2) | m_z;
            if (total > 100000 || total < -100000)
                total = static_cast<int>(name.size()) * 7 + count;
        }
        const uint32_t hours = rd32(kClockHours);
        std::printf("%s", fmt("%s %d %u %d\n", name.c_str(), total, hours, (int)kPedHealth).c_str());
        return total + static_cast<int>(trim(name).size());
    }
}
