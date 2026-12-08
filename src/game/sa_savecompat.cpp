// [sa] LOADFLIP2 (2026-11-28): the memory-card STREAMING block keeps the PS2 format with wide ids.
//
// CStreaming::Save (ovl_mc 0x895210) writes one byte per CStreamingInfo entry (the entry's flags if it is loaded, else 0xFF) and
// CStreaming::Load (ovl_mc 0x895290) reads them back and ORs them into the loaded entries' +6 byte. The PS2 game (and so every
// real PS2 save, and our builds before 11-27 12:50) has 0x4E26 = 20006 entries. The wide-id S-layout (tools/relocate_tables.py
// --shift*) had shifted that loop bound by kTotalIdExtra (28441 entries): loading a PS2 save then read 8435 bytes past the
// block, ORed the next blocks' bytes into the loaded TXD / COL / IPL entries (load state 1 -> 3, 5, 7: "loaded" is gone but
// the data stays) and CColStore::RequestCollision / the IPL walk re-requested those slots and ran LoadAllRequestedModels
// three times every frame).
//
// tools/relocate_tables.py now keeps the 0x4E26 bound and walks the ORIGINAL ids, mapping each through saStreamSaveEntry
// (old id -> wide id: the S-layout moves every kind base up). Saves written by the 11-27 .. 11-28 builds (one byte per WIDE
// id) still load: at entry 0x4E26 saStreamLoadBound peeks the work buffer; a PS2-format block is followed by the next block's
// "BLOCK" tag (a flag byte is never 'B': its low 3 bits are 0, or it is 0xFF), anything else is the wide format, so the bytes
// read so far are re-applied 1:1 and the loop continues to the wide count.
// Switch: SA_SAVE_STREAM_PS2=0 = the 11-27 behaviour (save / load one byte per wide id; PS2 saves then load wrong).
#include <cstdint>
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "game/sa_wideids.h"
#include "ps2_runtime_macros.h" // PS2_RAM_MASK, Ps2FastRead8 / Ps2FastRead32

namespace
{
    namespace w = gtasa::wideids;

    constexpr uint32_t kOldStreamEntries = 0x4E26u;                      // CStreamingInfo loop bound of the PS2 game (20006)
    constexpr uint32_t kWideStreamEntries = kOldStreamEntries + w::kTotalIdExtra; // the 11-27 builds' save block
    constexpr uint32_t kEntryStride = 12u;                               // sizeof(CStreamingInfo)
    constexpr uint32_t kStateOff = 6u;                                   // load state (low 3 bits) + flags
    // ovl_mc LoadDataFromWorkBuffer (0x88E9B0): buffer base [gp+0x12C8], read offset [gp+0x12CC], bytes in it [gp-0x3460]
    constexpr int32_t kGpBufBase = 0x12C8;
    constexpr int32_t kGpBufOff = 0x12CC;
    constexpr int32_t kGpBufLen = -0x3460;
    constexpr uint32_t kSpByte = 0x3F;                                   // CStreaming::Load reads each byte to $sp+0x3F

    // SA_SAVE_STREAM_PS2=0: the 11-27 wide block (read once)
    const bool g_ps2Format = sa_env::defaultOn("SA_SAVE_STREAM_PS2");

    // old (PS2) streaming id -> this build's id: models keep theirs, every later kind moves up by the extras below it
    uint32_t wideId(uint32_t k)
    {
        uint32_t d = 0;
        if (k >= 0x3AE8u)
            d += w::kIdExtra;
        if (k >= 0x4902u)
            d += w::kTxdExtra;
        if (k >= 0x4A01u)
            d += w::kColExtra;
        if (k >= 0x4B01u)
            d += w::kIplExtra;
        return k + d;
    }

    struct LoadState
    {
        bool wide = false;              // this load is a wide-format block
        std::vector<uint8_t> bytes;     // the bytes read so far (index = save index)
        std::vector<uint8_t> states;    // every entry's +6 byte before the load touched entries 1..
    };
    LoadState g_load;

