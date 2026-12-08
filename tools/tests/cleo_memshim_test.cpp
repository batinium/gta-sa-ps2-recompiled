// [sa] Unit test of the CLEO PC-memory shim (src/game/sa_cleo_memshim.cpp) on a fake guest RAM: no game, no disc.
// Built and run by tools/cleo_memshim_check.py.
#include "game/sa_cleo_memshim.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace gtasa::cleo::memshim;

namespace
{
    int g_fails = 0, g_checks = 0;
    void check(bool ok, const char *what, const std::string &detail = {})
    {
        ++g_checks;
        std::printf("%s %s%s%s\n", ok ? "ok  " : "FAIL", what, detail.empty() ? "" : ": ", detail.c_str());
        if (!ok)
            ++g_fails;
    }

    std::vector<uint8_t> g_ram(32u << 20);
    Guest G{g_ram.data(), static_cast<uint32_t>(32u << 20)};
    void w32(uint32_t a, uint32_t v) { std::memcpy(&g_ram[a], &v, 4); }
    void wf(uint32_t a, float f) { std::memcpy(&g_ram[a], &f, 4); }
    float rf(uint32_t a)
    {
        float f;
        std::memcpy(&f, &g_ram[a], 4);
        return f;
    }
    uint32_t bits(float f)
    {
        uint32_t v;
        std::memcpy(&v, &f, 4);
        return v;
    }

    // the console layout the shim reads (addresses as in the game)
    constexpr uint32_t kPedPoolPtr = 0x0066B918u, kVehPoolPtr = 0x0066B91Cu, kObjPoolPtr = 0x0066B924u, kPlayer = 0x007095D0u;
    constexpr uint32_t kPedPool = 0x00800000u, kPedFlags = 0x00800100u, kPeds = 0x00900000u;
    constexpr uint32_t kVehPool = 0x00800200u, kVehFlags = 0x00800300u, kVehs = 0x00A00000u;
    constexpr uint32_t kMats = 0x00C00000u;
    uint32_t ped(int slot) { return kPeds + 0x810u * slot; }
    uint32_t veh(int slot) { return kVehs + 0xA80u * slot; }

    void setup()
    {
        w32(kPedPoolPtr, kPedPool);
        w32(kPedPool, kPeds);
        w32(kPedPool + 4, kPedFlags);
        w32(kPedPool + 8, 4);
        // slot 0 player (id 1), slot 1 a random ped (id 2), slot 2 free, slot 3 a dead ped (id 5)
        g_ram[kPedFlags + 0] = 0x01;
        g_ram[kPedFlags + 1] = 0x02;
        g_ram[kPedFlags + 2] = 0x83;
        g_ram[kPedFlags + 3] = 0x05;
        w32(kPlayer, ped(0));
        const float pos[4][3] = {{100, 200, 10}, {110, 200, 10}, {0, 0, 0}, {105, 200, 10}};
        for (int i = 0; i < 4; ++i)
        {
            const uint32_t m = kMats + 0x40u * i;
            w32(ped(i) + 0x14, m);
            for (int k = 0; k < 3; ++k)
                wf(m + 0x30 + 4 * k, pos[i][k]);
            wf(ped(i) + 0x580, i == 3 ? 0.0f : 100.0f - i);
            wf(ped(i) + 0x588, 0.0f);
            g_ram[ped(i) + 0x4BC] = i == 0 ? 1 : 2;
            g_ram[ped(i) + 0x22] = static_cast<uint8_t>(i + 7);
        }
        w32(ped(0) + 0x5E0 + 2 * 0x1C, 22);       // slot 2: pistol
        w32(ped(0) + 0x5E0 + 2 * 0x1C + 0xC, 77); // its ammo
        w32(kVehPoolPtr, kVehPool);
        w32(kVehPool, kVehs);
        w32(kVehPool + 4, kVehFlags);
        w32(kVehPool + 8, 2);
        g_ram[kVehFlags] = 0x09;
        g_ram[kVehFlags + 1] = 0x80;
        wf(veh(0) + 0x4C8, 1000.0f);
        w32(veh(0) + 0x468, ped(0));
        w32(kObjPoolPtr, 0);
        g_ram[0x0066BD24u] = 8; // CWeather::OldWeatherType = 8 (rain)
    }
}

