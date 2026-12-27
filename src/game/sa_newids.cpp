// [sa] New models from mods: see sa_newids.h and docs/MODS_IDS.md.
#include "game/sa_ramview.h"
#include "game/sa_wideids.h" // [sa] wide ids: the model-info table's address
#include "game/sa_addr.h" // [sa] game addresses (cleanup F1: the named constants of this file)
#include "util/bytes.h" // sa_util::le16 / le32
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "game/sa_newids.h"
#include "game/sa_newweapons.h"
#include "game/sa_drawdist.h"
#include "game/sa_diag.h" // [sa] plugin health (docs/REPORTING.md)
#include "core/guest/hook.h"
#include "core/guest/whole_call.h"

#include "core/guest/game_function.h"
#include "game/sa_mapmods.h"
#include "game/sa_mods.h"
#include "game/sa_owncars.h"
#include "game/sa_trainer.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ps2_control.h"
#include "runtime/ps2_overlay_table.h"

#include <algorithm>
#include <cctype>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <unordered_map>

namespace gtasa::newids
{
    using namespace ::gtasa::addr::worldrender::newids; // [sa] its game addresses: src/game/sa_addr.h (cleanup F1)
    namespace
    {
        constexpr uint32_t kSector = 2048;
        // CDirectory::CDirectory(this, capacity) 0x3049C0: entries = new DirectoryInfo[capacity] (32 bytes each). The streaming
        // init (overlay fileload.nm, 0x894398) makes CStreaming::ms_pExtraObjectsDir (gp + 0xD68) with 0x186 = 390 entries;
        // CDirectory::AddItem 0x304A20 prints "Too many objects without modelinfo structures" and drops the entry when full.
        constexpr int kPs2ExtraDir = 0x186;
        constexpr uint32_t kImageTable = ::gtasa::wideids::kImageTable; // CStreaming's archives: kImageCapacity x {char name[0x20]; u32 start sector}
        constexpr uint32_t kImageCapacity = ::gtasa::wideids::kImageCapacity;
        constexpr uint32_t kObjectDat = ::gtasa::wideids::kObjectDat; // CObjectData::ms_aObjectInfo: kObjectDatCapacity x 0x50 B
        constexpr uint32_t kOriginalObjectDat = ::gtasa::wideids::kOriginalObjectDat;
        constexpr uint32_t kObjectDatStride = ::gtasa::wideids::kObjectDatStride;
        constexpr uint32_t kObjectDatCapacity = ::gtasa::wideids::kObjectDatCapacity;
        constexpr uint32_t kStreamingInfo = ::gtasa::wideids::kStreamingInfo; // CStreamingInfo[]: 12 bytes, +6 flags (low 3 bits: load state), +7 archive, +8 size << 20 | sector

        gtasa::RamPtr g_ram; // game/sa_ramview.h
        std::atomic<int> g_extraAsked{0}, g_extraMade{0};
        std::mutex g_mutex;
        std::vector<NewModel> g_models;
        std::vector<std::string> g_notes;

        using sa_util::le16; // little endian at p (util/bytes.h; was a file-local rd16)
        using sa_util::le32; // little endian at p (util/bytes.h; was a file-local rd32)
        bool sameName(const char *a, const std::string &b) // case-insensitive, `a` up to 24 characters
        {
            size_t i = 0;
            for (; i < 24 && a[i]; ++i)
                if (i >= b.size() || std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
                    return false;
            return i == b.size();
        }
        void wr32(uint8_t *p, uint32_t v)
        {
            for (int i = 0; i < 4; ++i)
                p[i] = static_cast<uint8_t>(v >> (8 * i));
        }

        int extraDirSize()
        {
            if (!enabled())
                return kPs2ExtraDir;
            if (const auto e = sa_env::optInt("SA_NEWIDS_EXTRA_DIR"))
                return std::clamp(*e, kPs2ExtraDir, 8192);
            return 2048; // 64 KB of the game heap
        }

        PS2_GUEST_CC void directoryCtorHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const int asked = static_cast<int>(GPR_U32(ctx, 5));
            if (asked == kPs2ExtraDir && GPR_U32(ctx, 31) == kExtraDirCallReturn)
            {
                const int size = extraDirSize();
                g_extraAsked.store(asked);
                g_extraMade.store(size);
                if (size != asked)
                {
                    SET_GPR_U32(ctx, 5, static_cast<uint32_t>(size));
                    std::fprintf(stderr, "[sa-newids] extra objects directory: %d entries (the PS2's %d)\n", size, asked);
                }
            }
            ps2GameFunction<kFnDirectoryCtor>(rdram, ctx, runtime);
        }

        // [sa] CStreaming::InitImageList 0x2BFA60 unrolls clearing slots 0..7; clear slots 8..kImageCapacity-1 when relocated.
        PS2_GUEST_CC void initImageListHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if constexpr (kImageCapacity > 8u)
                std::memset(rdram + kImageTable + 0x24u * 8u, 0, 0x24u * (kImageCapacity - 8u));
            ps2GameFunction<kFnInitImageList>(rdram, ctx, runtime);
        }

