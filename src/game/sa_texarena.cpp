// [sa] Dedicated guest-address arena for TXD pixel buffers (SLUS_209.46 v1.03).
//
// Keeps TXD raster pixel/CLUT/DMA buffers (allocated by fn_003534E8, 0x3534E8..0x355028) in a
// separate CMemoryHeap at 0x0A000000..0x0FFFC000 (96 MB, default) or 0x0C000000..0x0FFFC000 (64 MB, SA_TEX_ARENA_STREAM=0) so they
// never consume or fragment the main guest heap. Guest pointers and GS DMA uploads remain 100% normal.
// Stream budget: CStreaming::ms_memoryUsed (0x66BE0C) is recomputed from the per-tag byte tallies
// (CMemoryMgr::GetMemoryUsedByTag 7/8/0xB/0xC/0xD, 0x101650) after each model load / removal, never from CStreamingInfo::size,
// and the arena allocations bypass that tally: texture pixels in the arena are NOT charged to the budget (~2x effective
// budget for the same real memory). When the arena is full the allocation falls back to the main heap and is charged
// again, so the budget never undercounts without room. Arena 96 MB + heap 151 MB balance a non-texture stream of ~110 MB
// (pixels ~0.9x of it).
// Switches: SA_TEX_ARENA=0 old main-heap allocation; SA_TEX_ARENA_STREAM=0 keeps the 64 MB arena.
// Only with 256 MB of game memory (the arena is the upper half of the 256 MB RAM block): with 128 MB the arena is off, the heap and the
// stream accounting are the old ones and no extra memory is used.

