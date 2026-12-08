// [sa] Open sea to the far clip: the game's limit of 70 sea blocks outside the map, lifted.
//
// CWaterLevel splits the map into 12 x 12 blocks of 500 units. Each frame ScanThroughBlocks (0x183A90) walks the blocks the
// camera frustum covers up to the far plane; blocks inside the map mark their water.dat quads, blocks on the map's border
// row and outside it (the open sea beyond the 6000 x 6000 map) go to a list RenderWater (0x182850) draws as flat sea
// rectangles, in two passes. That list holds 70 blocks (the callback 0x1839D0 drops the rest). With the PS2's far clip
// (about 1300 at most) the frustum covers fewer than 70 blocks; with the view distance raised (sa_drawdist: far clip x view %,
// up to about 4000) it covers well over 100, the scan order drops whole rows, and the far sea shows as sharp, axis-aligned
// rectangles with the fog colour between them (Mount Chiliad's west slope, the coast; internal WATER_REPORT).
//
// Here: the callback keeps the blocks the game drops (in scan order, up to `max` blocks in all); at the end of each of
// RenderWater's two loops over the list (its calls 0x3C4DA0 at 0x182B78 and 0x189080 at 0x183978) the kept blocks are drawn
// with the same guest functions and arguments the loop uses. A call an EE checkpoint cuts short returns to the loop's end
// call site, which runs the hook again: it goes on with the next block. Default on; SA_WATER_BLOCKS=0 or `water off`: the
// game's 70. SA_WATER_BLOCKS_MAX (default 400, 70..2000): blocks in all. `water` reports the counts.
#include "game/sa_waterblocks.h"
#include "game/sa_addr.h"  // game addresses: namespace worldrender::waterblocks
#include "game/sa_guest.h" // guest RAM readers (rd32 / rdf / store)
#include "game/sa_hook.h"  // sa_hook::replace / callGuest
#include "game/sa_diag.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "runtime/ps2_control.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <string>
#include <vector>

namespace gtasa::waterblocks
{
    namespace
    {
        using namespace ::gtasa::addr::worldrender::waterblocks; // its game addresses: src/game/sa_addr.h
        constexpr int kDefaultMax = 400, kMaxLimit = 2000;

        PS2Runtime::RecompiledFunction g_origScan = nullptr, g_origCallback = nullptr, g_origRender = nullptr;
        PS2Runtime::RecompiledFunction g_origLoop1End = nullptr, g_origLoop2End = nullptr;
        PS2Runtime::RecompiledFunction g_detail = nullptr, g_flat = nullptr, g_rect = nullptr;
        bool g_envOff = false;
        std::atomic<bool> g_on{true};
        std::atomic<int> g_max{kDefaultMax};

        // game thread only: the blocks the game's list could not take, this frame's scan
        struct Block
        {
            int16_t x, y;
        };
        std::vector<Block> g_extra;
        size_t g_next1 = 0, g_next2 = 0; // RenderWater: the next kept block of loop 1 / loop 2
        int g_part1 = 0;                 // loop 1: the next of a block's (up to) two strips

        std::atomic<uint32_t> g_lastGame{0}, g_lastExtra{0}, g_peakWanted{0}, g_lastDrawn1{0}, g_lastDrawn2{0};
        std::atomic<uint64_t> g_scans{0}, g_overScans{0}, g_dropped{0}, g_cuts{0}, g_renders{0};
        uint32_t g_drawn1 = 0, g_drawn2 = 0;

        int32_t gpr(R5900Context *ctx, int r) { return static_cast<int32_t>(GPR_U32(ctx, r)); }

        PS2_GUEST_CC void scanHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t ra = GPR_U32(ctx, 31);
            g_extra.clear();
            g_origScan(rdram, ctx, runtime);
            if (g_checkpointUnwind || ctx->pc != ra)
                return;
            const uint32_t game = sa_guest::rd32(kOutsideCount), extra = static_cast<uint32_t>(g_extra.size());
            g_lastGame.store(game, std::memory_order_relaxed);
            g_lastExtra.store(extra, std::memory_order_relaxed);
            if (game + extra > g_peakWanted.load(std::memory_order_relaxed))
                g_peakWanted.store(game + extra, std::memory_order_relaxed);
            g_scans.fetch_add(1, std::memory_order_relaxed);
            if (extra)
                g_overScans.fetch_add(1, std::memory_order_relaxed);
        }

