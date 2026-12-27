// [sa] Limit adjuster (SLUS_209.46 v1.03): EE RAM for the heap, pool sizes, pool-full / heap-low reports.
//
// Memory (read from the EE code; $gp = 0x66B0F0):
// - CMemoryMgr::Init (0x100250) gives the whole RAM above the ELF to one heap: malloc(0x2000000 - 0x8AA900 = 23.3 MB)
//   (newlib, 0x54D7E0, sbrk up to EndOfHeap) and CMemoryHeap::Init(0x66CC80, ptr, size, 0) (0x10CD50); the 32 MB is a
//   constant in the code (lui 0x200). A 2.3 MB heap for small blocks (0x66CCD0) is carved from it. operator new
//   (0x101700) takes from those two; when both are full it frees streamed models (CStreaming::MakeSpaceFor 0x2C5670) and
//   tries again, up to 10 times, then gives up (0x244530).
// - Streamed models live in the same heap; CStreaming's budget (ms_memoryAvailable, $gp-0x42E8) only caps them. The
//   budget is the drawdist module's "model memory" setting (sa_drawdist.cpp).
// - The main thread's stack is the top 16 KB of RAM (SetupThread(stack = -1)).
// Everybody runs 256 MB and the high pools (0.1.3; no settings, SA_RAM_MB / SA_LIMITS for tests). The first step of it, SA_RAM_MB=64: the runtime's RAM is 64 MB (ps2_memory.h, like the 128 MB of the DTL-T10000 tool, which
// the EE address space has room for): the heap's malloc and Init are given 32 MB more (hooked by their return
// address in 0x100250), EndOfHeap reports the stack base below 64 MB. Nothing else moves: the ELF, the pools and
// everything allocated early stay where they were, later allocations (streamed models, task / event objects) may land
// above 32 MB. SA_RAM_MB=32: the PS2's heap (the RAM block is still 64 MB, unused above 32 MB).
//
// Pools: CPools::Initialise (0x265F10) creates 15 CPool<T> (+0 objects, +4 flag bytes, +8 size, +0xC top, +0x10 owns),
// each with its own constructor (size in $a1) and stores them at $gp+0x81C..0x854. The constructor hooks scale the
// size (SA_LIMITS: 0 = the PS2's, 1 = raised (the default up to 0.1.2), 2 = high (default)). Every loop over a pool reads its
// size (+8); one function compares a ped's slot with the constant 74: IsPedPointerValid (0x19CD00), replaced here by
// the same test against the pool's size when the ped pool is larger. CPedIntelligence (0x294 B) is a heap object
// (operator new in the CPed constructor), not pool slots. Saves taken with more peds / cars than the PS2 holds need
// at least that size to load.
//
// Events: each person's list takes up to 16 (CEventGroup::Add 0x3ED8xx copies an event into it and never asks whether there was room for the
// copy: JALR to 0 at 0x3EDA10), and about 3 more are kept while he reacts. Something a whole street notices makes one each: with 100 people
// the 400 there were ran out. The raised sizes hold 19 for everybody the ped pool holds.
//
// Reports: CPool::New returns NULL when a pool is full and most callers do not check (the constructor then writes
// at address 0: a script that creates its 141st car killed the game thread a few frames later through a vtable read
// from address 0). Each pool class's operator new (`lw $a0, pool; j CPool::New`, e.g. vehicles 0x167B80, peds
// 0x190D40, objects 0x1B0F40) is wrapped: a NULL is logged at once ("[sa-limits] ... pool full") with the caller and
// shown as a toast. Every 30 game frames
// all pools are counted (high-water marks, a "full" line for the others) and every 60 the heap's free list is walked
// (free MB, largest block; a line and a toast below 1 MB). `limits` (control channel): RAM, heap, budget, every pool
// as used / peak / size; `limits reset` clears the peaks.
//
// References (CReferences, 0x2EB760): whoever keeps a pointer to a person, car or object registers it, and deleting the entity clears
// all of them. There are 2250 places, made for 74 people. Each person alone registers up to 17 people and 17 cars around him, so about 110
// people close together use them all up, and then RegisterReference returns without registering: the pointer outlives its entity. The
// next reader takes a freed person's tasks (JALR to 0 at 0x461d10: the person another one had just bumped into). With raised pools the
// list gets kMoreRefs places more, cut from the end of the game's heap (SA_LIMITS_REFS=0: the 2250 of the PS2).
// Loaded kinds of vehicles (CVehicleModelInfo's structures): 256 places instead of 20, see kVehKinds (SA_LIMITS_VEHKINDS=0: 20).
//
// Texture dictionary store (CTxdStore, pool at $gp+0xF64, 3610 slots; streaming ids 0x3AE8.. so it cannot simply grow): the
// disc already uses 3604 of them, and every texture dictionary a mod adds to the archives (MODADD.IMG: one console stand-in
// per PC-format model) needs one more. Past the last slot AddTxdSlot (0x300D50) takes its new entry from CPool::New = NULL and
// writes through it (address 0), so every overflow dictionary shares one fake slot, and a name looked up later is not found:
// FindTxdSlot = -1. The pause menu (CMenuManager 0x233960, on leaving) does RemoveTxd(FindTxdSlot("frontend1")) = RemoveTxd(-1),
// which reads the pool's slot -1 (the 12 bytes in front of the array: 0x00010001 ...) as a dictionary and walks it with
// RwTexDictionaryForAllTextures (0x346750): the list there never ends (node 0, whose next is 0) and the game thread spins for
// good ("the game stopped", guest pc 0x346780). RemoveTxd is therefore ignored for a slot outside the store, and the walker
// leaves a dictionary pointer that cannot be one alone (SA_TXD_GUARD=0 = the game's own code).
#include "game/sa_ramview.h"
#include "game/sa_wideids.h" // [sa] wide ids: the model-info table's address
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "game/sa_limits.h"
#include "core/limits/limits.h" // the neutral part: pools counted, full / heap-low reports, `limits`, game.ram_mb / game.limits
#include "game/sa_addr.h" // [sa] game addresses (stage 4: the named constants of this file)
#include "core/guest/hook.h"
#include "core/guest/whole_call.h"
#include "game/sa_guest.h" // guest RAM readers (load)
#include "game/sa_drawdist.h" // [sa] streamCapMb for the `limits` line
#include "game/sa_texarena.h" // [sa] reserve upper 64 MB for texture pixel arena
#include "game/sa_diag.h" // [sa] plugin health (docs/REPORTING.md)