    uint32_t entryAddr(uint32_t id) { return w::kStreamingInfo + kEntryStride * id; }

    // The guest's own rule (0x8952BC..0x8952E4): a loaded entry (state & 7 == 1) gets the byte ORed in, unless it is 0xFF.
    void applyByte(uint8_t *rdram, uint32_t id, uint8_t b)
    {
        uint8_t &s = rdram[(entryAddr(id) + kStateOff) & PS2_RAM_MASK];
        if ((s & 7u) == 1u && b != 0xFFu)
            s = static_cast<uint8_t>(s | b);
    }

    // true when the work buffer's next bytes are the next block's "BLOCK" tag (as many of them as the buffer holds)
    bool nextIsBlockTag(const uint8_t *rdram, uint32_t gp)
    {
        const uint32_t base = Ps2FastRead32(rdram, gp + kGpBufBase);
        const uint32_t off = Ps2FastRead32(rdram, gp + kGpBufOff);
        const uint32_t len = Ps2FastRead32(rdram, gp + static_cast<uint32_t>(kGpBufLen));
        static const char kTag[] = "BLOCK";
        if (off >= len)
            return true; // the block ends exactly at the buffer's end: cannot look, take the PS2 format
        for (uint32_t i = 0; i < 5u && off + i < len; ++i)
            if (Ps2FastRead8(rdram, base + off + i) != static_cast<uint8_t>(kTag[i]))
                return false;
        return true;
    }
}

// s0 of the next loop iteration: the CStreamingInfo for save index k (save: load = 0; load: load = 1).
extern "C" uint32_t saStreamSaveEntry(uint32_t k, uint32_t load)
{
    if (!g_ps2Format || (load && g_load.wide))
        return entryAddr(k);
    return entryAddr(wideId(k));
}

// The save loop's bound: 0x4E26 (the PS2 format), the wide count with SA_SAVE_STREAM_PS2=0.
extern "C" uint32_t saStreamSaveBound()
{
    return g_ps2Format ? kOldStreamEntries : kWideStreamEntries;
}

// The load loop's bound, evaluated after each byte (k = bytes read so far): 0x4E26, or the wide count for a wide save.
extern "C" uint32_t saStreamLoadBound(uint8_t *rdram, uint32_t gp, uint32_t sp, uint32_t k)
{
    if (!g_ps2Format)
        return kWideStreamEntries;
    if (!rdram || k == 0u)
        return kOldStreamEntries;
    if (k == 1u)
    {
        g_load.wide = false;
        g_load.bytes.assign(kWideStreamEntries, 0xFFu);
        g_load.states.resize(kWideStreamEntries);
        for (uint32_t id = 0; id < kWideStreamEntries; ++id)
            g_load.states[id] = rdram[(entryAddr(id) + kStateOff) & PS2_RAM_MASK];
    }
    if (k <= g_load.bytes.size())
        g_load.bytes[k - 1u] = rdram[(sp + kSpByte) & PS2_RAM_MASK];
    if (g_load.wide)
        return kWideStreamEntries;
    if (k < kOldStreamEntries || w::kTotalIdExtra == 0u)
        return kOldStreamEntries;
    if (nextIsBlockTag(rdram, gp))
    {
        std::printf("[savecompat] STREAMING block: PS2 format (%u entries, old ids mapped to wide ids)\n", kOldStreamEntries);
        std::fflush(stdout);
        return kOldStreamEntries;
    }
    // a wide save of the 11-27 builds: undo the mapped bytes (entry 0 maps to itself) and apply them 1:1
    for (uint32_t id = 1; id < kWideStreamEntries; ++id)
        rdram[(entryAddr(id) + kStateOff) & PS2_RAM_MASK] = g_load.states[id];
    for (uint32_t id = 1; id < kOldStreamEntries; ++id)
        applyByte(rdram, id, g_load.bytes[id]);
    g_load.wide = true;
    std::printf("[savecompat] STREAMING block: wide format of the 11-27 builds (%u entries)\n", kWideStreamEntries);
    std::fflush(stdout);
    return kWideStreamEntries;
}