        // [sa] Animation files of mods (sa_newids.h): their blocks' own tables, and the game's own count kept in its range
        std::map<std::string, uint32_t> g_animBlocks; // lower-case name -> animations; set before the game runs
        PS2_GUEST_CC void registerAnimBlockHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            uint32_t count = 0;
            if (ctx->pc == kFnRegisterAnimBlock && !g_animBlocks.empty())
            {
                std::string name;
                for (uint32_t a = GPR_U32(ctx, 4) & PS2_RAM_MASK; a < PS2_RAM_SIZE && rdram[a] && name.size() < 24; ++a)
                    name.push_back(static_cast<char>(std::tolower(rdram[a])));
                if (const auto it = g_animBlocks.find(name); it != g_animBlocks.end())
                    count = it->second;
            }
            if (!count)
            {
                ps2GameFunction<kFnRegisterAnimBlock>(rdram, ctx, runtime);
                return;
            }
            core::hook::CheckpointDefer defer(&runtime->eeScheduler());
            ps2GameFunction<kFnRegisterAnimBlock>(rdram, ctx, runtime);
            const uint32_t index = GPR_U32(ctx, 2);
            uint8_t *block = rdram + kAnimBlocks + kAnimBlockBytes * index;
            if (index >= 180u || le32(block + kAnimBlockCount) != 0u)
                return;
            const uint32_t bytes = count * kAnimBytes;
            const R5900Context saved = *ctx;
            SET_GPR_U32(ctx, 4, bytes + kAnimBytes);
            ps2GameFunction<kFnOperatorNew>(rdram, ctx, runtime);
            uint32_t at = GPR_U32(ctx, 2) & PS2_RAM_MASK;
            *ctx = saved;
            if (!at || at < kAnimTable || at + bytes + kAnimBytes > PS2_RAM_SIZE)
            {
                std::fprintf(stderr, "[sa-newids] no memory for the list of %u animations\n", count);
                return;
            }
            at += (kAnimBytes - (at - kAnimTable) % kAnimBytes) % kAnimBytes; // a whole number of entries after the game's table
            std::memset(rdram + at, 0, bytes);
            wr32(block + kAnimBlockFirst, (at - kAnimTable) / kAnimBytes);
            wr32(block + kAnimBlockCount, count);
            std::fprintf(stderr, "[sa-newids] animation block %u: %u animations of a mod\n", index, count);
        }
        PS2_GUEST_CC void loadAnimFileHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            static uint32_t last = 0;
            if (ctx->pc == kFnLoadAnimFile)
            {
                if (const uint32_t n = le32(rdram + kAnimCount); n <= kAnimTableSize)
                    last = n;
                else // a mod's block was the last one read: its place is outside the table
                    wr32(rdram + kAnimCount, last);
            }
            ps2GameFunction<kFnLoadAnimFile>(rdram, ctx, runtime);
        }

        // [sa] CStreaming::ms_pedsLoaded (0x7FE6B0..0x7FE6D0, 8 x int32_t: the loaded PEDESTRIAN models) relocated & expanded to 64 slots.
        // "loadedVeh" in the names below is a wrong first reading (the vehicle list is 0x7FE680, not enlarged).
        // CStreaming::Init2 (ovl_fileload 0x893EA0) unrolls writing -1 to slots 0..7; slots 8..kLoadedVehCapacity-1 are
        // pre-filled with -1 at install() (never hook overlay addresses globally, as multiple overlays share 0x893EA0).

        bool loadedVehWideOn()
        {
            static const bool on = [] {
#if defined(SA_LOADEDVEH_WIDE) && SA_LOADEDVEH_WIDE == 0
                return false;
#else
                if (wideids::kLoadedVeh == wideids::kOriginalLoadedVeh || wideids::kLoadedVehCapacity <= 8u)
                    return false;
                return sa_env::defaultOn("SA_LOADEDVEH_WIDE");
#endif
            }();
            return on;
        }

        bool carGrpWideOn()
        {
            static const bool on = [] {
#if defined(SA_CARGRP_WIDE) && SA_CARGRP_WIDE == 0
                return false;
#else
                if (wideids::kCarGrp == wideids::kOriginalCarGrp || wideids::kCarGrpMaxPerGroup <= 23u)
                    return false;
                return sa_env::defaultOn("SA_CARGRP_WIDE");
#endif
            }();
            return on;
        }

        bool carmodsWideOn()
        {
            static const bool on = [] {
                if constexpr (wideids::kCarmodsSlots <= wideids::kCarmodsInlineSlots)
                    return false; // generated code recompiled without SA_CARMODS_WIDE: nothing routes through the side table
                return sa_env::defaultOn("SA_CARMODS_WIDE"); // runtime switch: 0 = slots >= 18 are dropped (stock count)
            }();
            return on;
        }

        // [sa] E5 carmods: CVehicleModelInfo::m_anUpgrades[18] (+0x86..+0xA9, followed by m_anRemapTxds[4] at +0xAA).
        // Slots 0..17 live in guest RAM; slots 18..kCarmodsSlots-1 live in this host side table keyed by masked CVehicleModelInfo address.
        // Every reader/writer of the array goes through saCarmodsReadUpgrade / saCarmodsWriteUpgrade (tools/relocate_tables.py CARMODS_*_PCS).
        constexpr uint32_t kMiUpgradesOff = 0x86u;
        std::mutex g_carmodsMutex;
        std::unordered_map<uint32_t, std::vector<int16_t>> g_carmodsExtra;
        std::atomic<uint32_t> g_carmodsExtraModels{0}; // g_carmodsExtra.size(), lock-free fast path for the common "no extras" read

        PS2_GUEST_CC void vehModelInfoCtorHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t mi = GPR_U32(ctx, 4) & PS2_RAM_MASK;
            if (g_carmodsExtraModels.load(std::memory_order_relaxed) != 0u)
            {
                std::lock_guard<std::mutex> lock(g_carmodsMutex);
                g_carmodsExtra.erase(mi);
                g_carmodsExtraModels.store(static_cast<uint32_t>(g_carmodsExtra.size()), std::memory_order_relaxed);
            }
            ps2GameFunction<kFnVehModelInfoCtor>(rdram, ctx, runtime);
        }

        void initLoadedVehTail(uint8_t *rdram)
        {
            for (uint32_t i = 8u; i < wideids::kLoadedVehCapacity; ++i)
            {
                const uint32_t addr = wideids::kLoadedVeh + wideids::kLoadedVehStride * i;
                rdram[addr] = 0xFFu;
                rdram[addr + 1] = 0xFFu;
                rdram[addr + 2] = 0xFFu;
                rdram[addr + 3] = 0xFFu;
            }
        }

        void clampLoadedVehTo8(uint8_t *rdram)
        {
            initLoadedVehTail(rdram);
            uint32_t used = 0;
            for (uint32_t i = 0; i < 8u; ++i)
            {
                const int32_t m = static_cast<int32_t>(le32(rdram + wideids::kLoadedVeh + wideids::kLoadedVehStride * i));
                if (m >= 0)
                    ++used;
            }
            const uint32_t cntAddr = wideids::kLoadedVehCountAddr;
            rdram[cntAddr] = static_cast<uint8_t>(used & 0xFFu);
            rdram[cntAddr + 1] = static_cast<uint8_t>((used >> 8) & 0xFFu);
            rdram[cntAddr + 2] = static_cast<uint8_t>((used >> 16) & 0xFFu);
            rdram[cntAddr + 3] = static_cast<uint8_t>((used >> 24) & 0xFFu);
        }

        template <uint32_t Fn>
        PS2_GUEST_CC void loadedVehClampHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            ps2GameFunction<Fn>(rdram, ctx, runtime);
            if (!loadedVehWideOn())
                clampLoadedVehTo8(rdram);
        }

        // 0x2CF280(const int models[8]) walks the whole list, but its callers hand over 8 numbers. Code translated by 0.1.0 / 0.1.1 read 56
        // more from the stack behind them and requested those as models: the game stood still at the door of the Four Dragons (#40).
        // tools/relocate_tables.py (LOADEDVEH_CODE_PCS) has the rule for the slots past the table; a phone's game pack made before
        // that still has the old loop, so it gets a table as long as the list here. SA_PEDLIST_GUARD=0: off.
        PS2_GUEST_CC void pedListSwapHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            constexpr uint32_t kTable = wideids::kLoadedVeh + wideids::kLoadedVehCapacity * wideids::kLoadedVehStride; // free up to the car groups
            static_assert(wideids::kLoadedVehCapacity <= 8u || kTable + wideids::kLoadedVehCapacity * 4u <= wideids::kCarGrpRelocBase);
            const uint32_t models = GPR_U32(ctx, 4) & PS2_RAM_MASK;
            const int32_t last = static_cast<int32_t>(le32(rdram + models + 4u * 7u));
            for (uint32_t i = 0; i < wideids::kLoadedVehCapacity; ++i)
            {
                int32_t model = i < 8u ? static_cast<int32_t>(le32(rdram + models + 4u * i)) : (last == -1 ? -1 : -2);
                if (model == 0 || model >= 15080) // the cheat at 0x59F410 has only 7 numbers on the disc: the 8th is whatever the stack held (0 = CJ)
                    model = -1;
                std::memcpy(rdram + kTable + 4u * i, &model, 4u);
            }
            SET_GPR_S32(ctx, 4, static_cast<int32_t>(kTable));
            ps2GameFunction<kFnPedListSwap>(rdram, ctx, runtime);
        }

        // Code translated before 20 Dec 2026 takes and drops its references on the hand models of the gang signs (394..397, 0x3FE8E0 and 0x3FE540)
        // through the game's old model table, which is empty here: the models were never held, left when memory ran low, and a ped's
        // hand was then made from no model at all, writing over the heap block behind its skeleton (the game stood still later, in the
        // heap). tools/relocate_tables.py finds those reads now; a phone's game pack made before that gets the four words in the old
        // place, which nothing else reads. SA_HANDMODEL_GUARD=0: off.
        PS2_GUEST_CC void handSignalControlHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            std::memcpy(rdram + wideids::kOriginalModelInfoPtrs + 4u * wideids::kHandModelFirst,
                        rdram + wideids::kModelInfoPtrs + 4u * wideids::kHandModelFirst, 4u * wideids::kHandModelCount);
            ps2GameFunction<kFnHandSignalControl>(rdram, ctx, runtime);
        }

        // [sa] A hook here that needs the answer of a short game function: an EE checkpoint in one of its loops came back to the hook
        // before the answer was there, and what the hook adds was left out. In the look-up of a model by name that was one new model
        // in some starts: its archive entry got no place, and the first street that showed it asked for a read of nothing for ever
        // ("Error reading the disc"). Checkpoints wait while such a call runs. SA_NEWIDS_WHOLE_CALLS=0: as before.
        EeScheduler *wholeCalls(PS2Runtime *runtime)
        {
            static const bool on = sa_env::defaultOn("SA_NEWIDS_WHOLE_CALLS");
            return on ? &runtime->eeScheduler() : nullptr;
        }

        // CStreaming::AddImageToList(name, notPlayerImg) 0x2BFB20: the archive's start sector comes from the game's own file table
        // (0x679560, filled at boot for the disc's files, looked up by 0x112210), not from a disc search: a new archive got sector 0
        // and its models were read from the start of the disc. The mods layer knows where it is.
        std::atomic<int> g_imagesFixed{0};
        PS2_GUEST_CC void addImageHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            {
                const core::hook::CheckpointDefer defer(wholeCalls(runtime));
                ps2GameFunction<kFnAddImageToList>(rdram, ctx, runtime);
            }
            const uint32_t idx = GPR_U32(ctx, 2);
            if (idx >= kImageCapacity)
                return;
            uint8_t *e = rdram + kImageTable + 0x24u * idx;
            if (le32(e + 0x20) != 0u)
                return;
            char name[0x21] = {};
            std::memcpy(name, e, 0x20);
            uint32_t lsn = 0, size = 0;
            if (gtasa::mods::ModDisc *mods = gtasa::mods::current();
                mods && mods->active() && mods->findFile(gtasa::IsoImage::normalizePath(name), lsn, size) && lsn)
            {
                wr32(e + 0x20, lsn);
                g_imagesFixed.fetch_add(1);
                std::fprintf(stderr, "[sa-newids] archive %u %s: start sector %u (a mod's file)\n", idx, name, lsn);
            }
        }

        // ---- [sa] enlarged model-info stores: vehicles (0x28BC40), objects (0x28B9C0), peds (0x28BD10) ----
        // Each static store has no bound check on the PS2 (vehicles 212 @ 0x798C20 overflows into peds; peds 278 @ 0x7A2490 overflows into
        // the 2dfx store @ 0x7A6E70; objects 13980 @ 0x728180). Past the static cap, entries come from a heap block (operator new 0x101700,
        // constructed with the game's ctor, Init via vtable + 0x20). When the enlarged store is full we refuse, log, and return a 1-entry
        // dummy slot without registering ms_modelInfoPtrs[id] so the caller never crashes on NULL and the next static store is never overwritten.
        // Car generators (0x2967C0) are hooked below (createCarGeneratorHook) to accept ids >= 631.
        constexpr uint32_t kModelInfoPtrs = ::gtasa::wideids::kModelInfoPtrs;
        constexpr uint32_t kEntityModel = 0x22u;
        constexpr int kModelSlots = static_cast<int>(::gtasa::wideids::kModelSlots);

        constexpr int kVehStoreSize = 212;
        constexpr uint32_t kVehEntry = 0xB8u;

        constexpr int kAtomStoreSize = 13980;
        constexpr uint32_t kAtomEntry = 0x20u;

        // damageable and timed objects: 70 and 169 static entries of 36 bytes (docs/MODS_MAPS.md: a pack with more got a guest call to 0)
        constexpr int kDamStoreSize = 70, kTimedStoreSize = 169;
        constexpr uint32_t kDamEntry = 0x24u;
        constexpr int kDamExtra = 512, kTimedExtra = 512;

        constexpr int kPedStoreSize = 278;
        constexpr uint32_t kPedEntry = 0x44u;

        struct StoreBlock
        {
            const char *label;
            uint32_t countAddr;
            int staticCap;
            uint32_t entryBytes;
            uint32_t ctorFn;
            std::atomic<uint32_t> block{0};
            std::atomic<uint32_t> dummy{0};
            std::atomic<int> used{0}, peak{0}, refused{0};
        };

        StoreBlock g_vehStore{"vehicle", kVehStoreCount, kVehStoreSize, kVehEntry, kFnVehModelInfoCtor};
        StoreBlock g_atomStore{"object", kAtomStoreCount, kAtomStoreSize, kAtomEntry, kFnAtomCtor};
        StoreBlock g_damStore{"damageable object", kDamStoreCount, kDamStoreSize, kDamEntry, kFnDamCtor};
        StoreBlock g_timedStore{"timed object", kTimedStoreCount, kTimedStoreSize, kDamEntry, kFnTimedCtor};
        // [sa] animated objects (`anim` and `hier` lines) and weapon models: 92 and 51 static entries, the disc leaves 3 and 1 of them
        constexpr int kClumpStoreSize = 92, kWeapStoreSize = 51;
        constexpr uint32_t kClumpEntry = 0x24u, kWeapEntry = 0x28u;
        StoreBlock g_clumpStore{"animated object", kClumpStoreCount, kClumpStoreSize, kClumpEntry, kFnClumpCtor};
        StoreBlock g_weapStore{"weapon", kWeapStoreCount, kWeapStoreSize, kWeapEntry, kFnWeapCtor};
        StoreBlock g_pedStore{"ped", kPedStoreCount, kPedStoreSize, kPedEntry, kFnPedInfoCtor};

        int16_t g_donor[kModelSlots]; // model id -> disc vehicle id (0: none); written at publish, read on the game thread
        bool g_objCol[kModelSlots];   // model id -> a new object with an entry in a collision file of the mods (written at publish)

        bool carsOn()
        {
            static const bool on = sa_env::defaultOn("SA_NEWIDS_CARS");
            return on;
        }
        bool pedsOn()
        {
            static const bool on = sa_env::defaultOn("SA_NEWIDS_PEDS");
            return on;
        }
        int vehExtraMax()
        {
            static const int cap = [] {
                if (const auto e = sa_env::optInt("SA_NEWIDS_CARS_MAX"))
                    return std::clamp(*e, 0, kMaxNewVehicles);
                return kMaxNewVehicles;
            }();
            return cap;
        }
        int atomExtraMax()
        {
            static const int cap = [] {
                if (const auto e = sa_env::optInt("SA_NEWIDS_ATOMS_MAX"))
                    return std::clamp(*e, 0, 16384);
                return mapmods::kExtraAtomicModels;
            }();
            return cap;
        }
        int pedExtraMax()
        {
            static const int cap = [] {
                if (const auto e = sa_env::optInt("SA_NEWIDS_PEDS_MAX"))
                    return std::clamp(*e, 0, kMaxNewPeds);
                return kMaxNewPeds;
            }();
            return cap;
        }

        int clumpExtraMax()
        {
            static const int cap = mapmods::animEnabled() ? sa_env::intClamped("SA_NEWIDS_ANIM_MAX", 512, 0, 4096) : 0;
            return cap;
        }

        uint32_t allocStoreEntries(StoreBlock &s, int count, uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const core::hook::CheckpointDefer defer(wholeCalls(runtime)); // the block, then the game's constructor for each entry
            SET_GPR_U32(ctx, 4, s.entryBytes * static_cast<uint32_t>(count));
            ps2GameFunction<kFnOperatorNew>(rdram, ctx, runtime);
            const uint32_t blk = GPR_U32(ctx, 2) & 0x1FFFFFFFu;
            if (!blk || blk + s.entryBytes * static_cast<uint32_t>(count) > PS2_RAM_SIZE)
            {
                std::fprintf(stderr, "[sa-newids] %s store: no heap for %d entries\n", s.label, count);
                gtasa::diag::health::error("newids", std::string(s.label) + " store: no heap for the new entries");
                std::abort();
            }
            if (PS2Runtime::RecompiledFunction ctor = runtime->lookupFunction(s.ctorFn))
            {
                for (int i = 0; i < count; ++i)
                {
                    SET_GPR_U32(ctx, 4, blk + s.entryBytes * static_cast<uint32_t>(i));
                    ctor(rdram, ctx, runtime);
                }
            }
            return blk;
        }

        template <uint32_t OrigFn>
        PS2_GUEST_CC void addExtraModelCore(StoreBlock &s, int maxExtra, uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            // [sa] the guest calls here run to their end: an EE checkpoint inside the game's function came back to this hook at the resume, with $ra
            // inside that function, and addAtomicModelHook sent the game there a second time: its frame was taken off the stack twice, the
            // object lines went on with a wrong stack and the main thread ended in gta.dat (some starts with a map mod: the game hung
            // on the full loading bar)
            core::hook::CheckpointDefer defer(&runtime->eeScheduler());
            const int count = static_cast<int>(le32(rdram + s.countAddr));
            if (count < s.staticCap)
            {
                if (count == 0)
                    s.used.store(0); // CModelInfo::Initialise ran again: the store starts over
                ps2GameFunction<OrigFn>(rdram, ctx, runtime);
                return;
            }
            const uint32_t id = GPR_U32(ctx, 4) & 0xFFFFu, ra = GPR_U32(ctx, 31);
            const int k = s.used.load();
            if (k >= maxExtra || id >= static_cast<uint32_t>(kModelSlots))
            {
                // Never call OrigFn past staticCap: the PS2 store has no bound check and overflows into the next static array.
                s.refused.fetch_add(1);
                std::fprintf(stderr, "[sa-newids] %s model %u: no room in the enlarged %s store (%d)\n", s.label, id, s.label, maxExtra);
                gtasa::diag::health::refusal("newids", std::string(s.label) + " model " + std::to_string(id) + ": no room in the enlarged " + s.label + " store");
                uint32_t dummy = s.dummy.load();
                if (!dummy)
                {
                    dummy = allocStoreEntries(s, 1, rdram, ctx, runtime);
                    s.dummy.store(dummy);
                }
                SET_GPR_U32(ctx, 31, ra);
                setReturnU32(ctx, dummy);
                ctx->pc = ra;
                return;
            }
            uint32_t block = s.block.load();
            if (!block)
            {
                block = allocStoreEntries(s, maxExtra, rdram, ctx, runtime);
                s.block.store(block);
                std::fprintf(stderr, "[sa-newids] %s store: %d more entries at 0x%08x\n", s.label, maxExtra, block);
            }
            const uint32_t entry = block + s.entryBytes * static_cast<uint32_t>(k);
            s.used.store(k + 1);
            s.peak.store(std::max(s.peak.load(), k + 1));
            // as the original: entry->Init() through its vtable, then the model table slot
            const uint32_t init = le32(rdram + (le32(rdram + entry) & 0x1FFFFFFFu) + 0x20u);
            SET_GPR_U32(ctx, 4, entry);
            if (PS2Runtime::RecompiledFunction fn = runtime->lookupFunction(init))
                fn(rdram, ctx, runtime);
            wr32(rdram + kModelInfoPtrs + 4u * id, entry);
            std::fprintf(stderr, "[sa-newids] %s model %u: store entry %d of the enlarged store (0x%08x)\n", s.label, id, s.staticCap + k, entry);
            SET_GPR_U32(ctx, 31, ra);
            setReturnU32(ctx, entry);
            ctx->pc = ra;
        }

        PS2_GUEST_CC void addVehicleModelHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            addExtraModelCore<kFnAddVehicleModel>(g_vehStore, vehExtraMax(), rdram, ctx, runtime);
        }

        PS2_GUEST_CC void addDamageModelHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            addExtraModelCore<kFnAddDamageModel>(g_damStore, kDamExtra, rdram, ctx, runtime);
        }
        PS2_GUEST_CC void addTimedModelHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            addExtraModelCore<kFnAddTimedModel>(g_timedStore, kTimedExtra, rdram, ctx, runtime);
        }

        PS2_GUEST_CC void addPedModelHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            addExtraModelCore<kFnAddPedModel>(g_pedStore, pedExtraMax(), rdram, ctx, runtime);
        }

        PS2_GUEST_CC void addWeaponModelHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            addExtraModelCore<kFnAddWeaponModel>(g_weapStore, weaponExtra(), rdram, ctx, runtime);
        }

        // A COLFILE line's loader (fileload.nm 0x8923a0) fills the collision model a model info already has; for one without it allocates a
        // collision model but leaves the register that holds it (s2) as the caller had it (the path in the gta.dat text), so the entry's
        // data went into the gta.dat text buffer and the model stayed empty. A new object with an entry in a mod's collision file gets an
        // empty collision model here (CColModel 0x30 bytes: operator new 0x12BF50, constructor 0x12BE60, CBaseModelInfo::SetColModel
        // 0x290420 as the loader does it): the loader then fills it.
        template <uint32_t OrigFn>
        PS2_GUEST_CC void addModelWithCol(StoreBlock &store, int maxExtra, uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            core::hook::CheckpointDefer defer(&runtime->eeScheduler()); // as in addExtraModelCore
            const uint32_t id = GPR_U32(ctx, 4) & 0xFFFFu, ra = GPR_U32(ctx, 31);
            addExtraModelCore<OrigFn>(store, maxExtra, rdram, ctx, runtime);
            const uint32_t mi = GPR_U32(ctx, 2);
            if (mi && id < static_cast<uint32_t>(kModelSlots) && g_objCol[id])
            {
                SET_GPR_U32(ctx, 4, 0x30u);
                ps2GameFunction<kFnColAlloc>(rdram, ctx, runtime);
                uint32_t col = GPR_U32(ctx, 2);
                if (col)
                {
                    SET_GPR_U32(ctx, 4, col);
                    ps2GameFunction<kFnColCtor>(rdram, ctx, runtime);
                    col = GPR_U32(ctx, 2);
                    SET_GPR_U32(ctx, 4, mi);
                    SET_GPR_U32(ctx, 5, col);
                    SET_GPR_U32(ctx, 6, 1u);
                    ps2GameFunction<kFnSetColModel>(rdram, ctx, runtime);
                }
            }
            SET_GPR_U32(ctx, 31, ra);
            setReturnU32(ctx, mi);
            ctx->pc = ra;
        }

        PS2_GUEST_CC void addAtomicModelHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            addModelWithCol<kFnAddAtomicModel>(g_atomStore, atomExtraMax(), rdram, ctx, runtime);
        }
        PS2_GUEST_CC void addClumpModelHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            addModelWithCol<kFnAddClumpModel>(g_clumpStore, clumpExtraMax(), rdram, ctx, runtime);
        }

        // [sa] The `2dfx` lines (lights, smoke, signs at a point of a model): the store has 100 places, the disc uses 97, and its loader
        // writes on without a check, over the table of the model pointers behind it. Every access takes the store's address from 0x28BD90, so
        // at the line that finds it full the store moves into a block of the game heap (the 100 entries with it) and the getter gives
        // that address. A line whose model does not exist (the loader writes through its NULL info) or whose model already has the 255 a
        // byte can count is left out. SA_2DFX_STORE=0: no move, lines past the 100th are left out.
        constexpr int kEffectStatic = 100;
        constexpr uint32_t kEffectBytes = 64u;
        std::atomic<uint32_t> g_effectBlock{0};     // the block (0: never needed)
        std::atomic<bool> g_effectMoved{false};     // it is the store now
        std::atomic<int> g_effectRefused{0};
        PS2Runtime::RecompiledFunction g_loadEffectLine = nullptr;
        int effectCap()
        {
            static const int cap = sa_env::defaultOn("SA_2DFX_STORE") ? sa_env::intClamped("SA_2DFX_MAX", 2048, kEffectStatic, 16384) : kEffectStatic;
            return cap;
        }
        PS2_GUEST_CC void getEffectStoreHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *)
        {
            // CModelInfo::Initialise zeroes the static count: the store starts over there
            if (g_effectMoved.load(std::memory_order_relaxed) && le32(rdram + kEffectStore2d) == 0u)
                g_effectMoved.store(false);
            setReturnU32(ctx, effectStore());
            ctx->pc = GPR_U32(ctx, 31);
        }
        PS2_GUEST_CC void loadEffectLineHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc != kFnLoadEffectLine)
            {
                g_loadEffectLine(rdram, ctx, runtime);
                return;
            }
            const uint32_t ra = GPR_U32(ctx, 31), text = GPR_U32(ctx, 4) & PS2_RAM_MASK;
            if (g_effectMoved.load() && le32(rdram + kEffectStore2d) == 0u)
                g_effectMoved.store(false);
            int id = -1;
            {
                char line[24] = {};
                std::memcpy(line, rdram + text, std::min<size_t>(sizeof line - 1, PS2_RAM_SIZE - text));
                char *end = nullptr;
                const long v = std::strtol(line, &end, 10);
                if (end != line && v >= 0 && v < kModelSlots)
                    id = static_cast<int>(v);
            }
            const uint32_t mi = id >= 0 ? le32(rdram + kModelInfoPtrs + 4u * static_cast<uint32_t>(id)) & PS2_RAM_MASK : 0u;
            const char *why = nullptr;
            const bool moved = g_effectMoved.load(), full = static_cast<int>(le32(rdram + effectStore())) >= (moved ? effectCap() : kEffectStatic);
            if (!mi)
                why = "no model of that id";
            else if (rdram[mi + 0x0Du] == 0xFFu)
                why = "the model has 255 effects already";
            else if (full && (moved || effectCap() <= kEffectStatic))
                why = "the effect store is full";
            if (!why && full)
            {
                uint32_t block = g_effectBlock.load();
                if (!block)
                {
                    core::hook::CheckpointDefer defer(&runtime->eeScheduler());
                    const R5900Context saved = *ctx;
                    SET_GPR_U32(ctx, 4, 4u + kEffectBytes * static_cast<uint32_t>(effectCap()));
                    ps2GameFunction<kFnOperatorNew>(rdram, ctx, runtime);
                    block = GPR_U32(ctx, 2) & PS2_RAM_MASK;
                    *ctx = saved;
                    if (block && block + 4u + kEffectBytes * static_cast<uint32_t>(effectCap()) > PS2_RAM_SIZE)
                        block = 0;
                    g_effectBlock.store(block);
                }
                if (block)
                {
                    std::memcpy(rdram + block, rdram + kEffectStore2d, 4u + kEffectBytes * kEffectStatic);
                    g_effectMoved.store(true);
                    std::fprintf(stderr, "[sa-newids] 2dfx store: the game's %d places are full, moved to 0x%08x (%d places)\n", kEffectStatic, block, effectCap());
                }
                else
                    why = "no memory for a bigger effect store";
            }
            if (why)
            {
                if (g_effectRefused.fetch_add(1) < 8)
                    std::fprintf(stderr, "[sa-newids] 2dfx line of model %d left out: %s\n", id, why);
                gtasa::diag::health::refusal("newids", "2dfx line of model " + std::to_string(id) + ": " + why);
                ctx->pc = ra;
                return;
            }
            g_loadEffectLine(rdram, ctx, runtime);
        }

        // [sa] big COLFILE entries (docs/MODS_MAPS.md): the COLFILE loader (fileload.nm 0x8923a0) reads each entry body into the static
        // 32768-byte buffer 0x89BB80 (address baked into the overlay code: lui 0x8A / addiu -0x4480 at 0x892420 and 0x8924a4) and hands the
        // same address to the collision parsers (0x3C7B20 for COL2 / 0x3C7D70 for COL1; they copy into their own allocations). A bigger entry
        // overwrote the game heap behind it. When an entry body is larger than the buffer the read (0x233250, called from 0x89242C) goes to a
        // 1 MB block of the game heap (operator new 0x101700, once) and the parser called next gets that address. SA_MAPMODS_COL_BIG=0: off.
        constexpr uint32_t kColStaticSize = 32768u, kColBigSize = 1u << 20; // (kColStatic / kColLoaderReadRa: sa_addr.h)
        std::atomic<uint32_t> g_colBig{0};     // the 1 MB block (0: not made)
        std::atomic<bool> g_colBigInUse{false}; // the entry just read is in the block
        std::atomic<int> g_colBigCount{0}, g_colBigRefused{0};
        PS2_GUEST_CC void colFileReadHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (GPR_U32(ctx, 5) == kColStatic && GPR_U32(ctx, 31) == kColLoaderReadRa)
            {
                g_colBigInUse.store(false);
                const uint32_t n = GPR_U32(ctx, 6), ra = GPR_U32(ctx, 31), handle = GPR_U32(ctx, 4);
                if (n > kColStaticSize && n <= kColBigSize)
                {
                    uint32_t blk = g_colBig.load();
                    if (!blk)
                    {
                        const core::hook::CheckpointDefer defer(wholeCalls(runtime));
                        SET_GPR_U32(ctx, 4, kColBigSize);
                        ps2GameFunction<kFnOperatorNew>(rdram, ctx, runtime);
                        blk = GPR_U32(ctx, 2);
                        g_colBig.store(blk);
                        std::fprintf(stderr, "[sa-newids] COLFILE big-entry buffer: 1 MB at 0x%08x (static buffer 32 KB)\n", blk);
                    }
                    if (blk)
                    {
                        g_colBigCount.fetch_add(1);
                        g_colBigInUse.store(true);
                        SET_GPR_U32(ctx, 5, blk);
                    }
                    else
                        g_colBigRefused.fetch_add(1);
                    SET_GPR_U32(ctx, 4, handle);
                    SET_GPR_U32(ctx, 6, n);
                    SET_GPR_U32(ctx, 31, ra);
                }
            }
            ps2GameFunction<kFnFileRead>(rdram, ctx, runtime);
        }
        template <uint32_t Fn>
        PS2_GUEST_CC void colParseHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (g_colBigInUse.load() && GPR_U32(ctx, 4) == kColStatic)
            {
                SET_GPR_U32(ctx, 4, g_colBig.load());
                g_colBigInUse.store(false);
            }
            ps2GameFunction<Fn>(rdram, ctx, runtime);
        }

        int donorOf(uint32_t model) { return model < static_cast<uint32_t>(kModelSlots) ? g_donor[model] : 0; }

        // CModelInfo::GetModelInfo(name) through the disc's precomputed name table (0x28B910, called by 0x523490 when the table
        // file was loaded: a0 table, a1 name, a2 int *id or 0): a name the table does not have is "no model", so the archive
        // directory put a new vehicle's .dff into the extra-objects directory and carcols.dat / carmods.dat lines found no model.
        // The new vehicles are looked up here when the table misses (the linear search 0x28B6E0 would find them).
        std::unordered_map<std::string, int> g_carNames; // lower case name -> model id: new vehicles, objects and people (under g_mutex)
        std::atomic<bool> g_haveCars{false};
        PS2_GUEST_CC void modelInfoByTableHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t name = GPR_U32(ctx, 5) & 0x1FFFFFFFu, idOut = GPR_U32(ctx, 6) & 0x1FFFFFFFu;
            {
                // SA_NEWIDS_CUT_TEST=1 asks for a checkpoint in every look-up (the check: no archive entry may be without a place)
                static const bool cutTest = sa_env::is1("SA_NEWIDS_CUT_TEST");
                if (cutTest)
                    runtime->eeScheduler().postEvent(EeEvent{});
                const core::hook::CheckpointDefer defer(wholeCalls(runtime));
                ps2GameFunction<kFnModelInfoByTable>(rdram, ctx, runtime);
            }
            if (GPR_U32(ctx, 2) != 0u || !g_haveCars.load() || name + 24u > PS2_RAM_SIZE)
                return;
            std::string n;
            for (uint32_t i = 0; i < 24 && rdram[name + i]; ++i)
                n.push_back(static_cast<char>(std::tolower(rdram[name + i])));
            int id = -1;
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                if (const auto it = g_carNames.find(n); it != g_carNames.end())
                    id = it->second;
            }
            if (id < 0)
                return;
            const uint32_t mi = le32(rdram + kModelInfoPtrs + 4u * static_cast<uint32_t>(id));
            if (!mi)
                return;
            if (idOut && idOut + 4u <= PS2_RAM_SIZE)
                wr32(rdram + idOut, static_cast<uint32_t>(id));
            setReturnU32(ctx, mi);
        }

        // the vehicle's model id is the donor's for the length of the call
        template <uint32_t Fn, int VehReg>
        PS2_GUEST_CC void asDonorHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t veh = GPR_U32(ctx, VehReg) & 0x1FFFFFFFu;
            uint8_t *m = veh >= ::gtasa::addr::kGuestRamLow && veh + 0x24u <= PS2_RAM_SIZE ? rdram + veh + kEntityModel : nullptr;
            const uint16_t model = m ? static_cast<uint16_t>(m[0] | m[1] << 8) : 0;
            const int d = m && (model < 400u || model > 611u) ? donorOf(model) : 0;
            if (d)
                m[0] = static_cast<uint8_t>(d), m[1] = static_cast<uint8_t>(d >> 8);
            static core::hook::WholeSite site{"new vehicle as its donor", core::hook::WholeSite::Kind::Watch};
            core::hook::callWhole(site, &ps2GameFunction<Fn>, rdram, ctx, runtime);
            if (d && (m[0] | m[1] << 8) == d)
                m[0] = static_cast<uint8_t>(model), m[1] = static_cast<uint8_t>(model >> 8);
        }

        // [sa] CTheCarGenerators::CreateCarGenerator(id, x, y, z, angle, c1, c2, forceSpawn, alarm, doorLock, minDelay, maxDelay) 0x2967C0:
        // The array at kCarGenerators holds kCarGenCapacity CCarGenerator entries (0x20 B each, count at $gp+0xA5C). CCarGenerator::Setup (0x295C40) stores
        // model id as int16_t at +0x0 (no id-indexed table). 0x2967E4..0x2967F8 rejects ids >= 631 (slti $at, $a0, 0x277) with -1.
        // For 631 <= id < kModelSlots with a populated ms_modelInfoPtrs[id], run the prologue/setup and tail-call 0x2967C0 at 0x296818.
        constexpr uint32_t kCarGenerators = ::gtasa::wideids::kCarGenerators;
        constexpr int kCarGenCapacity = static_cast<int>(::gtasa::wideids::kCarGenCapacity);
        constexpr uint32_t kCarGenStride = ::gtasa::wideids::kCarGenStride;
        std::atomic<int> g_cargenWideAccepted{0};
        std::atomic<bool> g_testCargenActive{false};

        bool darkelWideOn()
        {
            static const bool on = [] {
                if (wideids::kDarkel == wideids::kOriginalDarkel)
                    return false;
                return sa_env::defaultOn("SA_DARKEL_WIDE");
            }();
            return on;
        }

        bool cargenWideOn()
        {
            static const bool on = sa_env::defaultOn("SA_CARGEN_WIDE");
            return on;
        }

        PS2_GUEST_CC void createCarGeneratorHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc != kFnCreateCarGenerator)
            {
                ps2GameFunction<kFnCreateCarGenerator>(rdram, ctx, runtime);
                return;
            }
            if (g_testCargenActive.exchange(false))
            {
                // [sa] control-channel test call: place near Grove Street (or player) with default generator flags
                ctx->f[12] = 2488.5f;
                ctx->f[13] = -1666.7f;
                ctx->f[14] = 13.3f;
                ctx->f[15] = 0.0f;
                SET_GPR_S32(ctx, 8, -1); // color1
                SET_GPR_S32(ctx, 9, -1); // color2
                SET_GPR_S32(ctx, 10, 1); // forceSpawn
                SET_GPR_S32(ctx, 11, 0); // alarm/doorLock
                const uint32_t sp = GPR_U32(ctx, 29);
                if ((sp & PS2_RAM_MASK) + 0x10u <= PS2_RAM_SIZE)
                {
                    wr32(rdram + (sp & PS2_RAM_MASK), 0u);
                    wr32(rdram + (sp & PS2_RAM_MASK) + 8u, 0xFFu); // non-zero iplFile so IPL-0 cleanup does not remove it
                }
            }
            const int32_t id = static_cast<int32_t>(GPR_U32(ctx, 4));
            if (!cargenWideOn() || id < 631 || id >= static_cast<int32_t>(kModelSlots) ||
                le32(rdram + kModelInfoPtrs + 4u * static_cast<uint32_t>(id)) == 0u)
            {
                ps2GameFunction<kFnCreateCarGenerator>(rdram, ctx, runtime);
                return;
            }
            // Mirror 0x2967C0..0x296814 prologue and enter at label_296818 (bypassing slti 0x277).
            SET_GPR_S32(ctx, 29, static_cast<int32_t>(ADD32(GPR_U32(ctx, 29), 0xFFFFFFC0u)));
            {
                constexpr uint32_t ps2AccessPc = kFnCreateCarGenerator;
                WRITE64(ADD32(GPR_U32(ctx, 29), 48), GPR_U64(ctx, 31));
                WRITE128(ADD32(GPR_U32(ctx, 29), 32) & ~0xFu, GPR_VEC(ctx, 16));
            }
            SET_GPR_U64(ctx, 25, GPR_U64(ctx, 5));
            SET_GPR_U64(ctx, 24, GPR_U64(ctx, 6));
            SET_GPR_U64(ctx, 15, GPR_U64(ctx, 7));
            SET_GPR_U64(ctx, 14, GPR_U64(ctx, 8));
            SET_GPR_U64(ctx, 13, GPR_U64(ctx, 9));
            SET_GPR_U64(ctx, 12, GPR_U64(ctx, 10));
            SET_GPR_S32(ctx, 3, static_cast<int32_t>(kCarGenerators));
            SET_GPR_U64(ctx, 16, 0);
            ctx->pc = kCarGenAfterIdCheck;
            g_cargenWideAccepted.fetch_add(1);
            ps2GameFunction<kFnCreateCarGenerator>(rdram, ctx, runtime);
        }

    }

    bool enabled()
    {
        static const bool on = sa_env::defaultOn("SA_NEWIDS");
        return on;
    }

    std::vector<uint8_t> buildImg(const std::vector<BuildItem> &items)
    {
        const uint32_t dirSectors = static_cast<uint32_t>((8 + 32 * items.size() + kSector - 1) / kSector);
        uint32_t next = dirSectors;
        std::vector<uint32_t> offs;
        for (const BuildItem &it : items)
        {
            offs.push_back(next);
            next += static_cast<uint32_t>((it.bytes->size() + kSector - 1) / kSector);
        }
        std::vector<uint8_t> out(static_cast<size_t>(next) * kSector, 0);
        std::memcpy(out.data(), "VER2", 4);
        wr32(&out[4], static_cast<uint32_t>(items.size()));
        for (size_t i = 0; i < items.size(); ++i)
        {
            uint8_t *r = &out[8 + 32 * i];
            const uint32_t sectors = static_cast<uint32_t>((items[i].bytes->size() + kSector - 1) / kSector);
            wr32(r, offs[i]);
            r[4] = static_cast<uint8_t>(sectors);
            r[5] = static_cast<uint8_t>(sectors >> 8);
            std::memcpy(r + 8, items[i].name.data(), std::min<size_t>(items[i].name.size(), 23));
            std::memcpy(&out[static_cast<size_t>(offs[i]) * kSector], items[i].bytes->data(), items[i].bytes->size());
        }
        return out;
    }

    StoreUse vehicleStoreUse() { return {g_vehStore.used.load(), carsOn() && enabled() ? vehExtraMax() : 0, g_vehStore.refused.load()}; }
    StoreUse objectStoreUse() { return {g_atomStore.used.load(), mapmods::objectsEnabled() && enabled() ? atomExtraMax() : 0, g_atomStore.refused.load()}; }
    StoreUse smallStoreUse(SmallStore which) // the damageable and the timed object store (same switches, another block)
    {
        if (which == SmallStore::Clump)
            return {g_clumpStore.used.load(), enabled() ? clumpExtraMax() : 0, g_clumpStore.refused.load()};
        if (which == SmallStore::Weapon)
            return {g_weapStore.used.load(), weaponExtra(), g_weapStore.refused.load()};
        const bool timed = which == SmallStore::Timed;
        const StoreBlock &b = timed ? g_timedStore : g_damStore;
        return {b.used.load(), mapmods::objectsEnabled() && enabled() ? (timed ? kTimedExtra : kDamExtra) : 0, b.refused.load()};
    }
    std::vector<std::string> storeLimitNotes()
    {
        std::vector<std::string> out;
        struct Row { const char *what; StoreUse u; int disc; };
        const Row rows[] = {{"objects", objectStoreUse(), kAtomStoreSize}, {"damageable objects", smallStoreUse(SmallStore::Damageable), kDamStoreSize},
                            {"timed objects", smallStoreUse(SmallStore::Timed), kTimedStoreSize}, {"animated objects", smallStoreUse(SmallStore::Clump), kClumpStoreSize}, {"weapons", smallStoreUse(SmallStore::Weapon), kWeapStoreSize},
                            {"peds", pedStoreUse(), kPedStoreSize},
                            {"vehicles", vehicleStoreUse(), kVehStoreSize}};
        for (const Row &r : rows)
            if (r.u.refused > 0)
                out.push_back("limit: " + std::to_string(r.u.refused) + " " + r.what + " skipped, no room in the game's model store (" + std::to_string(r.disc) +
                              " on the disc + " + std::to_string(r.u.cap) + " added by this build); the game goes on without them");
        if (const EffectStoreUse e = effectStoreUse(); e.refused > 0)
            out.push_back("limit: " + std::to_string(e.refused) + " 2dfx effects (lights, smoke at a model) skipped, of a model the game does not have or past the " +
                          std::to_string(e.cap) + " places; the game goes on without them");
        return out;
    }
    int weaponExtra()
    {
        static const int cap = enabled() && sa_env::defaultOn("SA_NEWIDS_WEAPONS") ? sa_env::intClamped("SA_NEWIDS_WEAP_MAX", kMaxNewWeapons, 0, 1024) : 0;
        return cap;
    }
    uint32_t effectStore() { return g_effectMoved.load(std::memory_order_relaxed) ? g_effectBlock.load(std::memory_order_relaxed) : kEffectStore2d; }
    EffectStoreUse effectStoreUse()
    {
        return {g_ram ? static_cast<int>(le32(g_ram + effectStore())) : 0, enabled() ? effectCap() : kEffectStatic, g_effectRefused.load(), g_effectMoved.load()};
    }
    void hookEffectLoader(PS2Runtime &runtime, const char *overlay)
    {
        if (g_loadEffectLine || !enabled() || std::strcmp(overlay, "fileload.nm") != 0)
            return;
        g_loadEffectLine = runtime.lookupFunction(kFnLoadEffectLine);
        if (g_loadEffectLine && !ps2_overlay::wrap(g_loadEffectLine, &loadEffectLineHook))
            std::fprintf(stderr, "[sa-newids] cannot hook 0x%x of FILELOAD.NM\n", kFnLoadEffectLine);
    }
    StoreUse pedStoreUse() { return {g_pedStore.used.load(), pedsOn() && enabled() ? pedExtraMax() : 0, g_pedStore.refused.load()}; }

    namespace
    {
        // " store=<the game's count>/<static size> extra=<used>/<cap> refused=<n>": a model store in the newids replies
        std::string storeText(const StoreBlock &st, const StoreUse &u)
        {
            return " store=" + std::to_string(g_ram ? le32(g_ram + st.countAddr) : 0u) + "/" + std::to_string(st.staticCap) +
                   " extra=" + std::to_string(u.used) + "/" + std::to_string(u.cap) + " refused=" + std::to_string(u.refused);
        }

        // the model info pointer in a new model's slot (0: no slot, or no guest RAM yet)
        uint32_t modelInfoOf(const NewModel &m)
        {
            return g_ram && m.ideId >= 0 ? le32(g_ram + kModelInfoPtrs + 4u * static_cast<uint32_t>(m.ideId)) : 0u;
        }
    }

    int vehicleDonor(int modelId) { return modelId >= 0 && modelId < kModelSlots && g_donor[modelId] ? g_donor[modelId] : -1; }

    void publish(std::vector<NewModel> models, std::vector<std::string> notes)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        for (const NewModel &m : g_models) // [sa] new vehicles: the donor table
            if (m.ideId >= 0 && m.ideId < kModelSlots)
                g_donor[m.ideId] = 0;
        g_carNames.clear();
        for (const NewModel &m : models)
            if (m.kind == "vehicle" && m.ideId >= 0 && m.ideId < kModelSlots && m.donorId >= 400 && m.donorId <= 611)
            {
                g_donor[m.ideId] = static_cast<int16_t>(m.donorId);
                g_carNames[m.name] = m.ideId;
            }
            else if ((m.kind == "object" || m.kind == "ped" || m.kind == "weapon") && m.ideId >= 0 && m.ideId < kModelSlots)
                g_carNames[m.name] = m.ideId; // [sa] new objects, people and weapons: the same name fallback
        std::memset(g_objCol, 0, sizeof(g_objCol));
        for (const NewModel &m : models)
            if (m.kind == "object" && m.hasCol && m.ideId >= 0 && m.ideId < kModelSlots)
                g_objCol[m.ideId] = true;
        g_haveCars.store(!g_carNames.empty());
        g_models = std::move(models);
        g_notes = std::move(notes);
    }

    std::vector<NewModel> models()
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        return g_models;
    }

    bool animBlocksEnabled()
    {
        static const bool on = enabled() && sa_env::defaultOn("SA_NEWANIMS");
        return on;
    }
    void setAnimBlocks(const std::map<std::string, uint32_t> &blocks) { g_animBlocks = blocks; }

    std::string virtualPedName(int id)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        for (const NewModel &m : g_models)
            if (m.virtualId == id)
                return m.name;
        return {};
    }

    std::string idePedName(int id)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        for (const NewModel &m : g_models)
            if (m.kind == "ped" && m.ideId == id && id >= 0)
                return m.name;
        return {};
    }

    void install(PS2Runtime &runtime)
    {
        gtasa::diag::health::add("newids", "new model ids / archive entries for mods (SA_NEWIDS=0: off)", enabled());
        g_ram = runtime.memory().getRDRAM();
        if (enabled())
        {
            runtime.replaceFunction(kFnDirectoryCtor, &directoryCtorHook);
            runtime.replaceFunction(kFnInitImageList, &initImageListHook);
            runtime.replaceFunction(kFnAddImageToList, &addImageHook);
            if (animBlocksEnabled())
            {
                runtime.replaceFunction(kFnRegisterAnimBlock, &registerAnimBlockHook);
                runtime.replaceFunction(kFnLoadAnimFile, &loadAnimFileHook);
            }
            if (mapmods::objectsEnabled()) // [sa] new objects
            {
                runtime.replaceFunction(kFnAddAtomicModel, &addAtomicModelHook);
                runtime.replaceFunction(kFnAddDamageModel, &addDamageModelHook); // [sa] more than 70 damageable / 169 timed objects
                runtime.replaceFunction(kFnAddTimedModel, &addTimedModelHook);
                runtime.replaceFunction(kFnAddClumpModel, &addClumpModelHook); // [sa] more than 92 animated objects
                if (sa_env::defaultOn("SA_MAPMODS_COL_BIG")) // [sa] big COLFILE entries
                {
                    runtime.replaceFunction(kFnFileRead, &colFileReadHook);
                    runtime.replaceFunction(kFnColParse2, &colParseHook<kFnColParse2>);
                    runtime.replaceFunction(kFnColParse1, &colParseHook<kFnColParse1>);
                }
                if (!carsOn())
                    runtime.replaceFunction(kFnModelInfoByTable, &modelInfoByTableHook);
            }
            if (carsOn())
            {
                runtime.replaceFunction(kFnAddVehicleModel, &addVehicleModelHook);
                runtime.replaceFunction(kFnModelInfoByTable, &modelInfoByTableHook);
                runtime.replaceFunction(kFnVehAudioUpdate, &asDonorHook<kFnVehAudioUpdate, 5>);
                if (!darkelWideOn())
                    runtime.replaceFunction(kFnDarkelCarBlownUp, &asDonorHook<kFnDarkelCarBlownUp, 4>);
                runtime.replaceFunction(kFnCreateCarGenerator, &createCarGeneratorHook);
            }
            runtime.replaceFunction(kFnGetEffectStore, &getEffectStoreHook); // [sa] more than 100 `2dfx` effects
            runtime.replaceFunction(kFnAddWeaponModel, &addWeaponModelHook); // [sa] more than 51 weapon models (with 0 more: refused, not written past the store)
            if (pedsOn())
            {
                runtime.replaceFunction(kFnAddPedModel, &addPedModelHook);
                if (!carsOn() && !mapmods::objectsEnabled())
                    runtime.replaceFunction(kFnModelInfoByTable, &modelInfoByTableHook);
            }
            runtime.replaceFunction(kFnVehModelInfoCtor, &vehModelInfoCtorHook);
            if (wideids::kModelInfoPtrs != wideids::kOriginalModelInfoPtrs && sa_env::defaultOn("SA_HANDMODEL_GUARD"))
                runtime.replaceFunction(kFnHandSignalControl, &handSignalControlHook);
            if constexpr (wideids::kLoadedVehCapacity > 8u)
            {
                initLoadedVehTail(g_ram);
                if (wideids::kLoadedVeh != wideids::kOriginalLoadedVeh && sa_env::defaultOn("SA_PEDLIST_GUARD"))
                    runtime.replaceFunction(kFnPedListSwap, &pedListSwapHook);
                if (!loadedVehWideOn())
                {
                    runtime.replaceFunction(kFnLoadedVehAdd1, &loadedVehClampHook<kFnLoadedVehAdd1>);
                    runtime.replaceFunction(kFnLoadedVehAdd2, &loadedVehClampHook<kFnLoadedVehAdd2>);
                }
            }
        }
        owncars::install(runtime, enabled() && carsOn()); // [sa] own handling and sound rows; the save guard also without mods
        // newids [dir|notes] -> ok <n> models ;; name archive kind ... ;; ...
        ps2control::addCommand("newids", [](const std::string &args, ps2control::Reply reply) {
            std::string out = "ok";
            uint32_t count = 0, capacity = 0;
            if (g_ram)
            {
                const uint32_t dir = le32(g_ram + kExtraDirPtr) & PS2_RAM_MASK;
                if (dir && dir + 12 <= PS2_RAM_SIZE)
                {
                    capacity = le32(g_ram + dir + 4);
                    count = le32(g_ram + dir + 8);
                }
            }
            out += " extra_dir=" + std::to_string(count) + "/" + std::to_string(capacity) + (enabled() ? "" : " (SA_NEWIDS=0)");
            if (args == "dir")
                return reply(out);
            if (args == "stores") // [sa] the small model stores and the 2dfx store: what the game's own hold and what the enlarged ones took
            {
                const std::pair<const StoreBlock *, SmallStore> rows[] = {{&g_damStore, SmallStore::Damageable}, {&g_timedStore, SmallStore::Timed},
                                                                          {&g_clumpStore, SmallStore::Clump}, {&g_weapStore, SmallStore::Weapon}};
                for (const auto &[st, which] : rows)
                    out += std::string(" ;; ") + st->label + storeText(*st, smallStoreUse(which));
                const EffectStoreUse e = effectStoreUse();
                char b[160];
                std::snprintf(b, sizeof b, " ;; 2dfx used=%d/%d at 0x%08x moved=%d refused=%d", e.used, e.moved ? e.cap : kEffectStatic, effectStore(), e.moved ? 1 : 0, e.refused);
                return reply(out + b);
            }
            if (args == "weapons" && g_ram) // [sa] every new weapon's model slot: info, its dictionary slot, the weapon type weapon.dat gave it
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                for (const NewModel &m : g_models)
                    if (m.kind == "weapon")
                    {
                        const uint32_t mi = modelInfoOf(m) & PS2_RAM_MASK;
                        char b[200];
                        std::snprintf(b, sizeof b, " ;; %s id %d (mod id %d) donor %s modelinfo 0x%08x txd %d type %d", m.name.c_str(), m.ideId, m.pcId, m.donor.c_str(), mi,
                                      mi ? static_cast<int16_t>(le16(g_ram + mi + 0x0Au)) : -1, mi ? static_cast<int>(le32(g_ram + mi + 0x24u)) : -1);
                        out += b;
                    }
                out += newweapons::typesText();
                return reply(out);
            }
            if (args == "objects") // [sa] new objects: the enlarged store and every new object's model slot
            {
                out += storeText(g_atomStore, objectStoreUse());
                std::lock_guard<std::mutex> lock(g_mutex);
                for (const NewModel &m : g_models)
                    if (m.kind == "object")
                    {
                        const uint32_t mi = modelInfoOf(m);
                        char b[200];
                        std::snprintf(b, sizeof(b), " ;; %s id %d (mod id %d) donor %s modelinfo 0x%08x", m.name.c_str(), m.ideId, m.pcId, m.donor.c_str(), mi);
                        out += b;
                    }
                return reply(out);
            }
            if (args == "cargen" && g_ram) // [sa] car generators: count/400, wide accepted, active slots >= 631
            {
                const uint32_t count = le32(g_ram + kCarGenCountAddr);
                out += " cargen=" + std::to_string(count) + "/" + std::to_string(kCarGenCapacity) +
                       " wide=" + std::to_string(g_cargenWideAccepted.load()) + (cargenWideOn() ? "" : " (SA_CARGEN_WIDE=0)");
                for (int i = 0; i < kCarGenCapacity; ++i)
                {
                    const uint8_t *g = g_ram + kCarGenerators + kCarGenStride * static_cast<uint32_t>(i);
                    if (!g[0x1Du])
                        continue;
                    const int16_t model = static_cast<int16_t>(uint16_t(g[0]) | uint16_t(g[1]) << 8);
                    if (model >= 631)
                    {
                        char b[96];
                        std::snprintf(b, sizeof(b), " ;; slot %d model %d used %u", i, static_cast<int>(model), g[0x1Du]);
                        out += b;
                    }
                }
                return reply(out);
            }
            if (args == "objdat" && g_ram) // [sa] object.dat physics table: used/capacity, base, old_nonzero, and entries >= 160
            {
                auto rdF32 = [](const uint8_t *p) {
                    float f = 0.0f;
                    std::memcpy(&f, p, 4);
                    return f;
                };
                uint32_t used = 0, oldNonzero = 0;
                std::string tail;
                uint32_t tailCount = 0;
                for (uint32_t i = 0; i < kObjectDatCapacity; ++i)
                {
                    const uint8_t *e = g_ram + kObjectDat + kObjectDatStride * i;
                    bool nz = false;
                    for (uint32_t j = 0; j < kObjectDatStride; ++j)
                        if (e[j] != 0)
                        {
                            nz = true;
                            break;
                        }
                    if (!nz)
                        continue;
                    ++used;
                    if (i >= 160u && tailCount < 10u)
                    {
                        char b[128];
                        std::snprintf(b, sizeof(b), " ;; idx %u mass %.2f turn %.2f uproot %.2f dmgfx %u", i, rdF32(e), rdF32(e + 4), rdF32(e + 0x14), e[0x1C]);
                        tail += b;
                        ++tailCount;
                    }
                }
                if (kObjectDat != kOriginalObjectDat)
                    for (uint32_t i = 0; i < 160u * kObjectDatStride; ++i)
                        oldNonzero += g_ram[kOriginalObjectDat + i] != 0u ? 1u : 0u;
                char hdr[128];
                std::snprintf(hdr, sizeof(hdr), " objdat=%u/%u base=0x%08x old_nonzero=%u", used, kObjectDatCapacity, kObjectDat, oldNonzero);
                out += hdr;
                out += tail;
                return reply(out);
            }
            if (args == "carcols" && g_ram) // [sa] carcols.dat colour table: used/capacity, byte_limit, base, old_nonzero, and entries >= 128
            {
                uint32_t used = 0, oldNonzero = 0;
                std::string tail;
                uint32_t tailCount = 0;
                for (uint32_t i = 0; i < wideids::kCarColsCapacity; ++i)
                {
                    const uint8_t *e = g_ram + wideids::kCarCols + wideids::kCarColsStride * i;
                    if ((e[0] | e[1] | e[2] | e[3]) == 0u)
                        continue;
                    ++used;
                    if (i >= 128u && tailCount < 10u)
                    {
                        char b[96];
                        std::snprintf(b, sizeof(b), " ;; idx %u rgba(%u,%u,%u,%u)", i, e[0], e[1], e[2], e[3]);
                        tail += b;
                        ++tailCount;
                    }
                }
                if (wideids::kCarCols != wideids::kOriginalCarCols)
                    for (uint32_t i = 0; i < 128u * wideids::kCarColsStride; ++i)
                        oldNonzero += g_ram[wideids::kOriginalCarCols + i] != 0u ? 1u : 0u;
                char hdr[160];
                std::snprintf(hdr, sizeof(hdr), " carcols=%u/%u byte_limit=%u base=0x%08x old_nonzero=%u",
                              used, wideids::kCarColsCapacity, wideids::kCarColsByteLimit, wideids::kCarCols, oldNonzero);
                out += hdr;
                out += tail;
                return reply(out);
            }
            if (args == "darkel" && g_ram) // [sa] CDarkel::RegisteredKills: nonzero/capacity, base, wide, old_nonzero, and entries >= 800
            {
                uint32_t nonzero = 0, oldNonzero = 0;
                std::string tail;
                uint32_t tailCount = 0;
                for (uint32_t i = 0; i < wideids::kDarkelCapacity; ++i)
                {
                    const uint32_t addr = wideids::kDarkel + wideids::kDarkelStride * i;
                    const int16_t p0 = static_cast<int16_t>(g_ram[addr] | (g_ram[addr + 1] << 8));
                    const int16_t p1 = static_cast<int16_t>(g_ram[addr + 2] | (g_ram[addr + 3] << 8));
                    if (p0 == 0 && p1 == 0)
                        continue;
                    ++nonzero;
                    if (i >= 800u && tailCount < 10u)
                    {
                        char b[96];
                        std::snprintf(b, sizeof(b), " ;; model %u p0=%d p1=%d", i, static_cast<int>(p0), static_cast<int>(p1));
                        tail += b;
                        ++tailCount;
                    }
                }
                if (wideids::kDarkel != wideids::kOriginalDarkel)
                    for (uint32_t i = 0; i < 800u * wideids::kDarkelStride; ++i)
                        oldNonzero += g_ram[wideids::kOriginalDarkel + i] != 0u ? 1u : 0u;
                char hdr[160];
                std::snprintf(hdr, sizeof(hdr), " darkel=%u/%u base=0x%08x wide=%d old_nonzero=%u",
                              nonzero, wideids::kDarkelCapacity, wideids::kDarkel, darkelWideOn() ? 1 : 0, oldNonzero);
                out += hdr;
                out += tail;
                return reply(out);
            }
            if (args == "lists" || args == "renderlists") // [sa] CRenderer visible/LOD/invisible + scratchlod render lists
            {
                const auto s = drawdist::renderListStats();
                char buf[384];
                std::snprintf(buf, sizeof(buf),
                              "ok wide=%d vis=%d/%d/%d@0x%08x lod=%d/%d/%d@0x%08x invis=%d/%d/%d@0x%08x scratch=%d/%d/%d@0x%08x dropped=%u/%u",
                              s.wide ? 1 : 0,
                              s.vis, s.visMax, s.visCap, wideids::kVisList,
                              s.lod, s.lodMax, s.lodCap, wideids::kLodList,
                              s.invis, s.invisMax, s.invisCap, wideids::kInvList,
                              s.scratch, s.scratchMax, s.scratchCap, wideids::kScratchLod,
                              s.droppedEntities, s.droppedLods);
                return reply(buf);
            }
            if (args == "loadedveh" && g_ram) // [sa] CStreaming::ms_pedsLoaded (pedestrian models): used/capacity, count var, base, wide
            {
                uint32_t used = 0;
                std::string slots;
                for (uint32_t i = 0; i < wideids::kLoadedVehCapacity; ++i)
                {
                    const int32_t m = static_cast<int32_t>(le32(g_ram + wideids::kLoadedVeh + wideids::kLoadedVehStride * i));
                    if (m >= 0)
                    {
                        ++used;
                        if (used <= 16u)
                            slots += (slots.empty() ? "" : ",") + std::to_string(m);
                    }
                }
                const uint32_t cnt = le32(g_ram + wideids::kLoadedVehCountAddr);
                char hdr[256];
                std::snprintf(hdr, sizeof(hdr), " loadedveh=%u/%u count_var=%u base=0x%08x wide=%d",
                              used, wideids::kLoadedVehCapacity, cnt, wideids::kLoadedVeh, loadedVehWideOn() ? 1 : 0);
                out += hdr;
                if (!slots.empty())
                    out += " models=[" + slots + (used > 16u ? ",..." : "") + "]";
                return reply(out);
            }
            if (args.rfind("cargrp dump", 0) == 0 && g_ram) // [sa] newids cargrp dump [FILE]: every car / ped group, count + members, flagged oddities
            {
                std::string file = args.size() > 12 ? args.substr(12) : "";
                std::string txt;
                uint32_t bad = 0;
                auto dump = [&](char kind, uint32_t cap, uint32_t maxMem, uint32_t base, uint32_t stride, uint32_t cntBase) {
                    for (uint32_t g = 0; g < cap; ++g)
                    {
                        const uint16_t cnt = le16(g_ram + cntBase + g * 2u);
                        std::string line = std::string(1, kind) + std::to_string(g) + " n=" + std::to_string(cnt) + ":";
                        uint32_t padBad = 0;
                        for (uint32_t i = 0; i < maxMem; ++i)
                        {
                            const uint16_t m = le16(g_ram + base + g * stride + i * 2u);
                            if (i < cnt)
                            {
                                line += " " + std::to_string(m);
                                if (m >= 20980u || m == 0xFFFFu)
                                    line += "!", ++bad;
                            }
                            else if (m != 2000u)
                                ++padBad;
                        }
                        if (cnt > maxMem)
                            line += " COUNT>MAX", ++bad;
                        if (padBad)
                            line += " padbad=" + std::to_string(padBad), ++bad;
                        txt += line + "\n";
                    }
                };
                dump('C', wideids::kCarGrpCapacity, wideids::kCarGrpMaxPerGroup, wideids::kCarGrp, wideids::kCarGrpStride, wideids::kCarGrpCnt);
                dump('P', wideids::kPedGrpCapacity, wideids::kPedGrpMembers, wideids::kPedGrp, wideids::kPedGrpStride, wideids::kPedGrpCnt);
                if (!file.empty())
                    if (FILE *f = std::fopen(file.c_str(), "w"))
                    {
                        std::fputs(txt.c_str(), f);
                        std::fclose(f);
                    }
                return reply(out + " flagged=" + std::to_string(bad) + " bytes=" + std::to_string(txt.size()));
            }
            if (args == "cargrp" && g_ram) // [sa] CPopulation::m_CarGroups / m_PedGroups: groups, members/group, bases
            {
                uint32_t carUsed = 0, carMaxMembers = 0;
                std::string counts;
                for (uint32_t g = 0; g < wideids::kCarGrpCapacity; ++g)
                {
                    const uint16_t cnt = le16(g_ram + wideids::kCarGrpCnt + g * wideids::kCarGrpCntStride);
                    if (cnt > 0u)
                    {
                        ++carUsed;
                        if (cnt > carMaxMembers)
                            carMaxMembers = cnt;
                    }
                    if (g < 34u || cnt > 0u)
                        counts += (counts.empty() ? "" : ",") + std::to_string(cnt);
                }
                uint32_t pedUsed = 0;
                for (uint32_t g = 0; g < wideids::kPedGrpCapacity; ++g)
                    if (le16(g_ram + wideids::kPedGrpCnt + g * wideids::kPedGrpCntStride) > 0u)
                        ++pedUsed;
                char hdr[256];
                std::snprintf(hdr, sizeof(hdr),
                              " cargrp=%u/%ux%u(max_seen=%u) base=0x%08x cnt=0x%08x pedgrp=%u/%ux%u base=0x%08x cnt=0x%08x wide=%d",
                              carUsed, wideids::kCarGrpCapacity, wideids::kCarGrpMaxPerGroup, carMaxMembers,
                              wideids::kCarGrp, wideids::kCarGrpCnt,
                              pedUsed, wideids::kPedGrpCapacity, wideids::kPedGrpMembers,
                              wideids::kPedGrp, wideids::kPedGrpCnt, carGrpWideOn() ? 1 : 0);
                out += hdr;
                if (!counts.empty())
                    out += " counts=[" + counts + "]";
                return reply(out);
            }
            if (args == "carmods" && g_ram) // [sa] E5 carmods: per-model upgrade counts, overflow models, and stock FNV-1a hash
            {
                uint32_t withUpgrades = 0, totalSlots = 0, maxSlots = 0, overflowModels = 0;
                uint64_t stockHash = 14695981039346656037ull;
                auto hashByte = [&](uint8_t b) {
                    stockHash ^= b;
                    stockHash *= 1099511628211ull;
                };
                for (uint32_t id = 400u; id <= 611u; ++id)
                {
                    const uint32_t mi = le32(g_ram + wideids::kModelInfoPtrs + 4u * id) & PS2_RAM_MASK;
                    if (mi < ::gtasa::addr::kGuestRamLow || mi + 0xB8u > PS2_RAM_SIZE)
                        continue;
                    uint32_t cnt = 0;
                    for (uint32_t s = 0; s < wideids::kCarmodsSlots; ++s)
                    {
                        const int16_t u = saCarmodsReadUpgrade(g_ram, mi, s);
                        if (u < 0)
                            break;
                        ++cnt;
                        hashByte(static_cast<uint8_t>(u & 0xFF));
                        hashByte(static_cast<uint8_t>((u >> 8) & 0xFF));
                    }
                    hashByte(0xFFu);
                    if (cnt > 0u)
                        ++withUpgrades;
                    totalSlots += cnt;
                    if (cnt > maxSlots)
                        maxSlots = cnt;
                    if (cnt > wideids::kCarmodsInlineSlots)
                        ++overflowModels;
                }
                size_t extraMapSize = 0;
                {
                    std::lock_guard<std::mutex> lock(g_carmodsMutex);
                    extraMapSize = g_carmodsExtra.size();
                }
                char hdr[256];
                std::snprintf(hdr, sizeof(hdr),
                              " carmods_models=%u total_slots=%u max_slots=%u overflow_models=%u extra_entries=%zu stock_hash=0x%016llx wide=%d",
                              withUpgrades, totalSlots, maxSlots, overflowModels, extraMapSize,
                              static_cast<unsigned long long>(stockHash), carmodsWideOn() ? 1 : 0);
                return reply(out + hdr);
            }
            if (args.rfind("carmods list ", 0) == 0 && g_ram) // [sa] E5: `newids carmods list <modelId>` = the model's upgrade ids slot by slot (to the first -1)
            {
                const uint32_t id = static_cast<uint32_t>(std::strtoul(args.c_str() + 13, nullptr, 10));
                if (id < 400u || id >= wideids::kModelSlots)
                    return reply("error model id");
                const uint32_t mi = le32(g_ram + wideids::kModelInfoPtrs + 4u * id) & PS2_RAM_MASK;
                if (mi < ::gtasa::addr::kGuestRamLow || mi + 0xB8u > PS2_RAM_SIZE)
                    return reply("error no model info");
                std::string list;
                uint32_t n = 0;
                for (uint32_t s = 0; s < wideids::kCarmodsSlots; ++s, ++n)
                {
                    const int16_t u = saCarmodsReadUpgrade(g_ram, mi, s);
                    if (u < 0)
                        break;
                    list += (s ? "," : "") + std::to_string(u);
                }
                return reply(out + " model=" + std::to_string(id) + " n=" + std::to_string(n) + " ids=" + list);
            }
            if (args == "carmods_test" && g_ram) // [sa] E5 carmods: part in slot 20 (> 17) of Sultan is found by 0x4F27D0 (the vehicle-fits-part loop), +0xAA untouched
            {
                if (!trainer::guestAvailable())
                    return reply("error trainer not available");
                const uint32_t mi = le32(g_ram + wideids::kModelInfoPtrs + 4u * 560u) & PS2_RAM_MASK;
                if (mi < ::gtasa::addr::kGuestRamLow || mi + 0xB8u > PS2_RAM_SIZE)
                    return reply("error sultan modelinfo missing");
                const bool queued = trainer::postGuest([mi, reply](uint32_t scratch, uint32_t v0, int stage) -> trainer::GuestStep {
                    static uint8_t s_saved[0x2Cu]; // +0x86..+0xB1 (upgrades[18] + remapTxds[4])
                    static std::vector<int16_t> s_savedExtra;
                    static bool s_hadExtra = false;
                    static uint8_t s_savedStub[0x40u];
                    static int16_t s_part = -1;
                    static uint32_t s_found = 0;
                    const uint32_t veh = scratch & PS2_RAM_MASK;
                    auto setExtraCount = [] { g_carmodsExtraModels.store(static_cast<uint32_t>(g_carmodsExtra.size()), std::memory_order_relaxed); };
                    auto restore = [&] {
                        std::memcpy(g_ram + veh, s_savedStub, sizeof(s_savedStub));
                        std::memcpy(g_ram + mi + kMiUpgradesOff, s_saved, sizeof(s_saved));
                        std::lock_guard<std::mutex> lock(g_carmodsMutex);
                        if (s_hadExtra)
                            g_carmodsExtra[mi] = std::move(s_savedExtra);
                        else
                            g_carmodsExtra.erase(mi);
                        setExtraCount();
                    };
                    if (stage == 0)
                    {
                        std::memcpy(s_saved, g_ram + mi + kMiUpgradesOff, sizeof(s_saved));
                        {
                            std::lock_guard<std::mutex> lock(g_carmodsMutex);
                            const auto it = g_carmodsExtra.find(mi);
                            s_hadExtra = it != g_carmodsExtra.end();
                            s_savedExtra = s_hadExtra ? it->second : std::vector<int16_t>();
                        }
                        s_part = saCarmodsReadUpgrade(g_ram, mi, 0u);
                        if (s_part < 1000)
                        {
                            reply("error sultan has no part in slot 0");
                            return {};
                        }
                        std::memcpy(s_savedStub, g_ram + veh, sizeof(s_savedStub));
                        std::memset(g_ram + veh, 0, sizeof(s_savedStub));
                        g_ram[veh + 0x22u] = static_cast<uint8_t>(560 & 0xFF);
                        g_ram[veh + 0x23u] = static_cast<uint8_t>(560 >> 8);
                        for (uint32_t s = 0; s < wideids::kCarmodsSlots; ++s)
                            saCarmodsWriteUpgrade(g_ram, mi, s, -1);
                        saCarmodsWriteUpgrade(g_ram, mi, 20u, s_part);
                        return {false, "", kFnModGarageAcceptUpgrade, {static_cast<uint32_t>(s_part), veh, 0u, 0u}};
                    }
                    if (stage == 1)
                    {
                        s_found = v0;
                        saCarmodsWriteUpgrade(g_ram, mi, 20u, -1);
                        return {false, "", kFnModGarageAcceptUpgrade, {static_cast<uint32_t>(s_part), veh, 0u, 0u}};
                    }
                    const bool remapUntouched = std::memcmp(s_saved + 0x24u, g_ram + mi + 0xAAu, 8u) == 0;
                    restore();
                    char buf[200];
                    std::snprintf(buf, sizeof(buf), "ok part=%d slot20_found=%u slot20_cleared_found=%u remap_untouched=%d wide=%d",
                                  static_cast<int>(s_part), s_found, v0, remapUntouched ? 1 : 0, carmodsWideOn() ? 1 : 0);
                    reply(buf);
                    return {};
                });
                if (!queued)
                    return reply("error queue full");
                return;
            }
            if (args == "loadedveh_test" && g_ram) // [sa] test on the game thread: 0x2CE690(2) loads the people of a house, 0x2CF050(10) picks one of them
            {
                const bool queued = trainer::postGuest([reply](uint32_t, uint32_t v0, int stage) -> trainer::GuestStep {
                    if (stage == 0)
                        return {false, "", kFnLoadedVehAdd2, {2u, 0u, 0u, 0u}};
                    if (stage == 1)
                        return {false, "", kFnLoadedVehTest2, {10u, 0u, 0u, 0u}};
                    const int32_t picked = static_cast<int32_t>(v0);
                    uint32_t used = 0;
                    for (uint32_t i = 0; i < wideids::kLoadedVehCapacity; ++i)
                        if (static_cast<int32_t>(le32(g_ram + wideids::kLoadedVeh + wideids::kLoadedVehStride * i)) >= 0)
                            ++used;
                    const uint32_t cnt = le32(g_ram + wideids::kLoadedVehCountAddr);
                    reply("ok used=" + std::to_string(used) + "/" + std::to_string(wideids::kLoadedVehCapacity) +
                          " count_var=" + std::to_string(cnt) + " picked_from_10=" + std::to_string(picked) +
                          " wide=" + std::to_string(loadedVehWideOn() ? 1 : 0));
                    return {};
                });
                if (!queued)
                    return reply("error queue full");
                return;
            }
            if (args.rfind("cargen_add ", 0) == 0) // [sa] test CreateCarGenerator(0x2967C0) on game thread
            {
                const int id = std::atoi(args.c_str() + 11);
                if (!trainer::guestAvailable())
                    return reply("error trainer not available");
                const bool queued = trainer::postGuest([id, reply](uint32_t, uint32_t v0, int stage) -> trainer::GuestStep {
                    if (stage == 0)
                    {
                        g_testCargenActive.store(true);
                        return {false, "", kFnCreateCarGenerator, {static_cast<uint32_t>(id), 0u, 0u, 0u}};
                    }
                    reply("ok slot=" + std::to_string(static_cast<int32_t>(v0)) + " id=" + std::to_string(id));
                    return {};
                });
                if (!queued)
                    return reply("error queue full");
                return;
            }
            if (args.rfind("darkel_test ", 0) == 0 && g_ram) // [sa] test QueryModelsKilledByPlayer(0x2D2410) + ResetModelsKilledByPlayer(0x2D23B0) at wide id
            {
                const int id = std::atoi(args.c_str() + 12);
                if (id < 0 || static_cast<uint32_t>(id) >= wideids::kDarkelCapacity)
                    return reply("error id out of range");
                if (!trainer::guestAvailable())
                    return reply("error trainer not available");
                const uint32_t addr = wideids::kDarkel + wideids::kDarkelStride * static_cast<uint32_t>(id);
                const bool queued = trainer::postGuest([id, addr, reply](uint32_t, uint32_t v0, int stage) -> trainer::GuestStep {
                    static int32_t s_before = 0, s_afterSet = 0;
                    if (stage == 0)
                        return {false, "", kFnDarkelQuery, {static_cast<uint32_t>(id), 0u, 0u, 0u}};
                    if (stage == 1)
                    {
                        s_before = static_cast<int16_t>(v0 & 0xFFFFu);
                        g_ram[addr] = 7u;
                        g_ram[addr + 1] = 0u;
                        return {false, "", kFnDarkelQuery, {static_cast<uint32_t>(id), 0u, 0u, 0u}};
                    }
                    if (stage == 2)
                    {
                        s_afterSet = static_cast<int16_t>(v0 & 0xFFFFu);
                        return {false, "", kFnDarkelReset, {0u, 0u, 0u, 0u}};
                    }
                    const int32_t afterReset = static_cast<int16_t>(v0 & 0xFFFFu);
                    (void)afterReset;
                    const int16_t memAfterReset = static_cast<int16_t>(g_ram[addr] | (g_ram[addr + 1] << 8));
                    reply("ok id=" + std::to_string(id) + " before=" + std::to_string(s_before) +
                          " after_set=" + std::to_string(s_afterSet) + " after_reset=" + std::to_string(memAfterReset));
                    return {};
                });
                if (!queued)
                    return reply("error queue full");
                return;
            }
            if (args == "cars") // [sa] new vehicles: the enlarged store and every new vehicle's model slot
            {
                out += storeText(g_vehStore, vehicleStoreUse());
                std::lock_guard<std::mutex> lock(g_mutex);
                for (const NewModel &m : g_models)
                    if (m.kind == "vehicle")
                    {
                        const uint32_t mi = modelInfoOf(m);
                        char b[200];
                        std::snprintf(b, sizeof(b), " ;; %s id %d donor %d (%s) modelinfo 0x%08x", m.name.c_str(), m.ideId, m.donorId, m.donor.c_str(), mi);
                        out += b + owncars::ownRowsText(m.ideId);
                    }
                return reply(out);
            }
            if (args == "peds") // [sa] ped store: static 278 + enlarged extra entries
            {
                out += storeText(g_pedStore, pedStoreUse());
                std::lock_guard<std::mutex> lock(g_mutex);
                for (const NewModel &m : g_models)
                    if (m.kind == "ped" && m.ideId >= 0)
                    {
                        char b[200];
                        std::snprintf(b, sizeof(b), " ;; %s id %d (mod id %d) stand-in %s modelinfo 0x%08x", m.name.c_str(), m.ideId, m.pcId, m.donor.empty() ? "-" : m.donor.c_str(), modelInfoOf(m));
                        out += b;
                    }
                return reply(out);
            }
            char buf[160];
            if (args == "images" && g_ram) // the game's archive table: name, start sector
            {
                for (uint32_t i = 0; i < kImageCapacity; ++i)
                {
                    const uint8_t *e = g_ram + kImageTable + 0x24u * i;
                    if (!e[0])
                        continue;
                    std::snprintf(buf, sizeof(buf), " ;; image %u %.31s lsn %u", i, reinterpret_cast<const char *>(e), le32(e + 0x20));
                    out += buf;
                }
                return reply(out);
            }
            if (args.rfind("find ", 0) == 0 && g_ram) // an extra-objects directory entry by name: offset (img << 24 | sector), sectors
            {
                const std::string want = args.substr(5);
                const uint32_t dir = le32(g_ram + kExtraDirPtr) & PS2_RAM_MASK;
                const uint32_t items = dir ? le32(g_ram + dir) & PS2_RAM_MASK : 0;
                for (uint32_t i = 0; items && i < count && items + 32u * (i + 1) <= PS2_RAM_SIZE; ++i)
                {
                    const uint8_t *e = g_ram + items + 32u * i;
                    if (sameName(reinterpret_cast<const char *>(e + 8), want))
                    {
                        std::snprintf(buf, sizeof(buf), " ;; %s entry %u offset 0x%08x sectors %u", want.c_str(), i, le32(e), uint32_t(e[4]) | uint32_t(e[5]) << 8);
                        return reply(out + buf);
                    }
                }
                return reply(out + " ;; " + want + " not in the directory");
            }
            if (args.rfind("info ", 0) == 0 && g_ram) // CStreamingInfo of a streaming id: flags, archive, sector, size
            {
                const uint32_t id = static_cast<uint32_t>(std::strtoul(args.c_str() + 5, nullptr, 10));
                if (id < ::gtasa::wideids::kStreamIds)
                {
                    const uint8_t *s = g_ram + kStreamingInfo + 12u * id;
                    const uint32_t pos = le32(s + 8);
                    std::snprintf(buf, sizeof(buf), " ;; id %u flags 0x%02x load %u img %u sector %u sectors %u", id, s[6], s[6] & 7u, s[7], pos & 0xFFFFFu, pos >> 20);
                    out += buf;
                }
                return reply(out);
            }
            std::lock_guard<std::mutex> lock(g_mutex);
            out += " models=" + std::to_string(g_models.size());
            if (g_ram) // [sa] new models whose archive entry got no place (wholeCalls): the game can never load them
            {
                int none = 0;
                std::string names;
                for (const NewModel &m : g_models)
                    if (m.ideId >= 0 && static_cast<uint32_t>(m.ideId) < ::gtasa::wideids::kModelSlots && modelInfoOf(m) && le32(g_ram + kStreamingInfo + 12u * static_cast<uint32_t>(m.ideId) + 8u) == 0u && ++none <= 8)
                        names += (names.empty() ? " (" : ", ") + m.name;
                out += " no_place=" + std::to_string(none) + (names.empty() ? "" : names + ")");
            }
            if (args == "notes")
            {
                for (const std::string &n : g_notes)
                    out += " ;; " + n;
                return reply(out);
            }
            for (const NewModel &m : g_models)
            {
                out += " ;; " + m.name + " " + m.kind + " " + m.archive + " mod=" + m.mod;
                if (m.ideId >= 0)
                    out += " id=" + std::to_string(m.ideId) + (m.pcId >= 0 && m.pcId != m.ideId ? " (mod id " + std::to_string(m.pcId) + ")" : "");
                if (m.virtualId >= 0)
                    out += " trainer_ped=" + std::to_string(m.virtualId);
                out += m.pc ? " pc(drawn by the host, stand-in " + m.donor + ")" : " console";
                if (!m.hasTxd && m.kind != "texture")
                    out += " no-txd";
            }
            reply(out);
        });
    }
}

