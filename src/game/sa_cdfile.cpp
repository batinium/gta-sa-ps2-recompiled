// [sa] missingfile: see sa_cdfile.h.
//
// The game state (SLUS_209.46, read from the EE code with tools/eedis.py, 2026-11-29; addresses in sa_addr.h `cdfile`):
// - Every file the game opens by name goes through RenderWare's file table (RwOsGetFileInterface() 0x825074, installed by
//   fn_00112E50): rwfopen 0x1125F0 -> the CD file open 0x112450. RwStreamOpen(rwSTREAMFILENAME) (0x337F40), CFileMgr::
//   OpenFile (0x233210: .dat / .ide / .ipl / .gxt / .cfg ...), CFileMgr::LoadFile (0x233140) and rwfexist (0x1126A0)
//   all end there. So do the script commands and loaders that name a .txd / .ifp / .dff / .col / cutscene file.
// - The open builds "<root><NAME>;1", takes the location from a table of known files, else searches the disc: when the
//   search fails it prints "Cannot find %s on CD", sleeps 1 s and searches again, for ever. On a PS2 that waits for the
//   disc to come back. Our disc is an image (or host files): a name the search does not find now is never found, so the
//   loop was a permanent hang (LOADFREEZE_REPORT.md: CLEO Help.cs LOAD_TXD_DICTIONARY 'TEXTURE').
// - The open's own failure value is 0 (its free list is empty). Its callers handle 0: rwfopen returns it, RwStreamOpen
//   returns NULL, CFileMgr::LoadFile returns -1, rwfexist says "not there", rwfclose skips a 0 file. A loader that does not
//   test the handle reads the file state at 0 + 0x4000 (position / size: kernel-area words the runtime leaves zero), i.e.
//   an empty file (from the disassembly of rwfread 0x112860 / rwfgets 0x112CD0; not checked live). One caller loops on its own:
//   CTxdStore::LoadTxd(slot, name) 0x300F90 retries RwStreamOpen while it is NULL (a busy loop): it is hooked too and
//   returns false (its result when the stream is NULL), which LOAD_TXD_DICTIONARY and the loaders already handle.
// Guard (SA_CD_MISSING_CHECK=0 off): before the open runs, the path is built as the game builds it, looked up in the known
// files table and searched with the same sceCdSearchFile the game's loop calls (the disc image with the mods' redirects
// and new-ID archives, or the host files). Found: the game's own open runs as before. Not found: one log line per path and
// the open returns 0 at once. Files on the disc never take the new path: the same search finds them in the game's loop.
#include "game/sa_cdfile.h"
#include "game/sa_addr.h"
#include "game/sa_guest.h"
#include "game/sa_hook.h"
#include "game/sa_keygen.h"
#include "util/env.h"

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "ps2_stubs.h"

#include <cstdio>
#include <cstring>
#include <mutex>
#include <set>
#include <string>

namespace gtasa::cdfile
{
    namespace
    {
        using namespace ::gtasa::addr::cdfile;

        constexpr uint32_t kMaxKnown = 0x118u;  // fn_001122E0 refuses a file past this many
        constexpr uint32_t kPathBuf = 0x100u;   // the open's path buffer (its frame +0x50 .. +0x150)

        PS2Runtime::RecompiledFunction g_origOpen = nullptr, g_origTxd = nullptr;
        std::mutex g_mutex;
        std::set<std::string> g_reported;

        // the CD path the open builds for `name` (fn_00112390): root + name, from the end back to a ':' a..z upper case and
        // '/' -> '\', then ";1"
        std::string cdPath(const uint8_t *ram, const std::string &name)
        {
            std::string s = sa_guest::readCString(ram, kRoot, 64) + name;
            for (size_t i = s.size(); i-- > 0;)
            {
                const char c = s[i];
                if (c >= 'a' && c <= 'z')
                    s[i] = static_cast<char>(c - 0x20);
                else if (c == '/')
                    s[i] = '\\';
                else if (c == ':')
                    break;
            }
            return s + sa_guest::readCString(ram, kVersion, 8);
        }

