// [sa] Heat haze: on hot days (the extra sunny weathers, 10:00 to 19:00, fading in and out over 20 game minutes) the game
// draws 120 squares of the picture, each copied a little enlarged over itself and blended in, rising up the screen
// (CPostEffects::HeatHazeFX, called from CPostEffects::Render with CWeather::HeatHaze). The PC version has it too but
// many players turn it off with a mod, so it is a setting here: Off skips the call (the picture is left as drawn).
#include "game/sa_heat_haze.h"
#include "game/sa_addr.h"
#include "game/sa_guest.h"
#include "runtime/gs/gs_hw.h" // gsHwHeatHazeDraws
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "util/settings_rows.h" // settings::Rows

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <atomic>
#include <cstdio>
#include <string>

namespace gtasa::heathaze
{
    namespace
    {
        using namespace gtasa::addr;

        std::atomic<int> g_mode{1};
        std::atomic<uint64_t> g_drawn{0}, g_skipped{0};
        PS2Runtime::RecompiledFunction g_orig = nullptr;

        // HeatHazeFX(float intensity $f12, bool maskMode $a0): a void function
        PS2_GUEST_CC void heatHazeHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (g_mode.load(std::memory_order_relaxed) == 0)
            {
                g_skipped.fetch_add(1, std::memory_order_relaxed);
                ctx->pc = GPR_U32(ctx, 31);
                return;
            }
            g_drawn.fetch_add(1, std::memory_order_relaxed);
            g_orig(rdram, ctx, runtime);
        }
    }

    void setHazeMode(int m) { g_mode.store(m <= 0 ? 0 : 1); }

    int hazeMode() { return g_mode.load(); }

    void registerSettings()
    {
        const settings::Rows imageEffects{"Image", "Effects"}; // util/settings_rows.h
        imageEffects.choice("graphics.heat_haze", "Heat haze",
                            "The shimmer on hot afternoons.",
                            {{"Off", 0}, {"On (as the game)", 1}}, 1, "SA_HEAT_HAZE", [](int v) { setHazeMode(v); });
        setHazeMode(1); // before the settings are applied: the default
    }

    void install(PS2Runtime &runtime)
    {
        g_orig = runtime.lookupFunction(kFnHeatHazeFX);
        if (!g_orig || !runtime.replaceFunction(kFnHeatHazeFX, &heatHazeHook))
        {
            g_orig = nullptr;
            std::fprintf(stderr, "[heathaze] cannot hook CPostEffects::HeatHazeFX\n");
        }
        // heathaze [0|1] -> ok mode=<0|1> hooked=<0|1> drawn=<calls> skipped=<calls> haze=<CWeather::HeatHaze> type=<fx type>
        //   gs=<the renderer's heat haze draws: told apart from the speed blur, drawn at the game's strength>
        ps2control::addCommand("heathaze", [](const std::string &args, ps2control::Reply reply) {
            if (!args.empty())
            {
                if (args[0] != '0' && args[0] != '1')
                    return reply("error heathaze 0|1 (off, as the game)");
                setHazeMode(args[0] - '0');
            }
            char buf[192];
            std::snprintf(buf, sizeof(buf), "ok mode=%d hooked=%d drawn=%llu skipped=%llu haze=%.3f type=%d gs=%llu", hazeMode(), g_orig ? 1 : 0,
                          static_cast<unsigned long long>(g_drawn.load()), static_cast<unsigned long long>(g_skipped.load()),
                          sa_guest::rdf(kWeatherHeatHaze), static_cast<int>(sa_guest::rd32(kHeatHazeFxType)),
                          static_cast<unsigned long long>(gsHwHeatHazeDraws()));
            reply(buf);
        });
    }
}
