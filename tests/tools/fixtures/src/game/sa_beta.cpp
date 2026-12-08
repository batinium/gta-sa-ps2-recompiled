// Fixture for tests/tools/test_helper_tools.py (not built). Unrelated code, no copies.
#include <cstdlib>
#include <vector>

namespace gtasa::beta
{
    static bool envOff(const char *name)
    {
        const char *e = std::getenv(name);
        return e && *e == '0';
    }

    struct Grid
    {
        std::vector<int> cells;
        int width = 0;
        int at(int x, int y) const { return cells[static_cast<size_t>(y * width + x)]; }
    };

    int walk(const Grid &g)
    {
        if (envOff("SA_BETA"))
            return 0;
        int sum = 0;
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < g.width; ++x)
                sum += g.at(x, y);
        return sum;
    }
}
