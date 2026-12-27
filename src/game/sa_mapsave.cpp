// [sa] Saves and map mods: see sa_mapsave.h. Everything here runs on the game thread.
#include "game/sa_mapsave.h"

#include "game/sa_addr.h"
#include "game/sa_guest.h"
#include "core/guest/hook.h"
#include "game/sa_mapmods.h"
#include "game/sa_lua.h"
#include "game/sa_net.h"
#include "game/sa_net_map.h"
#include "game/sa_trainer.h"
#include "game/sa_net_freeroam.h"
#include "game/sa_net_stats.h"
#include "game/sa_wideids.h"
#include "runtime/ps2_overlay_table.h"
#include "util/bytes.h"
#include "util/env.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <unordered_set>
#include <vector>

namespace gtasa::mapsave
{
    namespace
    {
        using namespace ::gtasa::addr::worldrender::mapsave;
        using ::gtasa::addr::worldrender::limits::kIplFileNumber;
        using sa_guest::rd32;
        using sa_guest::wr32;
        using Fn = PS2Runtime::RecompiledFunction;

        // ---- the map: text IPL lines ----
        // a pool of entities the lines make: {objects, flags, size, last place given}; a new entity takes the next free place
        struct Pool
        {
            const char *name;
            uint32_t ptr;
            uint32_t next = 0; // the last place given to a new line's entity (0: none yet)
            bool full = false;
            uint32_t at() const { return rd32(ptr); }
            uint32_t last() const { return rd32(at() + 0xCu); }
            void setLast(uint32_t v) const { wr32(at() + 0xCu, v); }
        };
        Pool g_pools[2] = {{"building", ::gtasa::addr::kBldPoolPtr}, {"dummy", ::gtasa::addr::kDummyPoolPtr}};
        ::gtasa::mapmods::SaveOrder g_order;
        bool g_started = false;
        uint32_t g_file = 0;
        std::unordered_set<uint32_t> g_decor; // spray tags of new lines: plain buildings
        // the tags as a build up to 0.1.1 counted them (moved ones twice): place in its save -> tag here, -1 none
        std::vector<int> g_oldTags, g_oldMoved;

        Fn g_loadInstance = nullptr, g_isTag = nullptr, g_saveLoaded = nullptr;

        void ret(R5900Context *ctx, uint32_t v)
        {
            SET_GPR_U32(ctx, 2, v);
            ctx->pc = GPR_U32(ctx, 31);
        }

        void nextFile(uint32_t file)
        {
            if (!g_started || file < g_file) // the first file of a map load
            {
                g_started = true;
                g_order = ::gtasa::mapmods::saveOrder();
                g_decor.clear();
                g_oldTags.clear();
                g_oldMoved.clear();
                for (Pool &p : g_pools)
                    p.next = 0, p.full = false;
            }
            g_oldTags.insert(g_oldTags.end(), g_oldMoved.begin(), g_oldMoved.end());
            g_oldMoved.clear();
            g_file = file;
        }

        // the places the disc's entities would have taken stay free (a mod's file without them)
        void leaveGap(uint32_t gap)
        {
            if (gap >= g_order.gaps.size())
                return;
            for (const int id : g_order.gaps[gap])
            {
                const uint32_t info = id >= 0 && static_cast<uint32_t>(id) < ::gtasa::wideids::kModelSlots ? rd32(::gtasa::wideids::kModelInfoPtrs + 4u * static_cast<uint32_t>(id)) : 0u;
                if (!info)
                    continue;
                const Pool &p = g_pools[sa_guest::rd16s(info + 0x10u) == -1 ? 0 : 1]; // an object.dat entry: a dummy
                if (p.last() + 1u < rd32(p.at() + 8u))
                    p.setLast(p.last() + 1u);
            }
        }

