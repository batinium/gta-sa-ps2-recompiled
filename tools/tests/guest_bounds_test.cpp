// Unit test for the guest RAM bounds of src/game/sa_guest.h (bugs3): inSpan / inRam must never wrap, so a guest address near
// 2^32 (0xFFFFFFFC..0xFFFFFFFF, a garbage pointer read from the game) is refused instead of reading ~4 GB past the RAM block,
// and every valid address keeps the answer of the old `a + n <= size` test. The readers and writers (rd32 / rd16 / rd16s /
// rd8 / wr32 / wrf, load / store) are run against a RAM block of exactly PS2_RAM_SIZE bytes: an access past it would crash
// (the block is a fresh mapping) or fail a check. Runner: tools/guest_bounds_check.py. Exit code 1 on a failure.
#include "game/sa_guest.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace
{
    int g_fail = 0;
    int g_checks = 0;
#define CHECK(c, ...)                                                                                                            \
    do                                                                                                                           \
    {                                                                                                                            \
        ++g_checks;                                                                                                              \
        if (!(c))                                                                                                                \
        {                                                                                                                        \
            ++g_fail;                                                                                                            \
            std::printf("  FAIL: " __VA_ARGS__);                                                                                 \
            std::printf("\n");                                                                                                   \
        }                                                                                                                        \
    } while (0)

    uint8_t *g_ram = nullptr; // what gtasa::trainer::guestRam() hands the live-RAM readers
}

namespace gtasa::trainer
{
    // dup-ok: the test's stand-in for sa_trainer.cpp's guestRam (the headless test links no trainer)
    uint8_t *guestRam() { return g_ram; }
}

namespace
{
    // the old bound of sa_timing rd32 / sa_coop r32 (and, with the kernel lower bound, sa_timing_physics rdF / wrF)
    bool oldWrapping(uint32_t a, uint32_t n, uint32_t size) { return a + n <= size; }
    // the old inSpan (cleanup F1): non-wrapping through `a + n > a`
    bool oldInSpan(uint32_t a, uint32_t n, uint32_t size) { return a + n <= size && a + n > a; }

    const uint32_t kWrap[] = {0xFFFFFFFCu, 0xFFFFFFFDu, 0xFFFFFFFEu, 0xFFFFFFFFu, 0xFFFFFFF0u, 0xFFFFFF00u, 0x80000000u};

    void boundRules()
    {
        const uint32_t size = PS2_RAM_SIZE;
        // the bug: the old bound lets the wrap addresses through
        CHECK(oldWrapping(0xFFFFFFFCu, 4, size), "old a + 4 <= size should wrap at 0xFFFFFFFC (the bug this test pins)");
        for (uint32_t a : kWrap)
            for (uint32_t n : {1u, 2u, 4u, 8u, 12u, 0x40u, 0x200u})
            {
                CHECK(!sa_guest::inSpan(a, n), "inSpan(0x%08x, %u) must be false", a, n);
                CHECK(!sa_guest::inSpan(a & sa_guest::kKsegMask, n) || (a & sa_guest::kKsegMask) <= size - n,
                      "folded inSpan(0x%08x, %u)", a, n);
                CHECK(!sa_guest::inRam(a, n), "inRam(0x%08x, %u) must be false", a, n);
            }
        // valid and edge addresses: inSpan answers what the old non-wrapping forms answered
        const uint32_t probes[] = {0u, 1u, 3u, 4u, 0x100000u - 4u, 0x100000u, 0x123456u, size / 2u, size - 0x41u, size - 0x40u, size - 16u,
                                   size - 5u, size - 4u, size - 3u, size - 2u, size - 1u, size, size + 1u, size + 4u, 0x7FFFFFFFu};
        for (uint32_t a : probes)
            for (uint32_t n = 0; n <= 0x44u; ++n)
            {
                CHECK(sa_guest::inSpan(a, n) == oldInSpan(a, n, size), "inSpan(0x%08x, %u) changed against the old inSpan", a, n);
                if (n)
                    CHECK(sa_guest::inSpan(a, n) == oldWrapping(a, n, size), "inSpan(0x%08x, %u) != old a + n <= size for a valid address",
                          a, n);
                const bool oldRam = a >= gtasa::addr::kGuestRamLow && oldWrapping(a, n, size) && n; // sa_timing_physics, bugshot
                CHECK(sa_guest::inRam(a, n) == oldRam || n == 0, "inRam(0x%08x, %u) != the old kernel-bounded test", a, n);
            }
        CHECK(!sa_guest::inSpan(0, 0) && !sa_guest::inSpan(16, 0), "n = 0 stays false");
        CHECK(sa_guest::inSpan(size - 4u, 4) && !sa_guest::inSpan(size - 3u, 4), "the last word is in, one byte later is out");
        // a smaller span (sa_popspawn's g_ramSize)
        CHECK(sa_guest::inSpan(60, 4, 64) && !sa_guest::inSpan(61, 4, 64) && !sa_guest::inSpan(0xFFFFFFFEu, 4, 64) && !sa_guest::inSpan(0, 65, 64),
              "inSpan with a small size");
    }

