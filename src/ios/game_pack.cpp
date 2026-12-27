// [shared] Resolve and validate the signed game framework. See game_pack.h.
#include "ios/game_pack.h"

#include "ps2_runtime.h"

#include <CoreFoundation/CoreFoundation.h>
#include <dlfcn.h>
#include <limits.h>
#include <sys/stat.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace
{
    // the value of `name=` in the stamp, "" without it
    std::string stampField(const std::string &stamp, const char *name)
    {
        const std::string key = std::string(" ") + name + "=";
        const size_t at = stamp.find(key);
        if (at == std::string::npos)
            return {};
        const size_t from = at + key.size();
        return stamp.substr(from, stamp.find(' ', from) - from);
    }

    void *g_handle = nullptr;
    std::string g_game;
    std::string g_pack_error;

    std::string checkStamp(const char *raw, const std::string &gameId)
    {
        const std::string stamp = raw ? raw : "";
        if (stamp.rfind(RECOMP_PACK_STAMP_PREFIX, 0) != 0 ||
            std::atoi(stamp.c_str() + std::strlen(RECOMP_PACK_STAMP_PREFIX)) != RECOMP_PACK_FORMAT)
            return "This is not a game pack this app can read. Make the pack again with the version of the project this app came from.";
        const std::string abi = stampField(stamp, "abi"), game = stampField(stamp, "game");
        if (abi != RECOMP_PACK_STR(RECOMP_PACK_ABI))
            return "The game pack was made for another version of the app (interface " + abi + ", this app has " RECOMP_PACK_STR(RECOMP_PACK_ABI) "). Make the pack again.";
        if (game != gameId)
            return "The game pack is for " + game + ", not " + gameId + ". Make the pack again.";
        if (stampField(stamp, "layout") != RECOMP_PACK_LAYOUT)
            return "The game pack has the game's tables in other places than this app expects. Convert the disc and make the pack again.";
        if (stampField(stamp, "headers") != RECOMP_PACK_HEADERS)
            std::fprintf(stderr, "[game-pack] made with other headers than this app (" RECOMP_PACK_HEADERS "), same interface: going on\n");
        return {};
    }
}

namespace sa_ios
{
    std::string packLibraryName(const std::string &gameId) { return "RecompGame_" + gameId; }

    std::string packLibraryPath(const std::string &gameId)
    {
        char path[PATH_MAX] = {};
        if (CFURLRef url = CFBundleCopyPrivateFrameworksURL(CFBundleGetMainBundle()))
        {
            CFURLGetFileSystemRepresentation(url, true, reinterpret_cast<UInt8 *>(path), sizeof(path));
            CFRelease(url);
        }
        const std::string name = packLibraryName(gameId);
        const std::string framework = std::string(path) + "/" + name + ".framework";
        CFStringRef text = CFStringCreateWithCString(nullptr, framework.c_str(), kCFStringEncodingUTF8);
        if (!text)
            return {};
        CFURLRef url = CFURLCreateWithFileSystemPath(nullptr, text, kCFURLPOSIXPathStyle, true);
        CFRelease(text);
        if (!url)
            return {};
        CFBundleRef bundle = CFBundleCreate(nullptr, url);
        CFRelease(url);
        if (!bundle)
            return {};
        CFURLRef executable = CFBundleCopyExecutableURL(bundle);
        CFRelease(bundle);
        if (!executable)
            return {};
        path[0] = 0;
        CFURLGetFileSystemRepresentation(executable, true, reinterpret_cast<UInt8 *>(path), sizeof(path));
        CFRelease(executable);
        return std::string(path);
    }

    bool hasPack(const std::string &gameId)
    {
        struct stat st;
        return stat(packLibraryPath(gameId).c_str(), &st) == 0;
    }

    bool validatePack(const std::string &gameId, std::string &error)
    {
        if (g_handle)
        {
            if (g_game == gameId)
            {
                error = g_pack_error;
                return error.empty();
            }
            error = "Another game's framework is already loaded. Restart the app to switch games.";
            return false;
        }
        const std::string path = packLibraryPath(gameId);
        if (path.empty())
        {
            error = "The game's framework is missing. Add the pack to the app and sign it again.";
            return false;
        }
        // RTLD_NOW reports missing runtime symbols before the game starts.
        void *handle = dlopen(path.c_str(), RTLD_NOW | RTLD_GLOBAL);
        if (!handle)
        {
            const char *why = dlerror();
            error = std::string("The game pack can't be loaded: ") + (why ? why : "unknown error");
            return false;
        }
        const char *stamp = static_cast<const char *>(dlsym(handle, "recomp_game_stamp"));
        std::fprintf(stderr, "[game-pack] %s: %s\n", path.c_str(), stamp ? stamp : "(no stamp)");
        // Initialisers have run, so retain the handle and its result until the process ends.
        g_handle = handle;
        g_game = gameId;
        g_pack_error = checkStamp(stamp, gameId);
        error = g_pack_error;
        return error.empty();
    }

    bool loadPack(const std::string &gameId, std::string &error)
    {
        if (!validatePack(gameId, error))
            return false;
        void *handle = g_handle;
        auto *table = static_cast<PS2Runtime::RecompiledFunction *>(dlsym(handle, "g_ps2RecompiledFunctionTable"));
        const auto *base = static_cast<const uint32_t *>(dlsym(handle, "g_ps2RecompiledFunctionTableBase"));
        const auto *end = static_cast<const uint32_t *>(dlsym(handle, "g_ps2RecompiledFunctionTableEnd"));
        const auto *slots = static_cast<const uint32_t *>(dlsym(handle, "g_ps2RecompiledFunctionTableSlotCount"));
        if (!table || !base || !end || !slots)
        {
            error = "The game pack has no function table. Make the pack again.";
            return false;
        }
        ps2xAttachGameTable(table, *base, *end, *slots);
        std::fprintf(stderr, "[game-pack] %s loaded: table 0x%x-0x%x, %u slots\n", gameId.c_str(), *base, *end, *slots);
        return true;
    }

    // dup-ok: this platform's loaded pack; src/android/pack_loader.cpp has Android's, and no app has both
    void *packSymbol(const char *name) { return g_handle ? dlsym(g_handle, name) : nullptr; }
}