        PS2_GUEST_CC void loadInstanceHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc != kFnLoadInstance || GPR_U32(ctx, 31) != kRaTextInstance)
                return g_loadInstance(rdram, ctx, runtime);
            if (const uint32_t file = rd32(kIplFileNumber); !g_started || file != g_file)
                nextFile(file);
            const uint32_t inst = GPR_U32(ctx, 4), area = rd32(inst + kInstArea);
            const uint32_t mark = static_cast<int32_t>(area) < 0 ? 0u : area & ::gtasa::mapmods::kMarkAny;
            if (mark)
                wr32(inst + kInstArea, area & ~::gtasa::mapmods::kMarkAny);
            if (mark & ::gtasa::mapmods::kMarkGap)
                leaveGap(mark >> ::gtasa::mapmods::kMarkGapShift & (::gtasa::mapmods::kMarkGapMax - 1u));
            const bool isNew = (mark & ::gtasa::mapmods::kMarkNew) != 0u;
            uint32_t kept[2] = {0, 0};
            if (isNew)
                for (int i = 0; i < 2; ++i)
                {
                    Pool &p = g_pools[i];
                    const uint32_t size = rd32(p.at() + 8u);
                    kept[i] = p.last();
                    if (!p.next && g_order.newLines + 1u < size)
                        p.next = size - static_cast<uint32_t>(g_order.newLines) - 1u;
                    if (p.next > kept[i] || kept[i] == 0xFFFFFFFFu)
                        p.setLast(p.next);
                    else if (!p.full)
                    {
                        p.full = true;
                        std::fprintf(stderr, "[mapsave] the %s pool (%u places) has no room behind the disc's entities for %zu new ones: a save can hide or swap other buildings\n", p.name, size, g_order.newLines);
                    }
                }
            const uint32_t tags = rd32(kTagCount);
            {
                core::hook::CheckpointDefer defer(&runtime->eeScheduler());
                g_loadInstance(rdram, ctx, runtime);
            }
            if (isNew)
                for (int i = 0; i < 2; ++i)
                    if (Pool &p = g_pools[i]; !p.full)
                    {
                        p.next = p.last();
                        p.setLast(kept[i]);
                    }
            if (rd32(kTagCount) != tags + 1u)
                return;
            const uint32_t entity = rd32(kTags + 8u * tags);
            if (isNew && !(mark & ::gtasa::mapmods::kMarkKeepTag))
            {
                if (g_decor.empty())
                    std::fprintf(stderr, "[mapsave] a mod adds spray tags: they can't be sprayed (a save has room for the disc's only)\n");
                g_decor.insert(entity);
                wr32(kTagCount, tags);
                g_oldTags.push_back(-1);
                return;
            }
            g_oldTags.push_back(static_cast<int>(tags));
            if (mark & ::gtasa::mapmods::kMarkMoved)
                g_oldMoved.push_back(static_cast<int>(tags));
        }

        PS2_GUEST_CC void isTagHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc == kFnIsTag && !g_decor.empty() && g_decor.count(GPR_U32(ctx, 4)))
                return ret(ctx, 0u);
            g_isTag(rdram, ctx, runtime);
        }

        // ---- the memory card overlay: the tags' block of a save ----
        Fn g_bufWrite = nullptr, g_bufRead = nullptr, g_loadIplBlock = nullptr, g_loadFailed = nullptr;
        int g_tagsHere = -1; // while that block is read: the number of tags in the world

        // The tags' loader passes its count to the function that WRITES the buffer (a slip in the game: with the same count it makes no
        // difference). It gets the count of the save here.
        PS2_GUEST_CC void bufWriteHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc != kFnBufWrite || GPR_U32(ctx, 31) != kRaTagCount || !g_bufRead)
            {
                ::gtasa::net::beforeSave();
                ::gtasa::trainer::starsBeforeSave();
                if (ctx->pc == kFnBufWrite && GPR_U32(ctx, 31) == kRaIplByte && ::gtasa::net::wholemap::standsInSave(GPR_U32(ctx, 16)))
                    sa_guest::writeIn(rdram, GPR_U32(ctx, 4), uint8_t{1});
                ::gtasa::lua::hideBlipsForSave();
                return g_bufWrite(rdram, ctx, runtime);
            }
            g_tagsHere = static_cast<int>(rd32(kTagCount));
            ctx->pc = kFnBufRead;
            g_bufRead(rdram, ctx, runtime);
        }

        PS2_GUEST_CC void bufReadHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (g_tagsHere >= 0 && ctx->pc == kFnBufRead && GPR_U32(ctx, 31) == kRaTagByte && rd32(kTagCount) > kTagPlaces)
            {
                std::fprintf(stderr, "[mapsave] the save names %u spray tags, the game has room for %u: damaged?\n", rd32(kTagCount), kTagPlaces);
                wr32(kTagCount, static_cast<uint32_t>(g_tagsHere));
                g_tagsHere = -1;
            }
            g_bufRead(rdram, ctx, runtime);
        }

        // the block after the tags': the count is the world's again, each tag has its byte
        void tagsRead(uint8_t *rdram)
        {
            const uint32_t saved = rd32(kTagCount), here = static_cast<uint32_t>(g_tagsHere);
            g_tagsHere = -1;
            if (saved == here || saved > kTagPlaces || here > kTagPlaces)
                return;
            const bool old = g_oldTags.size() == saved; // saved by a build up to 0.1.1 with this mod on
            uint8_t alpha[kTagPlaces] = {};
            for (uint32_t i = 0; i < saved; ++i)
            {
                const int to = old ? g_oldTags[i] : i < here ? static_cast<int>(i) : -1;
                if (to >= 0 && static_cast<uint32_t>(to) < here)
                    alpha[to] = std::max(alpha[to], rdram[(kTags + 8u * i + 4u) & PS2_RAM_MASK]);
            }
            for (uint32_t i = 0; i < std::max(saved, here); ++i)
                rdram[(kTags + 8u * i + 4u) & PS2_RAM_MASK] = i < here ? alpha[i] : 0u;
            wr32(kTagCount, here);
            std::fprintf(stderr, "[mapsave] the save has %u spray tags, the map %u: %s\n", saved, here, old ? "matched (saved with an older version and this mod)" : "taken in order, the rest skipped");
        }

        PS2_GUEST_CC void loadIplBlockHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc == kFnLoadIplBlock && g_tagsHere >= 0)
                tagsRead(rdram);
            g_loadIplBlock(rdram, ctx, runtime);
        }

        // the log says what became of a save: the game itself starts a new game without a word
        PS2_GUEST_CC void loadFailedHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc == kFnLoadFailed)
            {
                std::fprintf(stderr, "\n[mapsave] SAVE REFUSED %s block %u of 28: the game starts a new game\n", GPR_U32(ctx, 5) == 2u ? "after" : "in", GPR_U32(ctx, 4));
                if (g_tagsHere >= 0)
                    wr32(kTagCount, static_cast<uint32_t>(g_tagsHere));
                g_tagsHere = -1;
            }
            g_loadFailed(rdram, ctx, runtime);
        }

        // [sa] A save keeps a pickup's model id. A weapon or object of a mod that is no longer there has no model info, and the game makes the
        // pickup's object from it without a look (0x2DF940): such pickups are taken out before the first frame. What the player carries
        // is kept as weapon types and ammunition, which are the game's own. SA_MAPSAVE_PICKUPS=0: left as loaded.
        void dropPickupsWithoutModel(uint8_t *rdram)
        {
            using namespace ::gtasa::addr::byfile;
            namespace ax = cleoext;
            if (!sa_env::defaultOn("SA_MAPSAVE_PICKUPS"))
                return;
            int gone = 0;
            for (uint32_t i = 0; i < ax::kPickupCount; ++i)
            {
                uint8_t *p = rdram + coop::kPickups + i * ax::kPickupBytes;
                const uint32_t id = sa_util::le16(p + ax::kPickupModel);
                if (!p[ax::kPickupType] || (id < wideids::kModelSlots && sa_util::le32(rdram + wideids::kModelInfoPtrs + 4u * id)))
                    continue;
                std::memset(p + 4, 0, 4); // as CPickups::Init leaves an empty place: no object, no type
                p[ax::kPickupType] = 0;
                ++gone;
            }
            if (gone)
                std::fprintf(stderr, "[mapsave] %d pickup(s) of a model that is not there any more (a mod taken out) removed\n", gone);
        }

        PS2_GUEST_CC void saveLoadedHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc == kFnSaveLoaded)
            {
                std::fprintf(stderr, "\n[mapsave] SAVE LOADED: all 28 blocks read\n");
                dropPickupsWithoutModel(rdram);
                ::gtasa::trainer::starsAfterLoad();
                ::gtasa::net::wholemap::otherWorld();
                ::gtasa::net::freeroam::saveLoaded();
                ::gtasa::net::stats::forgetLent();
            }
            g_saveLoaded(rdram, ctx, runtime);
        }

        void hookCardOverlay(PS2Runtime &runtime, uint32_t address, Fn hook, Fn &orig)
        {
            orig = runtime.lookupFunction(address);
            if (orig && !ps2_overlay::wrap(orig, hook))
                std::fprintf(stderr, "[mapsave] cannot hook 0x%x of MC.NM\n", address);
        }
    }

    void overlayLoaded(PS2Runtime &runtime, const char *name)
    {
        if (g_loadFailed || std::strcmp(name, "mc.nm") != 0)
            return;
        hookCardOverlay(runtime, kFnLoadFailed, &loadFailedHook, g_loadFailed);
        hookCardOverlay(runtime, kFnBufWrite, &bufWriteHook, g_bufWrite);
        if (!::gtasa::mapmods::saveOrderEnabled())
            return;
        hookCardOverlay(runtime, kFnBufRead, &bufReadHook, g_bufRead);
        hookCardOverlay(runtime, kFnLoadIplBlock, &loadIplBlockHook, g_loadIplBlock);
    }

    void install(PS2Runtime &runtime)
    {
        core::hook::replace(runtime, kFnSaveLoaded, &saveLoadedHook, g_saveLoaded, "mapsave");
        if (!::gtasa::mapmods::saveOrderEnabled())
            return;
        if (core::hook::replace(runtime, kFnIsTag, &isTagHook, g_isTag, "mapsave"))
            core::hook::replace(runtime, kFnLoadInstance, &loadInstanceHook, g_loadInstance, "mapsave");
    }
}