    void accessors()
    {
        const uint32_t size = PS2_RAM_SIZE;
        // the last word holds a marker; every refused access reads 0 and writes nothing
        const uint32_t marker = 0xA1B2C3D4u;
        std::memcpy(g_ram + size - 4u, &marker, 4);
        CHECK(sa_guest::rd32(size - 4u) == marker, "rd32 of the last word");
        CHECK(sa_guest::load<uint32_t>(g_ram, size - 4u, sa_guest::inSpan(size - 4u, 4)) == marker, "load of the last word");
        CHECK(sa_guest::load<uint32_t>(g_ram, size - 3u, sa_guest::inSpan(size - 3u, 4)) == 0u, "load one byte past the last word");
        for (uint32_t a : kWrap)
        {
            CHECK(sa_guest::rd32(a & ~3u) == 0u, "rd32(0x%08x)", a & ~3u);
            CHECK(sa_guest::rd16(a & ~1u) == 0u && sa_guest::rd16s(a & ~1u) == 0, "rd16(0x%08x)", a & ~1u);
            CHECK(sa_guest::rd8(a) == 0, "rd8(0x%08x)", a);
            CHECK(sa_guest::rdf(a & ~3u) == 0.0f, "rdf(0x%08x)", a & ~3u);
            CHECK(sa_guest::load<uint32_t>(g_ram, a, sa_guest::inSpan(a, 4)) == 0u, "load(0x%08x)", a);
            CHECK(sa_guest::load<float>(g_ram, a, sa_guest::inSpan(a, 4)) == 0.0f, "load<float>(0x%08x)", a);
            sa_guest::wr32(a & ~3u, 0xDEADBEEFu);
            sa_guest::wrf(a & ~3u, 1.0f);
            sa_guest::store(g_ram, a, sa_guest::inSpan(a, 4), 0xDEADBEEFu);
            sa_guest::store(g_ram, a, sa_guest::inSpan(a, 4), 2.0f);
            // the folded form (sa_physguard / sa_rwcheck / rig): a & mask in the last 3 bytes is refused, not copied past the end
            const uint32_t f = a & PS2_RAM_MASK;
            if (f > size - 4u)
            {
                CHECK(sa_guest::load<uint32_t>(g_ram, f, sa_guest::inSpan(f, 4)) == 0u, "folded load(0x%08x)", f);
                sa_guest::store(g_ram, f, sa_guest::inSpan(f, 4), 0xDEADBEEFu);
            }
        }
        uint32_t last = 0;
        std::memcpy(&last, g_ram + size - 4u, 4);
        CHECK(last == marker, "a refused write changed the last word (0x%08x)", last);
        // a valid write and read still work
        sa_guest::wr32(0x200000u, 0x11223344u);
        CHECK(sa_guest::rd32(0x200000u) == 0x11223344u, "wr32 / rd32 at a valid address");
        sa_guest::store(g_ram, 0x200004u, sa_guest::inSpan(0x200004u, 4), 1.5f);
        CHECK(sa_guest::load<float>(g_ram, 0x200004u, sa_guest::inSpan(0x200004u, 4)) == 1.5f, "store / load at a valid address");
        // no RAM (before the game starts): 0, nothing written, no crash
        uint8_t *saved = g_ram;
        g_ram = nullptr;
        CHECK(sa_guest::rd32(0x200000u) == 0u && sa_guest::rd8(0x200000u) == 0, "null RAM reads 0");
        sa_guest::wr32(0x200000u, 1u);
        CHECK(sa_guest::load<uint32_t>(nullptr, 0x200000u, true) == 0u, "load from null RAM");
        sa_guest::store<uint32_t>(nullptr, 0x200000u, true, 1u);
        g_ram = saved;
        CHECK(sa_guest::rd32(0x200000u) == 0x11223344u, "the null-RAM write did not land");
    }
}

int main()
{
    // exactly PS2_RAM_SIZE bytes (zero pages are committed lazily): nothing after it to read by mistake
    std::vector<uint8_t> ram(PS2_RAM_SIZE, 0);
    g_ram = ram.data();
    boundRules();
    accessors();
    std::printf("guest_bounds: %d checks, %d failed (PS2_RAM_SIZE 0x%08x)\n", g_checks, g_fail, PS2_RAM_SIZE);
    return g_fail ? 1 : 0;
}