        // the path is in the open's table of known files (it then skips the search)
        bool known(const uint8_t *ram, const std::string &path)
        {
            int32_t count = 0;
            if (!sa_guest::readIn(ram, kKnownCount, count) || count <= 0)
                return false;
            const uint32_t key = gtasa::keygen::uppercaseKey(path);
            for (uint32_t i = 0; i < static_cast<uint32_t>(count) && i < kMaxKnown; ++i)
            {
                uint32_t k = 0;
                if (sa_guest::readIn(ram, kKnownFiles + i * 12u, k) && k == key)
                    return true;
            }
            return false;
        }

        // the game's own search (the sceCdSearchFile its loop calls) finds `path`; true too when it cannot be asked (no room
        // on the guest stack below the caller's frame, or a path longer than the open's buffer): then the old path runs
        bool searchFinds(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, const std::string &path)
        {
            const uint32_t sp = GPR_U32(ctx, 29) & sa_guest::kKsegMask;
            if (path.size() >= kPathBuf || sp < 0x400u)
                return true;
            // below the open's 0x180-byte frame and the calls it makes before its search: free stack at this point
            const uint32_t pathAddr = (sp - 0x300u) & ~0xFu, fileAddr = (sp - 0x340u) & ~0xFu;
            if (!sa_guest::inRam(fileAddr, 0x340u))
                return true;
            std::memcpy(rdram + pathAddr, path.c_str(), path.size() + 1);
            R5900Context saved = *ctx, *call = &saved;
            SET_GPR_U32(call, 4, fileAddr);
            SET_GPR_U32(call, 5, pathAddr);
            SET_GPR_U32(call, 6, 0u);
            ps2_stubs::sceCdSearchFile(rdram, call, runtime);
            return GPR_U32(call, 2) != 0u;
        }

        // `name` (guest string at `nameAddr`) is a file the open would wait for for ever; logs it once
        bool missing(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, uint32_t nameAddr, const char *what)
        {
            const std::string name = sa_guest::readCString(rdram, nameAddr, kPathBuf);
            if (name.empty())
                return false;
            const std::string path = cdPath(rdram, name);
            if (known(rdram, path) || searchFinds(rdram, ctx, runtime, path))
                return false;
            std::lock_guard<std::mutex> lock(g_mutex);
            if (g_reported.size() < 256 && g_reported.insert(path).second)
                std::fprintf(stderr,
                             "[sa-cdfile] %s is not on the disc: %s fails (the game would search for it for ever; caller 0x%x). "
                             "SA_CD_MISSING_CHECK=0: old\n",
                             path.c_str(), what, GPR_U32(ctx, 31));
            return true;
        }

        // a hook whose file name is in register `reg`: returns 0 for a missing file, else runs `orig`
        void guarded(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, int reg, PS2Runtime::RecompiledFunction orig,
                     const char *what)
        {
            if (!missing(rdram, ctx, runtime, GPR_U32(ctx, reg), what))
                return orig(rdram, ctx, runtime);
            setReturnU32(ctx, 0u);
            ctx->pc = GPR_U32(ctx, 31);
        }

        // the CD file open (name): 0 for a missing file, else the game's open
        PS2_GUEST_CC void openHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            guarded(rdram, ctx, runtime, 4, g_origOpen, "the open");
        }

        // CTxdStore::LoadTxd(slot, name): false for a missing file (the game would retry RwStreamOpen without end)
        PS2_GUEST_CC void txdHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            guarded(rdram, ctx, runtime, 5, g_origTxd, "CTxdStore::LoadTxd");
        }
    }

    void install(PS2Runtime &runtime)
    {
        if (!sa_env::defaultOn("SA_CD_MISSING_CHECK"))
            return;
        sa_hook::replace(runtime, kFnOpen, &openHook, g_origOpen, "cdfile");
        sa_hook::replace(runtime, kFnTxdLoadByName, &txdHook, g_origTxd, "cdfile");
    }
}
