// [sa] See sa_gang.h.
#include "game/sa_gang.h"
#include "core/guest/whole_call.h"
#include "core/guest/entry_call.h"
#include "game/sa_addr.h"
#include "game/sa_aimbar.h"
#include "game/sa_controls.h"
#include "game/sa_gang_core.h"
#include "game/sa_guest.h"
#include "game/sa_timing_engine_core.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ps2_control.h"
#include "util/env.h"
#include "util/strfmt.h"

#include <atomic>
#include <mutex>

namespace gtasa::gang
{
    namespace
    {
        using sa_guest::inRam, sa_guest::rd32, sa_guest::rd8, sa_guest::rdf, sa_guest::wr32;

        PS2Runtime::RecompiledFunction g_orig = nullptr;
        const bool g_aim = sa_env::defaultOn("SA_GANG_AIM"), g_hold = sa_env::defaultOn("SA_GANG_HOLD");
        const bool g_recruit = sa_env::defaultOn("SA_GANG_RECRUIT"); // [sa] =0 restores firearm-only targeting
        core::hook::WholeSite g_site{"gang", core::hook::WholeSite::Kind::Watch}; // an order can start speech: it may wait
        timing::Ps2FrameTick g_tick;
        std::atomic<uint32_t> g_lent{0}, g_lastPed{0}, g_kept{0};
        struct Trace
        {
            uint32_t frames = 0, aimed = 0, found = 0, count = 0, aimNow = 0, freeNow = 0;
            uint32_t previous = 0, candidate = 0, entity = 0, type = 0, lockAfter = 0;
        };
        std::mutex g_traceMu;
        Trace g_trace;

        struct GroupCall
        {
            uint32_t player = 0, target = 0, previous = 0, owner = 0, data = 0;
            uint32_t at[2]{}, before[2]{}, given[2]{};
            bool due = false, trace = false, aimed = false, freeNow = false;
        };
        core::hook::EntryCallStats g_callStats;
        core::hook::EntryCall<GroupCall> g_call{addr::kFnProcessGroupBehaviour, g_callStats};
        std::atomic<uint32_t> g_loanPlayer{0}, g_loanTarget{0}, g_resumed{0}, g_rejectCuts{0};
        const bool g_cutTest = sa_env::is1("SA_GANG_CUT_TEST");
        PS2Runtime::RecompiledFunction g_origSay = nullptr;

        // Finish only after the guest has really returned, including after a scheduler transfer.
        void finishGroup(uint8_t *rdram, const GroupCall &c)
        {
            if (c.player)
            {
                if (inRam(c.player, 0x800) && c.player == (rd32(addr::kPlayersPed) & PS2_RAM_MASK) && rd32(c.player + addr::kPedLockTarget) == c.target)
                    wr32(c.player + addr::kPedLockTarget, c.previous);
                g_loanPlayer.store(0, std::memory_order_release);
                g_loanTarget.store(0, std::memory_order_relaxed);
            }
            if (c.trace)
            {
                std::lock_guard<std::mutex> lock(g_traceMu);
                ++g_trace.frames;
                g_trace.aimed += c.aimed;
                g_trace.found += c.target != 0;
                g_trace.count = c.before[0];
                g_trace.aimNow = c.aimed;
                g_trace.freeNow = c.freeNow;
                g_trace.previous = c.previous;
                g_trace.candidate = c.target;
                g_trace.entity = c.target ? rd8(c.target + addr::net::kEntType) : 0;
                g_trace.type = c.target ? rd32(c.target + addr::net::kPedType) : 0;
                g_trace.lockAfter = inRam(c.player, 0x800) && c.player == (rd32(addr::kPlayersPed) & PS2_RAM_MASK) ? rd32(c.player + addr::kPedLockTarget) : 0;
            }
            const uint32_t current = rd32(addr::kPlayersPed) & PS2_RAM_MASK;
            if (!g_hold || current != c.owner || !inRam(current, 0x800) || !inRam(c.data, 0x90) ||
                (rd32(current + addr::kPedPlayerDataPtr) & PS2_RAM_MASK) != c.data)
                return;
            for (int i = 0; i < 2; ++i)
            {
                const uint32_t now = static_cast<uint32_t>(rd8(c.at[i])), keep = keptCount(c.before[i], c.given[i], now, c.due);
                if (keep != now)
                {
                    rdram[c.at[i]] = static_cast<uint8_t>(keep);
                    g_kept.fetch_add(1, std::memory_order_relaxed);
                }
            }
        }

        // Test-only speech hook. Schedule a real checkpoint at the native rejection speech call.
        PS2_GUEST_CC void sayCutTest(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (GPR_U32(ctx, 31) == addr::kRaGroupRejectSay && g_loanPlayer.load(std::memory_order_acquire))
            {
                g_rejectCuts.fetch_add(1, std::memory_order_relaxed);
                runtime->eeScheduler().postEvent(EeEvent{});
            }
            g_origSay(rdram, ctx, runtime);
        }

