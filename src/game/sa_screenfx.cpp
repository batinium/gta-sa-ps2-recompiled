// [sa] Two of the PS2's screen effects, drawn by CPostEffects::Render (0x513B10) after the colour grade:
//  - Glow (CPostEffects::Radiosity 0x517A90): the picture is copied at half and a quarter of its size, a flat quad takes its
//    darker part away, and what is left is blown up and added to the picture: the soft light around lamps and bright walls.
//    Render calls it for the glow in two places (kGlowRaLimits / kGlowRaFixed) and once for the darkness effect, which goes on.
//  - Film grain (CPostEffects::Grain 0x51A7E0): a 64x64 noise texture with a new random strength per texel over the whole picture.
//    Render calls it for the rain (kGrainRaRain) and a switch nothing sets (kGrainRaAlways), and for the night and thermal goggles,
//    whose picture needs it: those go on.
// Off returns from the step without drawing. Neither keeps anything for later steps (they only append their own draws).
#include "game/sa_screenfx.h"
#include "game/sa_addr.h"
#include "game/sa_guest.h"
#include "core/guest/hook.h"
#include "core/display/picture_rows.h"
#include "render/crt.h"
#include "runtime/ps2_control.h"
#include "util/settings_rows.h" // settings::Rows

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <string>

namespace gtasa::screenfx
{
    namespace
    {
        using namespace gtasa::addr;

        struct Effect
        {
            std::atomic<bool> on{true};
            std::atomic<uint64_t> drawn{0}, skipped{0};
            PS2Runtime::RecompiledFunction orig = nullptr;
        };
        Effect g_glow, g_grain;
        std::atomic<uint64_t> g_otherGlow{0}, g_goggles{0}; // calls that are not the setting's

        // `mine`: this call is the effect of the setting; a void function either way
        void runEffect(Effect &e, bool mine, std::atomic<uint64_t> &other, uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (mine && !e.on.load(std::memory_order_relaxed))
            {
                e.skipped.fetch_add(1, std::memory_order_relaxed);
                ctx->pc = GPR_U32(ctx, 31);
                return;
            }
            (mine ? e.drawn : other).fetch_add(1, std::memory_order_relaxed);
            e.orig(rdram, ctx, runtime);
        }

        // RaA / RaB: the return addresses of the calls that are the setting's
        template <Effect &E, std::atomic<uint64_t> &Other, uint32_t RaA, uint32_t RaB>
        PS2_GUEST_CC void effectHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t ra = GPR_U32(ctx, 31);
            runEffect(E, ra == RaA || ra == RaB, Other, rdram, ctx, runtime);
        }
    }

    void setGlow(bool on) { g_glow.on.store(on); }
    void setGrain(bool on) { g_grain.on.store(on); }

    void registerSettings()
    {
        const settings::Rows imageEffects{"Image", "Effects"};
        imageEffects.lookRow("graphics.glow", "Glow", "The soft light around lamps, windows and bright walls.",
                             {{"Off", 0}, {"On (as the game)", 1}}, [](int v) { setGlow(v != 0); });
        imageEffects.lookRow("graphics.film_grain", "Film grain", "The fine speckle over the picture when it rains.",
                             {{"Off", 0}, {"On (as the game)", 1}}, [](int v) { setGrain(v != 0); });
        settings::add(core::display::rows::dithering(imageEffects)); // [sa] graphics.dither, shared with the other games
    }

    void registerFilters()
    {
        const settings::Rows filters{"Graphics", "Filters"};
        core::display::rows::crtFilter(filters, "SA_CRT_FILTER", "SA_FILTER_STRENGTH");
    }

    void install(PS2Runtime &runtime)
    {
        // crt [time 0|1] -> the CRT filter: look, strength, drawn pictures, output pixels per scan line, GPU time (time 1)
        ps2control::addCommand("crt", [](const std::string &args, ps2control::Reply reply) {
            if (args == "time 0" || args == "time 1")
                render::crt::setPassTiming(args.back() == '1');
            else if (!args.empty())
                return reply("error usage: crt [time 0|1]");
            reply(render::crt::report());
        });
        core::hook::replace(runtime, kFnRadiosity, &effectHook<g_glow, g_otherGlow, kGlowRaLimits, kGlowRaFixed>, g_glow.orig, "screenfx", nullptr);
        core::hook::replace(runtime, kFnGrain, &effectHook<g_grain, g_goggles, kGrainRaRain, kGrainRaAlways>, g_grain.orig, "screenfx", nullptr);
        // screenfx [glow|grain 0|1] -> ok glow=<0|1> glow_drawn= glow_skipped= glow_other= grain=<0|1> grain_drawn= grain_skipped=
        //   goggles=<grain calls of the goggles> goggles_on=<night><thermal> rain_grain=<0..128, CPostEffects' rain grain strength>
        ps2control::addCommand("screenfx", [](const std::string &args, ps2control::Reply reply) {
            if (args == "glow 0" || args == "glow 1")
                setGlow(args.back() == '1');
            else if (args == "grain 0" || args == "grain 1")
                setGrain(args.back() == '1');
            else if (!args.empty())
                return reply("error usage: screenfx [glow|grain 0|1]");
            const auto n = [](const std::atomic<uint64_t> &v) { return static_cast<unsigned long long>(v.load()); };
            char buf[288];
            std::snprintf(buf, sizeof(buf),
                          "ok glow=%d glow_drawn=%llu glow_skipped=%llu glow_other=%llu grain=%d grain_drawn=%llu grain_skipped=%llu goggles=%llu "
                          "goggles_on=%d%d rain_grain=%d",
                          g_glow.on.load() ? 1 : 0, n(g_glow.drawn), n(g_glow.skipped), n(g_otherGlow), g_grain.on.load() ? 1 : 0, n(g_grain.drawn),
                          n(g_grain.skipped), n(g_goggles), sa_guest::rd8(kNightVisionOn),
                          sa_guest::rd8(kThermalVisionOn), static_cast<int>(sa_guest::rd32(kRainGrain)));
            reply(buf);
        });
    }
}