        // (x, y): the game appends a border / outside block while its count is below 70 (0x183A18 - 0x183A40)
        PS2_GUEST_CC void callbackHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (g_on.load(std::memory_order_relaxed))
            {
                const int32_t x = gpr(ctx, 4), y = gpr(ctx, 5);
                const bool listed = x <= 0 || y <= 0 || x >= 11 || y >= 11;
                if (listed && static_cast<int32_t>(sa_guest::rd32(kOutsideCount)) >= kOutsideCap)
                {
                    if (static_cast<int>(g_extra.size()) + kOutsideCap < g_max.load(std::memory_order_relaxed))
                        g_extra.push_back({static_cast<int16_t>(x), static_cast<int16_t>(y)});
                    else
                        g_dropped.fetch_add(1, std::memory_order_relaxed);
                }
            }
            g_origCallback(rdram, ctx, runtime);
        }

        PS2_GUEST_CC void renderWaterHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            g_next1 = g_next2 = 0;
            g_part1 = 0;
            g_drawn1 = g_drawn2 = 0;
            g_renders.fetch_add(1, std::memory_order_relaxed);
            g_origRender(rdram, ctx, runtime);
        }

        // loop 1's body for one kept block (0x182930 - 0x182B60): strip `part` (0: the x strip or the whole block, 1: the y
        // strip of a map edge block); false when the block has no such strip
        bool loop1Args(const Block &b, int part, R5900Context *ctx, bool &detail)
        {
            const float cx = (static_cast<float>(b.x) + 0.5f) * 500.0f - 3000.0f, cy = (static_cast<float>(b.y) + 0.5f) * 500.0f - 3000.0f;
            const uint32_t m = sa_guest::rd32(kCamMatrixPtr) & sa_guest::kKsegMask;
            const uint32_t p = m ? m + 0x30u : kCamPlacementPos;
            const float dx = sa_guest::rdf(p) - cx, dy = sa_guest::rdf(p + 4u) - cy, dz = sa_guest::rdf(p + 8u);
            detail = std::sqrt(dx * dx + dy * dy + dz * dz) < sa_guest::rdf(kDetailRange);
            float f12 = 0.0f, f13 = 1.0f, f14 = 0.0f, f15 = 1.0f; // first call: x from / to, y from / to (block fractions)
            float g12 = 0.0f, g13 = 1.0f, g14 = 0.0f, g15 = 1.0f; // second call
            bool first = true, second = false;
            if (b.x >= 0 && b.y >= 0 && b.x < 12 && b.y < 12) // a block of the map's edge row: only the strip outside water.dat
            {
                first = false;
                if (b.x == 0)
                    f13 = 0.04f, first = true;
                else if (b.x == 11)
                    f12 = 0.96f, first = true;
                if (b.y == 0)
                    g15 = 0.04f, second = true;
                else if (b.y == 11)
                    g14 = 0.96f, g15 = 1.0f, second = true;
            }
            if (part == 0 && !first)
                return false;
            if (part == 1 && !second)
                return false;
            SET_GPR_U32(ctx, 4, static_cast<uint32_t>(b.x));
            SET_GPR_U32(ctx, 5, static_cast<uint32_t>(b.y));
            ctx->f[12] = part ? g12 : f12;
            ctx->f[13] = part ? g13 : f13;
            ctx->f[14] = part ? g14 : f14;
            ctx->f[15] = part ? g15 : f15;
            return true;
        }

        // 0x3C4DA0 (a render-state call with 18 callers): RenderWater's call after loop 1 first draws the kept blocks
        PS2_GUEST_CC void loop1EndHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (GPR_U32(ctx, 31) == kRaLoop1End && g_on.load(std::memory_order_relaxed))
            {
                while (g_next1 < g_extra.size())
                {
                    const Block b = g_extra[g_next1];
                    const int part = g_part1;
                    if (part == 0)
                        g_part1 = 1;
                    else
                    {
                        g_part1 = 0;
                        ++g_next1;
                    }
                    bool detail = false;
                    if (!loop1Args(b, part, ctx, detail))
                        continue;
                    ++g_drawn1;
                    if (!sa_hook::callGuest(detail ? g_detail : g_flat, detail ? kFnDetailBlock : kFnFlatBlock, kSiteLoop1End, rdram, ctx, runtime))
                    {
                        g_cuts.fetch_add(1, std::memory_order_relaxed);
                        return; // resumed, the call returns to the jal at 0x182B78: this hook again
                    }
                }
                g_lastDrawn1.store(g_drawn1, std::memory_order_relaxed);
                SET_GPR_U32(ctx, 31, kRaLoop1End);
                ctx->pc = kFnLoop1End;
            }
            g_origLoop1End(rdram, ctx, runtime);
        }

        // 0x189080 (only called at 0x183978): loop 2 for the kept blocks outside the map (0x1837D0 - 0x183960)
        PS2_GUEST_CC void loop2EndHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (GPR_U32(ctx, 31) == kRaLoop2End && g_on.load(std::memory_order_relaxed))
            {
                const uint32_t sp = GPR_U32(ctx, 29) & sa_guest::kKsegMask;
                uint8_t *ram = rdram;
                const bool ok = sa_guest::inSpan(sp + 0x80u, 0x40u);
                while (ok && g_next2 < g_extra.size())
                {
                    const Block b = g_extra[g_next2++];
                    if (b.x >= 0 && b.y >= 0 && b.x < 12 && b.y < 12)
                        continue;
                    for (uint32_t r = 0x80u; r <= 0xB0u; r += 0x10u) // four corner records {0, 1.0, 0, u8 0, u8 0}
                    {
                        sa_guest::store(ram, sp + r, true, 0.0f);
                        sa_guest::store(ram, sp + r + 4u, true, 1.0f);
                        sa_guest::store(ram, sp + r + 8u, true, 0.0f);
                        sa_guest::store(ram, sp + r + 12u, true, static_cast<uint16_t>(0));
                    }
                    SET_GPR_U32(ctx, 4, static_cast<uint32_t>(500 * b.x - 3000));
                    SET_GPR_U32(ctx, 5, static_cast<uint32_t>(500 * (b.x + 1) - 3000));
                    SET_GPR_U32(ctx, 6, static_cast<uint32_t>(500 * b.y - 3000));
                    SET_GPR_U32(ctx, 7, static_cast<uint32_t>(500 * (b.y + 1) - 3000));
                    SET_GPR_U32(ctx, 8, sp + 0xB0u);
                    SET_GPR_U32(ctx, 9, sp + 0xA0u);
                    SET_GPR_U32(ctx, 10, sp + 0x90u);
                    SET_GPR_U32(ctx, 11, sp + 0x80u);
                    ++g_drawn2;
                    if (!sa_hook::callGuest(g_rect, kFnRect, kSiteLoop2End, rdram, ctx, runtime))
                    {
                        g_cuts.fetch_add(1, std::memory_order_relaxed);
                        return; // resumed, the call returns to the jal at 0x183978: this hook again
                    }
                }
                g_lastDrawn2.store(g_drawn2, std::memory_order_relaxed);
                SET_GPR_U32(ctx, 31, kRaLoop2End);
                ctx->pc = kFnLoop2End;
            }
            g_origLoop2End(rdram, ctx, runtime);
        }

        std::string report()
        {
            char b[400];
            std::snprintf(b, sizeof(b),
                          "ok on=%d max=%d game=%u extra=%u wanted=%u peak=%u drawn1=%u drawn2=%u scans=%llu over_scans=%llu "
                          "renders=%llu dropped=%llu cut=%llu",
                          g_on.load() ? 1 : 0, g_max.load(), g_lastGame.load(), g_lastExtra.load(), g_lastGame.load() + g_lastExtra.load(),
                          g_peakWanted.load(), g_lastDrawn1.load(), g_lastDrawn2.load(), static_cast<unsigned long long>(g_scans.load()),
                          static_cast<unsigned long long>(g_overScans.load()), static_cast<unsigned long long>(g_renders.load()),
                          static_cast<unsigned long long>(g_dropped.load()), static_cast<unsigned long long>(g_cuts.load()));
            return b;
        }
    }

    void install(PS2Runtime &runtime)
    {
        g_envOff = sa_env::off("SA_WATER_BLOCKS");
        g_max.store(sa_env::intClamped("SA_WATER_BLOCKS_MAX", kDefaultMax, kOutsideCap, kMaxLimit));
        bool ok = !g_envOff;
        if (ok)
        {
            g_detail = runtime.lookupFunction(kFnDetailBlock);
            g_flat = runtime.lookupFunction(kFnFlatBlock);
            g_rect = runtime.lookupFunction(kFnRect);
            ok = g_detail && g_flat && g_rect &&
                 sa_hook::replace(runtime, kFnScanBlocks, &scanHook, g_origScan, "water") &&
                 sa_hook::replace(runtime, kFnBlockCallback, &callbackHook, g_origCallback, "water") &&
                 sa_hook::replace(runtime, kFnRenderWater, &renderWaterHook, g_origRender, "water") &&
                 sa_hook::replace(runtime, kFnLoop1End, &loop1EndHook, g_origLoop1End, "water") &&
                 sa_hook::replace(runtime, kFnLoop2End, &loop2EndHook, g_origLoop2End, "water");
            if (!ok)
                std::fprintf(stderr, "[sa-water] sea blocks: not installed\n");
        }
        g_on.store(ok);
        gtasa::diag::health::add("water_blocks", "open sea to the far clip, past the game's 70 blocks (SA_WATER_BLOCKS=0: off)", ok);

        // water [on|off|max N|reset]: the kept blocks (game = the game's list, extra = kept here, wanted = both, drawn1 / drawn2:
        // the kept blocks each loop drew in the last RenderWater, cut = calls an EE checkpoint cut short)
        ps2control::addCommand("water", [ok](const std::string &args, ps2control::Reply reply) {
            if (args == "on" || args == "off")
            {
                if (!ok)
                    return reply("error off for this run (SA_WATER_BLOCKS=0 or not installed)");
                g_on.store(args == "on");
            }
            else if (args.rfind("max ", 0) == 0)
            {
                const int n = std::atoi(args.c_str() + 4);
                if (n < kOutsideCap || n > kMaxLimit)
                    return reply("error max 70..2000");
                g_max.store(n);
            }
            else if (args == "reset")
            {
                g_peakWanted.store(0);
                g_scans.store(0);
                g_overScans.store(0);
                g_dropped.store(0);
                g_cuts.store(0);
                g_renders.store(0);
            }
            else if (!args.empty() && args != "status")
                return reply("error usage: water [on|off|max N|reset|status]");
            reply(report());
        });
    }
}