        // CPlayerPed::ProcessGroupBehaviour(ped, pad)
        PS2_GUEST_CC void groupBehaviour(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (auto *r = g_call.resumed(ctx, runtime))
            {
                finishGroup(rdram, r->payload);
                g_resumed.fetch_add(1, std::memory_order_relaxed);
                ctx->pc = GPR_U32(ctx, 31);
                return;
            }
            const uint32_t ped = GPR_U32(ctx, 4) & PS2_RAM_MASK, data = rd32(ped + addr::kPedPlayerDataPtr) & PS2_RAM_MASK;
            if (!inRam(ped, 0x800) || !inRam(data, 0x90))
            {
                core::hook::callWhole(g_site, g_orig, rdram, ctx, runtime);
                return;
            }
            GroupCall c;
            c.owner = ped;
            c.data = data;
            c.at[0] = data + addr::kPlayerGroupForwardHeld;
            c.at[1] = data + addr::kPlayerGroupBackHeld;
            c.before[0] = static_cast<uint32_t>(rd8(c.at[0]));
            c.before[1] = static_cast<uint32_t>(rd8(c.at[1]));
            const float part = timing::ps2FramePart(rdf(addr::kTimerTimeStep));
            c.due = part >= 1.0f || g_tick.due(rd32(addr::kFrameCounter), part);
            for (int i = 0; i < 2; ++i)
            {
                c.given[i] = c.before[i];
                if (g_hold && (c.given[i] = givenCount(c.before[i], c.due)) != c.before[i])
                    rdram[c.at[i]] = static_cast<uint8_t>(c.given[i]);
            }
            const bool player = ped == (rd32(addr::kPlayersPed) & PS2_RAM_MASK);
            c.trace = g_recruit && c.before[0] && player;
            c.aimed = c.trace && controls::aimHeldOnFoot();
            c.freeNow = c.trace && controls::freeAimHeld();
            // A loan needs a free return record. Never replace a native lock or another live loan.
            const bool want = g_aim && player && !g_loanPlayer.load(std::memory_order_acquire) &&
                (g_recruit ? c.before[0] && controls::freeAimTargetHeld() :
                             (c.before[0] || c.before[1]) && controls::freeAimActive());
            if (want && !rd32(ped + addr::kPedLockTarget) && g_call.available(ctx, runtime))
            {
                aimbar::PedInfo info;
                float sx = 0.0f, sy = 0.0f;
                if (aimbar::findTarget(info, sx, sy, g_recruit) && !info.dead &&
                    (!g_recruit || rd32(info.ped + addr::net::kPedType) == 8u))
                {
                    c.player = ped;
                    c.target = info.ped;
                    c.previous = 0;
                    g_loanTarget.store(c.target, std::memory_order_relaxed);
                    g_loanPlayer.store(ped, std::memory_order_release);
                    wr32(ped + addr::kPedLockTarget, c.target);
                    g_lastPed.store(c.target, std::memory_order_relaxed);
                    g_lent.fetch_add(1, std::memory_order_relaxed);
                }
            }
            if (c.player)
            {
                // The original returns to the hook entry. A cut resumes there with the same stack and thread.
                if (!g_call.call(g_orig, addr::kFnProcessGroupBehaviour, GPR_U32(ctx, 4), rdram, ctx, runtime, nullptr, c))
                    return;
                finishGroup(rdram, c);
                ctx->pc = GPR_U32(ctx, 31);
                return;
            }
            if (core::hook::callWhole(g_site, g_orig, rdram, ctx, runtime))
                finishGroup(rdram, c);
        }

    }

    bool ownsTarget(uint32_t player, uint32_t target)
    {
        return player && target && g_loanPlayer.load(std::memory_order_acquire) == player && g_loanTarget.load(std::memory_order_relaxed) == target;
    }

    void install(PS2Runtime &runtime)
    {
        g_call.reset();
        g_loanPlayer.store(0, std::memory_order_release);
        g_loanTarget.store(0, std::memory_order_relaxed);
        if (!g_aim && !g_hold)
            return;
        if (g_cutTest)
            core::hook::replace(runtime, addr::kFnPedSay, &sayCutTest, g_origSay, "gang-cut-test");
        core::hook::replace(runtime, addr::kFnProcessGroupBehaviour, &groupBehaviour, g_orig, "gang");
        ps2control::addCommand("gang", [](const std::string &args, ps2control::Reply reply) {
            if (args == "trace")
            {
                std::lock_guard<std::mutex> lock(g_traceMu);
                return reply(sa_str::fmt("ok recruit=%d frames=%u aimed=%u found=%u count=%u aim_now=%u free_now=%u previous=%08x candidate=%08x entity=%02x type=%u lock_after=%08x", g_recruit ? 1 : 0,
                                        g_trace.frames, g_trace.aimed, g_trace.found, g_trace.count, g_trace.aimNow, g_trace.freeNow,
                                        g_trace.previous, g_trace.candidate, g_trace.entity, g_trace.type, g_trace.lockAfter));
            }
            reply(sa_str::fmt("ok hooked=%d aim=%d hold=%d lent=%u ped=%08x kept=%u recruit=%d cut=%u thrown=%u resumed=%u reject_cuts=%u", g_orig ? 1 : 0, g_aim ? 1 : 0, g_hold ? 1 : 0, g_lent.load(), g_lastPed.load(), g_kept.load(), g_recruit ? 1 : 0, g_callStats.cut.load(), g_callStats.thrown.load(), g_resumed.load(), g_rejectCuts.load()));
        });
    }
}
