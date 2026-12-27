// [sa] The guest RAM view for host code that reads the game's memory: THE inRam bound and the rd32 / rdf / rd16s / rd8
// readers of the live RAM (trainer::guestRam()). Cleanup stage 3: these were file-local copies in sa_aimbar, sa_dbgoverlay,
// sa_photo and others (docs/HELPERS.md lists the rest). The RAM is PS2_RAM_SIZE bytes (never 32 MB).
// Reads are safe at any address: outside RAM, misaligned (rd32 / rd16s) or before the RAM exists they return 0.
#pragma once

#include "game/sa_addr.h"
#include "runtime/ps2_memory.h" // PS2_RAM_SIZE

#include <cstdint>
#include <cstring>
#include <string>

namespace gtasa::trainer
{
    uint8_t *guestRam(); // sa_trainer.h: guest RAM base, PS2_RAM_SIZE bytes (null when not installed)
}

namespace sa_guest
{
    // [a, a + n) lies inside guest RAM, above the kernel area
    inline bool inRam(uint32_t a, uint32_t n)
    {
        return a >= gtasa::addr::kGuestRamLow && a < PS2_RAM_SIZE && n <= PS2_RAM_SIZE - a;
    }

    // a 32-bit word of the live guest RAM (0: no RAM, outside it, or not 4-aligned)
    inline uint32_t rd32(uint32_t a)
    {
        const uint8_t *ram = gtasa::trainer::guestRam();
        uint32_t v = 0;
        if (ram && !(a & 3u) && inRam(a, 4))
            std::memcpy(&v, ram + a, 4);
        return v;
    }

    // a mission runs: the main script's ONMISSION variable (the offset the game keeps of it) is not 0
    inline bool onMission()
    {
        const uint32_t ofs = rd32(gtasa::addr::kOnMissionOfsVar);
        return ofs >= 8u && rd32(gtasa::addr::kScriptSpace + ofs) != 0;
    }

    // the bits of a 32-bit word as a float
    inline float asFloat(uint32_t bits)
    {
        float f;
        std::memcpy(&f, &bits, 4);
        return f;
    }

    // a float of the live guest RAM (rd32's rules)
    inline float rdf(uint32_t a) { return asFloat(rd32(a)); }

    // a signed 16-bit value of the live guest RAM (0: no RAM, outside it, or not 2-aligned)
    inline int rd16s(uint32_t a)
    {
        const uint8_t *ram = gtasa::trainer::guestRam();
        int16_t v = 0;
        if (ram && !(a & 1u) && inRam(a, 2))
            std::memcpy(&v, ram + a, 2);
        return v;
    }

    // a 32-bit word at `a` masked to 0x1FFFFFFF (KSEG addresses), any alignment, read from `ram` (the RDRAM base the
    // caller holds; not null): the readers of game-thread hooks (sa_camtrace, sa_jitterrec). 0 outside RAM.
    inline uint32_t rd32Masked(const uint8_t *ram, uint32_t a)
    {
        uint32_t v = 0;
        a &= 0x1FFFFFFFu;
        if (inRam(a, 4))
            std::memcpy(&v, ram + a, 4);
        return v;
    }

    // a byte of the live guest RAM (0: no RAM or outside it)
    inline int rd8(uint32_t a)
    {
        const uint8_t *ram = gtasa::trainer::guestRam();
        return ram && inRam(a, 1) ? ram[a] : 0;
    }

    // ---- cleanup F1 (world / render group): unsigned 16-bit read, the live-RAM writers, the caller-held-RAM readers --

    // an unsigned 16-bit value of the live guest RAM (0: no RAM, outside it, or not 2-aligned)
    inline uint32_t rd16(uint32_t a)
    {
        const uint8_t *ram = gtasa::trainer::guestRam();
        uint16_t v = 0;
        if (ram && !(a & 1u) && inRam(a, 2))
            std::memcpy(&v, ram + a, 2);
        return v;
    }

    // write a 32-bit word into the live guest RAM (nothing: no RAM, outside it, or not 4-aligned)
    inline void wr32(uint32_t a, uint32_t v)
    {
        uint8_t *ram = gtasa::trainer::guestRam();
        if (ram && !(a & 3u) && inRam(a, 4))
            std::memcpy(ram + a, &v, 4);
    }

    // write a 16-bit value into the live guest RAM (nothing: no RAM, outside it, or not 2-aligned)
    inline void wr16(uint32_t a, uint16_t v)
    {
        uint8_t *ram = gtasa::trainer::guestRam();
        if (ram && !(a & 1u) && inRam(a, 2))
            std::memcpy(ram + a, &v, 2);
    }

    // write a byte into the live guest RAM (nothing: no RAM, outside it)
    inline void wr8(uint32_t a, uint8_t v)
    {
        uint8_t *ram = gtasa::trainer::guestRam();
        if (ram && inRam(a, 1))
            ram[a] = v;
    }