extern "C" void saCarmodsWriteUpgrade(uint8_t *rdram, uint32_t mi, uint32_t slot, int16_t id)
{
    using namespace gtasa::newids;
    if (!rdram)
        return;
    const uint32_t miAddr = mi & PS2_RAM_MASK;
    if (miAddr < ::gtasa::addr::kGuestRamLow || miAddr + 0xB8u > PS2_RAM_SIZE)
        return;
    if (slot < gtasa::wideids::kCarmodsInlineSlots)
    {
        const uint32_t addr = miAddr + kMiUpgradesOff + 2u * slot;
        const uint16_t u = static_cast<uint16_t>(id);
        rdram[addr] = static_cast<uint8_t>(u & 0xFFu);
        rdram[addr + 1u] = static_cast<uint8_t>(u >> 8);
        return;
    }
    if (!carmodsWideOn() || slot >= gtasa::wideids::kCarmodsSlots)
        return; // beyond the list: dropped (stock would have overwritten +0xAA m_anRemapTxds)
    const uint32_t extraIdx = slot - gtasa::wideids::kCarmodsInlineSlots;
    std::lock_guard<std::mutex> lock(g_carmodsMutex);
    auto &vec = g_carmodsExtra[miAddr];
    if (extraIdx >= vec.size())
        vec.resize(extraIdx + 1u, -1);
    vec[extraIdx] = id;
    g_carmodsExtraModels.store(static_cast<uint32_t>(g_carmodsExtra.size()), std::memory_order_relaxed);
}