#include "core/guest/game_function.h"
#include "game/sa_lodlights.h"
#include "game/sa_mapmods.h"
#include "game/sa_newids.h"
#include "game/sa_rwcheck.h" // [sa] noteTxdRemoved
#include "game/sa_trainer.h"
#include "platform/platform.h" // systemRamMb, handheld
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "settings/settings.h"
#include "ui/gametext.h"
#include "util/settings_rows.h" // settings::Rows

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace gtasa::limits
{
    namespace
    {
        using namespace ::gtasa::addr::worldrender::limits; // [sa] its game addresses: src/game/sa_addr.h
        constexpr uint32_t kTxdPoolGp = 0x0F64u;           // CTxdStore's CPool at $gp + this
        constexpr uint32_t kStreamingAvailable = kGp - 0x42E8u; // CStreaming::ms_memoryAvailable
        constexpr uint32_t kStreamingUsed = kGp + 0xD1Cu;       // CStreaming::ms_memoryUsed

        // [sa] id-space census / capacity rows
        constexpr uint32_t kModelInfoPtrs = ::gtasa::wideids::kModelInfoPtrs; // CModelInfo::ms_modelInfoPtrs[15080]
        constexpr uint32_t kModelSlots = ::gtasa::wideids::kModelSlots;         // = the first texture dictionary streaming id 0x3AE8
        constexpr uint32_t kStreamInfo = ::gtasa::wideids::kStreamingInfo;    // CStreamingInfo[0x4DD3], 12 bytes: +6 state, +7 archive, +8 size << 20 | position
        constexpr uint32_t kImageTable = gtasa::wideids::kImageTable; // kImageCapacity archives x 0x24 bytes
        constexpr uint32_t kImageCapacity = gtasa::wideids::kImageCapacity;
        constexpr uint32_t kColPoolGp = 0x1224u;         // CColStore's slot pool at $gp + this
        constexpr uint32_t kIdBase[8] = {::gtasa::wideids::kIdBase[0], ::gtasa::wideids::kIdBase[1], ::gtasa::wideids::kIdBase[2], ::gtasa::wideids::kIdBase[3], ::gtasa::wideids::kIdBase[4], ::gtasa::wideids::kIdBase[5], ::gtasa::wideids::kIdBase[6], ::gtasa::wideids::kIdBase[7]};
        constexpr const char *kIdKind[8] = {"dff", "txd", "col", "ipl", "dat", "ifp", "rrr", "scm"};
        constexpr uint32_t kStreamIds = ::gtasa::wideids::kStreamIds;

        struct PoolDef
        {
            const char *name;
            uint32_t gpOffset; // CPool* at $gp + this
            uint32_t ctor;     // CPool<T>::CPool(size, name)
            int size[3];       // the PS2's, raised, high
            uint32_t alloc;    // operator new of the pool's class: `lw $a0, pool; j CPool::New` (0: none found)
        };
        // Sizes: raised ~ x1.5-2 for the entity pools (+1.6 MB of heap), high ~ x3 (+4 MB); both need the 64 MB heap to
        // leave the streaming budget its room.
        // the constructors and allocators: ::gtasa::addr::byfile::limits::kPoolCtor / kPoolAlloc (src/game/sa_addr.h), same order
        using ::gtasa::addr::byfile::limits::kPoolCtor, ::gtasa::addr::byfile::limits::kPoolAlloc;
        constexpr PoolDef kPools[] = {
            {"ptr nodes (single)", 0x81Cu, kPoolCtor[0], {60000, 90000, 140000}, kPoolAlloc[0]},
            {"ptr nodes (double)", 0x820u, kPoolCtor[1], {2800, 6000, 12000}, kPoolAlloc[1]},
            {"entry info nodes", 0x824u, kPoolCtor[2], {500, 1200, 2500}, kPoolAlloc[2]},
            {"peds", 0x828u, kPoolCtor[3], {74, 140, 220}, kPoolAlloc[3]},
            {"vehicles", 0x82Cu, kPoolCtor[4], {70, 140, 220}, kPoolAlloc[4]},
            {"buildings", 0x830u, kPoolCtor[5], {12000, 16000, 24000}, kPoolAlloc[5]},
            {"objects", 0x834u, kPoolCtor[6], {250, 600, 1200}, kPoolAlloc[6]},
            {"dummies", 0x838u, kPoolCtor[7], {2300, 4000, 6000}, kPoolAlloc[7]},
            {"col models", 0x83Cu, kPoolCtor[8], {10150, 14000, 20000}, kPoolAlloc[8]},
            {"tasks", 0x840u, kPoolCtor[9], {450, 2000, 3200}, kPoolAlloc[9]},
            {"events", 0x844u, kPoolCtor[10], {200, 2800, 4300}, kPoolAlloc[10]},
            {"point routes", 0x848u, kPoolCtor[11], {64, 128, 256}, kPoolAlloc[11]},
            {"patrol routes", 0x84Cu, kPoolCtor[12], {32, 64, 128}, kPoolAlloc[12]},
            {"node routes", 0x850u, kPoolCtor[13], {64, 128, 256}, kPoolAlloc[13]},
            {"task allocators", 0x854u, kPoolCtor[14], {16, 32, 64}, kPoolAlloc[14]},
        };
        static_assert(sizeof(kPools) / sizeof(kPools[0]) == sizeof(kPoolCtor) / sizeof(kPoolCtor[0]), "one constructor per pool");
        constexpr int kNumPools = static_cast<int>(sizeof(kPools) / sizeof(kPools[0]));
        constexpr int kEntryInfoPool = 2, kPedPool = 3, kVehPool = 4, kObjPool = 6;

        // SA_RAM_MB and SA_LIMITS, the pools' counts, the heap walk and `limits`: core/limits/limits.h
        using core::limits::level;
        bool g_ramDecided = false;
        uint32_t g_top = 0x02000000u;
        // Every kind of vehicle that is loaded has a place here; the PS2's 20 are filled by the streets and some players in cars of their own,
        // and the model loader writes to address 0 then and never ends. 256: more than the disc has kinds. Cut from the end of the heap too.
        constexpr uint32_t kVehKinds = 256u, kVehKindsPs2 = 20u, kVehKindBytes = 0x440u, kVehKindsBlock = kVehKinds * (kVehKindBytes + 1u);
        std::atomic<uint32_t> g_vehKindsBlock{0};
        gtasa::RamPtr g_ram; // game/sa_ramview.h

        std::atomic<uint32_t> g_smallFree{0};
        // CMemoryHeap's free list: the first block at +0x18, the list's end at +0x20; a block's size at +0, its next at +0x10
        constexpr core::limits::FreeListShape kHeapShape{0x18u, 0x20u, 0x0u, 0x10u};

        constexpr uint32_t kMoreRefs = 12000u; // 220 people x (34 around them + what holds them) and the rest, with room to spare
        std::atomic<uint32_t> g_refsBlock{0};  // the extra places in guest RAM, 0: none
        std::atomic<int> g_refsSize{0}, g_refsUsed{0}, g_refsPeak{0};
        std::atomic<uint32_t> g_refsFullHits{0};

        bool inRam(uint32_t a, uint32_t n) { return a + n <= PS2_RAM_SIZE && a + n >= a; }
        uint32_t rd32(uint32_t a) { return sa_guest::load<uint32_t>(g_ram, a & sa_guest::kKsegMask, inRam(a & sa_guest::kKsegMask, 4)); }
        uint8_t rd8(uint32_t a) { return sa_guest::load<uint8_t>(g_ram, a & sa_guest::kKsegMask, inRam(a & sa_guest::kKsegMask, 1)); }

        // [sa] The default Game memory: 256 MB on every device, phones too (core::limits::defaultRamMb); decideRam() still goes down to
        // 128 where the system cannot give 256
        void decideRam()
        {
            if (g_ramDecided)
                return;
            g_ramDecided = true;
            core::limits::RamRules rules;
            rules.tag = "sa-limits", rules.env = "SA_RAM_MB", rules.file = "sa.ini", rules.where = "";
            const int mb = core::limits::decideRamMb(rules);
            g_top = static_cast<uint32_t>(mb) * 1048576u;
            gtasa::texarena::setRamMb(mb); // [sa] the arena needs the 256 MB game memory
            if (gtasa::texarena::enabled() && g_top > gtasa::texarena::arenaBase())
                g_top = gtasa::texarena::arenaBase(); // [sa] reserve upper RAM for TXD pixel arena
            // [sa] wide ids: the relocated model-info table (tools/relocate_tables.py) lives at kModelInfoPtrs; keep that block out of the
            // heap (the heap, the sbrk ceiling and extraHeapBytes() all end at g_top). It sits just below the texture arena (0x0A000000 at 96 MB).
            static_assert(!gtasa::wideids::relocated() || gtasa::wideids::kBlockBase + gtasa::wideids::kBlockBytes <= PS2_RAM_SIZE, "the relocated tables must lie inside the guest RAM block");
            static_assert(gtasa::wideids::kIdExtra == 0u || PS2_RAM_SIZE >= 192u * 1024u * 1024u, "wide ids (W > 0) require PS2_RAM_SIZE >= 192 MB");
            if (gtasa::wideids::kIdExtra > 0u && mb < 192)
                std::fprintf(stderr, "[sa-limits] wide ids (W=%u) tables sit at 0x%08X (outside %d MB heap, inside %u MB guest RAM)\n",
                             gtasa::wideids::kIdExtra, gtasa::wideids::kBlockBase, mb, PS2_RAM_SIZE >> 20);
            if (gtasa::wideids::relocated() && g_top > gtasa::wideids::kBlockBase)
                g_top = gtasa::wideids::kBlockBase;
        }

        // ---- heap set-up: CMemoryMgr::Init's malloc and CMemoryHeap::Init get the extra RAM ----
        PS2_GUEST_CC void mallocHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (GPR_U32(ctx, 31) == kRaHeapMalloc && GPR_U32(ctx, 4) == kPs2HeapSize && extraHeapBytes())
                SET_GPR_U32(ctx, 4, kPs2HeapSize + extraHeapBytes());
            ps2GameFunction<kFnMalloc>(rdram, ctx, runtime);
        }

        PS2_GUEST_CC void heapInitHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const bool main = GPR_U32(ctx, 31) == kRaHeapInit && GPR_U32(ctx, 4) == kMainHeap;
            if (main && GPR_U32(ctx, 6) == kPs2HeapSize && extraHeapBytes())
            {
                if (GPR_U32(ctx, 5) == 0u) // malloc failed: keep the PS2's size (the game stops either way)
                {
                    std::fprintf(stderr, "[sa-limits] heap malloc failed\n");
                    gtasa::diag::health::error("limits", "heap malloc failed");
                }
                else
                {
                    uint32_t size = kPs2HeapSize + extraHeapBytes();
                    if (level() > 0 && sa_env::defaultOn("SA_LIMITS_REFS"))
                    {
                        size -= kMoreRefs * kRefBytes;
                        g_refsBlock.store(GPR_U32(ctx, 5) + size);
                    }
                    if (level() > 0 && sa_env::defaultOn("SA_LIMITS_VEHKINDS"))
                    {
                        size -= (kVehKindsBlock + 0xFu) & ~0xFu;
                        g_vehKindsBlock.store(GPR_U32(ctx, 5) + size);
                    }
                    SET_GPR_U32(ctx, 6, size);
                }
            }
            const uint32_t ptr = GPR_U32(ctx, 5), size = GPR_U32(ctx, 6);
            ps2GameFunction<kFnHeapInit>(rdram, ctx, runtime);
            if (main)
            {
                core::limits::setHeap(ptr, ptr + size);
                std::fprintf(stderr, "[sa-limits] game heap 0x%08x-0x%08x (%.1f MB, EE RAM %d MB)\n", ptr, ptr + size,
                             size / 1048576.0, core::limits::ramMb());
            }
        }

        // ---- kinds of vehicles (CVehicleModelInfo's structures) ----
        // CPool::New(pool): the first one moves the pool, which is still empty, to the bigger block
        PS2_GUEST_CC void vehKindNewHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t p = GPR_U32(ctx, 4) & sa_guest::kKsegMask, block = g_vehKindsBlock.load(), at = block & sa_guest::kKsegMask;
            if (block && rd32(p + 8) == kVehKindsPs2 && inRam(at, kVehKindsBlock) && inRam(p, 0x14))
            {
                bool empty = true;
                for (uint32_t k = 0; k < kVehKindsPs2; ++k)
                    empty = empty && rd8(rd32(p + 4) + k) & 0x80u;
                if (empty)
                {
                    const uint32_t flags = at + kVehKinds * kVehKindBytes;
                    std::memset(g_ram + at, 0, kVehKindsBlock - kVehKinds), std::memset(g_ram + flags, 0x80, kVehKinds);
                    sa_guest::store<uint32_t>(g_ram, p, true, block);
                    sa_guest::store<uint32_t>(g_ram, p + 4u, true, flags);
                    sa_guest::store<uint32_t>(g_ram, p + 8u, true, kVehKinds);
                    sa_guest::store<uint32_t>(g_ram, p + 12u, true, 0xFFFFFFFFu); // the last one given out: none
                    g_ram[p + 16u] = 0; // the arrays are not its own to free
                }
            }
            ps2GameFunction<kFnVehKindNew>(rdram, ctx, runtime);
        }

        // ---- references ----
        core::hook::WholeSite g_refsSite{"reference places made"};
        PS2_GUEST_CC void refsInitHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (!core::hook::callWhole(g_refsSite, &ps2GameFunction<kFnRefsInit>, rdram, ctx, runtime))
                return;
            const uint32_t block = g_refsBlock.load() & sa_guest::kKsegMask, first = rd32(kRefsFree);
            g_refsSize.store(static_cast<int>(kRefsPlaces));
            if (!block || !first || !inRam(block, kMoreRefs * kRefBytes))
                return;
            for (uint32_t k = 0; k < kMoreRefs; ++k) // in front of the game's own places
            {
                const uint32_t at = block + k * kRefBytes;
                sa_guest::store<uint32_t>(g_ram, at, true, k + 1 < kMoreRefs ? at + kRefBytes : first);
                sa_guest::store<uint32_t>(g_ram, at + 4u, true, 0u);
            }
            sa_guest::store<uint32_t>(g_ram, kRefsFree, true, block);
            g_refsSize.store(static_cast<int>(kRefsPlaces + kMoreRefs));
        }
        void pollRefs()
        {
            const int size = g_refsSize.load();
            int free = 0;
            for (uint32_t at = rd32(kRefsFree); at && free < size; at = rd32(at))
                ++free;
            g_refsUsed.store(size - free);
            g_refsPeak.store(std::max(g_refsPeak.load(), size - free));
        }
        // every frame: the game says nothing when there is no place left
        void watchRefs()
        {
            if (g_refsSize.load() == 0 || rd32(kRefsFree) != 0u || g_refsFullHits.fetch_add(1) != 0u)
                return;
            g_refsPeak.store(g_refsSize.load());
            std::fprintf(stderr, "[sa-limits] references full (%d): pointers to deleted people and cars are no longer cleared, the game may stop\n", g_refsSize.load());
            std::fflush(stderr);
            gtasa::diag::health::error("limits", "references full: too many people and cars close together");
        }

        // ---- pools ----
        // [sa] Map mods that replace the city's text IPLs (LS Property Pack: LAn, LAn2, LAhills, LAe2 ... with ~2150 inst lines) put every
        // building and LOD of the area in the world at boot (the disc keeps them in stream IPLs); each entity takes one node of the sector
        // lists it overlaps, a big LOD or hill road dozens. The PS2 pool (2800) and the raised one (6000) were full at boot (5000+ "pool full"
        // lines, then a crash). The ptr node pools get 48 (single: 24) nodes (16 bytes each) for each mod inst line on top of the level's size;
        // SA_LIMITS_MODS=0 turns it off, SA_LIMITS_PTR_DOUBLE=n sets the double pool's size directly (experiments).
        constexpr int kPtrNodesPerInst = 48, kPtrNodesSinglePerInst = 24; // measured: the pack (2122 lines) needs 33.6k double and +23k single nodes, with Franklin House +60k single
        // [sa] The pools a mod's content fills scale per mod by default: every placed `inst` line of a mod's text IPL takes a building / dummy slot,
        // an entry-info node for its streaming link and, for a new model with collision (objects, vehicles, peds: every new model), a collision
        // model. (Entry info nodes in fact go to physicals only, CPhysical::Add.) Counted at boot from the enabled mods (the IPL inst lines the map mods rewrite, newids' model list): toggle a mod set, restart.
        // Peds and vehicles stay as the level says (arrays elsewhere are indexed by their pool index: audio, population counters, car
        // recordings; not safe to grow per mod); tasks, events, routes and task allocators follow people, not map content; objects (not
        // placed by IPL lines, made when a dummy breaks) scale only with SA_POOLS_OBJECTS=1.
        // Each pool: extra = lines * kPerInst (+25% and 16 slots of slack for the content pools), then a hard cap in entries (kPoolCap, the PC
        // adjuster's sizes) and a heap byte budget shared by all scaled pools (poolBudgetBytes). Bytes per entry were read from the pool ctors
        // (element size + 1 flag byte): buildings / dummies 65, col models 33, entry info nodes 17, ptr nodes 16 (counted generously).
        // Switches: SA_LIMITS_MODS=0 all mod scaling off; SA_POOLS_SCALE=0 the content pools (buildings, dummies, col models, entry info, objects)
        // off; SA_POOLS_BUILDINGS / _DUMMIES / _COLMODELS / _ENTRYINFO = 0 restores that pool's fixed level size (a number > 1 sets its cap);
        // SA_POOLS_BUDGET_MB=n overrides the byte budget.
        constexpr int kPerInst[kNumPools] = {kPtrNodesSinglePerInst, kPtrNodesPerInst, 1, 0, 0, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0};
        constexpr int kEntryBytes[kNumPools] = {16, 16, 17, 0, 0, 65, 448, 65, 33, 0, 0, 0, 0, 0, 0};
        constexpr int kPoolCap[kNumPools] = {400000, 200000, 30000, 0, 0, 100000, 6000, 50000, 50000, 0, 0, 0, 0, 0, 0}; // entries; 0: never scaled
        constexpr const char *kPoolEnv[kNumPools] = {nullptr, nullptr, "SA_POOLS_ENTRYINFO", nullptr, nullptr, "SA_POOLS_BUILDINGS", "SA_POOLS_OBJECTS", "SA_POOLS_DUMMIES", "SA_POOLS_COLMODELS", nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
        std::atomic<int64_t> g_budgetLeft{-1}; // heap bytes the scaled pools may still add (-1: not computed)
        std::atomic<int> g_modExtra[kNumPools]; // slots added for mod content (after caps), for `limits`
        int newModelCount()
        {
            return static_cast<int>(gtasa::newids::models().size());
        }
        // The heap the pools may take on top of the level's sizes: a quarter of the heap beyond the 44 MB the game and its streaming need
        // (20 MB boot use + 24 MB kept free): 18.8 MB with 128 MB of game memory (heap 119 MB), 26.6 MB at 256 (heap 150 MB).
        int64_t poolBudgetBytes()
        {
            if (const auto e = sa_env::optInt("SA_POOLS_BUDGET_MB"))
                return static_cast<int64_t>(std::max(0, *e)) << 20;
            const int64_t heap = static_cast<int64_t>(core::limits::heapEnd()) - static_cast<int64_t>(core::limits::heapStart());
            return std::max<int64_t>(0, (heap - (44ll << 20)) / 4);
        }
        template <int I>
        int modPoolSize()
        {
            if constexpr (I == 1)
            {
                if (const auto e = sa_env::optInt("SA_LIMITS_PTR_DOUBLE"))
                    return std::max(1, *e);
            }
            if constexpr (kPerInst[I] == 0)
                return 0;
            if (sa_env::off("SA_LIMITS_MODS"))
                return 0;
            int cap = kPoolCap[I];
            if constexpr (I > 1)
            {
                if (sa_env::off("SA_POOLS_SCALE"))
                    return 0;
                if constexpr (I == 6) // objects: opt in
                {
                    if (!sa_env::is1(kPoolEnv[I]))
                        return 0;
                }
                else if (sa_env::isNonEmpty(kPoolEnv[I]))
                {
                    if (!sa_env::flagExact(kPoolEnv[I], true))
                        return 0;
                    if (sa_env::intOr(kPoolEnv[I], 0) > 1)
                        cap = sa_env::intOr(kPoolEnv[I], 0);
                }
            }
            const size_t lines = gtasa::mapmods::modIplInstLines();
            int64_t extra = static_cast<int64_t>(lines) * kPerInst[I];
            if constexpr (I > 1)
                if (extra > 0)
                    extra += extra / 4 + 16;
            if constexpr (I == 8)
                extra += newModelCount();
            if (extra <= 0)
                return 0;
            const int base = kPools[I].size[level()];
            extra = std::min<int64_t>(extra, std::max(0, cap - base));
            if (g_budgetLeft.load() < 0)
                g_budgetLeft.store(poolBudgetBytes());
            const int64_t room = g_budgetLeft.load() / kEntryBytes[I];
            if (extra > room)
                std::fprintf(stderr, "[sa-limits] %s pool: %lld extra slots wanted, heap budget leaves %lld (%d B each); SA_POOLS_BUDGET_MB raises it\n",
                             kPools[I].name, (long long)extra, (long long)room, kEntryBytes[I]);
            extra = std::min<int64_t>(extra, room);
            g_budgetLeft.fetch_sub(extra * kEntryBytes[I]);
            g_modExtra[I].store(static_cast<int>(extra));
            if (extra > 0)
                std::fprintf(stderr, "[sa-limits] %s pool: %d + %d for the mods' content (%.2f MB heap, cap %d)\n", kPools[I].name, base, (int)extra,
                             extra * kEntryBytes[I] / 1048576.0, cap);
            return extra > 0 ? base + static_cast<int>(extra) : 0;
        }
        template <int I>
        PS2_GUEST_CC void poolCtorHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const int asked = static_cast<int>(GPR_U32(ctx, 5));
            int size = asked;
            if (asked == kPools[I].size[0]) // only the call from CPools::Initialise with the PS2's number
                size = kPools[I].size[level()];
            if (asked == kPools[I].size[0])
                size = std::max(size, modPoolSize<I>());
            core::limits::noteCreated(I, asked, size);
            if (size != asked)
                SET_GPR_U32(ctx, 5, static_cast<uint32_t>(size));
            ps2GameFunction<kPools[I].ctor>(rdram, ctx, runtime);
        }
        template <int... Is>
        void hookPoolCtors(PS2Runtime &runtime, std::integer_sequence<int, Is...>)
        {
            (runtime.replaceFunction(kPools[Is].ctor, &poolCtorHook<Is>), ...);
        }

        using core::limits::PoolView, core::limits::countUsed, core::limits::reportFull;
        PoolView poolAtGp(uint32_t gpOffset) { return core::limits::poolAt(kGp + gpOffset); }
        PoolView pool(int i) { return core::limits::poolNow(i); }

        // a full pool's toast (core::limits::reportFull says when)
        void fullToast(const char *name, int size)
        {
            trainer::showToast(ui::gametext::trf(TR_NOOP("Limit reached: {0} pool full ({1})."), {name, std::to_string(size)}).c_str());
        }

        // [sa] matrices (issue 49). CPlaceable::InitMatrixArray makes 900 CMatrixLinks; every tilted building and every physical
        // holds one for good (AllocateStaticMatrix). With all 900 held, the allocator takes one back from an empty list: it calls
        // RemoveMatrix on a null object, which corrupts the free list; the next object gets a garbage matrix pointer, its bounds
        // are ~1e37 and one CPhysical::Add takes every entry info node (the load screen never ends). Mods' placements add links to
        // the free list: one per inst line, within the pools' heap budget. SA_POOLS_MATRICES=0 keeps the game's 900, n > 1 caps
        // the extra links at n. A list that still runs out is refilled by removeMatrixHook.
        constexpr int kMatrixExtraCap = 20000;
        constexpr uint32_t kMatrixLinkBytes = 0x50u;
        // n more links on the free list: new[] of the game, then the same insert at the head as InitMatrixArray's loop
        // (+0x44 previous, +0x48 next). False: no memory (said), or the call was cut short.
        bool addMatrixLinks(uint32_t n, uint32_t ra, uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            SET_GPR_U32(ctx, 4, n * kMatrixLinkBytes);
            const bool done = core::hook::callGuest(&ps2GameFunction<addr::worldrender::drawdist::kFnOperatorNewArray>,
                                                 addr::worldrender::drawdist::kFnOperatorNewArray, ra, rdram, ctx, runtime);
            const uint32_t block = GPR_U32(ctx, 2);
            if (!done || !block)
            {
                std::fprintf(stderr, "[sa-limits] matrices: no memory for %u more\n", n);
                return false;
            }
            std::memset(rdram + (block & 0x1FFFFFFFu), 0, static_cast<size_t>(n) * kMatrixLinkBytes);
            for (uint32_t i = 0; i < n; ++i)
            {
                const uint32_t link = block + i * kMatrixLinkBytes;
                const uint32_t first = rd32(kMatrixFreeHead + 0x48u);
                sa_guest::wr32(link + 0x48u, first);
                sa_guest::wr32(first + 0x44u, link);
                sa_guest::wr32(link + 0x44u, kMatrixFreeHead);
                sa_guest::wr32(kMatrixFreeHead + 0x48u, link);
            }
            return true;
        }
        template <uint32_t Fn>
        PS2_GUEST_CC void initMatrixHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t ra = GPR_U32(ctx, 31);
            const core::hook::CheckpointDefer defer(&runtime->eeScheduler()); // the list and its extension in one go
            if (!core::hook::callGuest(&ps2GameFunction<Fn>, Fn, ra, rdram, ctx, runtime))
                return;
            const size_t lines = gtasa::mapmods::modIplInstLines();
            if (lines == 0 || sa_env::off("SA_LIMITS_MODS") || sa_env::off("SA_POOLS_SCALE") || sa_env::off("SA_POOLS_MATRICES"))
                return;
            const int set = sa_env::intOr("SA_POOLS_MATRICES", 0);
            int64_t extra = std::min<int64_t>(static_cast<int64_t>(lines) + lines / 4 + 16, set > 1 ? set : kMatrixExtraCap);
            if (g_budgetLeft.load() < 0)
                g_budgetLeft.store(poolBudgetBytes());
            extra = std::min<int64_t>(extra, g_budgetLeft.load() / kMatrixLinkBytes);
            if (extra <= 0)
                return;
            if (!addMatrixLinks(static_cast<uint32_t>(extra), ra, rdram, ctx, runtime))
                return;
            g_budgetLeft.fetch_sub(extra * kMatrixLinkBytes);
            std::fprintf(stderr, "[sa-limits] matrices: %d + %d for the mods' content (%.2f MB heap)\n", 900, static_cast<int>(extra),
                         extra * kMatrixLinkBytes / 1048576.0);
        }
        // With every link held for good the allocator calls RemoveMatrix(NULL) (that corrupted the free list) and then looks at
        // the free list once more: the guard refills it there instead, 512 links at a time. SA_MATRIX_GUARD=0 keeps the game's way.
        constexpr uint32_t kMatrixRefill = 512, kMatrixRefillMax = 40; // at most 20480 links, 1.6 MB
        template <uint32_t Fn>
        PS2_GUEST_CC void removeMatrixHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (GPR_U32(ctx, 4) != 0u)
            {
                ps2GameFunction<Fn>(rdram, ctx, runtime);
                return;
            }
            static std::atomic<uint32_t> refills{0};
            const uint32_t ra = GPR_U32(ctx, 31);
            const core::hook::CheckpointDefer defer(&runtime->eeScheduler());
            if (refills.load() < kMatrixRefillMax && addMatrixLinks(kMatrixRefill, ra, rdram, ctx, runtime))
                std::fprintf(stderr, "[sa-limits] matrices: all held, %u more added (%u so far)\n", kMatrixRefill,
                             (refills.fetch_add(1) + 1u) * kMatrixRefill);
            else
                std::fprintf(stderr, "[sa-limits] matrices: all held and none to add, the game breaks\n");
            ctx->pc = ra;
        }

        // The class's operator new (a thunk that tail-jumps into CPool::New; the tail jump is a direct call in the
        // recompiled code, so CPool::New itself cannot be hooked): NULL = the pool is full.
        template <int I>
        PS2_GUEST_CC void poolNewHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t caller = GPR_U32(ctx, 31);
            ps2GameFunction<kPools[I].alloc>(rdram, ctx, runtime);
            // only when the New has run (pc back at the caller): a thunk whose New starts inside another recompiled function
            // (the routes' 0x4D64B0 ...) leaves through the dispatcher and the New runs after this returns
            if (ctx->pc == caller && GPR_U32(ctx, 2) == 0u)
                reportFull(I, caller, true);
        }
        template <int... Is>
        void hookPoolNews(PS2Runtime &runtime, std::integer_sequence<int, Is...>)
        {
            ((kPools[Is].alloc ? (void)runtime.replaceFunction(kPools[Is].alloc, &poolNewHook<Is>) : (void)0), ...);
        }

        // IsPedPointerValid(ped): the game's test of the slot against the constant 74, against the pool's size here
        PS2_GUEST_CC void isPedPointerValid(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t ped = GPR_U32(ctx, 4);
            const PoolView v = pool(kPedPool);
            const int32_t off = static_cast<int32_t>(ped - v.objects);
            bool ok = v.size > 0 && off >= 0 && off / 0x810 < v.size;
            if (ok && rd32(ped + 0xB0u) == 0u)
            {
                const uint32_t ra = GPR_U32(ctx, 31);
                SET_GPR_S32(ctx, 4, -1);
                ps2GameFunction<kFnFindPlayerPed>(rdram, ctx, runtime);
                ok = GPR_U32(ctx, 2) == ped;
                SET_GPR_U32(ctx, 31, ra);
            }
            setReturnU32(ctx, ok ? 1u : 0u);
            ctx->pc = GPR_U32(ctx, 31);
        }


        // ---- [sa] texture dictionary store guard (see the comment at the top) ----
        std::atomic<bool> g_txdGuard{true}; // SA_TXD_GUARD=0: the game's own code
        std::atomic<int> g_txdUsed{0}, g_txdSize{0};
        std::atomic<uint32_t> g_txdFullHits{0}, g_txdBadSlot{0}, g_txdBadDict{0}, g_txdDeduped{0}, g_txdKeptRefs{0};
        std::atomic<bool> g_txdRefs{true}; // SA_TXD_REFS=0: the game's own code
        std::atomic<bool> g_txdDedupe{true}; // SA_TXD_DEDUPE=0: AddTxdSlot always makes a new slot (the game's code)

        // CKeyGen::GetKey(name): the game's name hash of a dictionary (lower-cased CRC32 through the game's own table)
        uint32_t nameKey(const std::string &name)
        {
            uint32_t h = 0xFFFFFFFFu;
            for (const char ch : name)
            {
                const uint32_t c = static_cast<uint8_t>(std::tolower(static_cast<unsigned char>(ch)));
                h = (h >> 8) ^ rd32(kKeyGenTable + 4u * ((h ^ c) & 0xFFu));
            }
            return h;
        }

        std::string guestName(uint32_t addr)
        {
            std::string n;
            const uint32_t pa = addr & 0x1FFFFFFFu;
            for (uint32_t i = 0; i < 24 && inRam(pa + i, 1); ++i)
            {
                const char c = static_cast<char>(g_ram[pa + i]);
                if (!c)
                    break;
                n.push_back(c >= 32 && c < 127 ? c : '?');
            }
            return n;
        }

        // AddTxdSlot(name): the game's code unchanged; a full store is only counted and named (the first few)
        PS2_GUEST_CC void addTxdSlotHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc == kFnAddTxdSlot && g_txdDedupe.load(std::memory_order_relaxed))
            {
                // [sa] a name that has a slot already gets that slot (the callers FindTxdSlot first; two mods' lines / entries of one name
                // would otherwise take a second slot, and the store has no spare). The hash is the one the game stored at entry + 8.
                const PoolView v = poolAtGp(kTxdPoolGp);
                if (v.size > 0)
                {
                    const std::string nm = guestName(GPR_U32(ctx, 4));
                    const uint32_t key = nameKey(nm);
                    const uint32_t base = v.objects & 0x1FFFFFFFu;
                    const uint8_t *f = g_ram + (v.flags & 0x1FFFFFFFu);
                    for (int i = 0; i < v.size && nm != "*"; ++i) // "*": the game's placeholder dictionary, added again on purpose
                        if ((f[i] & 0x80u) == 0u && inRam(base + 12u * static_cast<uint32_t>(i), 12) && rd32(base + 12u * static_cast<uint32_t>(i) + 8u) == key)
                        {
                            if (g_txdDeduped.fetch_add(1) < 12u)
                            {
                                std::fprintf(stderr, "[sa-limits] AddTxdSlot(\"%s\"): the dictionary has slot %d already, no new slot (further ones are only counted)\n", nm.c_str(), i);
                                std::fflush(stderr);
                            }
                            SET_GPR_U32(ctx, 2, static_cast<uint32_t>(i));
                            ctx->pc = GPR_U32(ctx, 31);
                            return;
                        }
                }
            }
            if (ctx->pc == kFnAddTxdSlot && g_txdGuard.load(std::memory_order_relaxed))
            {
                const PoolView v = poolAtGp(kTxdPoolGp);
                if (v.size > 0 && countUsed(v) >= v.size)
                {
                    const uint32_t n = g_txdFullHits.fetch_add(1) + 1;
                    if (n <= 3u)
                    {
                        std::fprintf(stderr,
                                     "[sa-limits] texture dictionary slots full (%d of %d): \"%s\" gets no slot of its own (the dictionaries of mods "
                                     "share one stand-in entry; further names are not listed)\n",
                                     v.size, v.size, guestName(GPR_U32(ctx, 4)).c_str());
                        std::fflush(stderr);
                        if (n == 1u)
                            gtasa::diag::health::note("limits", "texture dictionary slots full (mods add dictionaries)");
                    }
                }
            }
            ps2GameFunction<kFnAddTxdSlot>(rdram, ctx, runtime);
        }

        // The game adds a user to a dictionary's parent when the dictionary has loaded, and RemoveTxd takes one off without
        // looking whether it ever had: a load that failed (no memory) or was cut off between the two halves of a big file took
        // a user of somebody else's. The parent's count fell below zero, so the next removal of any child deleted it while other
        // children and models still used it (issue 36). True: nothing is loaded in this slot, there is nothing to remove.
        bool keepParentUsers(const PoolView &v, int32_t slot, uint32_t ra)
        {
            if (v.size <= 0 || slot < 0 || slot >= v.size || (g_ram[(v.flags & 0x1FFFFFFFu) + slot] & 0x80u))
                return false;
            const uint32_t def = v.objects + 12u * static_cast<uint32_t>(slot);
            const int32_t parent = static_cast<int16_t>(rd32(def + 4u) >> 16);
            const bool empty = rd32(def) == 0u;
            if (parent < 0 || parent >= v.size || (!empty && ra != kRaRemoveHalfTxd))
                return false;
            g_txdKeptRefs.fetch_add(1);
            if (empty)
                return true;
            const uint32_t pdef = v.objects + 12u * static_cast<uint32_t>(parent), word = rd32(pdef + 4u);
            sa_guest::store<uint32_t>(g_ram, (pdef + 4u) & sa_guest::kKsegMask, true, (word & 0xFFFF0000u) | ((word + 1u) & 0xFFFFu)); // the game's code takes it off again
            return false;
        }

        // RemoveTxd(slot): a slot outside the store is the pool's neighbour memory, not a dictionary
        PS2_GUEST_CC void removeTxdHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc == kFnRemoveTxd && g_txdGuard.load(std::memory_order_relaxed))
            {
                const int32_t slot = static_cast<int32_t>(GPR_U32(ctx, 4));
                const PoolView v = poolAtGp(kTxdPoolGp);
                if (v.size > 0 && (slot < 0 || slot >= v.size))
                {
                    if (g_txdBadSlot.fetch_add(1) == 0u)
                    {
                        std::fprintf(stderr,
                                     "[sa-limits] RemoveTxd(%d) ignored: no such texture dictionary slot (the store has %d, %d in use), caller 0x%08x. "
                                     "Its dictionary was never given a slot - the store is full (mods add dictionaries)\n",
                                     slot, v.size, countUsed(v), GPR_U32(ctx, 31));
                        std::fflush(stderr);
                    }
                    ctx->pc = GPR_U32(ctx, 31); // a void function
                    return;
                }
            }
            if (ctx->pc == kFnRemoveTxd && g_txdRefs.load(std::memory_order_relaxed) &&
                keepParentUsers(poolAtGp(kTxdPoolGp), static_cast<int32_t>(GPR_U32(ctx, 4)), GPR_U32(ctx, 31)))
            {
                ctx->pc = GPR_U32(ctx, 31);
                return;
            }
            if (ctx->pc == kFnRemoveTxd)
                gtasa::rwcheck::noteTxdRemoved(ctx); // [sa] a later search in this dictionary names who removed it
            ps2GameFunction<kFnRemoveTxd>(rdram, ctx, runtime);
        }

        // RwTexDictionaryForAllTextures(dict, cb, data): the list of a pointer that cannot be a dictionary never ends
        PS2_GUEST_CC void texDictForAllHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc == kFnTexDictForAll && g_txdGuard.load(std::memory_order_relaxed))
            {
                const uint32_t dict = GPR_U32(ctx, 4);
                const uint32_t pa = dict & 0x1FFFFFFFu;
                if ((dict & 3u) != 0u || pa < ::gtasa::addr::kGuestRamLow || !inRam(pa, 0x10))
                {
                    if (g_txdBadDict.fetch_add(1) == 0u)
                    {
                        std::fprintf(stderr, "[sa-limits] RwTexDictionaryForAllTextures(0x%08x) ignored: not a dictionary, caller 0x%08x\n", dict,
                                     GPR_U32(ctx, 31));
                        std::fflush(stderr);
                    }
                    setReturnU32(ctx, dict);
                    ctx->pc = GPR_U32(ctx, 31);
                    return;
                }
            }
            ps2GameFunction<kFnTexDictForAll>(rdram, ctx, runtime);
        }


        // [sa] The text IPL files a map mod adds (docs/MODS_MAPS.md "More IPL files than the disc has"). The disc's gta.dat names 52 IPL files;
        // two tables of the loader are made for them and neither is checked:
        // - MODELS/CINFO.BIN (read by 0x58BFD0) has a list of model / entity patches per IPL file, taken by a running file number ($gp+0x1978).
        //   A mod's file has number 52 and up: its range is read from memory nobody wrote (from 64 on: behind the array), and the "patches"
        //   there go through any pointer: Proper Fixes + Urbanize (14 more files) cleared entries of two vtables, "guest fault ... JALR target 0x0".
        //   Files past the disc's have no patches.
        // - IplEntityIndexArrays, 40 places (the disc uses 30, one per file with `inst` lines): the 11th such file of the mods was written
        //   over the data behind it. Places from 40 on are kept here (the game stores the index as 16 bits).
        // SA_IPL_FILES=0: the game's own code.
        constexpr uint32_t kDiscIplFiles = 52u, kIplArrayPlaces = 40u;
        std::vector<uint32_t> g_moreIplArrays; // game thread only
        uint32_t g_iplFilesSkipped = 0;        // game thread only

        PS2_GUEST_CC void iplFilePatchesHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc == kFnIplFilePatches && rd32(kIplFileNumber) >= kDiscIplFiles)
            {
                if (g_iplFilesSkipped++ == 0u)
                    std::fprintf(stderr, "[sa-limits] IPL files past the disc's %u: no CINFO.BIN patches for them (SA_IPL_FILES)\n", kDiscIplFiles);
                ctx->pc = GPR_U32(ctx, 31); // a void function
                return;
            }
            ps2GameFunction<kFnIplFilePatches>(rdram, ctx, runtime);
        }

        // The game's function writes place 39 for us (it allocates the array), then the place gets its own array back.
        core::hook::WholeSite g_iplArraySite{"IPL entity array made", core::hook::WholeSite::Kind::Watch};
        PS2_GUEST_CC void iplArrayNewHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t index = rd32(kIplArrayCount);
            if (ctx->pc != kFnIplArrayNew || index < kIplArrayPlaces)
                return ps2GameFunction<kFnIplArrayNew>(rdram, ctx, runtime);
            constexpr uint32_t last = kIplArrayPlaces - 1u, lastPlace = kIplArrays + 4u * last;
            const uint32_t kept = rd32(lastPlace);
            sa_guest::writeIn<uint32_t>(g_ram, kIplArrayCount, last);
            core::hook::callWhole(g_iplArraySite, &ps2GameFunction<kFnIplArrayNew>, rdram, ctx, runtime);
            if (index == kIplArrayPlaces)
                std::fprintf(stderr, "[sa-limits] more than %u IPL files with placements: the rest of their entity arrays kept outside the game's table (SA_IPL_FILES)\n", kIplArrayPlaces);
            g_moreIplArrays.resize(index - kIplArrayPlaces); // a new game starts again from 0
            g_moreIplArrays.push_back(rd32(lastPlace));
            sa_guest::writeIn<uint32_t>(g_ram, lastPlace, kept);
            sa_guest::writeIn<uint32_t>(g_ram, kIplArrayCount, index + 1u);
            SET_GPR_U32(ctx, 2, index);
        }

        PS2_GUEST_CC void iplArrayGetHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t index = GPR_U32(ctx, 4);
            if (ctx->pc != kFnIplArrayGet || index < kIplArrayPlaces || index - kIplArrayPlaces >= g_moreIplArrays.size())
                return ps2GameFunction<kFnIplArrayGet>(rdram, ctx, runtime);
            SET_GPR_U32(ctx, 2, g_moreIplArrays[index - kIplArrayPlaces]);
            ctx->pc = GPR_U32(ctx, 31);
        }

        // [sa] IPLRANGE: a stream IPL slot keeps the pool places of its buildings and dummies as 16-bit numbers (first / last, +0x22..+0x28;
        // CIplStore::IncludeEntity writes them, RemoveIpl walks them). A pool grown past 32767 places for the mods' content (buildings: cap
        // 100000) hands a stream entity a place the range cannot hold: the slot's "last" turns negative, RemoveIpl walks nothing, and its
        // entities stay in the world when the file is dropped (on the next load they come twice, their far versions count every copy).
        // Before a stream file is read, a pool whose "last place given" (+0xC) is in the top part of that range starts its search for free
        // places from the bottom again, so the file's entities take low places. SA_IPL_RANGE=0: the game's own order.
        constexpr uint32_t kIplRangeTop = 32767u - 1024u; // a stream file has a few hundred entities
        uint32_t g_iplRangeResets = 0;                     // game thread only
        PS2_GUEST_CC void loadIplHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc == kFnLoadIpl)
                for (const uint32_t off : {0x830u, 0x838u}) // buildings, dummies
                {
                    const uint32_t pool = rd32(kGp + off);
                    if (!pool || rd32(pool + 8u) <= 32768u)
                        continue;
                    const uint32_t last = rd32(pool + 0xCu);
                    if (last != 0xFFFFFFFFu && last >= kIplRangeTop)
                    {
                        sa_guest::writeIn<uint32_t>(g_ram, pool + 0xCu, 0xFFFFFFFFu);
                        if (g_iplRangeResets++ == 0u)
                            std::fprintf(stderr, "[sa-limits] a pool past 32767 places: stream IPL entities kept below it (SA_IPL_RANGE)\n");
                    }
                }
            ps2GameFunction<kFnLoadIpl>(rdram, ctx, runtime);
        }

        // [sa] fn_003790D8 walks a circular list (head a0, sentinel a0+8, link at +0 of a node, the object 0x40 before the node)
        // calling a1(object, a2) until the callback returns 0 or the walk is back at the sentinel. A list that never gets back
        // to the sentinel (a node linking to itself or to an earlier node: 2026-11-27 freeze at pc 0x37911c) spins the game
        // thread for ever. This hook looks first (bounded, Floyd) and, for such a list, logs it once per head (nodes, objects,
        // caller) and returns without calling. SA_LIST_GUARD=0: the game's own code, nothing logged.
        std::atomic<bool> g_listGuard{true};
        std::atomic<uint32_t> g_listCycles{0}, g_listWalks{0};
        PS2_GUEST_CC void linkListForAllHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc == kFnLinkListForAll && g_listGuard.load(std::memory_order_relaxed))
            {
                const uint32_t head = GPR_U32(ctx, 4);
                const uint32_t sent = head + 8u;
                auto okNode = [](uint32_t n) {
                    const uint32_t pa = n & 0x1FFFFFFFu;
                    return (n & 3u) == 0u && pa >= ::gtasa::addr::kGuestRamLow && inRam(pa, 8);
                };
                g_listWalks.fetch_add(1, std::memory_order_relaxed);
                uint32_t slow = rd32(sent), fast = slow, steps = 0;
                bool bad = false;
                if (!okNode(head))
                    bad = true;
                while (!bad && fast != sent)
                {
                    if (!okNode(fast)) { bad = true; break; }
                    fast = rd32(fast);
                    if (++steps > 4096u) { bad = true; break; }
                    if (fast == sent) break;
                    if (!okNode(fast)) { bad = true; break; }
                    fast = rd32(fast);
                    slow = rd32(slow);
                    if (fast == slow && fast != sent) { bad = true; break; }
                }
                if (bad)
                {
                    const uint32_t n = g_listCycles.fetch_add(1) + 1u;
                    if (n <= 8u)
                    {
                        std::fprintf(stderr, "[sa-list] CYCLE #%u: list head 0x%08x (sentinel 0x%08x) caller ra=0x%08x callback 0x%08x data 0x%08x; walk:", n, head, sent,
                                     GPR_U32(ctx, 31), GPR_U32(ctx, 5), GPR_U32(ctx, 6));
                        uint32_t p = rd32(sent);
                        for (int i = 0; i < 12 && p != sent && okNode(p); ++i)
                        {
                            std::fprintf(stderr, " [%08x next %08x prev %08x obj %08x type %02x/%02x]", p, rd32(p), rd32(p + 4), p - 0x40u, rd8(p - 0x40u), rd8(p - 0x3Fu));
                            p = rd32(p);
                        }
                        std::fprintf(stderr, "\n");
                        std::fprintf(stderr, "[sa-list] head words:");
                        for (uint32_t o = 0; o < 0x20u; o += 4u)
                            std::fprintf(stderr, " +%x=%08x", o, rd32(head + o));
                        std::fprintf(stderr, "\n");
                        std::fprintf(stderr, "[sa-list] code addresses on the stack (the callers, some of them stale):"); // who passed a list that is none
                        for (uint32_t o = 0, k = 0; o < 0x200u && k < 14u; o += 4u)
                            if (const uint32_t w = rd32(GPR_U32(ctx, 29) + o); w >= ::gtasa::addr::kGuestRamLow && w < ::gtasa::addr::kRaScanEnd && (w & 3u) == 0u)
                                ++k, std::fprintf(stderr, " %x", w);
                        std::fprintf(stderr, "\n");
                        std::fflush(stderr);
                    }
                    setReturnU32(ctx, head);
                    ctx->pc = GPR_U32(ctx, 31);
                    return;
                }
            }
            ps2GameFunction<kFnLinkListForAll>(rdram, ctx, runtime);
        }

        // [sa] A clump that could not be made (no memory left for the copy: streaming at its limit, seen after teleports) is 0. The
        // game gives that 0 its animation data too: it writes a pointer near address 0 and sets a bit in "frame 0", through a pointer
        // nobody has set - into any block of the heap, whose size then is wrong, and later the allocator goes round for ever.
        PS2_GUEST_CC void animClumpInitHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc != kFnAnimClumpInit || GPR_U32(ctx, 4) != 0u)
                return ps2GameFunction<kFnAnimClumpInit>(rdram, ctx, runtime);
            static std::atomic<uint32_t> n{0};
            if (n.fetch_add(1) < 4u)
                std::fprintf(stderr, "[sa-list] no clump to give animations to (from 0x%08x)\n", GPR_U32(ctx, 31));
            ctx->pc = GPR_U32(ctx, 31);
        }

        // [sa] The bones' array of an animated model whose root frame has no child: 0 bones, so 0 bytes. MallocAlign(0, 64) can answer
        // with the END of its 64-byte block (one time in four), and RpAnimBlendClumpInit sets bit 3 in "bone 0" whatever the count (0x102328; 0x102C88 and
        // 0x102E40 / 0x102E8C do it again every frame): into the size of the next heap block. A map mod makes such models: it lists a
        // model as `anim` whose file, the disc's or its own, has a single frame. One bone's room is asked for instead, the count stays 0:
        // the model stands still and the bits land in its own block. Nothing runs behind the game's call (a checkpoint may cut it).
        // SA_ANIM_NOBONES=0: the game's own code.
        PS2_GUEST_CC void mallocAlignHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc == kFnMallocAlign && GPR_U32(ctx, 4) == 0u && GPR_U32(ctx, 31) == kRaBonesAlloc)
            {
                // SetNumberOfBones' frame (0x30) is on top, RpAnimBlendClumpInit's behind it: its $ra +0x20, its caller's $s1 +0x10
                const uint32_t init = GPR_U32(ctx, 29) + 0x30u, from = rd32(init + 0x20u), info = rd32(init + 0x10u);
                static std::vector<uint32_t> told; // (game thread) each model once
                if (told.size() < 64u && std::find(told.begin(), told.end(), info) == told.end())
                {
                    told.push_back(info);
                    int id = -1;
                    for (uint32_t i = 0; from == kRaClumpInstanceInit && i < kModelSlots && id < 0; ++i)
                        if (rd32(kModelInfoPtrs + 4u * i) == info)
                            id = static_cast<int>(i);
                    std::fprintf(stderr, "[sa-list] animated model %d has no moving part (from 0x%08x): it stands still\n", id, from);
                }
                SET_GPR_U32(ctx, 4, GPR_U32(ctx, 5));
            }
            ps2GameFunction<kFnMallocAlign>(rdram, ctx, runtime);
        }

        // ---- heap walk (game thread): core::limits::walkFreeList with kHeapShape ----
        core::limits::HeapStats freeList(uint32_t heap) { return core::limits::walkFreeList(heap, kHeapShape); }

        // ---- [sa] census (game thread): which ids are in use, the streaming info's bit fields ----
        struct CensusRange
        {
            uint32_t a = 0, b = 0;
        };
        std::string idCensus()
        {
            std::string out;
            char b[256];
            if (!g_ram)
                return "error no ram";
            uint32_t used = 0, last = 0, firstFree = 0xFFFFFFFFu;
            std::vector<CensusRange> free;
            for (uint32_t id = 0; id < kModelSlots; ++id)
            {
                if (rd32(kModelInfoPtrs + 4u * id))
                {
                    ++used;
                    last = id;
                }
                else
                {
                    firstFree = std::min(firstFree, id);
                    if (!free.empty() && free.back().b + 1 == id)
                        free.back().b = id;
                    else
                        free.push_back({id, id});
                }
            }
            std::snprintf(b, sizeof(b), "models: used=%u/%u free=%u first_free=%u last_used=%u free_ranges=%zu", used, kModelSlots, kModelSlots - used,
                          firstFree, last, free.size());
            out += b;
            if (gtasa::wideids::relocated()) // [sa] wide ids: a writer the pass missed would fill the game's old table; it must stay empty
            {
                uint32_t stray = 0;
                for (uint32_t id = 0; id < kModelSlots; ++id)
                    if (id - gtasa::wideids::kHandModelFirst >= gtasa::wideids::kHandModelCount) // (those four: sa_newids.cpp puts them there)
                        stray += rd32(gtasa::wideids::kOriginalModelInfoPtrs + 4u * id) != 0u;
                std::snprintf(b, sizeof(b), " relocated=0x%08x old_table_nonzero=%u", kModelInfoPtrs, stray);
                out += b;
                if (gtasa::wideids::kStreamingInfo != gtasa::wideids::kOriginalStreamingInfo)
                {
                    uint32_t sw = 0;
                    for (uint32_t w = 0; w < (20006u + ::gtasa::wideids::kTotalIdExtra) * 3u; ++w)
                        sw += rd32(gtasa::wideids::kOriginalStreamingInfo + 4u * w) != 0u;
                    std::snprintf(b, sizeof(b), " stream=0x%08x old_stream_nonzero=%u", gtasa::wideids::kStreamingInfo, sw);
                    out += b;
                }
            }
            for (size_t i = 0; i < free.size() && i < 16; ++i)
            {
                std::snprintf(b, sizeof(b), " [%u-%u]", free[i].a, free[i].b);
                out += b;
            }
            // streaming ids: per kind the entries that have data, the largest size field (sectors), the archives
            uint32_t perKind[8] = {}, maxSize[8] = {}, maxPos[8] = {};
            uint32_t perArchive[gtasa::wideids::kImageRelocCapacity] = {}, archMaxSize[gtasa::wideids::kImageRelocCapacity] = {}, archMaxPos[gtasa::wideids::kImageRelocCapacity] = {};
            for (uint32_t id = 0; id < kStreamIds; ++id)
            {
                const uint32_t e = kStreamInfo + 12u * id;
                const uint32_t packed = rd32(e + 8u);
                const uint32_t size = packed >> 20, pos = packed & 0xFFFFFu;
                if (!size)
                    continue;
                int k = 7;
                while (k > 0 && id < kIdBase[k])
                    --k;
                ++perKind[k];
                maxSize[k] = std::max(maxSize[k], size);
                maxPos[k] = std::max(maxPos[k], pos);
                const uint32_t a = rd8(e + 7u);
                if (a < kImageCapacity)
                {
                    ++perArchive[a];
                    archMaxSize[a] = std::max(archMaxSize[a], size);
                    archMaxPos[a] = std::max(archMaxPos[a], pos);
                }
            }
            out += " ;; stream_kinds(id base, ids with data, max size sectors, max position sectors):";
            for (int k = 0; k < 8; ++k)
            {
                std::snprintf(b, sizeof(b), " %s(0x%X,%u,%u,%u)", kIdKind[k], kIdBase[k], perKind[k], maxSize[k], maxPos[k]);
                out += b;
            }
            out += " ;; archives(ids with data, max size, max position):";
            for (uint32_t a = 0; a < kImageCapacity; ++a)
            {
                const uint8_t *nm = g_ram + kImageTable + 0x24u * a;
                if (!nm[0] && !perArchive[a])
                    continue;
                std::snprintf(b, sizeof(b), " %u:%.20s(%u,%u,%u)", a, reinterpret_cast<const char *>(nm), perArchive[a], archMaxSize[a], archMaxPos[a]);
                out += b;
            }
            const PoolView t = poolAtGp(kTxdPoolGp), c = poolAtGp(kColPoolGp);
            std::snprintf(b, sizeof(b), " ;; txd_slots=%d/%d ids=0x%X-0x%X next_kind(col)=0x%X col_slots=%d/%d ids=0x%X-0x%X next_kind(ipl)=0x%X", t.size ? countUsed(t) : -1,
                          t.size, kIdBase[1], kIdBase[1] + static_cast<uint32_t>(t.size) - 1u, kIdBase[2], c.size ? countUsed(c) : -1, c.size, kIdBase[2],
                          kIdBase[2] + static_cast<uint32_t>(c.size) - 1u, kIdBase[3]);
            out += b;
            std::snprintf(b, sizeof(b), " ;; hard_limits: size_field=12bit(4095 sectors) position_field=20bit(%u sectors) model_ids=%u txd_ids=%u col_ids=%u ipl_ids=%u",
                          1u << 20, kIdBase[1] - kIdBase[0], kIdBase[2] - kIdBase[1], kIdBase[3] - kIdBase[2], kIdBase[4] - kIdBase[3]);
            out += b;
            return out;
        }

        // the pools themselves are counted by core::limits (every 30 frames); the texture dictionary store is San Andreas' own
        void pollTxd()
        {
            if (const PoolView t = poolAtGp(kTxdPoolGp); t.size > 0)
            {
                g_txdSize.store(t.size);
                g_txdUsed.store(countUsed(t));
            }
        }

        // the main heap is walked by core::limits (every 60 frames); the small blocks' heap carved from it here
        void pollSmallHeap()
        {
            const core::limits::HeapStats small = freeList(kSmallHeap);
            if (small.ok)
                g_smallFree.store(small.free);
        }

        // ---- [sa] capacity rows: what is in use against what the game (or a store the mods layer enlarged) can hold ----
        // Sampled on the game thread (every 30 frames, the visible lists every frame for their peak); read by the `limits` command and
        // by F2 Game > Limits > Capacity in use (read-only rows, amber from 85 %, red when full). A capacity of 0 = not in force.
        enum Cap
        {
            kCapModelIds, kCapTxd, kCapCol, kCapNewCars, kCapNewObjects, kCapNewPeds, kCapExtraDir, kCapPtrSingle, kCapPtrDouble, kCapVisible, kCapLod,
            kCapInstances, kCapStream, kCapArchives, kCapCoronas, kCapHeap, kCapPools, kNumCaps
        };
        struct CapInfo
        {
            const char *key;   // settings key / `limits` token
            const char *label; // F2 row
            const char *help;
            bool kb;           // shown in MB (values are KB)
        };
        constexpr CapInfo kCaps[kNumCaps] = {
            {"model_ids", "Model ids", "Model slots in use. Mods that find no free slot are left out.", false},
            {"txd_slots", "Texture dictionary slots", "Texture file slots in use.", false},
            {"col_slots", "Collision file slots", "Collision file slots in use.", false},
            {"new_cars", "New vehicle models", "New car models added by mods.", false},
            {"new_objects", "New object models", "New objects added by mods.", false},
            {"new_peds", "New ped models", "Ped model entries added beyond the disc's 278.", false},
            {"extra_dir", "Extra objects directory", "Extra character and cutscene names in use.", false},
            {"ptr_single", "List nodes (single)", "Nodes of the world's sector lists for buildings, objects and peds. Scaled with the mods' map lines.", false},
            {"ptr_double", "List nodes (double)", "World list entries for large objects.", false},
            {"visible", "Visible entity list", "Entities the game draws in one frame (1000). The most seen is the peak; further ones are dropped.", false},
            {"lod_list", "Distant (LOD) list", "Distant building models drawn in one frame (1000).", false},
            {"rw_instances", "Built models (render objects)", "Models ready to draw. When full, some pop in again.", false},
            {"stream", "Model memory", "Streamed models and textures in memory against the budget (Graphics > Advanced > Model memory).", true},
            {"archives", "Archive table", "Game archives open.", false},
            {"coronas", "Coronas", "Light glows in use.", false},
            {"heap", "Game heap", "The game's main memory in use, models and pools included.", true},
            {"pools", "Fullest pool", "The fullest list of people, cars or objects right now.", false},
        };
        bool g_capsOn = true; // SA_LIMITS_CAPS=0: no capacity rows (the menu shows none, the limits command no caps)
        std::atomic<long> g_capUsed[kNumCaps], g_capCap[kNumCaps], g_capPeak[kNumCaps];
        std::string g_fullestPool = "-";
        std::mutex g_capNameMutex;

        void setCap(Cap c, long used, long cap)
        {
            g_capUsed[c].store(used);
            g_capCap[c].store(cap);
            if (used > g_capPeak[c].load())
                g_capPeak[c].store(used);
        }
        long capFree(Cap c) { return g_capCap[c].load() - g_capUsed[c].load(); }
        int capLevel(Cap c)
        {
            const long cap = g_capCap[c].load(), used = g_capUsed[c].load();
            if (cap <= 0)
                return 0;
            return used >= cap ? 2 : used * 100 >= cap * 85 ? 1 : 0;
        }
        std::string capText(Cap c)
        {
            const long cap = g_capCap[c].load(), used = g_capUsed[c].load();
            char b[96];
            if (cap <= 0)
            {
                std::snprintf(b, sizeof(b), "off");
                return b;
            }
            if (kCaps[c].kb)
                std::snprintf(b, sizeof(b), "%.1f / %.1f MB (%ld%%)", used / 1024.0, cap / 1024.0, used * 100 / cap);
            else
                std::snprintf(b, sizeof(b), "%ld / %ld (%ld%%)", used, cap, used * 100 / cap);
            std::string t = b;
            if (c == kCapPools)
            {
                std::lock_guard<std::mutex> lock(g_capNameMutex);
                t = g_fullestPool + " " + t;
            }
            return t;
        }

        // CLinkList<T> (+0 used head, +0xC used tail, +0x18 free head, +0x24 free tail; links {data, prev, next}): links in the list
        int linkCount(uint32_t list, uint32_t headOff, uint32_t tailOff)
        {
            int n = 0;
            uint32_t p = rd32(list + headOff + 8u);
            const uint32_t end = list + tailOff;
            while (p && p != end && n < 200000 && inRam(p & 0x1FFFFFFFu, 12))
            {
                ++n;
                p = rd32(p + 8u);
            }
            return n;
        }

        void pollCaps(bool full)
        {
            // the lists are sampled every frame (their count is the last frame's), the rest on the poll
            const long vis = static_cast<long>(rd32(kNumVisible)), lod = static_cast<long>(rd32(kNumVisibleLods));
            setCap(kCapVisible, vis, 1000);
            setCap(kCapLod, lod, 1000);
            if (!full)
                return;
            long used = 0;
            for (uint32_t id = 0; id < kModelSlots; ++id)
                used += rd32(kModelInfoPtrs + 4u * id) != 0u;
            setCap(kCapModelIds, used, kModelSlots);
            setCap(kCapTxd, g_txdUsed.load(), g_txdSize.load());
            if (const PoolView c = poolAtGp(kColPoolGp); c.size > 0)
                setCap(kCapCol, countUsed(c), c.size);
            const gtasa::newids::StoreUse cars = gtasa::newids::vehicleStoreUse(), objs = gtasa::newids::objectStoreUse(), peds = gtasa::newids::pedStoreUse();
            setCap(kCapNewCars, cars.used, cars.cap);
            setCap(kCapNewObjects, objs.used, objs.cap);
            setCap(kCapNewPeds, peds.used, peds.cap);
            const uint32_t dir = rd32(kGp + 0xD68u) & 0x1FFFFFFFu;
            if (dir && inRam(dir, 12))
                setCap(kCapExtraDir, static_cast<long>(rd32(dir + 8u)), static_cast<long>(rd32(dir + 4u)));
            setCap(kCapPtrSingle, core::limits::poolUsed(0), pool(0).size);
            setCap(kCapPtrDouble, core::limits::poolUsed(1), pool(1).size);
            const int used1 = linkCount(kInstances, 0x0u, 0xCu), free1 = linkCount(kInstances, 0x18u, 0x24u);
            setCap(kCapInstances, used1, used1 + free1);
            setCap(kCapStream, static_cast<long>(rd32(kStreamingUsed) / 1024u), static_cast<long>(rd32(kStreamingAvailable) / 1024u));
            int images = 0;
            for (uint32_t i = 0; i < kImageCapacity; ++i)
                images += rd8(kImageTable + 0x24u * i) != 0u;
            setCap(kCapArchives, images, static_cast<long>(kImageCapacity));
            const auto cs = lodlights::coronaStats();
            setCap(kCapCoronas, cs.used, cs.cap);
            const long heapKb = static_cast<long>((core::limits::heapEnd() - core::limits::heapStart()) / 1024u);
            if (heapKb > 0 && core::limits::heapFree() > 0)
                setCap(kCapHeap, heapKb - static_cast<long>(core::limits::heapFree() / 1024u), heapKb);
            int worst = -1;
            long worstPct = -1;
            for (int i = 0; i < kNumPools; ++i)
            {
                const int sz = pool(i).size;
                if (sz > 0 && core::limits::poolUsed(i) * 100L / sz > worstPct)
                {
                    worstPct = core::limits::poolUsed(i) * 100L / sz;
                    worst = i;
                }
            }
            if (worst >= 0)
            {
                setCap(kCapPools, core::limits::poolUsed(worst), pool(worst).size);
                std::lock_guard<std::mutex> lock(g_capNameMutex);
                g_fullestPool = kPools[worst].name;
            }
        }

        // ---- the `limits` line's parts of San Andreas (core::limits writes the rest) ----
        std::string afterBlocks()
        {
            char b[200];
            std::snprintf(b, sizeof(b), " small_free=%.2fMB stream=%.2f/%.2fMB streamcap=%.2fMB", g_smallFree.load() / 1048576.0,
                          rd32(kStreamingUsed) / 1048576.0, rd32(kStreamingAvailable) / 1048576.0, gtasa::drawdist::streamCapMb());
            return b;
        }

        std::string afterFrames()
        {
            if (!gtasa::texarena::enabled())
                return {};
            // [sa] stream= above counts only main-heap bytes: texture pixels in the arena are not charged; real = both
            uint32_t au = 0, af = 0, al = 0;
            gtasa::texarena::stats(au, af, al);
            char a[200];
            std::snprintf(a, sizeof(a), " arena=%.2f/%.2fMB stream_real=%.2fMB", au / 1048576.0, (au + af) / 1048576.0,
                          (rd32(kStreamingUsed) + au) / 1048576.0);
            return a;
        }

        std::string limitsTail()
        {
            std::string out;
            char b[256];
            std::snprintf(b, sizeof(b), " txd_slots=%d/%d%s%s%s%s", g_txdUsed.load(), g_txdSize.load(),
                          g_txdDeduped.load() ? (" deduped=" + std::to_string(g_txdDeduped.load())).c_str() : "",
                          g_txdFullHits.load() ? (" FULLx" + std::to_string(g_txdFullHits.load())).c_str() : "",
                          ((g_txdBadSlot.load() ? " bad_remove=" + std::to_string(g_txdBadSlot.load()) : std::string()) +
                           (g_txdKeptRefs.load() ? " kept_parent_users=" + std::to_string(g_txdKeptRefs.load()) : std::string()))
                              .c_str(),
                          g_txdBadDict.load() ? (" bad_dict=" + std::to_string(g_txdBadDict.load())).c_str() : "");
            out += b;
            std::snprintf(b, sizeof(b), " references=%d/%d/%d%s", g_refsUsed.load(), g_refsPeak.load(), g_refsSize.load(),
                          g_refsFullHits.load() ? (" FULLx" + std::to_string(g_refsFullHits.load())).c_str() : "");
            out += b;
            std::snprintf(b, sizeof(b), " loadedveh=%u/%u", rd32(wideids::kLoadedVehCountAddr), wideids::kLoadedVehCapacity);
            out += b;
            std::snprintf(b, sizeof(b), " cargrp=%ux%u pedgrp=%ux%u",
                          wideids::kCarGrpCapacity, wideids::kCarGrpMaxPerGroup,
                          wideids::kPedGrpCapacity, wideids::kPedGrpMembers);
            out += b;
            if (g_capsOn)
                out += " caps(used/cap/peak):";
            for (int c = 0; c < kNumCaps && g_capsOn; ++c)
            {
                std::snprintf(b, sizeof(b), " %s=%ld/%ld/%ld%s", kCaps[c].key, g_capUsed[c].load(), g_capCap[c].load(), g_capPeak[c].load(),
                              capLevel(static_cast<Cap>(c)) == 2 ? "!FULL" : capLevel(static_cast<Cap>(c)) == 1 ? "!near" : "");
                out += b;
            }
            return out;
        }

        // game thread, after core::limits counted the pools (every 30 frames) and walked the heap (every 60)
        void limitsPoll(uint64_t f, bool forCommand)
        {
            if (forCommand)
            {
                pollTxd(), pollRefs(), pollSmallHeap();
                if (g_capsOn)
                    pollCaps(true);
                return;
            }
            watchRefs();
            if (f % 30u == 0u)
                pollTxd(), pollRefs();
            if (g_capsOn)
                pollCaps(f % 30u == 1u); // after the pools were counted in the frame before
            if (f % 60u == 0u)
                pollSmallHeap();
        }

        void frame() { core::limits::frame(); }
    }

    uint32_t guestRamTop()
    {
        decideRam();
        return g_top;
    }

    uint32_t extraHeapBytes()
    {
        decideRam();
        return g_top > 0x02000000u ? g_top - 0x02000000u : 0u;
    }

    uint32_t heapBytes()
    {
        decideRam();
        const uint32_t start = core::limits::heapStart(), end = core::limits::heapEnd();
        return end > start ? end - start : kPs2HeapSize + extraHeapBytes(); // before the game made its heap: what it will get
    }

    int defaultExtraModelMemoryMb()
    {
        // Called while the settings are registered, before sa.ini is read. A computer with more than 8 GB: the most (+80), it is only
        // filled where the player goes. A phone, a tablet and a small computer start at +24 (13.2 -> 37.2 MB, 2.8 times the PS2's), and
        // autoRaiseFrame adds what a place needs (sa_drawdist.cpp).
        constexpr uint64_t kSmallMb = 8u * 1024u + 512u; // (0: unknown, taken as small)
        if (PS2_RAM_SIZE < 0x04000000u)
            return 0;
        return !platform::handheld() && platform::systemRamMb() > kSmallMb ? 80 : 24;
    }

    void install(PS2Runtime &runtime)
    {
        gtasa::diag::health::add("limits", "256 MB EE RAM, high pools, pool-full reports (SA_LIMITS=0, SA_RAM_MB=32: the PS2's)", true);
        g_ram = runtime.memory().getRDRAM();
        decideRam();
        core::limits::Game game;
        game.tag = "sa-limits";
        for (const PoolDef &p : kPools)
            game.pools.push_back({p.name, kGp + p.gpOffset, p.alloc != 0u});
        game.mainHeap = kMainHeap, game.heapShape = kHeapShape;
        game.fullToast = &fullToast;
        game.heapLowWhy = "; the game frees streamed models to make room";
        game.heapLowToast = [] { trainer::showToast(ui::gametext::trs(TR_NOOP("Game memory is running low. Fewer mods or a shorter draw distance help.")).c_str()); };
        game.heapLowToastDue = [] { return extraHeapBytes() != 0u; }; // the PS2-size heap is this full by design: nothing to lower there
        game.problem = [](const std::string &what, bool error) { error ? gtasa::diag::health::error("limits", what) : gtasa::diag::health::note("limits", what); };
        game.ready = [] { return trainer::guestAvailable(); };
        game.afterBlocks = &afterBlocks, game.afterFrames = &afterFrames, game.tail = &limitsTail, game.poll = &limitsPoll;
        game.answer = [](const std::string &args) { return args == "ids" ? idCensus() : std::string(); };
        game.reset = [] {
            for (int c = 0; c < kNumCaps; ++c)
                g_capPeak[c].store(0);
            g_refsPeak.store(0), g_refsFullHits.store(0);
        };
        core::limits::install(runtime, std::move(game)); // `limits`, SA_LIMITS
        if (sa_env::off("SA_LIMITS_CAPS"))
            g_capsOn = false;
        if (extraHeapBytes())
        {
            runtime.replaceFunction(kFnMalloc, &mallocHook);
            runtime.replaceFunction(kFnHeapInit, &heapInitHook);
        }
        else
            runtime.replaceFunction(kFnHeapInit, &heapInitHook); // only reads the heap's place
        if (level() > 0 || gtasa::mapmods::enabled())
        {
            runtime.replaceFunction(kFnInitMatrixArray, &initMatrixHook<kFnInitMatrixArray>);
            if (!sa_env::off("SA_MATRIX_GUARD"))
                runtime.replaceFunction(kFnRemoveMatrix, &removeMatrixHook<kFnRemoveMatrix>);
            hookPoolCtors(runtime, std::make_integer_sequence<int, kNumPools>{});
            if (kPools[kPedPool].size[level()] != kPools[kPedPool].size[0])
                runtime.replaceFunction(kFnIsPedPointerValid, &isPedPointerValid);
        }
        if (sa_env::off("SA_TXD_GUARD"))
            g_txdGuard.store(false);
        if (sa_env::off("SA_TXD_REFS"))
            g_txdRefs.store(false);
        if (sa_env::off("SA_LIST_GUARD"))
            g_listGuard.store(false);
        else
        {
            runtime.replaceFunction(kFnLinkListForAll, &linkListForAllHook);
            runtime.replaceFunction(kFnAnimClumpInit, &animClumpInitHook);
        }
        if (sa_env::defaultOn("SA_ANIM_NOBONES"))
            runtime.replaceFunction(kFnMallocAlign, &mallocAlignHook);
        if (sa_env::defaultOn("SA_IPL_RANGE"))
            runtime.replaceFunction(kFnLoadIpl, &loadIplHook);
        if (sa_env::defaultOn("SA_IPL_FILES"))
        {
            runtime.replaceFunction(kFnIplFilePatches, &iplFilePatchesHook);
            runtime.replaceFunction(kFnIplArrayNew, &iplArrayNewHook);
            runtime.replaceFunction(kFnIplArrayGet, &iplArrayGetHook);
        }
        if (sa_env::off("SA_TXD_DEDUPE"))
            g_txdDedupe.store(false);
        else
        {
            runtime.replaceFunction(kFnAddTxdSlot, &addTxdSlotHook);
            runtime.replaceFunction(kFnRemoveTxd, &removeTxdHook);
            runtime.replaceFunction(kFnTexDictForAll, &texDictForAllHook);
        }
        if (sa_env::defaultOn("SA_LIMITS_REPORT"))
        {
            hookPoolNews(runtime, std::make_integer_sequence<int, kNumPools>{});
            trainer::addFrameCallback(&frame);
        }
        runtime.replaceFunction(kFnRefsInit, &refsInitHook);
        runtime.replaceFunction(kFnVehKindNew, &vehKindNewHook);
        std::fprintf(stderr, "[sa-limits] EE RAM %d MB (SA_RAM_MB), pools %s (SA_LIMITS=%d): peds %d, vehicles %d, objects %d, buildings %d\n",
                     core::limits::ramMb(), level() == 0 ? "as on the PS2" : level() == 1 ? "raised" : "high", level(),
                     kPools[kPedPool].size[level()], kPools[kVehPool].size[level()], kPools[kObjPool].size[level()], kPools[5].size[level()]);
    }

    void registerSettings()
    {
        const settings::Rows gameLimits{"Game", "Limits"}, gameCapacityInUse{"Game", "Capacity in use"}; // util/settings_rows.h
        // [sa] 0.1.3 (user, 2026-12-23): no rows for these two. Everybody runs 256 MB (the block is lazily committed, so it only costs
        // what the game fills; decideRam() goes down to 128 by itself where the system cannot give it) and the high pools. What an older
        // sa.ini says about them is dropped. SA_RAM_MB and SA_LIMITS stay for tests and reports.
        core::limits::Rows rows; // core/limits/limits.h
        rows.ram.env = "SA_RAM_MB", rows.ram.def = core::limits::defaultRamMb();
        rows.level.env = "SA_LIMITS", rows.level.def = 2;
        core::limits::registerSettings(rows);
        settings::retireKeys({"game.ram_mb", "game.limits"});
        settings::Spec s;

        // [sa] Read-only "Capacity in use" rows: live numbers, amber from 85 %, red when full (SA_LIMITS_CAPS=0: none)
        if (sa_env::off("SA_LIMITS_CAPS"))
            g_capsOn = false;
        for (int c = 0; c < kNumCaps && g_capsOn; ++c)
        {
            // an Action row: no value, nothing in sa.ini: a number that is read
            s = gameCapacityInUse.spec(std::string("limits.use.") + kCaps[c].key, kCaps[c].label, kCaps[c].help,
                                       settings::Type::Action);
            s.readout = [c] { return capText(static_cast<Cap>(c)); };
            s.readoutLevel = [c] { return capLevel(static_cast<Cap>(c)); };
            s.helpExtra = [c] {
                char b[96];
                std::snprintf(b, sizeof(b), "%ld%s", g_capPeak[c].load(), kCaps[c].kb ? " KB" : "");
                std::string t = ui::gametext::tagged("Most seen this run: {0}.", {b});
                if (const int mb = core::limits::ramMb(); c == kCapHeap && mb < core::limits::defaultRamMb())
                    t += " " + (sa_env::isNonEmpty("SA_RAM_MB") ? ui::gametext::tagged("SA_RAM_MB gives this run {0} MB of game memory.", {std::to_string(mb)})
                                                                : ui::gametext::tagged("This device was short of memory at the start, so the game runs with {0} MB instead of 256.", {std::to_string(mb)}));
                return t;
            };
            settings::add(s);
        }
    }
}