int main()
{
    setup();
    ScriptState st;
    uint32_t v = 0;
    std::string w;

    // globals
    check(read(G, st, 0xB6F5F0u, 4, v, w) == Res::Ok && v == ped(0), "0xB6F5F0 -> the player ped's console pointer", w);
    check(read(G, st, 0xC81320u, 2, v, w) == Res::Ok && v == 8, "0xC81320 (2) -> CWeather::OldWeatherType", w);
    check(read(G, st, 0xB74490u, 4, v, w) == Res::Ok && v == kPedPool, "0xB74490 -> the ped pool", w);
    check(read(G, st, 0xC378D4u, 4, v, w) == Res::Unknown, "an unknown PC address is refused", w);
    check(read(G, st, 0xB6F5F0u, 8, v, w) == Res::Refused, "a read of 8 bytes is refused", w);

    // ped fields through a pointer
    const uint32_t p0 = pointerOf(G, 'c', 0x0001), p1 = pointerOf(G, 'c', 0x0102);
    check(p0 == ped(0) && p1 == ped(1), "GET_PED_POINTER gives the console pointers");
    check(pointerOf(G, 'c', 0x0103) == 0 && pointerOf(G, 'c', 0x0283) == 0, "a stale / free handle gives 0");
    check(read(G, st, p0 + 0x540, 4, v, w) == Res::Ok && v == bits(100.0f), "ped +0x540 health -> +0x580", w);
    check(read(G, st, p1 + 0x484, 1, v, w) == Res::Ok && v == 2, "ped +0x484 created-by -> +0x4BC", w);
    check(read(G, st, p0 + 0x22, 2, v, w) == Res::Ok && v == 7, "entity +0x22 model", w);
    check(read(G, st, p0 + 0x5A0 + 2 * 0x1C, 4, v, w) == Res::Ok && v == 22, "weapon slot 2 type", w);
    check(read(G, st, p0 + 0x5A0 + 2 * 0x1C + 0xC, 4, v, w) == Res::Ok && v == 77, "weapon slot 2 ammo", w);
    check(read(G, st, p0 + 0x530, 4, v, w) == Res::Unknown, "an untabled ped offset is refused", w);
    check(read(G, st, ped(2) + 0x540, 4, v, w) == Res::Unknown, "a field of a free pool slot is refused", w);

    // matrix: only after the script read the entity's matrix pointer
    ScriptState fresh;
    check(read(G, fresh, kMats + 0x40 + 0x30, 4, v, w) == Res::Unknown, "a matrix not read through +0x14 is unknown", w);
    uint32_t m = 0;
    check(read(G, st, p1 + 0x14, 4, m, w) == Res::Ok && m == kMats + 0x40, "ped +0x14 matrix pointer", w);
    check(read(G, st, m + 0x30, 4, v, w) == Res::Ok && v == bits(110.0f), "matrix +0x30 = position x", w);
    check(read(G, st, m + 0x0C, 4, v, w) == Res::Unknown, "matrix row padding is not translated", w);

    // pool structures
    uint32_t flags = 0;
    check(read(G, st, 0xB74494u, 4, v, w) == Res::Ok && v == kVehPool, "0xB74494 -> the vehicle pool", w);
    check(read(G, st, v + 4, 4, flags, w) == Res::Ok && flags == kVehFlags, "vehicle pool +4 -> its flag bytes", w);
    check(read(G, st, flags + 0, 1, v, w) == Res::Ok && v == 0x09, "flag byte 0", w);
    check(read(G, st, flags + 2, 1, v, w) == Res::Unknown, "past the pool's flag bytes", w);
    check(read(G, st, veh(0) + 0x460, 4, v, w) == Res::Ok && v == ped(0), "vehicle +0x460 driver -> +0x468", w);

    // writes
    check(write(G, p0 + 0x548, 4, bits(50.0f), w) == Res::Ok && rf(ped(0) + 0x588) == 50.0f, "write ped armour 50", w);
    check(write(G, p0 + 0x548, 4, bits(5000.0f), w) == Res::Refused && rf(ped(0) + 0x588) == 50.0f, "armour 5000 refused", w);
    check(write(G, p0 + 0x540, 4, bits(std::nanf("")), w) == Res::Refused, "a NaN health refused", w);
    check(write(G, p0 + 0x540, 2, 0, w) == Res::Refused, "a partial write refused", w);
    check(write(G, p1 + 0x484, 1, 1, w) == Res::Refused && g_ram[ped(1) + 0x4BC] == 2, "created-by is read-only", w);
    check(write(G, 0xC81320u, 2, 1, w) == Res::Refused, "weather is read-only", w);
    check(write(G, 0xC378D4u, 4, 1, w) == Res::Unknown, "a write to an unknown PC address is refused", w);
    check(write(G, veh(0) + 0x4C0, 4, bits(250.0f), w) == Res::Ok && rf(veh(0) + 0x4C8) == 250.0f, "write vehicle health", w);

    // handles
    uint32_t h = 0;
    check(handleOf(G, 'c', ped(1), h) && h == 0x0102, "GET_PED_REF of a pointer");
    check(!handleOf(G, 'c', ped(1) + 4, h) && !handleOf(G, 'c', ped(2), h), "GET_PED_REF of a non-entity / free slot fails");

    // searches
    ScriptState s2;
    check(randomInSphere(G, s2, 'c', 100, 200, 10, 30, true, true, h) && h == 0x0102, "0AE1 finds the random ped, skips the player");
    check(!randomInSphere(G, s2, 'c', 100, 200, 10, 30, true, true, h), "0AE1 next: no more (dead ped skipped)");
    check(randomInSphere(G, s2, 'c', 100, 200, 10, 30, true, false, h) && h == 0x0102, "the cursor started over");
    check(randomInSphere(G, s2, 'c', 100, 200, 10, 30, true, false, h) && h == 0x0305, "pass_deads 0 finds the dead ped");
    check(!randomInSphere(G, s2, 'c', 100, 200, 10, 2, false, false, h), "nothing within 2 m except the player");
    check(randomInSphere(G, s2, 'v', 0, 0, 0, 1e6f, false, true, h) && h == 0x0009, "0AE2 finds the vehicle");

    std::printf("%d checks, %d failed\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
