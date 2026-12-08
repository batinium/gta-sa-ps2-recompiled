// [sa] The game's text language (sa_language.h).
#include "game/sa_language.h"
#include "game/sa_addr.h" // its guest addresses
#include "game/sa_hook.h" // [sa] sa_hook::tryReplace / replace

#include "game/sa_mods.h"

#include "runtime/ps2_control.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <string>

namespace sa::language
{
    namespace
    {
        using ::gtasa::addr::kPrefsLanguage; // FrontEndMenuManager.m_nPrefsLanguage (a byte): 0 American .. 4 Spanish
        using namespace ::gtasa::addr::byfile::language; // kFnTextLoad (CText::Load), kFnMissionLoad, kFnHelper: src/game/sa_addr.h
        const char *const kName[] = {"Auto", "American", "French", "German", "Italian", "Spanish"};

        std::atomic<int> g_choice{0}; // what the settings say now
        std::atomic<int> g_active{0}; // what install() took at start: a change in the menu applies at the next start
        std::atomic<uint32_t> g_forced{0};
        PS2Runtime::RecompiledFunction g_origLoad = nullptr, g_origMission = nullptr, g_origHelper = nullptr;

        std::atomic<uint8_t *> g_ram{nullptr}; // seen by a hook (for the `language` command)

        inline void force(uint8_t *rdram)
        {
            g_ram.store(rdram, std::memory_order_relaxed);
            const int c = g_active.load(std::memory_order_relaxed);
            if (c < 1 || c > 5)
                return;
            uint8_t &b = rdram[kPrefsLanguage & 0x1FFFFFFFu];
            if (b != static_cast<uint8_t>(c - 1))
            {
                b = static_cast<uint8_t>(c - 1);
                g_forced.fetch_add(1, std::memory_order_relaxed);
            }
        }

        PS2_GUEST_CC void loadHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            force(rdram);
            g_origLoad(rdram, ctx, runtime);
        }
        PS2_GUEST_CC void missionHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            force(rdram);
            g_origMission(rdram, ctx, runtime);
        }
        PS2_GUEST_CC void helperHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            force(rdram);
            g_origHelper(rdram, ctx, runtime);
        }

        // can the game read TEXT/<LANG>.GXT? The USA disc has only AMERICAN.GXT (the European ones have all five): asking the game
        // for a table nothing provides leaves it retrying the missing file at the loading screen for good. A table of the player's
        // own European disc in the languages folder counts (sa_mods.h: it is served to the game as that disc file); SA_LANGUAGES=0 off
        bool discHasTable(int choice)
        {
            static const char *const file[] = {"AMERICAN.GXT", "FRENCH.GXT", "GERMAN.GXT", "ITALIAN.GXT", "SPANISH.GXT"};
            auto *disc = gtasa::mods::current();
            return disc && disc->hasLanguageTable(file[choice - 1]);
        }

        bool hook(PS2Runtime &runtime, uint32_t addr, PS2Runtime::RecompiledFunction &orig, PS2Runtime::RecompiledFunction fn)
        {
            if (sa_hook::tryReplace(runtime, addr, fn, orig))
                return true;
            std::fprintf(stderr, "[sa-language] cannot hook 0x%x: the game's own language stays\n", addr);
            return false;
        }
    }

    void setChoice(int c) { g_choice = (c >= 0 && c <= 5) ? c : 0; }
    int choice() { return g_choice.load(); }

    void install(PS2Runtime &runtime)
    {
        ps2control::addCommand("language", [](const std::string &, ps2control::Reply reply) {
            uint32_t cur = 0;
            if (uint8_t *ram = g_ram.load())
                cur = ram[kPrefsLanguage & 0x1FFFFFFFu];
            reply(std::string("language active=") + kName[g_active.load()] + " setting=" + kName[g_choice.load()] + " variable=" +
                  std::to_string(cur) + " forced=" + std::to_string(g_forced.load()));
        });
        const int c = g_choice.load();
        if (c < 1 || c > 5)
            return; // Auto: nothing hooked, the game and its save decide
        if (!discHasTable(c))
        {
            std::fprintf(stderr, "[sa-language] no TEXT/%s.GXT on the disc or in the languages folder (the USA disc has only the American text): the game's own language stays\n", kName[c]);
            return;
        }
        g_active = c;
        const bool a = hook(runtime, kFnTextLoad, g_origLoad, &loadHook);
        const bool b = hook(runtime, kFnMissionLoad, g_origMission, &missionHook);
        const bool d = hook(runtime, kFnHelper, g_origHelper, &helperHook);
        if (!a || !b || !d)
        {
            std::fprintf(stderr, "[sa-language] a reader could not be hooked: not applied\n");
            g_active = 0; // hooks that did land now do nothing (force() sees Auto): never a half-applied language
        }
        else
            std::fprintf(stderr, "[sa-language] game text language: %s (sa.ini game.language / SA_LANGUAGE; Auto leaves the game's own)\n", kName[c]);
    }
}