    // write a float into the live guest RAM (wr32's rules)
    inline void wrf(uint32_t a, float f)
    {
        uint32_t v;
        std::memcpy(&v, &f, 4);
        wr32(a, v);
    }

    // `a` at or above the kernel area and [a & PS2_RAM_MASK, + n) inside RAM: the bound of the files that read at
    // `a & PS2_RAM_MASK` (sa_vehfeat, sa_paintjobs; cleanup F6: was their okAddr)
    inline bool inRamMasked(uint32_t a, uint32_t n) { return a >= gtasa::addr::kGuestRamLow && uint64_t(a & PS2_RAM_MASK) + n <= PS2_RAM_SIZE; }

    // KSEG0 / KSEG1 / mirror addresses fold to the physical one with this mask
    constexpr uint32_t kKsegMask = 0x1FFFFFFFu;

    // [a, a + n) ends inside `size` bytes without wrapping; no kernel-area lower bound (unlike inRam): the bound of the hook
    // files that hold their own RDRAM pointer (sa_drawdist, sa_population, sa_popspawn, sa_foliage, sa_timing ...).
    // [sa] bugs3: written as `a <= size - n` (n = 0 is false, as before); `a + n <= size` alone wraps for a near 2^32 (the
    // old sa_timing / sa_coop / sa_timing_physics bounds let a = 0xFFFFFFFC through: a read ~4 GB past the RAM block).
    inline bool inSpan(uint32_t a, uint32_t n, uint32_t size = PS2_RAM_SIZE) { return n != 0 && n <= size && a <= size - n; }

    // a T copied from `ram + a` (a RAM pointer the caller holds, may be null) when `ok` (the caller's bound test: inRam,
    // inSpan or its own); else T{}. The address is used as given: fold it with kKsegMask first where the caller does.
    template <class T>
    inline T load(const uint8_t *ram, uint32_t a, bool ok)
    {
        T v{};
        if (ram && ok)
            std::memcpy(&v, ram + a, sizeof v);
        return v;
    }

    // ---- cleanup F6: accessors with a success flag on a RAM pointer the caller holds (sa_trainer, sa_controls keep their
    // own pointer, set by their install, not trainer::guestRam()). false: `ram` null, outside RAM (inRam) or misaligned ----

    // the T at `a` into `v` (sizeof(T)-aligned)
    template <class T>
    inline bool readIn(const uint8_t *ram, uint32_t a, T &v)
    {
        if (!ram || (a & (sizeof(T) - 1u)) || !inRam(a, static_cast<uint32_t>(sizeof(T))))
            return false;
        std::memcpy(&v, ram + a, sizeof(T));
        return true;
    }

    // `v` written at `a` (sizeof(T)-aligned: a byte at any address)
    template <class T>
    inline bool writeIn(uint8_t *ram, uint32_t a, T v)
    {
        if (!ram || (a & (sizeof(T) - 1u)) || !inRam(a, static_cast<uint32_t>(sizeof(T))))
            return false;
        std::memcpy(ram + a, &v, sizeof(T));
        return true;
    }

    // the NUL-terminated string at `a` in `ram` (a RAM pointer the caller holds), at most `max` bytes; "" outside RAM
    inline std::string readCString(const uint8_t *ram, uint32_t a, uint32_t max = 256)
    {
        std::string s;
        a &= kKsegMask;
        while (ram && s.size() < max && inRam(a, 1) && ram[a])
            s.push_back(static_cast<char>(ram[a++]));
        return s;
    }

    // `v` copied to `ram + a` when `ram` is set and `ok` (load's rules)
    template <class T>
    inline void store(uint8_t *ram, uint32_t a, bool ok, T v)
    {
        if (ram && ok)
            std::memcpy(ram + a, &v, sizeof v);
    }

    // The bones of a person as the game last drew them: the HAnim hierarchy of the first atomic of its clump (sa_addr.h kHAnimInSkin):
    // `matrices` the world matrices (0x40 bytes each, rows right / up / at / position), `ids` the node ids (0x10 bytes each, the id first),
    // `count` the nodes. False for a person with no skeleton yet.
    inline bool pedBones(uint32_t ped, uint32_t &matrices, uint32_t &ids, uint32_t &count)
    {
        namespace a = gtasa::addr;
        const uint32_t clump = rd32(ped + a::kEntRwObject), link = inRam(clump, 0x10) ? rd32(clump + a::kClumpAtomics) : 0;
        if (!inRam(link, 0x10) || link == clump + a::kClumpAtomics)
            return false;
        const uint32_t skin = link - a::kAtomicLink + rd32(a::kHAnimInSkin), h = inRam(skin, 4) ? rd32(skin) : 0;
        if (!inRam(h, 0x14))
            return false;
        count = rd32(h + 4u) < 64u ? rd32(h + 4u) : 64u;
        matrices = rd32(h + 8u), ids = rd32(h + 0x10u);
        return count && inRam(matrices, 0x40u * count) && inRam(ids, 0x10u * count);
    }
}
