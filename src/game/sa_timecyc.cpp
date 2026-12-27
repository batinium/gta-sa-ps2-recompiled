// [sa] Time cycle without float noise.
//
// CTimeCycle::Update (0x2781E0) blends the stored colour sets of the hours around the clock into the "current" set
// ($706740..): ints (sky, ambient, fog colours...) are the truncated result of  a * (1 - t) + b * t.  Where both hours
// hold the same value (all the night's plateaus) that sum is a, or a - 1 ulp, depending on the rounding noise of this
// frame's t - and truncating it gave a or a - 1: every sky / ambient / fog colour flipped by one level from one game
// frame to the next.  The renderer's 16-bit frame (5 bits a channel, steps of 8) turns a level that sits on a step into a
// visible step: the whole night sky and everything lit by it flickered (user captures 00:43, 00:51, 01:39: whole frame
// +-2..4 in G and B alternating every few frames).  The PS2's FPU truncates every result, which the host does not.
//
// Measures (SA_TIMECYC / `timing timecyc N`: 0 as before, 2 = default, 1 and 3 add the rounding):
//  2. after the original, every 16-bit colour field and float colour of the current set keeps last frame's value unless the new
//     one moved by more than one level, or has stayed for kHoldFrames frames (a real slow change, one level an hour).
//  1. (option, measured: halves the flips, does not stop them) the blend runs with the host's FP rounding toward zero
//     (the PS2's), as the water program does.
#include "game/sa_ramview.h"
#include "core/guest/whole_call.h"
#include "game/sa_timing.h"
#include "game/sa_addr.h" // [sa] game addresses (cleanup F1: the named constants of this file)
#include "game/sa_guest.h" // [sa] bugs3: inSpan / load / store
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ps2_host_std.h"
#include "runtime/ps2_memory.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace gtasa::timing
{
    namespace
    {
        using namespace ::gtasa::addr::worldrender::timecyc; // kFnTimeCycleUpdate, kBase / kEnd (the current colour set): src/game/sa_addr.h
        constexpr uint32_t kHoldFrames = 30;
        constexpr uint32_t kWords = (kEnd - kBase) / 4;

        gtasa::RamPtr g_ram; // game/sa_ramview.h
        PS2Runtime::RecompiledFunction g_orig = nullptr;
        int g_mode = 2; // bit 0: rounding toward zero, bit 1: hysteresis
        uint32_t g_calls = 0, g_held = 0, g_accepted = 0;

        struct Lane
        {
            int32_t held = 0, cand = 0;
            uint32_t seen = 0;
            bool valid = false;
        };
        Lane g_lane[kWords * 2];
        struct FloatLane
        {
            float held = 0, cand = 0;
            uint32_t seen = 0;
            bool valid = false;
        };
        FloatLane g_float[kWords];

        // [sa] bugs3: through sa_guest (null RAM / outside it: 0, nothing written); these had no bound or null check
        uint32_t rd32(uint32_t a) { return sa_guest::load<uint32_t>(g_ram, a, sa_guest::inSpan(a, 4)); }
        void wr32(uint32_t a, uint32_t v) { sa_guest::store(g_ram, a, sa_guest::inSpan(a, 4), v); }

        // value `v` of a lane this frame: the held one, or v when it moved by more than one level or stayed
        int32_t settle(Lane &l, int32_t v)
        {
            if (!l.valid)
            {
                l = {v, v, 0, true};
                return v;
            }
            if (v == l.held)
            {
                l.seen = 0;
                return l.held;
            }
            if (std::abs(v - l.held) > 1)
            {
                l.held = l.cand = v;
                l.seen = 0;
                ++g_accepted;
                return v;
            }
            if (v == l.cand)
                ++l.seen;
            else
            {
                l.cand = v;
                l.seen = 1;
            }
            if (l.seen >= kHoldFrames)
            {
                l.held = v;
                l.seen = 0;
                ++g_accepted;
                return v;
            }
            ++g_held;
            return l.held;
        }

        // the words of the set are 16-bit pairs (colours, counts) or floats (blends, distances, int-derived colours / 255),
        // told apart by value: a float word has a plausible exponent and a high half above 0x0100
        void hysteresis()
        {
            for (uint32_t k = 0; k < kWords; ++k)
            {
                const uint32_t a = kBase + 4 * k;
                const uint32_t w = rd32(a);
                const bool isFloat = (w & 0x7F800000u) != 0 && (w >> 16) > 0x0100u;
                if (isFloat)
                {
                    // float noise (a few ulps of the blend, 2.5e-4 of the value at most) is dropped; below 1.0 a step of one
                    // colour level (1 / 255, an int-derived ambient) is held like the 16-bit lanes'
                    float f;
                    std::memcpy(&f, &w, 4);
                    FloatLane &l = g_float[k];
                    if (!l.valid)
                        l = {f, f, 0, true};
                    const float d = std::fabs(f - l.held), af = std::fabs(l.held);
                    if (d <= af * 2.5e-4f)
                        ;
                    else if (af < 1.0f && d <= 1.2f / 255.0f)
                    {
                        if (std::fabs(f - l.cand) <= af * 2.5e-4f)
                            ++l.seen;
                        else
                        {
                            l.cand = f;
                            l.seen = 1;
                        }
                        if (l.seen >= kHoldFrames)
                        {
                            l.held = f;
                            l.seen = 0;
                            ++g_accepted;
                        }
                        else
                            ++g_held;
                    }
                    else
                    {
                        l.held = l.cand = f;
                        l.seen = 0;
                        ++g_accepted;
                    }
                    std::memcpy(&f, &l.held, 4);
                    uint32_t out;
                    std::memcpy(&out, &f, 4);
                    wr32(a, out);
                }
                else
                {
                    uint32_t out = 0;
                    for (int h = 0; h < 2; ++h)
                    {
                        const int32_t v = static_cast<int16_t>((w >> (16 * h)) & 0xFFFFu);
                        const int32_t s = settle(g_lane[2 * k + h], v);
                        out |= (static_cast<uint32_t>(s) & 0xFFFFu) << (16 * h);
                    }
                    wr32(a, out);
                }
            }
        }

        core::hook::WholeSite g_site{"time cycle"};
        PS2_GUEST_CC void update(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            ++g_calls;
            bool whole = true;
            if (g_mode & 1)
            {
                const ps2x::FpControl saved = ps2x::fpControl();
                ps2x::setFpControl(ps2x::towardZero(saved));
                whole = core::hook::callWhole(g_site, g_orig, rdram, ctx, runtime);
                ps2x::setFpControl(saved);
            }
            else
                whole = core::hook::callWhole(g_site, g_orig, rdram, ctx, runtime);
            if (whole && (g_mode & 2))
                hysteresis();
        }
    }

    std::string timecycCommand(const std::string &args)
    {
        if (!args.empty() && args[0] >= '0' && args[0] <= '3')
            g_mode = args[0] - '0';
        char buf[160];
        std::snprintf(buf, sizeof buf, "ok timecyc=%d hooked=%d calls=%u held=%u accepted=%u", g_mode, g_orig ? 1 : 0, g_calls, g_held, g_accepted);
        return buf;
    }

    void installTimeCycleFix(PS2Runtime &runtime)
    {
        g_ram = runtime.memory().getRDRAM();
        for (const char c : {'0', '1', '2', '3'}) // the first character, 0..3
            if (sa_env::firstIs("SA_TIMECYC", c))
                g_mode = c - '0';
        if ((g_orig = runtime.lookupFunction(kFnTimeCycleUpdate)))
            runtime.replaceFunction(kFnTimeCycleUpdate, &update);
        std::fprintf(stderr, "[timing] time cycle without float noise (SA_TIMECYC=0: off): mode %d%s\n", g_mode, g_orig ? "" : " (not hooked)");
    }
}