#include "game/sa_ramview.h"
#include "core/guest/whole_call.h"
#include "game/sa_texarena.h"
#include "game/sa_addr.h" // [sa] game addresses (cleanup F1: the named constants of this file)
#include "game/sa_guest.h" // guest RAM readers (load)
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ps2_control.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace gtasa::texarena
{
    namespace
    {
        // game addresses: src/game/sa_addr.h (the CMemoryHeap names are sa_drawdist's / sa_limits')
        using ::gtasa::addr::worldrender::drawdist::kMainHeapObj, ::gtasa::addr::worldrender::drawdist::kFnHeapAlloc,
            ::gtasa::addr::worldrender::drawdist::kFnHeapFreeCore, ::gtasa::addr::worldrender::drawdist::kFnMoveMemory,
            ::gtasa::addr::worldrender::drawdist::kAllocatorCodeEnd;
        using ::gtasa::addr::worldrender::limits::kFnHeapInit;
        using namespace ::gtasa::addr::worldrender::texarena; // kFnTexStreamReadStart / End

        int g_ramMb = 0;
        gtasa::RamPtr g_ram; // game/sa_ramview.h
        bool g_arenaReady = false;
        PS2Runtime::RecompiledFunction g_origAlloc = nullptr;
        PS2Runtime::RecompiledFunction g_origFree = nullptr;
        PS2Runtime::RecompiledFunction g_origMove = nullptr;

        std::atomic<uint64_t> g_allocs{0}, g_frees{0}, g_fallbacks{0};

        uint32_t rd32(uint32_t a) { return sa_guest::load<uint32_t>(g_ram, a & PS2_RAM_MASK, (a & PS2_RAM_MASK) + 4u <= PS2_RAM_SIZE); }
        uint8_t rd8(uint32_t a) { return sa_guest::load<uint8_t>(g_ram, a & PS2_RAM_MASK, (a & PS2_RAM_MASK) < PS2_RAM_SIZE); }

        bool isFromTexStreamRead(uint32_t sp)
        {
            for (uint32_t i = 0; i < 40u; ++i)
            {
                const uint32_t w = rd32(sp + i * 4u);
                if (w >= kFnTexStreamReadStart && w < kFnTexStreamReadEnd)
                    return true;
                if (w >= kAllocatorCodeEnd && w < ::gtasa::addr::kCodeScanEnd && (w & 3u) == 0u)
                {
                    const uint32_t op = rd32(w - 8u);
                    if ((op >> 26) == 3u)
                        break;
                }
            }
            return false;
        }

        core::hook::WholeSite g_initSite{"texture arena made"}; // hookcut: callee 0x10CD50
        core::hook::WholeSite g_allocSite{"texture arena allocation"};
        void ensureArenaInit(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (g_arenaReady)
                return;
            g_arenaReady = true;
            const uint32_t base = arenaBase();
            const uint32_t start = arenaStart();
            std::memset(rdram + base, 0, 0x100u);
            const R5900Context saved = *ctx;
            SET_GPR_U32(ctx, 4, base);
            SET_GPR_U32(ctx, 5, start);
            SET_GPR_U32(ctx, 6, kArenaEnd - start);
            SET_GPR_U32(ctx, 7, 0u);
            if (auto fn = runtime->lookupFunction(kFnHeapInit))
                core::hook::callWhole(g_initSite, fn, rdram, ctx, runtime);
            *ctx = saved;
            std::fprintf(stderr, "[sa-texarena] initialized 0x%08x-0x%08x (%.1f MB)\n",
                         start, kArenaEnd, (kArenaEnd - start) / 1048576.0);
        }

        PS2_GUEST_CC void heapAllocHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (GPR_U32(ctx, 4) == kMainHeapObj && isFromTexStreamRead(GPR_U32(ctx, 29)))
            {
                ensureArenaInit(rdram, ctx, runtime);
                SET_GPR_U32(ctx, 4, arenaHeapObj());
                if (!core::hook::callWhole(g_allocSite, g_origAlloc, rdram, ctx, runtime)) // half an allocation is no "no memory"
                    return;
                if (GPR_U32(ctx, 2) != 0u)
                {
                    g_allocs.fetch_add(1, std::memory_order_relaxed);
                    return;
                }
                g_fallbacks.fetch_add(1, std::memory_order_relaxed);
                SET_GPR_U32(ctx, 4, kMainHeapObj);
            }
            g_origAlloc(rdram, ctx, runtime);
        }

        PS2_GUEST_CC void heapFreeHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t pay = GPR_U32(ctx, 5);
            if (g_arenaReady && pay >= arenaStart() && pay < kArenaEnd)
            {
                SET_GPR_U32(ctx, 4, arenaHeapObj());
                g_frees.fetch_add(1, std::memory_order_relaxed);
            }
            g_origFree(rdram, ctx, runtime);
        }

        PS2_GUEST_CC void moveMemoryHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t ptr = GPR_U32(ctx, 4);
            if (g_arenaReady && ptr >= arenaStart() && ptr < kArenaEnd)
            {
                SET_GPR_U32(ctx, 2, ptr);
                ctx->pc = GPR_U32(ctx, 31);
                return;
            }
            g_origMove(rdram, ctx, runtime);
        }

        bool hook(PS2Runtime &rt, uint32_t addr, PS2Runtime::RecompiledFunction fn, PS2Runtime::RecompiledFunction &orig)
        {
            orig = rt.lookupFunction(addr);
            if (!orig)
                return false;
            rt.replaceFunction(addr, fn);
            return true;
        }
    } // namespace

    bool enabled()
    {
        if (PS2_RAM_SIZE < 0x10000000u || g_ramMb < 256) // [sa] only with the 256 MB game memory: the arena is the upper RAM
            return false;
        return sa_env::defaultOn("SA_TEX_ARENA");
    }

    void setRamMb(int mb) { g_ramMb = mb; }

    bool streamDiscountEnabled()
    {
        if (!enabled())
            return false;
        return sa_env::defaultOn("SA_TEX_ARENA_STREAM");
    }

    uint32_t arenaBase()
    {
        static const uint32_t base = streamDiscountEnabled() ? 0x0A000000u : 0x0C000000u; // 96 MB vs 64 MB; read once: the allocator's hooks ask all the time
        return base;
    }

    bool inArena(uint32_t addr)
    {
        return g_arenaReady && addr >= arenaStart() && addr < kArenaEnd;
    }

    void stats(uint32_t &usedBytes, uint32_t &freeBytes, uint32_t &largestFree)
    {
        usedBytes = freeBytes = largestFree = 0;
        if (!g_arenaReady || !g_ram)
            return;
        const uint32_t start = rd32(arenaHeapObj());
        const uint32_t end = rd32(arenaHeapObj() + 4u);
        uint32_t b = start;
        while (b >= arenaStart() && b < end && b + 0x10u <= kArenaEnd)
        {
            const uint32_t sz = rd32(b);
            if ((sz & 0xFu) || b + 0x10u + sz > end)
                break;
            if (rd8(b + 4u))
                usedBytes += sz;
            else
            {
                freeBytes += sz;
                largestFree = std::max(largestFree, sz);
            }
            b += 0x10u + sz;
        }
    }

    void install(PS2Runtime &runtime)
    {
        if (!enabled())
        {
            std::fprintf(stderr, "[sa-texarena] off (%s)\n", g_ramMb < 256 ? "game memory under 256 MB" : "SA_TEX_ARENA=0");
            return;
        }
        g_ram = runtime.memory().getRDRAM();
        const bool ok = hook(runtime, kFnHeapAlloc, &heapAllocHook, g_origAlloc) &&
                        hook(runtime, kFnHeapFreeCore, &heapFreeHook, g_origFree) &&
                        hook(runtime, kFnMoveMemory, &moveMemoryHook, g_origMove);
        if (!ok)
        {
            std::fprintf(stderr, "[sa-texarena] hook install failed\n");
            return;
        }
        ps2control::addCommand("texarena", [](const std::string &, ps2control::Reply reply) {
            uint32_t u = 0, f = 0, l = 0;
            stats(u, f, l);
            char b[256];
            std::snprintf(b, sizeof b, "ok used=%.2fMB free=%.2fMB largest=%.2fMB allocs=%llu frees=%llu fallbacks=%llu",
                          u / 1048576.0, f / 1048576.0, l / 1048576.0,
                          (unsigned long long)g_allocs.load(), (unsigned long long)g_frees.load(),
                          (unsigned long long)g_fallbacks.load());
            reply(b);
        });
        std::fprintf(stderr, "[sa-texarena] on (0x%08x-0x%08x, %.0f MB, SA_TEX_ARENA=0 off; SA_TEX_ARENA_STREAM=0: 64 MB)\n",
                     arenaBase(), kArenaEnd, (kArenaEnd - arenaBase()) / 1048576.0);
    }
} // namespace gtasa::texarena
