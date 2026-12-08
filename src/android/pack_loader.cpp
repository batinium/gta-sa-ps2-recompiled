// [android] The runtime side of the game pack (pack_abi.h): libmain.so has no recompiled code of its own; it opens the
// pack the player prepared on their computer and imported into the app, checks it, and attaches its function table.
#include "android/pack_loader.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "android/pack_abi.h"
#include "disc/known_games.h"
#include "game/sa_overlays.h"

#include "ps2_runtime.h"

#include <dlfcn.h>
#include <sys/stat.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <type_traits>

#ifndef SA_PACK_ABI
#error "SA_PACK_ABI: the runtime interface id (CMakeLists.txt)"
#endif

static_assert(std::is_same_v<sa_pack::GuestFunction, PS2Runtime::RecompiledFunction>, "pack_abi.h: the guest function type");

namespace
{
    const sa_pack::Info *g_pack = nullptr;
    std::atomic<int> g_pendingOverlay{0}; // an overlay chosen before the pack was there (never, in practice)
}

namespace sa_android
{
    std::string gamePackPath()
    {
        if (const char *p = sa_env::nonEmpty("SA_PACK_PATH"))
            return p;
        const char *app = sa_env::nonEmpty("SA_APP_DIR");
        return std::string(app ? app : ".") + "/pack/" + sa_pack::kLibraryName;
    }

    bool loadGamePack(const std::string &path, std::string &error)
    {
        if (g_pack)
            return true;
        struct stat st{};
        if (::stat(path.c_str(), &st) != 0)
        {
            error = "Pack missing: prepare it on your PC.\n\nThe game's code is recompiled from your own disc on a "
                    "computer (the launcher's \"Prepare Android pack\", or python3 tools/android.py pack) - a phone "
                    "can't compile it. Then import the pack in this app (Disc > Import game pack).";
            return false;
        }
        std::fprintf(stderr, "[pack] opening %s (%.1f MB)\n", path.c_str(), double(st.st_size) / 1e6);
        // RTLD_NOW: a symbol the runtime no longer has is a clear error here, not a crash in the middle of a mission
        void *lib = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!lib)
        {
            const char *why = dlerror();
            error = std::string("The game pack can't be loaded: ") + (why ? why : "unknown error") +
                    "\n\nIt was probably prepared with another version of the source than this app: prepare it again.";
            return false;
        }
        const auto entry = reinterpret_cast<sa_pack::InfoFn>(dlsym(lib, sa_pack::kEntrySymbol));
        const sa_pack::Info *info = entry ? entry() : nullptr;
        const std::string why = sa_pack::check(info, SA_PACK_ABI, gtasa::disc::kGameSa.id, gtasa::disc::kGameSa.elfSha1);
        if (!why.empty())
        {
            // not closed: its static initialisers already ran (the VU1 microprograms register themselves with the
            // runtime); the game does not start, and the process ends with it. The app checks pack.json before it
            // gets here (the launcher's import, launcher/model/pack_status.cpp), so this is the second line of defence.
            error = "The game pack can't be used: " + why + ".";
            return false;
        }
        ps2xAttachGameTable(info->table, info->tableBase, info->tableEnd, info->tableSlots);
        g_pack = info;
        size_t count = 0;
        for (uint32_t i = 0; i < info->tableSlots; ++i)
            count += info->table[i] != nullptr ? 1u : 0u;
        std::fprintf(stderr, "[pack] loaded: %s, executable sha1 %s, source %s, %zu entry points in [0x%x, 0x%x), overlays %s\n",
                     info->abi, info->elfSha1, info->source ? info->source : "?", count, info->tableBase, info->tableEnd,
                     info->overlaysInstall ? "yes" : "no");
        if (const int pending = g_pendingOverlay.exchange(0); pending && info->overlaysSetActiveId)
            info->overlaysSetActiveId(pending);
        return true;
    }
}

// The overlay dispatcher src/game/sa_overrides.cpp calls (game/sa_overlays.h): in the desktop build it is the generated
// registry itself; here it forwards to the pack's copy.
namespace sa_overlays
{
    void install()
    {
        if (g_pack && g_pack->overlaysInstall)
            g_pack->overlaysInstall();
    }

    void setActiveId(int id)
    {
        if (g_pack && g_pack->overlaysSetActiveId)
            g_pack->overlaysSetActiveId(id);
        else
            g_pendingOverlay.store(id);
    }

    bool setActiveByName(const char *name)
    {
        return g_pack && g_pack->overlaysSetActiveByName ? g_pack->overlaysSetActiveByName(name) : false;
    }

    PS2Runtime::RecompiledFunction cutsceneFunction(uint32_t address)
    {
        if (g_pack && g_pack->overlayCutsceneFunction)
            return reinterpret_cast<PS2Runtime::RecompiledFunction>(g_pack->overlayCutsceneFunction(address));
        return nullptr;
    }
}