extern "C" int16_t saCarmodsReadUpgrade(const uint8_t *rdram, uint32_t mi, uint32_t slot)
{
    using namespace gtasa::newids;
    if (!rdram)
        return -1;
    const uint32_t miAddr = mi & PS2_RAM_MASK;
    if (miAddr < ::gtasa::addr::kGuestRamLow || miAddr + 0xB8u > PS2_RAM_SIZE)
        return -1;
    if (slot < gtasa::wideids::kCarmodsInlineSlots)
    {
        const uint32_t addr = miAddr + kMiUpgradesOff + 2u * slot;
        return static_cast<int16_t>(static_cast<uint16_t>(rdram[addr]) | (static_cast<uint16_t>(rdram[addr + 1u]) << 8));
    }
    if (slot >= gtasa::wideids::kCarmodsSlots || g_carmodsExtraModels.load(std::memory_order_relaxed) == 0u || !carmodsWideOn())
        return -1;
    const uint32_t extraIdx = slot - gtasa::wideids::kCarmodsInlineSlots;
    std::lock_guard<std::mutex> lock(g_carmodsMutex);
    if (const auto it = g_carmodsExtra.find(miAddr); it != g_carmodsExtra.end() && extraIdx < it->second.size())
        return it->second[extraIdx];
    return -1;
}
