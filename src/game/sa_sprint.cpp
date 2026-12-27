// [sa] SPRINTHOLD (sa_sprint.h)
#include "game/sa_sprint.h"
#include "core/guest/hook.h"
#include "game/sa_addr.h"
#include "game/sa_guest.h"
#include "game/sa_sprint_core.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "util/settings_rows.h"

#include <atomic>
#include <cstdio>
#include <cstring>

namespace gtasa::sprint
{
    namespace
    {
        namespace a = ::gtasa::addr;
        using sa_guest::rd16, sa_guest::rd32, sa_guest::rd8, sa_guest::rdf;

        PS2Runtime::RecompiledFunction g_orig = nullptr;
        Hold g_hold[2];
        std::atomic<bool> g_stick{false};
        std::atomic<float> g_last[2]{}; // `sprint`: the count left for the game, per player

        // CPad::GetSprint / SprintJustDown: the word of the state now and of the state before that the pad's button setup reads
        void sprintButton(uint32_t pad, bool &held, bool &press)
        {
            const uint32_t setup = rd16(pad + a::kPadSetup);
            held = press = false;
            if (rd16(pad + a::kPad0DisableControls - a::kPad0) != 0 || setup > 3)
                return;
            const uint32_t word = pad + (setup == 2 ? a::net::kPadCircle : a::kPadCross);
            held = rd16(word) != 0;
            press = held && rd16(word + a::kPadBefore) == 0;
        }

        // CPlayerPed::ControlButtonSprint(this, kind), once a frame while CJ runs, pedals or swims
        PS2_GUEST_CC void sprintHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t ped = GPR_U32(ctx, 4) & sa_guest::kKsegMask, kind = GPR_U32(ctx, 5);
            const uint32_t who = rd32(ped + a::net::kPedType);
            const uint32_t data = rd32(ped + a::kPedPlayerDataPtr) & sa_guest::kKsegMask;
            if (who < 2 && kind < 4 && data && sa_guest::inRam(data, 0x90))
            {
                Kind k;
                std::memcpy(&k, rdram + a::kSprintSet + 32u * kind, sizeof k);
                bool held = false, press = false;
                sprintButton(a::kPad0 + a::kPadStride * who, held, press);
                const int mode = settings::value("controls.sprint_hold");
                const bool on = (mode != 0 && (kind != 1 || mode == 2)) || (who == 0 && kind != 1 && g_stick.load(std::memory_order_relaxed));
                const float counter = rdf(data + a::kPlayerSprintCount);
                const float next = g_hold[who].before(k, counter, rdf(data + a::kPlayerSprintEnergy), held, press,
                                                      rd8(data + a::kPlayerSprintBarred) != 0, on, rdf(a::kTimerTimeStep));
                if (next != counter)
                    std::memcpy(rdram + data + a::kPlayerSprintCount, &next, 4);
                g_last[who].store(next, std::memory_order_relaxed);
            }
            g_orig(rdram, ctx, runtime);
        }
    }

    void stickSprint(bool on) { g_stick.store(on, std::memory_order_relaxed); }

    void registerSettings(const char *page)
    {
        settings::Rows{page, "Gamepad"}.choice(
            "controls.sprint_hold", "Sprint button",
            "Hold: full speed while you hold it, on every device. Tap: tap fast for full speed, as on the PS2.",
            {{"Tap (PS2)", 0}, {"Hold", 1}, {"Hold, also on bicycles", 2}}, 1, "SA_SPRINT_HOLD");
    }

    void install(PS2Runtime &runtime)
    {
        core::hook::replace(runtime, a::kFnControlButtonSprint, &sprintHook, g_orig, "sprint");
        // sprint -> ok mode=<0..2> stick=<0|1> energy=<now> count=<now> left=<count left for the game>: player 1
        ps2control::addCommand("sprint", [](const std::string &, ps2control::Reply reply) {
            const uint32_t ped = rd32(a::kPlayersPed) & sa_guest::kKsegMask;
            const uint32_t data = ped ? rd32(ped + a::kPedPlayerDataPtr) & sa_guest::kKsegMask : 0u;
            char buf[160];
            std::snprintf(buf, sizeof buf, "ok mode=%d stick=%d energy=%.1f count=%.2f left=%.2f", settings::value("controls.sprint_hold"),
                          g_stick.load() ? 1 : 0, data ? rdf(data + a::kPlayerSprintEnergy) : 0.0f,
                          data ? rdf(data + a::kPlayerSprintCount) : 0.0f, g_last[0].load());
            reply(buf);
        });
    }
}
