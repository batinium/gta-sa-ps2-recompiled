// [sa] See sa_achievements.h and docs/ACHIEVEMENTS.md.
#include "ps2_runtime.h" // Parse the runtime before Windows headers define EXCEPTION_BREAKPOINT.
#include "game/sa_achievements.h"

#include "core/achievements/card.h"
#include "core/guest/hook.h"
#include "game/sa_achievements_rules.h"
#include "game/sa_achievements_tables.h"
#include "game/sa_addr.h"
#include "game/sa_guest.h"
#include "game/sa_hud.h"
#include "game/sa_hudplace.h" // cardZones: the HUD the cards keep clear of
#include "game/sa_mods.h"
#include "game/sa_trainer.h"
#include "ps2_runtime_macros.h"
#include "util/strfmt.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#ifndef SA_BUILD_VERSION
#define SA_BUILD_VERSION ""
#endif

namespace gtasa::achievements
{
    namespace
    {
        namespace addr = ::gtasa::addr;
        using sa_str::fmt;

        std::atomic<uint32_t> g_buttonCheats{0}, g_hooked{0};
        PS2Runtime *g_runtime = nullptr;

        // ---- the game's own button cheats ---------------------------------------------------------------------------------
        // CCheat's table (kCheatTable: 92 void () functions the typed cheat codes call). Each is wrapped once, at the first game frame
        // (the table is data of the ELF): the wrapper locks the session, then runs the game's cheat. Not per frame: only when one fires.
        constexpr size_t kCheats = 92;
        std::array<PS2Runtime::RecompiledFunction, kCheats> g_origCheat{};

        template <size_t I>
        PS2_GUEST_CC void cheatHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (trainer::forbidden()) // multiplayer: the host wants no cheats
            {
                ctx->pc = getRegU32(ctx, 31);
                return;
            }
            g_buttonCheats.fetch_add(1, std::memory_order_relaxed);
            ruleHit("button-cheat");
            g_origCheat[I](rdram, ctx, runtime);
        }
        template <size_t... I>
        std::array<PS2Runtime::RecompiledFunction, kCheats> makeHooks(std::index_sequence<I...>)
        {
            return {&cheatHook<I>...};
        }

        bool g_cheatsHooked = false;
        void hookButtonCheats()
        {
            g_cheatsHooked = true;
            static const auto hooks = makeHooks(std::make_index_sequence<kCheats>());
            const uint8_t *ram = g_runtime ? g_runtime->memory().getRDRAM() : nullptr;
            if (!g_runtime || !ram)
                return;
            std::vector<uint32_t> seen;
            for (size_t i = 0; i < kCheats; ++i)
            {
                uint32_t fn = 0;
                if (!sa_guest::readIn<uint32_t>(ram, addr::kCheatTable + 4u * static_cast<uint32_t>(i), fn) || fn < addr::kGuestRamLow || fn >= addr::kCheatFnLimit)
                    continue;
                if (std::find(seen.begin(), seen.end(), fn) != seen.end())
                    continue; // the same function twice in the table: wrapped once
                seen.push_back(fn);
                if (core::hook::tryReplace(*g_runtime, fn, hooks[i], g_origCheat[i]))
                    g_hooked.fetch_add(1);
            }
            std::fprintf(stderr, "[sa-ach] %u game cheat function(s) wrapped for the session lock\n", g_hooked.load());
        }

        // The game's memory is set up once its main loop has started: CTimer's millisecond clock or frame counter moved off zero (the
        // C runtime has cleared and filled the globals long before; the engine, the title and the loading screens run inside that
        // loop). Until then the first VBlanks see the loader's zeroed memory, and nothing is evaluated. EE thread only.
        bool clockRuns(const uint8_t *ram)
        {
            uint32_t ms = 0, frames = 0;
            if (!sa_guest::readIn<uint32_t>(ram, addr::kTimerMs, ms) || !sa_guest::readIn<uint32_t>(ram, addr::kFrameCounter, frames))
                return false;
            return ms != 0 || frames != 0;
        }

        std::vector<ach::MovedRange> movedTables() { return ach::movedRanges(ach::TableConfig::fromBuild()); }
        std::string cheatStatus() { return fmt<128>("buttoncheats=%u hooked=%u", g_buttonCheats.load(), g_hooked.load()); }

        std::vector<ui::achcard::Rect> hudZones(const ui::achcard::Rect &picture)
        {
            float boxes[hudplace::kBlocks][4];
            const bool moved = hud::blockBoxes(boxes); // the HUD blocks where the renderer put them; false: SA's places
            ui::achcard::Rect hudBoxes[hudplace::kBlocks];
            for (int i = 0; i < hudplace::kBlocks; ++i)
                hudBoxes[i] = {boxes[i][0], boxes[i][1], boxes[i][2], boxes[i][3]};
            return hudplace::cardZones(picture, hud::layout(), moved, hudBoxes);
        }
        // the game's frontend sound 1 (the pause menu's "select"), through the trainer beep's path (docs/PS2RECOMP_PATCHES.md "Trainer beep")
        void unlockSound() { trainer::playFrontendSound(1); }

        constexpr Game kGame = {"sa-ach", "GTASARecompiled", SA_BUILD_VERSION, ach::kBootName, ach::kSupportedHash,
                                {ach::rules::kRules, std::size(ach::rules::kRules)}, &clockRuns, &movedTables, &cheatStatus};
    }

    void modsChanged()
    {
        mods::ModDisc *m = mods::current();
        if (!m || !ach::rules::ruleById("mod-gameplay-data") || !ach::rules::ruleById("mod-gameplay-data")->counts)
            return;
        for (const char *file : ach::rules::kDataFiles)
            if (!m->looseFingerprint(file).empty())
            {
                ruleHit("mod-gameplay-data");
                return;
            }
    }

    void registerSettings()
    {
        ui::achcard::setCardHost({&hudZones, &hud::layout, &trainer::pictureCovered, &unlockSound});
        ui::achcard::registerSettings();
    }

    void install(PS2Runtime &runtime, const std::filesystem::path &dir, const std::filesystem::path &executable)
    {
        g_runtime = &runtime;
        ::core::achievements::install(runtime, kGame, dir, executable);
        // Every cheat source records itself from here on, achievements on or not (a cheat typed before they are switched on, or
        // before a set is loaded, still locks the session): the game's button cheats are wrapped now (a wrapper costs nothing until a
        // cheat code fires); the trainer, Lua, CLEO and the other sources call ruleHit() where they change the game.
        hookButtonCheats();
        modsChanged(); // the mods installed at start (an enabled handling / weapon / ped data mod counts from the first frame)
    }
}
