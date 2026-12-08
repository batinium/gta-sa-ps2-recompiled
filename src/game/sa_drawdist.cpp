// [sa] Draw distance and LOD distance control (SLUS_209.46 v1.03).
//
// How the game decides what to draw (CRenderer, found in the ELF; $gp = 0x66B0F0):
// - CCamera::Process (0x21C780, at 0x21DFD0..0x21E014) sets TheCamera.LODDistMultiplier (0x6FE620) = 70 / FOV, copies
//   it to GenerationDistMultiplier (0x6FE624, ped and car generation), then multiplies LODDistMultiplier by
//   CRenderer::ms_lodDistScale (0x66659C). On the PC that scale is the menu's draw distance; on the PS2 nothing writes
//   it (1.0 from the ELF's data).
// - CRenderer::SetupEntityVisibility (0x271260): an entity is drawn while its distance (+ a fade band of 20 units, more
//   for big draw distances) is below min(model draw distance x LODDistMultiplier, far clip + bounding radius), else its
//   LOD is. The streaming code that requests models ahead (0x2C08B0, 0x2C5880) uses the same multiplier.
// - The far clip is the time cycle's (CTimeCycle current far clip 0x706804, fog start 0x706808), set on the scene's
//   RwCamera in the render loop (RwCameraSetFarClipPlane 0x33DC08 called at 0x246838). CRenderer::ConstructRenderList
//   (0x26F490) copies the camera's far plane to ms_fFarClipPlane (0x66B99C) and scans the world sectors up to it.
//
// What this does (each switch keeps the old behaviour at 100%):
// - LOD distance %: ms_lodDistScale = the setting / 100 before each ConstructRenderList (so in the next CCamera::Process).
//   Every model's draw distance and LOD switch moves out (Project2DFX's "draw distance" on the PC). Ped / car generation
//   distances (GenerationDistMultiplier) are not changed.
// - View distance %: the time cycle's far clip x the setting / 100 when the render loop sets it (only that call, by its
//   return address); fog start unchanged, so the fog spreads over the longer range and still hides the far edge.
// - Render list bounds: the visible entity lists (0x703BC0, count $gp+0x8B0, and 0x704B80, $gp+0x8B4, 1000 entries each)
//   and the LOD render list in the scratchpad (0x70000018..0x70002000, pointer $gp+0x8CC, 8 bytes an entry) are never
//   checked by the game (the invisible list is: 149, at 0x272AF0). More distance = more entities, so the adders
//   (AddEntityToRenderList 0x271130, AddToLodRenderList 0x273CF0) drop an entity when its list is full instead of
//   writing past the end. Not reached at 100% in any scene measured.
// - Streaming guard: CStreaming::MakeSpaceFor (0x2C5670) removes least-used models while ms_memoryUsed ($gp+0xD1C) +
//   the new model's size would pass ms_memoryAvailable ($gp-0x42E8, 13.23 MB once the game has started); when no model can be removed it
//   deletes the models behind the camera (DeleteRwObjectsBehindCamera 0x2C5C20) - turning round then shows them
//   streaming in again. When that happens with the LOD distance above 100%, the guard pulls the LOD scale back towards
//   100% for a few seconds and lets it out again slowly.
// - Model memory (vegetation / building pop-in when the camera turns): the game sets ms_memoryAvailable to 13.23 MB at
//   start-up, and in Grove Street / Jefferson the models around the player need ~14.9 MB, so ms_memoryUsed sits at the
//   budget and every camera turn makes MakeSpaceFor drop the least recently used models (those out of view) and stream
//   them in again when they come back into view, fading in from alpha 0 (CBaseModelInfo +0x0C). Measured with a 10 s
//   camera turn at 30 fps: 248-276 models removed (RemoveLeastUsedModel 0x2C5260), 5-6 fading in at once; with the
//   budget at 16 MB: 0-5 removed, 14.7-14.9 MB used. The setting adds MB to the game's own value. operator new
//   (0x101A00) already frees streamed models (MakeSpaceFor, up to 10 tries) when the heap is short, so a bigger budget
//   costs heap headroom, not a crash path of its own. Default: the game's own.
// - Heap cap (budgetFrame, SA_STREAM_CAP=0 = off): the budget never exceeds (heap - 13 MB - headroom) / 1.04 (the heap holds 1.04 bytes per
//   streamed byte + ~13 MB of the game's own objects) and is held each frame where the heap keeps SA_STREAM_HEADROOM MB (24 with a heap of
//   96 MB or more, else 4; with SA_STREAM_CAP=0: 4)
//   free for everything that is not a streamed model; counters split MakeSpaceFor's callers (the streamer's budget vs
//   the allocators with the heap full) and count what the heap-full calls removed.
//
// SA_DRAWDIST=0: nothing hooked. SA_LOD_DIST / SA_VIEW_DIST (percent) and SA_MODEL_MEM (MB) override the settings,
// SA_STREAM_HEADROOM=0 lets the budget fill the heap as before,
// SA_DRAWDIST_GUARD=0 turns the guard off, SA_ALPHA_LIST=n sizes the transparent entity list (200 = the game's; 1000 by
// default since more distance means more foliage in it). Control channel: `drawdist` (state and counters), `drawdist reset` (clear the maxima).
#include "game/sa_wideids.h" // [sa] wide ids: the model-info table's address
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "util/atomic_util.h" // [sa] storeZero / atomicMax (the counters of the state line)
#include "game/sa_drawdist.h"
#include "game/sa_hook.h" // [sa] sa_hook::replace
#include "game/sa_addr.h" // [sa] game addresses (stage 4: the named constants of this file)
#include "game/sa_guest.h" // guest RAM readers (inSpan / load / store)
#include "game/sa_texarena.h"
#include "game/sa_diag.h" // [sa] plugin health (docs/REPORTING.md)
#include "game/sa_limits.h"
#include "game/sa_newids.h" // [sa] SA_MEMPROBE: which ids a mod owns

#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "util/settings_rows.h" // settings::Rows
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace gtasa::drawdist
{
    namespace
    {
        using namespace ::gtasa::addr::worldrender::drawdist; // [sa] its game addresses: src/game/sa_addr.h
        std::atomic<uint32_t> g_rwCamera{0}; // the scene's RwCamera (seen by the far clip hook)
        constexpr uint32_t kStreamIds = 32768u;                 // streaming ids (models, then txds at 0x3AE8, ...)

        constexpr uint32_t kModelInfoPtrs = ::gtasa::wideids::kModelInfoPtrs;  // CModelInfo::ms_modelInfoPtrs
        constexpr uint32_t kLodListBase = ::gtasa::wideids::kScratchLod;
        constexpr uint32_t kLodListEnd = ::gtasa::wideids::kScratchLod + ::gtasa::wideids::kScratchLodCapacity * ::gtasa::wideids::kScratchLodStride;
        bool renderlistsWideOn()
        {
#if defined(SA_RENDERLISTS_WIDE) && SA_RENDERLISTS_WIDE == 0
            return false;
#else
            return sa_env::defaultOn("SA_RENDERLISTS_WIDE");
#endif
        }
        int g_visibleCap = static_cast<int>(std::min(::gtasa::wideids::kVisListCapacity, ::gtasa::wideids::kLodListCapacity));
        uint32_t g_lodListEnd = kLodListEnd;
        constexpr int kAlphaListGame = 200;
        constexpr int kRwInstancesGame = 1000;

        uint8_t *g_ram = nullptr;
        PS2Runtime::RecompiledFunction g_origConstruct = nullptr, g_origAddEntity = nullptr, g_origAddLod = nullptr,
                                       g_origFarClip = nullptr, g_origBehind = nullptr, g_origListInit = nullptr,
                                       g_origListInsert = nullptr, g_origRemoveLru = nullptr, g_origMakeSpace = nullptr,
                                       g_origHeapExhausted = nullptr, g_origHeapFreeCore = nullptr, g_origMoveMemory = nullptr, g_origHeapAlloc = nullptr, g_origStreamRead = nullptr, g_origRequestModel = nullptr, g_origRemoveModel = nullptr,
                                       g_origNewArray = nullptr;
        int g_heapCheckEvery = 0, g_heapGuardRuns = 150;
        bool g_heapMove = true;
        bool g_paranoid = false; // SA_HEAPCHECK=-1: a walk before and after every heap alloc / free / move (finds the call after which the heap is bad)
        uint32_t g_cleanRa = 0, g_cleanKind = 0, g_cleanFrame = 0; // SA_HEAPMOVE=0: MoveMemory (0x100FD0) moves nothing // [sa] SA_HEAPCHECK / SA_HEAPGUARD (heap diagnostics below)
        void heapCheckNow(const char *why, bool force);
        struct StreamReadEv
        {
            uint32_t dest, bytes, lsn, frame;
        };
        constexpr uint32_t kReadN = 256u;
        StreamReadEv g_reads[kReadN];
        uint32_t g_readAt = 0;
        struct PendingMove
        {
            uint32_t p, nb, size, ra;
        };
        std::vector<PendingMove> g_pendMoves;
        bool g_moveScan = false;
        uint32_t g_moveScans = 0, g_staleFound = 0;
        bool g_moveShared = false; // SA_HEAPMOVE_SHARED=1 (experiment, see above)
        uint32_t g_moveRefs = 2; // SA_HEAPMOVE_REFS: references a block may have and still be moved
        bool g_heapEscalate = true; // SA_HEAPFREE=0 off
        uint32_t g_movedShared = 0;
        uint32_t refsTo(uint32_t p);
        void evCovering(uint32_t addr);
        void moveScanFrame();
        void heapTrace();
        // [sa] SA_MEMPROBE=1 (see probeReport): read-only attribution of the guest heap and the streaming memory
        bool g_probe = false;
        std::atomic<int> g_probeWant{0};
        std::mutex g_probeMu;
        std::string g_probeOut;
        void probeAlloc(uint8_t *rdram, R5900Context *ctx, uint32_t heap, uint32_t size);
        void probeFree(uint32_t pay);
        void probeMove(uint32_t from, uint32_t to);
        void probeReport();
        std::vector<uint32_t> g_probeReqAll, g_probeReq, g_probeReReq, g_probeLruOut, g_probeOtherOut; // per streaming id, cumulative
        std::atomic<uint32_t> g_lruRemoved{0};
        // [sa] streaming / heap counters: MakeSpaceFor calls for the budget (stream) and from operator new (heap full), the
        // models and behind-camera deletions those heap calls caused, operator new's give-up calls
        std::atomic<uint32_t> g_makeSpaceStream{0}, g_makeSpaceHeap{0}, g_lruHeap{0}, g_behindHeap{0}, g_heapExhausted{0};
        bool g_inHeapMakeSpace = false; // game thread
        // [sa] streaming thrash (see thrashFrame): the frame (g_frames) a model was taken out by RemoveLeastUsedModel, so a request
        // for it soon after shows the budget is too small for what is in view
        std::vector<uint32_t> g_lruOutAt; // per streaming id, 0 = not recently
        std::vector<uint16_t> g_reRequest; // per streaming id: asked for again after a least-used removal (since the last heap trace line)
        bool g_inLru = false;             // game thread: inside RemoveLeastUsedModel
        uint32_t g_frameNo = 0;           // game thread: ConstructRenderList calls
        int g_thrashScore = 0;            // game thread: re-requests in the last frames, decaying
        std::atomic<uint32_t> g_thrash{0}, g_thrashSteps{0};
        std::atomic<bool> g_thrashGuard{false}; // SA_DRAWDIST_THRASH=1 / `drawthrash 1`: the guard reacts to it (default: counted only)
        constexpr uint32_t kThrashFrames = 30; // re-requested within this many frames of its removal: thrash
        // [sa] heap headroom (SA_STREAM_HEADROOM, MB; 0 = off): the budget is held at what the heap has room for, so streamed
        // models stop short of the last MB of the heap instead of filling it (see budgetFrame)
        // [sa] SA_STREAM_CAP (default on): the budget never exceeds what the heap can hold, (heap - kHeapFixedMb - headroom) / kHeapPerStream, and
        // the headroom is 24 MB (was 4). Measured (MOD_MEMORY_MEASURE.md): heap in use = 1.04 x streamed bytes + ~13 MB of the game's own
        // objects, so a 93 MB budget in the 119 MB heap left ~13 MB free before any fragmentation (the 80 -> 0.57 MB free collapse and the
        // freeze in the allocators' endless retry). SA_STREAM_CAP=0: the old headroom (4 MB, SA_STREAM_HEADROOM) and no formula.
        std::atomic<int> g_headroomMb{-1}; // MB kept free; -1 = auto: 24 with a heap of 96 MB or more (RAM 128 / 256), else 4 (the 55 MB heap of RAM 64 has no room for more)
        std::atomic<bool> g_streamCapOn{true};
        std::atomic<bool> g_hardCapOn{true}; // [sa] SA_STREAM_HARD_CAP=0 off: proactively evict streamed models when heap free < headroom or stream > budget
        std::atomic<uint32_t> g_streamCapBytes{0}; // the formula's result for this heap (set each frame)
        std::atomic<uint32_t> g_hardCapEvicts{0}, g_overlayEvicts{0};
        constexpr double kHeapFixedMb = 13.0, kHeapPerStream = 1.04;
        int headroomMb()
        {
            const int h = g_headroomMb.load();
            if (h >= 0)
                return h;
            return g_streamCapOn.load() && limits::heapBytes() >= 96u * 1048576u ? 24 : 4;
        }
        std::atomic<uint32_t> g_heapFree{0}, g_heapLargest{0}, g_budgetTarget{0}, g_cappedFrames{0};
        std::atomic<int> g_extraMb{0};     // graphics.model_memory: MB added to the game's streaming budget
        // [sa] Model memory, what is really used: the setting is a request. The effective extra is min(max(setting, auto raise), what the
        // RAM mode / heap holds), further held by the heap headroom; `modelMemoryNote()` tells the menu and the log which one it is.
        std::atomic<int> g_autoMb{0};         // raised by the game itself while the budget is the limit (autoRaiseFrame)
        std::atomic<bool> g_autoOn{true};     // graphics.model_memory_auto / SA_MODEL_MEM_AUTO
        std::atomic<int> g_capMb{0};          // what the RAM mode allows (set each frame)
        std::atomic<int> g_effMb{0};          // extra MB in force after the cap and the headroom (set each frame)
        std::atomic<uint32_t> g_boundFrames{0}; // frames the budget was full and models were being dropped and re-requested (memory-bound)
        std::atomic<int> g_autoRaises{0};
        std::atomic<bool> g_heapBound{false}; // the heap headroom, not the setting, holds the budget
        bool g_loggedBudget = false;
        // [sa] Streaming residency / request latency (diagnostic, game thread writes). CStreamingInfo is 12 bytes at 0x7C3C70 + id * 12,
        // the load state in the low 3 bits of the byte at +6 (0 not loaded, 1 loaded, 2 requested, 3 / 4 being read).
        constexpr uint32_t kStreamInfo = ::gtasa::wideids::kStreamingInfo;
        constexpr uint32_t kScanIds = 26000u;
        struct PendingReq
        {
            uint32_t id, frame;
            int64_t ms;
        };
        std::vector<PendingReq> g_pending;
        std::atomic<uint32_t> g_reqNew{0}, g_reqDone{0}, g_reqDropped{0}, g_latMaxFrames{0}, g_pendNow{0}, g_oldestPendFrames{0};
        std::atomic<uint64_t> g_latSumFrames{0}, g_latSumMs{0};
        std::atomic<uint32_t> g_latMaxMs{0};
        std::atomic<int> g_resVeh{0}, g_resPed{0}, g_resMdl{0}, g_resTxd{0}, g_pendVeh{0}, g_pendPed{0}, g_pendMdl{0}, g_pendTxd{0};
        uint32_t g_gameBudget = 0;         // the game's own ms_memoryAvailable (set once at start-up)
        uint32_t g_written = 0;            // what this wrote last (0: nothing)
        std::atomic<uint32_t> g_budgetNow{0};
        int g_alphaListSize = 1000; // SA_ALPHA_LIST (entries of m_alphaEntityList; 200 = the game's)
        bool g_alphaExtra = true;   // SA_ALPHA_EXTRA=0: keep underwater (100) and list3 (50) at game size
        int g_rwInstancesSize = 8000; // SA_RW_INSTANCES (entries of ms_rwObjectInstances; 0 or 1000 = the game's 1000)
        std::atomic<int> g_alphaUsed{0}, g_maxAlphaUsed{0}, g_alphaCap{kAlphaListGame};
        std::atomic<uint32_t> g_alphaFull{0}, g_alphaFullUw{0};

        std::atomic<int> g_lodPct{100}, g_farPct{100};
        std::atomic<bool> g_guardOn{true};
        float g_baseLodScale = 1.0f; // the ELF's ms_lodDistScale (read once)
        bool g_haveBase = false;

        // guard state (game thread)
        float g_guardFrac = 1.0f;    // share of (LOD scale - 1) let through
        int g_guardHold = 0;         // frames before it may let out again
        std::atomic<float> g_lodEff{1.0f};

        // counters (game thread writes, control thread reads)
        std::atomic<int> g_visible{0}, g_visibleLods{0}, g_invisible{0}, g_lodList{0}, g_fading{0};
        std::atomic<int> g_maxFading{0}, g_maxVisible{0}, g_maxVisibleLods{0}, g_maxInvisible{0}, g_maxLodList{0};
        std::atomic<uint32_t> g_memUsed{0}, g_memAvail{0}, g_maxMemUsed{0};
        std::atomic<uint32_t> g_droppedEntities{0}, g_droppedLods{0}, g_behindCamera{0}, g_guardSteps{0};
        std::atomic<float> g_farClip{0.0f}, g_lodMult{0.0f};
        std::atomic<uint64_t> g_frames{0};

        bool inRam(uint32_t a, uint32_t n) { return sa_guest::inSpan(a, n); }
        uint32_t rd32(uint32_t a) { return sa_guest::load<uint32_t>(g_ram, a & sa_guest::kKsegMask, inRam(a & sa_guest::kKsegMask, 4)); }
        float rdf(uint32_t a) { return sa_guest::asFloat(rd32(a)); }
        void wrf(uint32_t a, float f) { sa_guest::store(g_ram, a, inRam(a, 4), f); }
        using sa_atomic::atomicMax; // src/util/atomic_util.h

        float userLod() { return std::clamp(g_lodPct.load(), kMinPercent, kMaxPercent) / 100.0f; }
        float userFar() { return std::clamp(g_farPct.load(), kMinPercent, kMaxPercent) / 100.0f; }

        // The LOD scale this frame: the setting, pulled towards 1.0 by the streaming guard (only above 1.0)
        float effectiveLod()
        {
            const float u = userLod();
            if (u <= 1.0f || !g_guardOn.load())
                return u;
            return 1.0f + (u - 1.0f) * g_guardFrac;
        }

        // [sa] Streaming thrash: with the model budget full (Model memory at its heap-headroom cap, LOD distance 300 %) a load
        // makes RemoveLeastUsedModel drop another model, and when that one is in view it is asked for again at once. A model
        // requested within kThrashFrames of its LRU removal is counted (`drawdist` thrash=); measured standing in Grove Street at
        // night with the budget full: 9 in 5 s after turning round, 0 standing still. With SA_DRAWDIST_THRASH=1 (or
        // `drawthrash 1`) a few in a short time also pull the LOD scale in like a deletion behind the camera does.
        void thrashFrame()
        {
            g_thrashScore = g_thrashScore * 15 / 16; // ~ the last 16 frames
            if (g_thrashScore >= 4 * 16 && g_guardOn.load() && g_thrashGuard.load() && userLod() > 1.0f && g_guardFrac > 0.0f)
            {
                g_guardFrac = std::max(0.0f, g_guardFrac - 0.1f);
                g_guardHold = 300; // ~5 s at 60 fps before it lets out again
                g_thrashSteps.fetch_add(1);
                g_thrashScore = 0;
            }
        }

        void guardFrame()
        {
            if (g_guardHold > 0)
                --g_guardHold;
            else if (g_guardFrac < 1.0f)
                g_guardFrac = std::min(1.0f, g_guardFrac + 1.0f / 600.0f); // back out over ~10 s at 60 fps
        }

        // [sa] what the RAM mode allows as Model memory (MB): 256 MB: +160, 128: +80, 64: +28, 32: +6
        int ramCapMb()
        {
            const uint32_t heapExtra = limits::extraHeapBytes();
            return heapExtra >= 0x0E000000u ? kMaxExtraMb : heapExtra >= 0x06000000u ? kMaxExtraMb128 : heapExtra ? kMaxExtraMb64 : kMaxExtraMbPs2Ram;
        }

        // The streaming budget: the game's own value + the setting. The game sets ms_memoryAvailable once at start-up (13.23 MB
        // of the 25.6 MB in the ELF's data); anything else found there than what was written last is the game's.
        // [sa] Heap headroom: streamed models and everything else (peds, cars, collision, animations, tasks, the read buffers)
        // share one heap, and the budget is only a number. Measured (64 MB, raised pools, density 300%): everything that is
        // not a streamed model takes ~10.5 MB of the 55.3 MB heap, so streamed + free stays ~44.8 MB and +28 MB (41.2 MB)
        // leaves ~3.6 MB free when full (+24: ~7.6 MB). When the rest grows (mods, spawns, a smaller heap) the budget passes
        // what the heap holds and allocations that do not fit go through the allocators' emergency path (MakeSpaceFor from
        // 0x1005E0..0x101A00: 250 KB of least-used models per try, then DeleteRwObjectsBehindCamera when none can go, then
        // 0x244530): models dropped in the middle of a frame's work, the models behind the camera deleted. So each frame the
        // budget is held at min(game + setting, used + heap free - headroom): the streamer makes room itself (least-used
        // models, before a load) and the heap keeps `headroom` MB for the rest. Never below the game's own budget.
        // [sa] Proactively evict least-used streamed models until ms_memoryUsed <= targetBudget and heapFree >= minFreeBytes.
        // The game's MakeSpaceFor(size) stops if RemoveLeastUsedModel returns 0 and only runs when CStreaming loads a model;
        // lowering ms_memoryAvailable alone never trims an already-overshot stream or frees headroom before an overlay load.
        // [sa] Guest calls a hook makes before the guest function it replaced (entry hooks: ConstructRenderList, LoadOverlay, the heap's
        // exhausted handler). A guest call can run into an EE checkpoint (a higher-priority thread became ready, a semaphore wait, the time
        // slice): the whole guest call chain unwinds to the scheduler, which resumes it later at ctx->pc (g_checkpointUnwind). The old code
        // saved the context, called, and put the saved context back whatever happened: a call cut short was simply dropped half done. A
        // RemoveLeastUsedModel dropped in RpClumpDestroy left the model info holding its destroyed clump (+0x1C not cleared); the next
        // removal of that model destroyed it again while its freed atomics were already other entities' (cyclic atomic lists, the
        // RpWorld atomic destructor 0x38C228 looping: the freeze at pc 0x38c268 after teleports); one dropped inside free() kept the heap
        // semaphore (gp+0xA4) taken and the main thread waited on it for good in MoveMemory (the freeze at the idle pc 0x245e94).
        // Now (SA_EVICT_RESUME=0: the old save / restore) the call returns into the hooked function's own entry: run to its end here, the
        // hook goes on as before; cut short, the hook returns at once and the scheduler resumes the call, whose return enters the hook
        // again (same sp, ra = the entry), which restores the caller's registers and goes on.
        const bool g_evictResume = sa_env::defaultOn("SA_EVICT_RESUME");
        std::atomic<uint32_t> g_evictCalls{0}, g_evictCut{0}, g_evictDropped{0}, g_evictThrown{0}; // `drawdist` evict_calls / evict_cut (resumed) / evict_dropped (old path) / evict_thrown (left by EeDispatcherTransfer, resumed)
        // [sa] ALLOCBISECT / review 11-29 #1: a guest call leaves the hook in two ways when it cannot finish now: the flag unwind
        // (g_checkpointUnwind: fn returns here) and the scheduler's C++ exception (EeDispatcherTransfer from blockCurrent /
        // transferIfRequested: a WaitSema, a SignalSema that wakes a higher-priority thread ...), which unwinds through the hook, so
        // nothing after fn runs. The record is marked pending BEFORE the call and cleared on a normal return, so both kinds land in
        // resumed() (SA_ENTRYCALL_PREMARK=0: marked only after the call, as before). Review #2: one record per (hook, sp), up to
        // kRecords, so calls of the same hook that are out at once (another thread, nesting) do not overwrite each other's caller
        // registers; with every record taken the call takes the save / restore path (dropped if cut short).
        const bool g_entryPremark = sa_env::defaultOn("SA_ENTRYCALL_PREMARK");
        struct EntryCall
        {
            static constexpr int kRecords = 4;
            struct Rec
            {
                bool pending = false;
                bool cut = false; // fn came back here cut short (flag unwind); pending without it: left by the exception
                uint32_t sp = 0;
                __m128i ra{}, a[4]{};
                float f[4]{};
            };
            uint32_t entry; // the hooked guest function (the hook's own address)
            Rec rec[kRecords]{};

            // a call of this hook is out (cut short, not resumed yet)
            bool anyPending() const
            {
                for (const Rec &r : rec)
                    if (r.pending)
                        return true;
                return false;
            }
            // true: entered from the return of a call cut short earlier; the caller's registers are back, pc = the entry
            bool resumed(R5900Context *ctx)
            {
                if (GPR_U32(ctx, 31) != entry)
                    return false;
                for (Rec &r : rec)
                    if (r.pending && GPR_U32(ctx, 29) == r.sp)
                    {
                        if (!r.cut)
                            g_evictThrown.fetch_add(1, std::memory_order_relaxed);
                        r.pending = false;
                        restore(r, ctx);
                        return true;
                    }
                return false;
            }
            void restore(const Rec &r, R5900Context *ctx) const
            {
                ctx->r[31] = r.ra;
                for (int i = 0; i < 4; ++i)
                {
                    ctx->r[4 + i] = r.a[i];
                    ctx->f[12 + i] = r.f[i];
                }
                ctx->pc = entry;
            }
            // the record for a call at `sp`: a pending one of the same sp (that call never came back), else a free one
            Rec *recordFor(uint32_t sp)
            {
                for (Rec &x : rec)
                    if (x.pending && x.sp == sp)
                        return &x;
                for (Rec &x : rec)
                    if (!x.pending)
                        return &x;
                return nullptr;
            }
            // fn(a0) (the original of guest function `target`). true: it returned here (v0 in *v0, the hook's registers back);
            // false: cut short - the hook must return at once (old path: dropped, registers back, the hook goes on)
            bool call(PS2Runtime::RecompiledFunction fn, uint32_t target, uint32_t a0, uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, uint32_t *v0)
            {
                g_evictCalls.fetch_add(1, std::memory_order_relaxed);
                Rec *r = g_evictResume ? recordFor(GPR_U32(ctx, 29)) : nullptr;
                if (!r)
                {
                    const R5900Context saved = *ctx;
                    ctx->pc = target;
                    SET_GPR_U32(ctx, 4, a0);
                    fn(rdram, ctx, runtime);
                    const uint32_t back = static_cast<uint32_t>(_mm_cvtsi128_si32(saved.r[31])); // the hook's own ra: where a finished call lands
                    const bool cut = g_checkpointUnwind || ctx->pc != back;
                    if (v0)
                        *v0 = GPR_U32(ctx, 2);
                    *ctx = saved;
                    if (cut && g_evictDropped.fetch_add(1) < 20u)
                        std::fprintf(stderr, "[sa-drawdist] guest call 0x%x from the hook at 0x%x was cut short by an EE checkpoint and dropped half done (%s)\n",
                                     target, entry, g_evictResume ? "every resume record taken" : "SA_EVICT_RESUME=0");
                    return true;
                }
                r->sp = GPR_U32(ctx, 29);
                r->ra = ctx->r[31];
                for (int i = 0; i < 4; ++i)
                {
                    r->a[i] = ctx->r[4 + i];
                    r->f[i] = ctx->f[12 + i];
                }
                SET_GPR_U32(ctx, 4, a0);
                SET_GPR_U32(ctx, 31, entry);
                ctx->pc = target;
                r->cut = false;
                r->pending = g_entryPremark; // an EeDispatcherTransfer out of fn skips the rest: the resume still finds the record
                fn(rdram, ctx, runtime);
                if (g_checkpointUnwind || ctx->pc != entry || GPR_U32(ctx, 29) != r->sp)
                {
                    r->pending = true;
                    r->cut = true;
                    g_evictCut.fetch_add(1, std::memory_order_relaxed);
                    return false;
                }
                r->pending = false;
                if (v0)
                    *v0 = GPR_U32(ctx, 2);
                restore(*r, ctx);
                return true;
            }
        };
        constexpr uint32_t kLoadOverlayEntry = ::gtasa::addr::worldrender::overrides::kLoadOverlay; // sa_overrides.cpp hooks it, calls ensureOverlayHeadroom
        EntryCall g_ecConstruct{kFnConstructRenderList}, g_ecOverlay{kLoadOverlayEntry}, g_ecExhausted{kFnHeapExhausted};

        // [sa] CColStore::RemoveCol with the wide col slot (SA_COLSLOT_REMOVE, default on; =0 the recompiled original). The COL slot
        // widening (tools/relocate_tables.py COL_SLOT_*: CColModel's slot moved from the byte at +0x28 to a u16 at +0x2A) rewrote the
        // stores and three loads but not RemoveCol's `lbu $v1, 0x28($a0)` (0x39F498): it compares the slot with the old byte, which
        // nothing writes any more (0), so no model's collision data was ever freed when a col file was removed, and the next load of that
        // file allocated it again over the old pointer (CFileLoader::LoadCollisionFile 0x3C7B20 does not free first). The leak is heap
        // tag 0xC, one of the ids CStreaming::ms_memoryUsed sums (0x2C7420: ids 7, 8, 0xB, 0xC, 0xD), so it also ate the streaming
        // budget: a tp_sweep went 13 -> 56 MB of tag 0xC (35700 blocks) while 5800 col models said slot 0, the LRU removed every other
        // model and the stream still passed 93 -> 124 MB (the 137 MB of crash_1127). Same loop as the original, reading the u16.
        // Since COLSLOTRELOC the recompile rewrites 0x39F498 as well (COL_SLOT_LOAD_PCS), so SA_COLSLOT_REMOVE=0 frees the same
        // models; the hook stays as the switch (and covers generated code from an older recompile).
        const bool g_colRemoveOn = sa_env::defaultOn("SA_COLSLOT_REMOVE");
        PS2Runtime::RecompiledFunction g_origRemoveCol = nullptr, g_fnColRemoveVolumes = nullptr;
        std::atomic<uint32_t> g_colRemoveCalls{0}, g_colFreed{0};
        EntryCall g_ecRemoveCol{::gtasa::addr::worldrender::drawdist::kFnColStoreRemoveCol};
        uint32_t colModelSlot(uint32_t col)
        {
            return ::gtasa::wideids::kColExtra > 0 ? sa_guest::load<uint16_t>(g_ram, col + 0x2Au, inRam(col + 0x2Au, 2)) : sa_guest::load<uint8_t>(g_ram, col + 0x28u, inRam(col + 0x28u, 1));
        }
        PS2_GUEST_CC void removeColHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (!g_colRemoveOn || !g_fnColRemoveVolumes)
                return g_origRemoveCol(rdram, ctx, runtime);
            if (!g_ecRemoveCol.resumed(ctx)) // back from a RemoveCollisionVolumes cut short: start over (the freed ones have no data now)
                g_colRemoveCalls.fetch_add(1, std::memory_order_relaxed);
            const uint32_t slot = GPR_U32(ctx, 4);
            const uint32_t pool = rd32(kColPoolPtr), objs = rd32(pool), flags = rd32(pool + 4u);
            const uint32_t ret = GPR_U32(ctx, 31);
            if (pool && objs && flags && slot < ::gtasa::wideids::kColSlots && !(sa_guest::load<uint8_t>(g_ram, flags + slot, inRam(flags + slot, 1)) & 0x80u))
            {
                const uint32_t def = objs + 0x2Cu * slot;
                sa_guest::store<uint8_t>(g_ram, def + 0x28u, inRam(def + 0x28u, 1), uint8_t{0}); // the slot is not loaded any more
                const int lo = static_cast<int16_t>(sa_guest::load<uint16_t>(g_ram, def + 0x22u, inRam(def, 0x2C)));
                const int hi = static_cast<int16_t>(sa_guest::load<uint16_t>(g_ram, def + 0x24u, inRam(def, 0x2C)));
                for (int id = std::max(lo, 0); id <= hi && id < static_cast<int>(::gtasa::wideids::kModelSlots); ++id)
                {
                    const uint32_t mi = rd32(kModelInfoPtrs + 4u * static_cast<uint32_t>(id));
                    if (!mi || !inRam(mi, 0x18))
                        continue;
                    const uint32_t col = rd32(mi + 0x14u);
                    if (!col || !inRam(col, 0x30) || !(sa_guest::load<uint16_t>(g_ram, mi + 0x12u, true) & 0x80u) || colModelSlot(col) != slot ||
                        !rd32(col + 0x2Cu))
                        continue;
                    if (!g_ecRemoveCol.call(g_fnColRemoveVolumes, kFnColRemoveVolumes, col, rdram, ctx, runtime, nullptr))
                        return; // cut short: the scheduler resumes it, its return enters this hook again
                    g_colFreed.fetch_add(1, std::memory_order_relaxed);
                }
            }
            ctx->pc = ret; // return to the caller (RemoveModel)
        }

        // false: a call was cut short (ec.call): the hook returns at once
        bool evictForHeadroom(EntryCall &ec, uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime,
                              uint32_t targetBudget, uint32_t minFreeBytes, int maxEvict, bool allowBehind, uint32_t &evicted, bool *lruEmpty = nullptr)
        {
            evicted = 0;
            if (lruEmpty)
                *lruEmpty = false;
            if (!g_origRemoveLru || !rdram || !ctx || !runtime)
                return true;
            uint32_t heapFree = 0, heapLargest = 0;
            for (int i = 0; i < maxEvict; ++i)
            {
                const bool haveFree = limits::heapFreeNow(heapFree, heapLargest);
                const bool overBudget = targetBudget > 0 && rd32(kMemUsed) > targetBudget;
                const bool underHeadroom = haveFree && minFreeBytes > 0 && heapFree < minFreeBytes;
                if (!overBudget && !underHeadroom)
                    break;
                uint32_t v0 = 0;
                if (!ec.call(g_origRemoveLru, kFnRemoveLeastUsed, 0x80u, rdram, ctx, runtime, &v0))
                    return false;
                if ((v0 & 0xFFu) == 0u)
                {
                    if (lruEmpty)
                        *lruEmpty = true;
                    break;
                }
                ++evicted;
            }
            if (allowBehind && g_origBehind && minFreeBytes > 0 &&
                limits::heapFreeNow(heapFree, heapLargest) && heapFree < minFreeBytes)
                return ec.call(g_origBehind, kFnDeleteBehindCamera, minFreeBytes - heapFree, rdram, ctx, runtime, nullptr);
            return true;
        }

        // [sa] SKINHEAP streaming pressure (SA_STREAM_PRESSURE=0 off): the budget is only a number. When everything the LRU could take is
        // gone (the rest is held by entities in view at LOD / view 200 %, density 300 %, or flagged), CStreaming loads past it and the heap
        // fills: crash-20261203-150644 went stream 40.7 -> 135.6 of 93.2 MB in 30 s (LRU removed 1316, in-view models re-requested) until
        // a col file load found no block in 151 tries. Until now the only next step, DeleteRwObjectsBehindCamera, ran from the
        // heap-exhausted handler, with the heap already full and fragmented. Now, when the hard cap's LRU calls found nothing to remove
        // while the stream is over the budget or the heap under its headroom: the LOD guard goes to 0 (LOD distance back to 100 %, held
        // ~5 s, then lets out over ~10 s as after a deletion) and the models behind the camera are deleted, at most every 30 frames.
        std::atomic<bool> g_pressureOn{true};
        std::atomic<uint32_t> g_pressureFrames{0}, g_pressureBehind{0};
        std::atomic<int> g_pressureForce{0}; // `drawpressure N` (test): the next N frames count as under pressure
        uint32_t g_pressureLast = 0xFFFFFFFFu; // game thread: g_frameNo of the last behind-camera call (a resumed frame does not call again)
        constexpr uint32_t kPressureEvery = 30u;
        constexpr uint32_t kPressureMinBytes = 2u * 1048576u, kPressureMaxBytes = 16u * 1048576u; // what one behind-camera call is asked to free

        // false: the behind-camera call was cut short (EntryCall): constructHook returns at once
        bool pressureFrame(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, uint32_t budget, uint32_t minFree)
        {
            uint32_t heapFree = 0, heapLargest = 0;
            const uint32_t used = rd32(kMemUsed);
            const bool haveFree = limits::heapFreeNow(heapFree, heapLargest);
            const bool forced = g_pressureForce.load() > 0 && g_pressureForce.fetch_sub(1) > 0;
            const bool over = forced || (budget > 0 && used > budget);
            const bool low = haveFree && minFree > 0 && heapFree < minFree;
            if (!over && !low)
                return true;
            const uint32_t n = g_pressureFrames.fetch_add(1) + 1;
            if (g_guardOn.load() && userLod() > 1.0f)
            {
                if (g_guardFrac > 0.0f)
                    g_guardSteps.fetch_add(1);
                g_guardFrac = 0.0f;
                g_guardHold = 300; // ~5 s at 60 fps before it lets out again
            }
            if (!g_origBehind || g_pressureLast == g_frameNo || (g_pressureLast != 0xFFFFFFFFu && g_frameNo - g_pressureLast < kPressureEvery))
                return true;
            g_pressureLast = g_frameNo;
            const uint32_t b = g_pressureBehind.fetch_add(1) + 1;
            if (b <= 4u || (b & 63u) == 0u)
                std::fprintf(stderr, "[sa-drawdist] streaming pressure #%u (frame %u, %u frames so far): stream %.1f of %.1f MB, heap free %.2f MB (largest %.2f), nothing "
                                     "left for the LRU: LOD distance back to 100%%, models behind the camera deleted (SA_STREAM_PRESSURE=0 off)\n",
                             b, g_frameNo, n, used / 1048576.0, budget / 1048576.0, heapFree / 1048576.0, heapLargest / 1048576.0);
            const uint32_t overBytes = over && used > budget ? used - budget : 0u, lowBytes = low ? minFree - heapFree : 0u;
            const uint32_t want = std::clamp(std::max(overBytes, lowBytes), kPressureMinBytes, kPressureMaxBytes);
            return g_ecConstruct.call(g_origBehind, kFnDeleteBehindCamera, want, rdram, ctx, runtime, nullptr);
        }

        // false: an eviction call was cut short (EntryCall): constructHook returns at once
        bool budgetFrame(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            bool finished = true;
            const uint32_t cur = rd32(kMemAvailable);
            if (cur != g_written)
            {
                g_gameBudget = cur;
                g_written = 0;
            }
            // [sa] the 32 MB heap has room for a few MB only (sa_limits.cpp)
            const int cap = ramCapMb(); // [sa] 32 MB: +6, 64 MB: +28, 128 MB: +80, 256 MB: +160
            g_capMb.store(cap);
            const int wanted = std::max(g_extraMb.load(), g_autoOn.load() ? g_autoMb.load() : 0);
            const int extra = std::min(wanted, cap);
            uint32_t budget = g_gameBudget;
            if (extra > 0 && g_gameBudget > 0)
                budget = g_gameBudget + static_cast<uint32_t>(extra) * 1048576u;
            bool heapBound = false;
            // [sa] the heap's own limit (SA_STREAM_CAP): never more streamed models than the heap holds with the headroom kept free
            if (g_streamCapOn.load())
            {
                const double heapMb = limits::heapBytes() / 1048576.0;
                const double capMb = (heapMb - kHeapFixedMb - headroomMb()) / kHeapPerStream;
                const uint32_t capBytes = capMb > 0.0 ? static_cast<uint32_t>(capMb * 1048576.0) : 0u;
                g_streamCapBytes.store(capBytes);
                if (g_gameBudget > 0 && budget > g_gameBudget && budget > capBytes)
                {
                    budget = std::max(g_gameBudget, capBytes);
                    heapBound = true;
                }
            }
            else
                g_streamCapBytes.store(0);
            g_budgetTarget.store(budget);
            uint32_t heapFree = 0, heapLargest = 0;
            if (limits::heapFreeNow(heapFree, heapLargest))
            {
                g_heapFree.store(heapFree);
                g_heapLargest.store(heapLargest);
                const int headroom = headroomMb();
                if (headroom > 0 && budget > g_gameBudget)
                {
                    const int64_t room = static_cast<int64_t>(rd32(kMemUsed)) + heapFree - static_cast<int64_t>(headroom) * 1048576;
                    const int64_t capped = std::clamp<int64_t>(room, g_gameBudget, budget);
                    if (capped < budget)
                        g_cappedFrames.fetch_add(1);
                    if (capped < budget)
                        heapBound = true;
                    budget = static_cast<uint32_t>(capped);
                }
            }
            if (g_hardCapOn.load() && g_gameBudget > 0)
            {
                const int headroom = headroomMb();
                const uint32_t minFree = headroom > 0 ? static_cast<uint32_t>(headroom) * 1048576u : 0u;
                uint32_t n = 0;
                bool lruEmpty = false;
                finished = evictForHeadroom(g_ecConstruct, rdram, ctx, runtime, budget, minFree, 64, false, n, &lruEmpty);
                if (finished && (lruEmpty || g_pressureForce.load() > 0) && g_pressureOn.load())
                    finished = pressureFrame(rdram, ctx, runtime, budget, minFree);
                if (n > 0)
                {
                    g_hardCapEvicts.fetch_add(n);
                    if (limits::heapFreeNow(heapFree, heapLargest))
                    {
                        g_heapFree.store(heapFree);
                        g_heapLargest.store(heapLargest);
                    }
                }
            }
            g_heapBound.store(heapBound);
            if (budget != g_gameBudget && g_gameBudget > 0)
            {
                g_written = budget;
                std::memcpy(g_ram + kMemAvailable, &g_written, 4);
            }
            else if (g_written)
            {
                std::memcpy(g_ram + kMemAvailable, &g_gameBudget, 4);
                g_written = 0;
            }
            g_budgetNow.store(rd32(kMemAvailable));
            g_effMb.store(g_gameBudget && budget > g_gameBudget ? static_cast<int>((budget - g_gameBudget) / 1048576u) : 0);
            if (!g_loggedBudget && g_gameBudget > 0)
            {
                g_loggedBudget = true;
                std::fprintf(stderr, "[sa-drawdist] model memory: %s\n", modelMemoryNote().c_str());
            }
            return finished;
        }


        // [sa] popscan (diagnostic, `popscan 1`): which render list each entity is in, per frame, and the entities whose list
        // changes for ONE frame and goes back (A, B, A): a blink. Kinds: V = visible list, L = LOD-entity list, R = LOD render
        // list, - = in none. Logged with model id, entity and camera position. CAVEAT: it counts ConstructRenderList CALLS, and
        // not every call is a presented frame (while streaming / loading some calls end with tiny lists and nothing is drawn
        // from them; measured: ~100 of 400 calls in the first seconds after a teleport), so blinks need the pictures to
        // confirm them.
        constexpr uint32_t kVisibleList = ::gtasa::wideids::kVisList, kVisibleLodList = ::gtasa::wideids::kLodList;
        struct PopEvt
        {
            uint32_t frame, ent;
            int model;
            char a, b;
            float ex, ey, ez, cx, cy, cz;
        };
        std::atomic<bool> g_popOn{false};
        std::vector<PopEvt> g_popEvents; // game thread appends, control thread copies under g_popLock
        std::atomic<uint32_t> g_popBlinks{0}, g_popFrames{0}, g_popSwaps{0};
        std::atomic<uint32_t> g_popKind[4][4] = {};
        std::vector<std::pair<uint32_t, uint8_t>> g_popPrev1, g_popPrev2; // sorted by entity
        std::atomic<int> g_popLock{0};
        uint32_t g_popRa = 0; // [sa] popscan: the caller of the ConstructRenderList call being traced
        std::vector<std::array<int, 5>> g_popTrace; // per frame: visible, lod-entity list, entities total, blinks found in it

        int popKindIndex(char c) { return c == 'V' ? 1 : c == 'L' ? 2 : c == 'R' ? 3 : 0; }
        float entPos(uint32_t e, float *out)
        {
            const uint32_t m = rd32(e + 0x14u) & 0x1FFFFFFFu;
            if (!m || !inRam(m, 0x40))
                return 0.0f;
            for (int i = 0; i < 3; ++i)
                out[i] = rdf(m + 0x30u + 4u * i);
            return 1.0f;
        }
        void popFrame()
        {
            std::vector<std::pair<uint32_t, uint8_t>> cur;
            const int nv = std::min<int>(static_cast<int>(rd32(kNumVisible)), g_visibleCap);
            const int nl = std::min<int>(static_cast<int>(rd32(kNumVisibleLods)), g_visibleCap);
            cur.reserve(static_cast<size_t>(nv + nl) + 1100);
            for (int i = 0; i < nv; ++i)
                cur.emplace_back(rd32(kVisibleList + 4u * i) & 0x1FFFFFFFu, 1);
            for (int i = 0; i < nl; ++i)
                cur.emplace_back(rd32(kVisibleLodList + 4u * i) & 0x1FFFFFFFu, 2);
            const uint32_t lp = rd32(kLodListPtr);
            if (lp >= kLodListBase && lp <= kLodListEnd)
                for (uint32_t a = kLodListBase; a + 8u <= lp; a += 8u)
                    cur.emplace_back(rd32(a) & 0x1FFFFFFFu, 3);
            std::sort(cur.begin(), cur.end());
            auto look = [](const std::vector<std::pair<uint32_t, uint8_t>> &v, uint32_t e) -> int {
                auto it = std::lower_bound(v.begin(), v.end(), std::make_pair(e, uint8_t(0)));
                return it != v.end() && it->first == e ? it->second : 0;
            };
            if (!g_popPrev2.empty())
            {
                const char kc[4] = {'-', 'V', 'L', 'R'};
                for (const auto &pe : g_popPrev1)
                {
                    if (!pe.first)
                        continue;
                    const int s1 = pe.second, s2 = look(g_popPrev2, pe.first), s0 = look(cur, pe.first);
                    if (s2 == s0 && s1 != s2)
                    {
                        g_popBlinks.fetch_add(1);
                        g_popKind[s2][s1].fetch_add(1);
                        PopEvt ev{g_popFrames.load(), pe.first, -1, kc[s2], kc[s1], 0, 0, 0, 0, 0, 0};
                        if (inRam(pe.first, 0x40))
                        {
                            int16_t id = 0;
                            std::memcpy(&id, g_ram + pe.first + 0x22u, 2);
                            ev.model = id;
                            float p[3] = {};
                            if (entPos(pe.first, p))
                                ev.ex = p[0], ev.ey = p[1], ev.ez = p[2];
                        }
                        const uint32_t cm = rd32(kCameraMatrix - 0u);
                        (void)cm;
                        ev.cx = rdf(kCameraMatrix + 0x30u), ev.cy = rdf(kCameraMatrix + 0x34u), ev.cz = rdf(kCameraMatrix + 0x38u);
                        while (g_popLock.exchange(1)) {}
                        if (g_popEvents.size() < 4000)
                            g_popEvents.push_back(ev);
                        g_popLock.store(0);
                    }
                    else if (s0 != s1 && s1 != s2)
                        g_popSwaps.fetch_add(1);
                }
                for (const auto &pe : g_popPrev2) // blink-out: in the frames before and after, missing in the middle one
                {
                    if (!pe.first || look(g_popPrev1, pe.first))
                        continue;
                    const int s0 = look(cur, pe.first);
                    if (s0 != pe.second)
                        continue;
                    g_popBlinks.fetch_add(1);
                    g_popKind[pe.second][0].fetch_add(1);
                    PopEvt ev{g_popFrames.load(), pe.first, -1, kc[pe.second], '-', 0, 0, 0, 0, 0, 0};
                    if (inRam(pe.first, 0x40))
                    {
                        int16_t id = 0;
                        std::memcpy(&id, g_ram + pe.first + 0x22u, 2);
                        ev.model = id;
                        float p[3] = {};
                        if (entPos(pe.first, p))
                            ev.ex = p[0], ev.ey = p[1], ev.ez = p[2];
                    }
                    ev.cx = rdf(kCameraMatrix + 0x30u), ev.cy = rdf(kCameraMatrix + 0x34u), ev.cz = rdf(kCameraMatrix + 0x38u);
                    while (g_popLock.exchange(1)) {}
                    if (g_popEvents.size() < 4000)
                        g_popEvents.push_back(ev);
                    g_popLock.store(0);
                }
            }
            {
                const uint32_t b = g_popBlinks.load();
                static uint32_t lastB = 0;
                while (g_popLock.exchange(1)) {}
                if (g_popTrace.size() < 20000)
                    g_popTrace.push_back({nv, nl, static_cast<int>(cur.size()), static_cast<int>(b - lastB), static_cast<int>(g_popRa)});
                g_popLock.store(0);
                lastB = b;
            }
            g_popPrev2.swap(g_popPrev1);
            g_popPrev1.swap(cur);
            g_popFrames.fetch_add(1);
        }

        // [sa] Streaming diagnostics, once per ConstructRenderList: pending requests (request -> loaded latency in frames and ms),
        // and every 20 frames the residency by kind (vehicle models 400-611, ped models 0-312, other models, txds).
        void streamingFrame()
        {
            const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
            uint32_t oldest = 0;
            for (size_t i = 0; i < g_pending.size();)
            {
                const PendingReq r = g_pending[i];
                const uint32_t st = g_ram[(kStreamInfo + 12u * r.id + 6u) & 0x1FFFFFFFu] & 7u;
                if (st == 1u)
                {
                    const uint32_t lf = g_frameNo - r.frame;
                    const int64_t lm = nowMs - r.ms;
                    g_reqDone.fetch_add(1);
                    g_latSumFrames.fetch_add(lf);
                    g_latSumMs.fetch_add(static_cast<uint64_t>(lm));
                    if (lf > g_latMaxFrames.load())
                        g_latMaxFrames.store(lf);
                    if (lm > static_cast<int64_t>(g_latMaxMs.load()))
                        g_latMaxMs.store(static_cast<uint32_t>(lm));
                }
                else if (st == 0u)
                    g_reqDropped.fetch_add(1);
                else
                {
                    oldest = std::max(oldest, g_frameNo - r.frame);
                    ++i;
                    continue;
                }
                g_pending[i] = g_pending.back();
                g_pending.pop_back();
            }
            g_pendNow.store(static_cast<uint32_t>(g_pending.size()));
            g_oldestPendFrames.store(oldest);
            if (g_frameNo % 20u == 0u && g_ram && inRam(kStreamInfo, kScanIds * 12u))
            {
                int rv = 0, rp = 0, rm = 0, rt = 0, pv = 0, pp = 0, pm = 0, pt = 0;
                for (uint32_t id = 0; id < kScanIds; ++id)
                {
                    const uint32_t st = g_ram[kStreamInfo + 12u * id + 6u] & 7u;
                    if (st == 0u)
                        continue;
                    const bool loaded = st == 1u;
                    if (id >= 0x3AE8u)
                        (loaded ? rt : pt)++;
                    else if (id >= 400u && id <= 611u)
                        (loaded ? rv : pv)++;
                    else if (id <= 312u)
                        (loaded ? rp : pp)++;
                    else
                        (loaded ? rm : pm)++;
                }
                g_resVeh.store(rv);
                g_resPed.store(rp);
                g_resMdl.store(rm);
                g_resTxd.store(rt);
                g_pendVeh.store(pv);
                g_pendPed.store(pp);
                g_pendMdl.store(pm);
                g_pendTxd.store(pt);
            }
        }

        // [sa] Model memory that follows what the distances need: when the budget is full (in use within 3% of it) and models that
        // went out are asked for again within 30 frames (thrash), the game's own streamer is memory-bound. Every 120 frames of that
        // the extra goes up 4 MB (to the RAM mode's cap), and the log and a toast say so. Never lowers during a session; the
        // setting stays what the player chose (Model memory shows both). SA_MODEL_MEM_AUTO=0 / Image > Distance turns it off.
        uint32_t g_autoThrashMark = 0, g_autoCheckFrame = 0;
        void autoRaiseFrame()
        {
            if (!g_gameBudget || g_frameNo - g_autoCheckFrame < 120u)
                return;
            g_autoCheckFrame = g_frameNo;
            const uint32_t th = g_thrash.load();
            const uint32_t dth = th - g_autoThrashMark;
            g_autoThrashMark = th;
            const uint32_t avail = rd32(kMemAvailable), used = rd32(kMemUsed);
            const bool full = avail && used + avail / 33u >= avail;
            if (!(full && dth >= 6u))
                return;
            g_boundFrames.fetch_add(120u);
            if (!g_autoOn.load())
                return;
            const int cap = g_capMb.load();
            const int cur = std::max(g_effMb.load(), g_extraMb.load());
            if (g_heapBound.load() || cur >= cap)
            {
                static uint32_t lastWarn = 0;
                if (g_frameNo - lastWarn > 3600u)
                {
                    lastWarn = g_frameNo;
                    std::fprintf(stderr, "[sa-drawdist] streaming is memory-bound (%u models re-requested in 120 frames, budget %.1f of %.1f MB): %s\n", dth,
                                 used / 1048576.0, avail / 1048576.0,
                                 g_heapBound.load() ? "the heap has no more room; System > Memory and limits > Game memory 128 MB and fewer vehicles / lower distance help"
                                                    : "raise System > Memory and limits > Game memory");
                }
                return;
            }
            const int next = std::min(cap, cur + 4);
            g_autoMb.store(next);
            g_autoRaises.fetch_add(1);
            std::fprintf(stderr, "[sa-drawdist] streaming was memory-bound (%u models re-requested in 120 frames): model memory +%d -> +%d MB (setting +%d)\n",
                         dth, cur, next, g_extraMb.load());
        }

        PS2_GUEST_CC void constructHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (!g_haveBase)
            {
                g_baseLodScale = rdf(kLodDistScale);
                if (!(g_baseLodScale > 0.0f && g_baseLodScale < 10.0f))
                    g_baseLodScale = 1.0f;
                g_haveBase = true;
            }
            // [sa] back from an eviction call that an EE checkpoint cut short (EntryCall): the frame's checks ran already
            if (!g_ecConstruct.resumed(ctx))
            {
                g_popRa = GPR_U32(ctx, 31);
                if (g_heapCheckEvery > 0 && g_frameNo % static_cast<uint32_t>(g_heapCheckEvery) == 0u)
                    heapCheckNow("frame", false);
                moveScanFrame();
                heapTrace();
                if (g_probeWant.exchange(0))
                    probeReport();
            }
            if (!budgetFrame(rdram, ctx, runtime))
                return; // the scheduler resumes the call; its return comes back here
            ++g_frameNo;
            streamingFrame();
            autoRaiseFrame();
            thrashFrame();
            guardFrame();
            const float eff = effectiveLod();
            g_lodEff.store(eff);
            wrf(kLodDistScale, g_baseLodScale * eff); // read by the next CCamera::Process
            g_origConstruct(rdram, ctx, runtime);

            const int vis = static_cast<int>(rd32(kNumVisible)), lods = static_cast<int>(rd32(kNumVisibleLods));
            const int invis = static_cast<int>(rd32(kNumInvisible));
            const uint32_t lodPtr = rd32(kLodListPtr);
            const int lodList = lodPtr >= kLodListBase && lodPtr <= g_lodListEnd ? static_cast<int>((lodPtr - kLodListBase) / 8u) : -1;
            int fading = 0;
            {
                // the sorted alpha entity list: used links from the head (+0) to the tail (+0x14), next at +0x10
                int n = 0;
                uint32_t l = rd32(kAlphaEntityList + 0x10u);
                while (l && l != kAlphaEntityList + 0x14u && n < 100000)
                {
                    ++n;
                    // fading in after streaming: the model's alpha (CBaseModelInfo +0x0C) is below 255
                    const uint32_t e = rd32(l) & 0x1FFFFFFFu;
                    if (e && inRam(e, 0x40))
                    {
                        int16_t id = 0;
                        std::memcpy(&id, g_ram + e + 0x22u, 2);
                        const uint32_t mi = id >= 0 ? rd32(kModelInfoPtrs + 4u * static_cast<uint32_t>(id)) & 0x1FFFFFFFu : 0u;
                        if (mi && inRam(mi, 0x20) && g_ram[mi + 0x0Cu] != 0xFFu)
                            ++fading;
                    }
                    l = rd32(l + 0x10u);
                }
                g_alphaUsed.store(n);
                atomicMax(g_maxAlphaUsed, n);
            }
            g_visible.store(vis);
            g_visibleLods.store(lods);
            g_invisible.store(invis);
            g_lodList.store(lodList);
            g_fading.store(fading);
            atomicMax(g_maxFading, fading);
            atomicMax(g_maxVisible, vis);
            atomicMax(g_maxVisibleLods, lods);
            atomicMax(g_maxInvisible, invis);
            atomicMax(g_maxLodList, lodList);
            const uint32_t used = rd32(kMemUsed);
            g_memUsed.store(used);
            g_memAvail.store(rd32(kMemAvailable));
            if (used > g_maxMemUsed.load())
                g_maxMemUsed.store(used);
            g_farClip.store(rdf(kFarClipPlane));
            g_lodMult.store(rdf(kLodDistMult));
            if (g_popOn.load())
                popFrame();
            g_frames.fetch_add(1);
        }

        // AddEntityToRenderList(entity, distance): it goes to one of the two visible lists (unchecked in the game)
        PS2_GUEST_CC void addEntityHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (static_cast<int>(rd32(kNumVisible)) >= g_visibleCap || static_cast<int>(rd32(kNumVisibleLods)) >= g_visibleCap)
            {
                g_droppedEntities.fetch_add(1);
                ctx->pc = GPR_U32(ctx, 31);
                return;
            }
            g_origAddEntity(rdram, ctx, runtime);
        }

        // AddToLodRenderList(entity, distance): an 8-byte entry at *($gp+0x8CC) in the scratchpad/relocated list
        PS2_GUEST_CC void addLodHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t p = rd32(kLodListPtr);
            if (p < kLodListBase || p + 8u > g_lodListEnd)
            {
                g_droppedLods.fetch_add(1);
                ctx->pc = GPR_U32(ctx, 31);
                return;
            }
            g_origAddLod(rdram, ctx, runtime);
        }

        PS2_GUEST_CC void farClipHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (GPR_U32(ctx, 31) == kRaTimeCycleFarClip)
            {
                g_rwCamera.store(GPR_U32(ctx, 4), std::memory_order_relaxed);
                const float m = userFar();
                if (m != 1.0f && ctx->f[12] > 0.0f)
                    ctx->f[12] *= m;
            }
            g_origFarClip(rdram, ctx, runtime);
        }

        PS2_GUEST_CC void removeLruHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            g_inLru = true;
            g_origRemoveLru(rdram, ctx, runtime);
            g_inLru = false;
            if (GPR_U32(ctx, 2) & 0xFFu)
            {
                g_lruRemoved.fetch_add(1);
                if (g_inHeapMakeSpace)
                    g_lruHeap.fetch_add(1);
            }
        }

        // [sa] counters only: who asked for space (the budget before a load, or operator new with the heap full)
        PS2_GUEST_CC void makeSpaceHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const bool heap = GPR_U32(ctx, 31) < kAllocatorCodeEnd;
            (heap ? g_makeSpaceHeap : g_makeSpaceStream).fetch_add(1);
            g_inHeapMakeSpace = heap;
            g_origMakeSpace(rdram, ctx, runtime);
            g_inHeapMakeSpace = false;
        }


        // ---- [sa] heap diagnostics: SA_HEAPCHECK=n walks the guest heap every n frames (0 = off), SA_HEAPGUARD=0 turns the exhausted-handler
        // guard off. The guest heap (CMemoryHeap at 0x66CC80, small one 0x66CCD0): header 0x10 bytes {size (payload), used byte at +4,
        // tag at +6, previous block at +0xC}; the next block is at block + 0x10 + size; a free block's payload holds the free list links
        // (next +0x10, previous +0x14; list nodes are block addresses, head node heap+8, tail node heap+0x20 with size 0x7FFFFFFF;
        // sizes <= 0x400 sit in 0x40 bins at [heap+0x38], 0x3C bytes each, bin head = node, tail node = node+0x18).
        struct HeapEv
        {
            uint32_t kind, a, b, ra, frame, c;
        };
        constexpr uint32_t kEvN = 1024u;
        HeapEv g_ev[kEvN];
        uint32_t g_evAt = 0;                  // game thread
        std::atomic<uint32_t> g_heapChecks{0}, g_heapBad{0};
        bool g_heapReported = false;
        void evPush(uint32_t kind, uint32_t a, uint32_t b, uint32_t ra, uint32_t c = 0)
        {
            g_ev[g_evAt++ % kEvN] = {kind, a, b, ra, g_frameNo, c};
        }
        const char *evName(uint32_t k) { return k == 1 ? "free" : k == 2 ? "move" : k == 3 ? "exhausted" : k == 4 ? "alloc(size,ret)" : k == 5 ? "moved-to(newsize)" : k == 6 ? "cdread(dest,bytes,ra,lsn)" : "?"; }
        void evDump(uint32_t n)
        {
            const uint32_t have = std::min(g_evAt, kEvN);
            std::fprintf(stderr, "[sa-heap] last %u events (oldest first):\n", std::min(n, have));
            for (uint32_t i = std::min(n, have); i > 0; --i)
            {
                const HeapEv &e = g_ev[(g_evAt - i) % kEvN];
                std::fprintf(stderr, "[sa-heap]   f%u %s a=0x%08x b=0x%08x ra=0x%08x c=0x%x\n", e.frame, evName(e.kind), e.a, e.b, e.ra, e.c);
            }
        }
        uint8_t rd8(uint32_t a) { return sa_guest::load<uint8_t>(g_ram, a & sa_guest::kKsegMask, inRam(a & sa_guest::kKsegMask, 1)); }

        struct HeapWalk
        {
            uint32_t blocks = 0, freeBlocks = 0, usedBlocks = 0, freeBytes = 0, usedBytes = 0, largestFree = 0, uncoalesced = 0, bad = 0;
            uint32_t listBlocks = 0, binBlocks = 0;
            uint32_t firstBad = 0;
        };
        // returns the walk; logs up to 6 problems when `log`
        HeapWalk heapWalk(uint32_t heap, const char *name, bool log)
        {
            HeapWalk w;
            const uint32_t start = rd32(heap), end = rd32(heap + 4u);
            auto problem = [&](uint32_t blk, const char *what, uint32_t x, uint32_t y) {
                if (!w.bad++)
                    w.firstBad = blk;
                if (log && w.bad <= 6)
                    std::fprintf(stderr, "[sa-heap] %s: block 0x%08x: %s (0x%08x 0x%08x) hdr size=0x%08x used=%u tag=0x%04x prev=0x%08x\n", name, blk, what, x, y,
                                 rd32(blk), rd8(blk + 4u), rd32(blk + 4u) >> 16, rd32(blk + 0xCu));
            };
            if (!start || !end || end <= start || !inRam(end, 0x10))
            {
                problem(heap, "heap object", start, end);
                return w;
            }
            uint32_t prev = 0, b = start;
            bool prevFree = false;
            while (b < end && w.bad < 64)
            {
                const uint32_t size = rd32(b);
                const uint8_t used = rd8(b + 4u);
                if (b & 0xFu)
                    return problem(b, "misaligned block", b, 0), w;
                if ((size & 0xFu) || b + 0x10u + size > end || b + 0x10u + size < b)
                    return problem(b, "bad size", size, end), w;
                if (used > 1u)
                    problem(b, "bad used byte", used, 0);
                if (w.blocks && rd32(b + 0xCu) != prev)
                    problem(b, "bad previous link", rd32(b + 0xCu), prev);
                ++w.blocks;
                if (used)
                {
                    ++w.usedBlocks;
                    w.usedBytes += size;
                    prevFree = false;
                }
                else
                {
                    ++w.freeBlocks;
                    w.freeBytes += size;
                    w.largestFree = std::max(w.largestFree, size);
                    if (prevFree)
                        ++w.uncoalesced;
                    prevFree = true;
                    const uint32_t nx = rd32(b + 0x10u), pv = rd32(b + 0x14u);
                    if (!nx || !pv || !inRam(nx & 0x1FFFFFFFu, 0x18) || !inRam(pv & 0x1FFFFFFFu, 0x18))
                        problem(b, "free block links outside RAM", nx, pv);
                    else
                    {
                        if (rd32(nx + 0x14u) != b)
                            problem(b, "free list: next->prev is not this block", nx, rd32(nx + 0x14u));
                        if (rd32(pv + 0x10u) != b)
                            problem(b, "free list: prev->next is not this block", pv, rd32(pv + 0x10u));
                    }
                }
                prev = b;
                b += 0x10u + size;
            }
            if (b != end && !w.bad)
                problem(b, "walk did not end at the heap end", b, end);
            // the sorted list of the larger free blocks: ascending sizes, every node a free block, ends at the tail node
            {
                uint32_t p = rd32(heap + 0x18u), lastSize = 0;
                const uint32_t tail = heap + 0x20u;
                uint32_t n = 0;
                while (p && p != tail && n <= w.blocks + 8u && w.bad < 64)
                {
                    if (!inRam(p & 0x1FFFFFFFu, 0x18))
                        return problem(p, "free list node outside RAM", p, n), w;
                    const uint32_t size = rd32(p);
                    if (rd8(p + 4u))
                        problem(p, "free list node is a used block", size, n);
                    if (size < lastSize)
                        problem(p, "free list not sorted", size, lastSize);
                    lastSize = size;
                    p = rd32(p + 0x10u);
                    ++n;
                }
                w.listBlocks = n;
                if (p != tail)
                    problem(p, n > w.blocks ? "free list cycles (more nodes than blocks)" : "free list does not end at the tail node", p, n);
            }
            // the small-size bins
            if (const uint32_t bins = rd32(heap + 0x38u); bins && inRam(bins & 0x1FFFFFFFu, 0x40u * 0x3Cu))
            {
                for (uint32_t k = 0; k < 0x40u && w.bad < 64; ++k)
                {
                    const uint32_t head = bins + k * 0x3Cu, tail = head + 0x18u;
                    uint32_t p = rd32(head + 0x10u), n = 0;
                    while (p && p != tail && n <= w.blocks + 8u)
                    {
                        if (!inRam(p & 0x1FFFFFFFu, 0x18))
                        {
                            problem(p, "bin node outside RAM", k, n);
                            break;
                        }
                        if (rd8(p + 4u))
                            problem(p, "bin node is a used block", k, n);
                        p = rd32(p + 0x10u);
                        ++n;
                    }
                    if (p != tail)
                        problem(p, "bin does not end at its tail node", k, n);
                    w.binBlocks += n;
                }
            }
            if (!w.bad && w.listBlocks + w.binBlocks != w.freeBlocks)
                problem(0, "free blocks in the lists differ from the walk", w.listBlocks + w.binBlocks, w.freeBlocks);
            return w;
        }

        void heapCheckNow(const char *why, bool force)
        {
            if (g_heapReported && !force)
                return;
            const HeapWalk m = heapWalk(kMainHeapObj, "main", true);
            const HeapWalk s = heapWalk(kSmallHeapObj, "small", true);
            const uint32_t nChecks = g_heapChecks.fetch_add(1) + 1;
            if (!m.bad && !s.bad && (nChecks == 1u || nChecks % 20u == 0u))
                std::fprintf(stderr, "[sa-heap] ok #%u f%u: main blocks=%u used=%u/%.1f MB free=%u/%.2f MB largest %.2f MB uncoalesced=%u (list %u bins %u) | small blocks=%u free %.2f MB\n",
                             nChecks, g_frameNo, m.blocks, m.usedBlocks, m.usedBytes / 1048576.0, m.freeBlocks, m.freeBytes / 1048576.0, m.largestFree / 1048576.0,
                             m.uncoalesced, m.listBlocks, m.binBlocks, s.blocks, s.freeBytes / 1048576.0);
            if (m.bad || s.bad)
            {
                g_heapBad.fetch_add(1);
                std::fprintf(stderr, "[sa-heap] CORRUPT (%s) f%u: main bad=%u first=0x%08x blocks=%u free=%u/%.2f MB | small bad=%u first=0x%08x\n", why, g_frameNo,
                             m.bad, m.firstBad, m.blocks, m.freeBlocks, m.freeBytes / 1048576.0, s.bad, s.firstBad);
                if (!g_heapReported)
                {
                    const uint32_t fb = m.bad ? m.firstBad : s.firstBad;
                    for (uint32_t a = (fb & ~0xFu) - 0x20u; a < (fb & ~0xFu) + 0x50u; a += 16u)
                        std::fprintf(stderr, "[sa-heap]   %08x: %08x %08x %08x %08x\n", a, rd32(a), rd32(a + 4), rd32(a + 8), rd32(a + 12));
                    evDump(48);
                    evCovering(fb);
                }
                g_heapReported = true;
            }
        }
        PS2_GUEST_CC void streamReadHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const int32_t size = static_cast<int32_t>(GPR_U32(ctx, 7));
            const uint32_t bytes = size < 0 ? static_cast<uint32_t>(-size) : static_cast<uint32_t>(size) * 2048u;
            g_reads[g_readAt++ % kReadN] = {GPR_U32(ctx, 5), bytes, GPR_U32(ctx, 6), g_frameNo};
            g_origStreamRead(rdram, ctx, runtime);
        }
        void evCovering(uint32_t addr)
        {
            bool any = false;
            for (uint32_t i = std::min(g_readAt, kReadN); i > 0; --i)
            {
                const StreamReadEv &e = g_reads[(g_readAt - i) % kReadN];
                if (addr >= e.dest && addr < e.dest + e.bytes)
                {
                    std::fprintf(stderr, "[sa-heap] WRITER CANDIDATE: CDSTREAM read f%u dest 0x%08x bytes 0x%x lsn %u covers 0x%08x (%u reads ago; now f%u)\n", e.frame, e.dest,
                                 e.bytes, e.lsn, addr, i - 1, g_frameNo);
                    any = true;
                }
            }
            if (!any)
                std::fprintf(stderr, "[sa-heap] none of the last %u CDSTREAM reads covers 0x%08x\n", std::min(g_readAt, kReadN), addr);
        }
        // SA_HEAPCHECK=-1: walk at each hooked heap call; the first bad walk names the last clean call and this one
        bool paranoid(const char *tag, uint32_t kind, R5900Context *ctx)
        {
            if (!g_paranoid || g_heapReported)
                return false;
            const HeapWalk m = heapWalk(kMainHeapObj, "main", false);
            if (!m.bad)
            {
                g_cleanRa = GPR_U32(ctx, 31);
                g_cleanKind = kind;
                g_cleanFrame = g_frameNo;
                return false;
            }
            std::fprintf(stderr, "[sa-heap] PARANOID: bad at %s (ra 0x%08x, f%u, a0=0x%x a1=0x%x); last clean call kind %u ra 0x%08x f%u\n", tag, GPR_U32(ctx, 31), g_frameNo,
                         GPR_U32(ctx, 4), GPR_U32(ctx, 5), g_cleanKind, g_cleanRa, g_cleanFrame);
            const uint32_t sp = GPR_U32(ctx, 29);
            for (uint32_t i = 0; i < 16; ++i)
                std::fprintf(stderr, "[sa-heap]   sp+%02x: 0x%08x\n", i * 4u, rd32(sp + i * 4u));
            heapWalk(kMainHeapObj, "main", true);
            heapCheckNow("paranoid", true);
            return true;
        }
        PS2_GUEST_CC void heapAllocHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t heap = GPR_U32(ctx, 4), size = GPR_U32(ctx, 5), ra = GPR_U32(ctx, 31);
            if (heap == kMainHeapObj || heap == kSmallHeapObj)
                paranoid("before alloc", 4, ctx);
            g_origHeapAlloc(rdram, ctx, runtime);
            if (g_probe && ctx->pc == ra)
                probeAlloc(rdram, ctx, heap, size);
            if (g_paranoid && ctx->pc == ra && (heap == kMainHeapObj || heap == kSmallHeapObj))
            {
                evPush(4, size, GPR_U32(ctx, 2), ra);
                const uint32_t v0 = GPR_U32(ctx, 2), sv = GPR_U32(ctx, 31);
                (void)sv;
                if (paranoid("after alloc", 5, ctx))
                    std::fprintf(stderr, "[sa-heap]   (alloc of %u returned 0x%08x)\n", size, v0);
            }
        }
        // the free core: local checks of the block about to be freed, a ring of events
        PS2_GUEST_CC void heapFreeCoreHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t heap = GPR_U32(ctx, 4), pay = GPR_U32(ctx, 5), ra = GPR_U32(ctx, 31);
            evPush(1, heap, pay, ra);
            if (g_heapCheckEvery > 0 && !g_heapReported && (heap == kMainHeapObj || heap == kSmallHeapObj))
            {
                const uint32_t hdr = pay - 0x10u, size = rd32(hdr);
                const uint32_t nx = hdr + 0x10u + size;
                const uint32_t end = rd32(heap + 4u);
                if ((size & 0xFu) || nx > end || !rd8(hdr + 4u) || (nx < end && rd32(nx + 0xCu) != hdr))
                {
                    std::fprintf(stderr, "[sa-heap] free of a bad block: heap 0x%08x payload 0x%08x ra 0x%08x size 0x%08x used %u next-prev 0x%08x (f%u)\n", heap, pay, ra,
                                 size, rd8(hdr + 4u), nx < end ? rd32(nx + 0xCu) : 0u, g_frameNo);
                    heapCheckNow("free", true);
                    evDump(48);
                    g_heapReported = true;
                }
            }
            if (heap == kMainHeapObj || heap == kSmallHeapObj)
                paranoid("before free", 1, ctx);
            if (g_probe && heap == kMainHeapObj)
                probeFree(pay);
            g_origHeapFreeCore(rdram, ctx, runtime);
            // a recompiled loop's back edge may return at an EE checkpoint (ctx->pc != ra): the call is not finished then, the heap is mid-update
            if ((heap == kMainHeapObj || heap == kSmallHeapObj) && ctx->pc == ra)
                paranoid("after free", 2, ctx);
        }
        PS2_GUEST_CC void moveMemoryHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t p = GPR_U32(ctx, 4), ra = GPR_U32(ctx, 31);
            if (g_heapMove && g_moveShared && refsTo(p) > g_moveRefs)
            {
                ++g_movedShared;
                if (g_movedShared <= 8u || (g_movedShared & 1023u) == 0u)
                    std::fprintf(stderr, "[sa-heap] MoveMemory: block 0x%08x has %u references (shared geometry): left in place (#%u, ra 0x%08x)\n", p, refsTo(p), g_movedShared, ra);
                SET_GPR_U32(ctx, 2, p);
                ctx->pc = ra;
                return;
            }
            if (!g_heapMove)
            {
                // SA_HEAPMOVE=0 (experiment): the block stays where it is; callers see "not moved" (the same pointer back)
                SET_GPR_U32(ctx, 2, p);
                ctx->pc = ra;
                return;
            }
            paranoid("before move", 3, ctx);
            const uint32_t oldSize = rd32(p - 0x10u);
            g_origMoveMemory(rdram, ctx, runtime);
            const uint32_t nb = GPR_U32(ctx, 2);
            if (g_probe && nb != p && nb)
                probeMove(p, nb);
            evPush(2, p, nb, ra, oldSize | (rd32(nb - 0x10u) << 0 ? 0u : 0u));
            if (g_moveScan && nb != p && nb && g_pendMoves.size() < 64)
                g_pendMoves.push_back({p, nb, oldSize, ra});
            if (nb != p)
                evPush(5, nb, rd32(nb - 0x10u), ra, oldSize); // the block now at the new place: its size (c = old size)
            if (ctx->pc == ra)
                paranoid("after move", 6, ctx);
        }
        // [sa] FREEZE: who holds the allocators' lock (SA_HEAPLOCK_TRACK, default on; =0: not hooked). Every CMemoryMgr function takes
        // the heap semaphore (gp+0xA4, the game's only user is the main thread) with kFnHeapLock and gives it back with kFnHeapUnlock. A
        // host call that drops a guest call half done between the two keeps it taken: the next allocation of the main thread waits on it
        // for good (the freeze at the idle thread's pc 0x245e94, main thread "waiting 2/3" in MoveMemory). The tracker keeps the last
        // taker (lock call's ra, the allocator's caller, sp, frame, EE thread) and logs a lock wanted while it is still taken, naming
        // that taker; the freeze report shows the same (heapLockText).
        PS2Runtime::RecompiledFunction g_origHeapLock = nullptr, g_origHeapUnlock = nullptr;
        std::atomic<int> g_lockDepth{0};
        std::atomic<uint32_t> g_lockRa{0}, g_lockCaller{0}, g_lockSp{0}, g_lockFrame{0}, g_lockContended{0};
        std::atomic<int> g_lockThread{0};
        std::atomic<uint64_t> g_lockTakes{0};
        // the allocator's own return address: its prologue's `sd $ra, imm($sp)` (0xFFBF imm; the offset differs per allocator, 0x40 in
        // malloc 0x1005E0, 0x10 in free 0x1018E0), searched back from the lock call; 0 when not found
        uint32_t allocatorCaller(uint32_t lockRa, uint32_t sp)
        {
            for (uint32_t a = lockRa - 8u, n = 0; n < 24u && a >= ::gtasa::addr::kGuestRamLow; a -= 4u, ++n)
            {
                const uint32_t w = rd32(a);
                if ((w >> 16) == 0xFFBFu)
                    return inRam(sp + (w & 0xFFFFu), 4) ? rd32(sp + (w & 0xFFFFu)) : 0u;
            }
            return 0u;
        }
        PS2_GUEST_CC void heapLockHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t ra = GPR_U32(ctx, 31), sp = GPR_U32(ctx, 29) & 0x1FFFFFFFu;
            const uint32_t caller = allocatorCaller(ra, sp);
            const int tid = runtime->eeScheduler().currentThreadId();
            if (g_lockDepth.load(std::memory_order_relaxed) > 0)
            {
                const uint32_t n = g_lockContended.fetch_add(1, std::memory_order_relaxed) + 1u;
                if (n <= 8u)
                {
                    const uint32_t gp = GPR_U32(ctx, 28) & 0x1FFFFFFFu;
                    const uint32_t id = inRam(gp + kGpHeapSemaOffset, 4) ? rd32(gp + kGpHeapSemaOffset) : 0u;
                    const EeSemaphore *s = runtime->eeScheduler().semaphore(static_cast<int>(id));
                    std::fprintf(stderr,
                                 "[sa-heap] heap lock (sema %u, count %d) wanted at ra 0x%08x (caller 0x%08x, sp 0x%08x, thread %d, frame %u) while "
                                 "taken since frame %u by ra 0x%08x (caller 0x%08x, sp 0x%08x, thread %d) and not given back%s (#%u)\n",
                                 id, s ? s->count : -1, ra, caller, sp, tid, g_frameNo, g_lockFrame.load(), g_lockRa.load(), g_lockCaller.load(), g_lockSp.load(),
                                 g_lockThread.load(), s && s->count == 0 && tid == g_lockThread.load() ? ": the call that took it was dropped half done, this thread waits for good" : "", n);
                }
            }
            else
            {
                g_lockRa.store(ra, std::memory_order_relaxed);
                g_lockCaller.store(caller, std::memory_order_relaxed);
                g_lockSp.store(sp, std::memory_order_relaxed);
                g_lockFrame.store(g_frameNo, std::memory_order_relaxed);
                g_lockThread.store(tid, std::memory_order_relaxed);
            }
            g_lockDepth.fetch_add(1, std::memory_order_relaxed);
            g_lockTakes.fetch_add(1, std::memory_order_relaxed);
            g_origHeapLock(rdram, ctx, runtime);
        }
        PS2_GUEST_CC void heapUnlockHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (g_lockDepth.load(std::memory_order_relaxed) > 0)
                g_lockDepth.fetch_sub(1, std::memory_order_relaxed);
            g_origHeapUnlock(rdram, ctx, runtime);
        }

        uint32_t g_exhaustedDepth = 0;
        uint32_t g_exhaustedFrame = 0, g_exhaustedRun = 0;
        std::atomic<uint32_t> g_exhaustedRefused{0};

        // ---- SA_HEAPMOVESCAN=1: after a real move (the block went to a new place) look for words still pointing into the old block ----
        uint32_t blockOf(uint32_t addr, uint32_t &hdrSize)
        {
            const uint32_t end = rd32(kMainHeapObj + 4u);
            uint32_t b = rd32(kMainHeapObj);
            for (uint32_t n = 0; n < 4000000u && b < end; ++n)
            {
                const uint32_t size = rd32(b);
                if (addr >= b && addr < b + 0x10u + size)
                {
                    hdrSize = size;
                    return b;
                }
                if ((size & 0xFu) || !size)
                    break;
                b += 0x10u + size;
            }
            hdrSize = 0;
            return 0;
        }
        void moveScanFrame()
        {
            if (!g_moveScan || g_pendMoves.empty())
                return;
            const size_t n = std::min<size_t>(g_pendMoves.size(), 8);
            uint32_t lo = 0xFFFFFFFFu, hi = 0;
            for (size_t i = 0; i < n; ++i)
            {
                lo = std::min(lo, g_pendMoves[i].p);
                hi = std::max(hi, g_pendMoves[i].p + g_pendMoves[i].size);
            }
            for (uint32_t a = 0; a + 4u <= PS2_RAM_SIZE && a < limits::guestRamTop(); a += 4u) // [sa] the heap's RAM (was a fixed 128 MB)
            {
                const uint32_t v = rd32(a);
                if (v < lo || v >= hi)
                    continue;
                for (size_t i = 0; i < n; ++i)
                {
                    const PendingMove &m = g_pendMoves[i];
                    if (v < m.p || v >= m.p + m.size)
                        continue;
                    if (a >= m.p - 0x10u && a < m.p + m.size) // inside the old block's place: whatever lives there now
                        continue;
                    if (v != m.p) // interior values: block links of the neighbours that took the place over; only exact payload pointers are counted
                        continue;
                    if (g_staleFound++ >= 60)
                        continue;
                    uint32_t bs = 0;
                    const uint32_t blk = blockOf(a, bs);
                    std::fprintf(stderr, "[sa-heap] STALE REF f%u: word at 0x%08x (block 0x%08x size 0x%x, +0x%x, field +8=0x%08x) = 0x%08x points %s into the old place of 0x%x (size 0x%x, moved to 0x%x by ra 0x%x)%s\n",
                                 g_frameNo, a, blk, bs, blk ? a - blk : 0u, blk ? rd32(blk + 8u) : 0u, v, v == m.p ? "at the start" : "inside", m.p, m.size, m.nb, m.ra,
                                 (a >= m.nb && a < m.nb + m.size) ? " [inside the moved block itself: an unadjusted internal pointer]" : "");
                }
            }
            ++g_moveScans;
            g_pendMoves.erase(g_pendMoves.begin(), g_pendMoves.begin() + static_cast<long>(n));
            if (g_pendMoves.size() > 64)
                g_pendMoves.clear();
        }
        // ---- [sa] shared geometry: MoveMemory callers (0x243xxx / 0x244xxx compaction) fix up the model's atomic and ONE entity's atomic only ----
        // Measured (SA_HEAPMOVESCAN=1): after a move, other words still hold the old payload address (the other atomics sharing the
        // geometry); the next entity then moves "its" old pointer, i.e whatever block took the old place, and adds the move delta to its
        // fields (+0x2C..+0x38, +0x5C): heap corruption. A block with more than 2 references is left where it is (SA_HEAPMOVE_SHARED=0: the game's way).
        std::vector<uint32_t> g_startBits; // 16-byte granule bitmap of the used blocks' payload addresses
        std::unordered_map<uint32_t, uint16_t> g_refCount;
        uint32_t g_refFrame = 0xFFFFFFFFu;
        void buildRefCounts()
        {
            g_refCount.clear();
            const uint32_t end = rd32(kMainHeapObj + 4u);
            const uint32_t start = rd32(kMainHeapObj);
            g_startBits.assign((PS2_RAM_SIZE >> 4) / 32u + 1u, 0u);
            for (uint32_t b = start, n = 0; b < end && n < 4000000u; ++n)
            {
                const uint32_t size = rd32(b);
                if ((size & 0xFu) || b + 0x10u + size > end)
                    break;
                if (rd8(b + 4u))
                {
                    const uint32_t pl = (b + 0x10u) >> 4;
                    g_startBits[pl >> 5] |= 1u << (pl & 31u);
                }
                b += 0x10u + size;
            }
            for (uint32_t a = start; a + 4u <= end && a + 4u <= PS2_RAM_SIZE; a += 4u)
            {
                const uint32_t v = rd32(a);
                if ((v & 0xFu) || v < start || v >= end)
                    continue;
                const uint32_t pl = v >> 4;
                if (g_startBits[pl >> 5] & (1u << (pl & 31u)))
                    ++g_refCount[v];
            }
            g_refFrame = g_frameNo;
        }
        uint32_t refsTo(uint32_t p)
        {
            if (g_refFrame != g_frameNo)
                buildRefCounts();
            const auto it = g_refCount.find(p);
            return it == g_refCount.end() ? 0u : it->second;
        }
        // a line every 30 s: heap free / largest block, streaming use, give-ups (SA_HEAPTRACE=0 off): shows a slow drift in a long run
        void heapTrace()
        {
            static bool off = sa_env::off("SA_HEAPTRACE");
            static auto next = std::chrono::steady_clock::now() + std::chrono::seconds(30);
            if (off || std::chrono::steady_clock::now() < next)
                return;
            next = std::chrono::steady_clock::now() + std::chrono::seconds(30);
            const HeapWalk w = heapWalk(kMainHeapObj, "main", false);
            const uint32_t fr = w.freeBytes, largest = w.largestFree;
            static uint32_t s_badSeen = 0; // [sa] a worse walk than before: name the blocks (the counts alone cannot be followed up)
            if (w.bad > s_badSeen)
            {
                s_badSeen = w.bad;
                heapWalk(kMainHeapObj, "main", true);
            }
            std::string top;
            if (g_reRequest.size() == kStreamIds)
            {
                std::vector<std::pair<uint16_t, uint32_t>> v;
                for (uint32_t i = 0; i < kStreamIds; ++i)
                    if (g_reRequest[i])
                        v.push_back({g_reRequest[i], i});
                std::sort(v.rbegin(), v.rend());
                char b[48];
                for (size_t i = 0; i < v.size() && i < 8; ++i)
                {
                    std::snprintf(b, sizeof b, " %u:%ux", v[i].second, v[i].first);
                    top += b;
                }
                std::fill(g_reRequest.begin(), g_reRequest.end(), 0);
            }
            if (!top.empty())
                std::fprintf(stderr, "[sa-heap] re-requested after removal (id:count, last 30 s):%s\n", top.c_str());
            std::fprintf(stderr, "[sa-heap] trace f%u: heap free %.2f MB, largest %.2f MB, stream %.1f/%.1f MB, exhausted calls %u, free blocks %u (walk problems %u), used blocks %u, thrash %u, lru removed %u\n", g_frameNo, fr / 1048576.0,
                         largest / 1048576.0, rd32(kMemUsed) / 1048576.0, rd32(kMemAvailable) / 1048576.0, g_heapExhausted.load(), w.freeBlocks, w.bad, w.usedBlocks, g_thrash.load(), g_lruRemoved.load());
        }
        // ---- [sa] SA_MEMPROBE=1: where the guest heap and the streaming budget go (read-only; `memprobe` control command).
        // Live main-heap blocks are tracked from the try-allocate hook (0x10CED0) with the first three return addresses found on the
        // stack that sit after a jal / jalr (a heuristic: the real callers are the frames above the allocator), dropped at free and
        // moved with MoveMemory. The report joins them to a walk of the heap, so blocks the tracking missed show as "unknown".
        struct LiveRec
        {
            uint32_t size, ra[3], frame;
        };
        std::unordered_map<uint32_t, LiveRec> g_live;
        bool isCallSite(uint32_t ra)
        {
            if (ra < ::gtasa::addr::worldrender::overrides::kElfEntry || ra >= ::gtasa::addr::kCodeScanEnd || (ra & 3u))
                return false;
            const uint32_t op = rd32(ra - 8u);
            return (op >> 26) == 3u || (op & 0xFC1FFFFFu) == 0x0000F809u; // jal / jalr ra
        }
        void probeAlloc(uint8_t *, R5900Context *ctx, uint32_t heap, uint32_t size)
        {
            const uint32_t pay = GPR_U32(ctx, 2);
            if (heap != kMainHeapObj || !pay)
                return;
            LiveRec r{rd32(pay - 0x10u), {0, 0, 0}, g_frameNo};
            (void)size;
            const uint32_t sp = GPR_U32(ctx, 29);
            int n = 0;
            for (uint32_t i = 0; i < 96u && n < 3; ++i)
            {
                const uint32_t w = rd32(sp + i * 4u);
                if (w >= kAllocatorCodeEnd && isCallSite(w))
                    r.ra[n++] = w;
            }
            g_live[pay] = r;
        }
        void probeFree(uint32_t pay) { g_live.erase(pay); }
        void probeMove(uint32_t from, uint32_t to)
        {
            const auto it = g_live.find(from);
            if (it == g_live.end())
                return;
            const LiveRec r = it->second;
            g_live.erase(it);
            g_live[to] = r;
        }
        const char *streamKind(uint32_t id)
        {
            using namespace ::gtasa::wideids;
            return id < kTxdBase ? "dff" : id < kColBase ? "txd" : id < kIplBase ? "col" : id < kIdBase[4] ? "ipl" : id < kIdBase[5] ? "dat" : id < kIdBase[6] ? "ifp" : id < kIdBase[7] ? "rrr" : "scm";
        }
        // [sa] `streamwhy` (diagnostic, read-only, runs on the control thread so it answers while the game thread is stuck): why
        // the streamer cannot get under its budget. Walks the loaded list both ways (cycle / broken chain), and splits what is loaded
        // (load state 1) by kind, in the list or not, and what keeps it (model refs at modelinfo +0x8, txd refs, flag bits of +6).
        std::string streamWhy()
        {
            using namespace ::gtasa::wideids;
            std::string out = "ok";
            char b[400];
            auto line = [&](const char *fmt, auto... a) {
                std::snprintf(b, sizeof b, fmt, a...);
                out += " ;; ";
                out += b;
            };
            auto rd16s = [](uint32_t a) { return static_cast<int16_t>(sa_guest::load<uint16_t>(g_ram, a, inRam(a, 2))); };
            const uint32_t startNode = rd32(kLoadedListStart), endNode = rd32(kLoadedListEnd);
            auto idOf = [&](uint32_t node) { return node >= kStreamInfo ? (node - kStreamInfo) / 12u : 0xFFFFFFFFu; };
            const uint32_t sId = idOf(startNode), eId = idOf(endNode);
            line("memUsed=%.2fMB avail=%.2fMB start=0x%x(id %u) end=0x%x(id %u)", rd32(kMemUsed) / 1048576.0, rd32(kMemAvailable) / 1048576.0, startNode, sId, endNode, eId);
            std::vector<uint8_t> seen(kStreamIds, 0); // bit 1: on the next walk, bit 2: on the prev walk
            for (int dir = 0; dir < 2; ++dir)
            {
                const uint32_t from = dir ? eId : sId, to = dir ? sId : eId;
                uint32_t id = from, steps = 0, cycleAt = 0xFFFFFFFFu, brokenAt = 0xFFFFFFFFu;
                std::vector<uint8_t> vis(kStreamIds, 0);
                while (steps < 70000u)
                {
                    if (id >= kStreamIds) { brokenAt = id; break; }
                    const int16_t nx = rd16s(kStreamInfo + 12u * id + (dir ? 2u : 0u));
                    if (nx < 0) { brokenAt = id; break; }
                    id = static_cast<uint32_t>(nx);
                    if (id == to)
                        break;
                    if (id >= kStreamIds) { brokenAt = id; break; }
                    if (vis[id]) { cycleAt = id; break; }
                    vis[id] = 1;
                    seen[id] |= static_cast<uint8_t>(1u << dir);
                    ++steps;
                }
                line("walk %s: %u nodes, %s%u", dir ? "prev(end->start)" : "next(start->end)", steps,
                     cycleAt != 0xFFFFFFFFu ? "CYCLE at id " : brokenAt != 0xFFFFFFFFu ? "BROKEN at id " : "reached the other end ",
                     cycleAt != 0xFFFFFFFFu ? cycleAt : brokenAt != 0xFFFFFFFFu ? brokenAt : to);
            }
            // loaded entries: kind / in list / held
            struct Acc { uint32_t n = 0; uint64_t bytes = 0; };
            std::map<std::string, Acc> acc;
            uint64_t total = 0;
            uint32_t flagHist[8] = {};
            const uint32_t txdPool = rd32(kTxdPoolPtr), txdObjs = rd32(txdPool), txdFlags = rd32(txdPool + 4u);
            std::vector<std::pair<uint32_t, uint32_t>> heldBig; // (bytes, id) of models with refs
            const uint32_t scanEnd = std::min({kStreamIds, sId, eId}); // every id below the sentinels (kScanIds stops before the col ids)
            for (uint32_t id = 0; id < scanEnd; ++id)
            {
                const uint8_t fl = rd8(kStreamInfo + 12u * id + 6u);
                const uint32_t bytes = (rd32(kStreamInfo + 12u * id + 8u) >> 20) * 2048u;
                if ((fl & 7u) != 1u)
                {
                    if (fl & 7u) // requested / being read / big-file second half: not "loaded" but may hold memory
                    {
                        char key[64];
                        std::snprintf(key, sizeof key, "%s/state%u", streamKind(id), fl & 7u);
                        Acc &a = acc[key];
                        ++a.n, a.bytes += bytes;
                    }
                    continue;
                }
                total += bytes;
                for (int k = 3; k < 8; ++k)
                    if (fl & (1u << k))
                        ++flagHist[k];
                const char *kind = streamKind(id);
                int refs = -1;
                if (id < kTxdBase)
                {
                    const uint32_t mi = rd32(kModelInfoPtrs + 4u * id);
                    refs = mi ? rd16s(mi + 8u) : -2;
                }
                else if (id < kColBase && txdObjs && txdFlags)
                {
                    const uint32_t slot = id - kTxdBase;
                    refs = (rd8(txdFlags + slot) & 0x80u) ? -3 : rd16s(txdObjs + 12u * slot + 4u);
                }
                const char *held = refs > 0 ? "refs" : refs == 0 ? "free" : refs == -1 ? "n/a" : "nomi";
                char key[96];
                std::snprintf(key, sizeof key, "%s/%s/%s/%s", kind, (seen[id] & 1u) ? "inlist" : "NOTINLIST", held, (fl & 0xF8u) ? "flagged" : "plain");
                Acc &a = acc[key];
                ++a.n, a.bytes += bytes;
                if (refs > 0 && id < kTxdBase)
                    heldBig.push_back({bytes, id});
            }
            line("loaded total %.2fMB (memUsed - total = %.2fMB); flag bits 3..7 set on: %u %u %u %u %u", total / 1048576.0,
                 (static_cast<double>(rd32(kMemUsed)) - static_cast<double>(total)) / 1048576.0, flagHist[3], flagHist[4], flagHist[5], flagHist[6], flagHist[7]);
            for (const auto &[k, a] : acc)
                line("%s n=%u %.2fMB", k.c_str(), a.n, a.bytes / 1048576.0);
            std::sort(heldBig.rbegin(), heldBig.rend());
            for (size_t i = 0; i < heldBig.size() && i < 10; ++i)
            {
                const uint32_t mi = rd32(kModelInfoPtrs + 4u * heldBig[i].second);
                line("held_big id=%u %.2fMB refs=%d", heldBig[i].second, heldBig[i].first / 1048576.0, rd16s(mi + 8u));
            }
            // collision data of streamed col models (CBaseModelInfo +0x14 CColModel, +0x12 bit 0x80 = from a streamed col file; CColModel
            // +0x28 col slot, +0x2C CCollisionData: CColStore::RemoveCol 0x39F3F0 frees it for the ids in the slot's range +0x22..+0x24)
            {
                const uint32_t colPool = rd32(kColPoolPtr), colObjs = rd32(colPool), colFlags = rd32(colPool + 4u);
                uint32_t nLive = 0, nLeak = 0, nLeakOut = 0;
                uint64_t bLive = 0, bLeak = 0, bLeakOut = 0;
                std::map<uint32_t, uint32_t> leakSlots;
                for (uint32_t id = 0; id < kTxdBase && colObjs && colFlags; ++id)
                {
                    const uint32_t mi = rd32(kModelInfoPtrs + 4u * id);
                    if (!mi || !inRam(mi, 0x18) || !(sa_guest::load<uint16_t>(g_ram, mi + 0x12u, true) & 0x80u))
                        continue;
                    const uint32_t col = rd32(mi + 0x14u);
                    if (!col || !inRam(col, 0x30) || !rd32(col + 0x2Cu))
                        continue;
                    const uint32_t data = rd32(col + 0x2Cu), bytes = inRam(data - 0x10u, 4) ? rd32(data - 0x10u) : 0u;
                    const uint32_t slot = colModelSlot(col);
                    const bool slotLoaded = (rd8(kStreamInfo + 12u * (kColBase + slot) + 6u) & 7u) == 1u;
                    if (slotLoaded)
                    {
                        ++nLive, bLive += bytes;
                        continue;
                    }
                    const bool used = !(rd8(colFlags + slot) & 0x80u);
                    const int lo = used ? rd16s(colObjs + 0x2Cu * slot + 0x22u) : 0, hi = used ? rd16s(colObjs + 0x2Cu * slot + 0x24u) : -1;
                    ++nLeak, bLeak += bytes, ++leakSlots[slot];
                    if (static_cast<int>(id) < lo || static_cast<int>(id) > hi)
                        ++nLeakOut, bLeakOut += bytes;
                }
                line("colmodels with data: slot loaded n=%u %.2fMB | slot NOT loaded n=%u %.2fMB (of them outside the slot's id range n=%u %.2fMB) in %zu slots",
                     nLive, bLive / 1048576.0, nLeak, bLeak / 1048576.0, nLeakOut, bLeakOut / 1048576.0, leakSlots.size());
                int shown = 0;
                for (const auto &[s, c] : leakSlots)
                    if (shown++ < 8)
                    {
                        const bool used = !(rd8(colFlags + s) & 0x80u);
                        line("col_leak slot=%u n=%u range=%d..%d", s, c, used ? rd16s(colObjs + 0x2Cu * s + 0x22u) : 0, used ? rd16s(colObjs + 0x2Cu * s + 0x24u) : -1);
                    }
            }
            // entities holding an RW object (CLinkList<CEntity*>: used head +0, tail +0xC; a link is data, prev, next)
            {
                uint32_t link = rd32(kRwInstances + 8u), n = 0;
                const uint32_t tail = kRwInstances + 0xCu;
                std::map<int, uint32_t> byModel;
                while (link && link != tail && n < 70000u && inRam(link, 12))
                {
                    const uint32_t ent = rd32(link);
                    if (ent && inRam(ent, 0x24))
                        ++byModel[rd16s(ent + 0x22u)];
                    link = rd32(link + 8u);
                    ++n;
                }
                uint64_t mb = 0;
                for (const auto &[m, c] : byModel)
                    if (m >= 0 && static_cast<uint32_t>(m) < kTxdBase && (rd8(kStreamInfo + 12u * m + 6u) & 7u) == 1u)
                        mb += (rd32(kStreamInfo + 12u * m + 8u) >> 20) * 2048u;
                line("rw_instances used=%u%s distinct models=%zu their loaded size=%.2fMB", n, link == tail ? "" : " (walk did not end at the tail)", byModel.size(), mb / 1048576.0);
            }
            return out;
        }
        void probeReport()
        {
            std::string out = "ok";
            char b[400];
            auto line = [&](const char *fmt, auto... a) {
                std::snprintf(b, sizeof b, fmt, a...);
                out += " ;; ";
                out += b;
            };
            // ---- owners of streaming ids
            enum Own { kStock = 0, kDonor, kConsole, kPcNoDonor, kModTxd, kOwnN };
            const char *ownName[kOwnN] = {"stock", "modstandin_donor", "mod_console_fmt", "mod_pc_nodonor", "mod_txd"};
            std::vector<uint8_t> own(kStreamIds, kStock);
            uint32_t nDonor = 0, nConsole = 0, nPc = 0;
            for (const auto &m : gtasa::newids::models())
            {
                if (m.ideId < 0 || static_cast<uint32_t>(m.ideId) >= ::gtasa::wideids::kModelSlots)
                    continue;
                const uint8_t o = !m.donor.empty() ? kDonor : m.pc ? kPcNoDonor : kConsole;
                own[size_t(m.ideId)] = o;
                (o == kDonor ? nDonor : o == kConsole ? nConsole : nPc)++;
                const uint32_t mi = rd32(kModelInfoPtrs + 4u * uint32_t(m.ideId));
                if (mi)
                {
                    const uint16_t slot = uint16_t(rd32(mi + 8u) >> 16); // s16 at +0xA
                    if (slot < ::gtasa::wideids::kTxdSlots && ::gtasa::wideids::kTxdBase + slot < kStreamIds)
                        own[::gtasa::wideids::kTxdBase + slot] = kModTxd;
                }
            }
            for (uint32_t id = ::gtasa::wideids::kTxdBase + 3604u; id < ::gtasa::wideids::kColBase; ++id) // txd slots the disc does not use
                own[id] = kModTxd;
            // ---- stream residency by kind and owner (decoding A: size = packed >> 20 sectors; B: packed & 0xFFF)
            struct Acc
            {
                uint32_t n = 0;
                uint64_t a = 0, bsz = 0;
            };
            std::map<std::string, Acc> res, reg; // resident (loaded) / registered, key "kind/owner"
            uint64_t sumA = 0, sumB = 0;
            std::vector<std::pair<uint32_t, uint32_t>> big; // (bytes A, id)
            for (uint32_t id = 0; id < kScanIds; ++id)
            {
                const uint8_t st = g_ram[kStreamInfo + 12u * id + 6u] & 7u;
                const uint32_t pk = rd32(kStreamInfo + 12u * id + 8u);
                const uint32_t sa = pk >> 20, sb = pk & 0xFFFu;
                if (!pk)
                    continue;
                const std::string key = std::string(streamKind(id)) + "/" + ownName[own[id]];
                Acc &r = reg[key];
                ++r.n, r.a += sa * 2048ull, r.bsz += sb * 2048ull;
                if (st == 1u)
                {
                    Acc &x = res[key];
                    ++x.n, x.a += sa * 2048ull, x.bsz += sb * 2048ull;
                    sumA += sa * 2048ull, sumB += sb * 2048ull;
                    big.push_back({sa * 2048u, id});
                }
            }
            std::sort(big.rbegin(), big.rend());
            line("probe f%u ms_memoryUsed=%.2fMB sum_loaded_sizes A(>>20)=%.2fMB B(&0xFFF)=%.2fMB (the one matching ms_memoryUsed is the size field) mod_ids donor=%u console=%u pc_nodonor=%u", g_frameNo,
                 rd32(kMemUsed) / 1048576.0, sumA / 1048576.0, sumB / 1048576.0, nDonor, nConsole, nPc);
            if (gtasa::texarena::enabled())
            {
                uint32_t au = 0, af = 0, al = 0;
                gtasa::texarena::stats(au, af, al);
                line("stream_real ms_memoryUsed=%.2fMB (main heap only) + texture arena used=%.2fMB (not charged) = %.2fMB real; arena=%.0fMB free=%.2fMB",
                     rd32(kMemUsed) / 1048576.0, au / 1048576.0, (rd32(kMemUsed) + au) / 1048576.0, (au + af) / 1048576.0, af / 1048576.0);
            }
            for (const auto &[k, a] : res)
                line("stream_resident %s n=%u A=%.2fMB B=%.2fMB", k.c_str(), a.n, a.a / 1048576.0, a.bsz / 1048576.0);
            for (const auto &[k, a] : reg)
                if (k.find("/stock") == std::string::npos)
                    line("stream_registered %s n=%u A=%.2fMB B=%.2fMB", k.c_str(), a.n, a.a / 1048576.0, a.bsz / 1048576.0);
            for (size_t i = 0; i < big.size() && i < 12; ++i)
                line("stream_big_loaded #%zu id=%u %s/%s %.2fMB raw=0x%08x", i + 1, big[i].second, streamKind(big[i].second), ownName[own[big[i].second]], big[i].first / 1048576.0,
                     rd32(kStreamInfo + 12u * big[i].second + 8u));
            // mod model ids: registered size (the donor-sized stand-ins)
            {
                std::vector<std::pair<uint32_t, uint32_t>> v;
                uint64_t tot = 0;
                for (uint32_t id = 0; id < 0x3AE8u; ++id)
                    if (own[id] != kStock)
                    {
                        const uint32_t sz = (rd32(kStreamInfo + 12u * id + 8u) >> 20) * 2048u;
                        v.push_back({sz, id});
                        tot += sz;
                    }
                std::sort(v.rbegin(), v.rend());
                line("mod_model_ids n=%zu registered_total=%.2fMB (decoding A)", v.size(), tot / 1048576.0);
                for (size_t i = 0; i < v.size() && i < 8; ++i)
                    line("mod_model_biggest id=%u %.3fMB %s", v[i].second, v[i].first / 1048576.0, ownName[own[v[i].second]]);
            }
            // ---- re-requests (cumulative since the start)
            {
                std::vector<std::pair<uint32_t, uint32_t>> v;
                uint64_t tot = 0, totReq = 0, totOut = 0, totOther = 0;
                std::map<std::string, uint64_t> byOwn, byKind;
                for (uint32_t id = 0; id < kStreamIds; ++id)
                {
                    totReq += g_probeReq[id], totOut += g_probeLruOut[id], totOther += g_probeOtherOut[id];
                    if (g_probeReReq[id])
                    {
                        v.push_back({g_probeReReq[id], id});
                        tot += g_probeReReq[id];
                        byOwn[ownName[own[id]]] += g_probeReReq[id];
                        byKind[streamKind(id)] += g_probeReReq[id];
                    }
                }
                std::sort(v.rbegin(), v.rend());
                line("rerequest total=%llu (loads started %llu, LRU removals %llu, other removals %llu)", (unsigned long long)tot, (unsigned long long)totReq,
                     (unsigned long long)totOut, (unsigned long long)totOther);
                for (auto &[k, c] : byOwn)
                    line("rerequest_by_owner %s %llu", k.c_str(), (unsigned long long)c);
                for (auto &[k, c] : byKind)
                    line("rerequest_by_kind %s %llu", k.c_str(), (unsigned long long)c);
                for (size_t i = 0; i < v.size() && i < 20; ++i)
                {
                    const uint32_t id = v[i].second;
                    line("rerequest_top #%zu id=%u %s/%s x%u (loads %u, lru-out %u, size %.3fMB)", i + 1, id, streamKind(id), ownName[own[id]], v[i].first, g_probeReq[id], g_probeLruOut[id],
                         (rd32(kStreamInfo + 12u * id + 8u) >> 20) * 2048 / 1048576.0);
                }
            }
            // ---- heap: walk, histograms, biggest used blocks, by caller
            {
                const uint32_t heap = kMainHeapObj, start = rd32(heap), end = rd32(heap + 4u);
                uint32_t fb[32] = {}, ub[32] = {};
                uint64_t fbs[32] = {}, ubs[32] = {};
                struct Blk
                {
                    uint32_t size, addr, tag;
                };
                std::vector<Blk> usedBig;
                std::map<uint32_t, std::pair<uint64_t, uint32_t>> tagAcc; // tag -> bytes, count
                struct CallerAcc
                {
                    uint64_t bytes = 0;
                    uint32_t n = 0, biggest = 0;
                };
                std::map<uint32_t, CallerAcc> by1;
                std::map<std::pair<uint32_t, uint32_t>, CallerAcc> by12;
                uint64_t unknownBytes = 0, usedBytes = 0, freeBytes = 0;
                uint32_t unknownN = 0, blocks = 0, usedN = 0, freeN = 0;
                uint32_t b = start;
                auto lg = [](uint32_t sz) {
                    uint32_t k = 0;
                    while ((sz >> (k + 1)) && k < 31)
                        ++k;
                    return k;
                };
                std::vector<std::pair<uint32_t, uint32_t>> usedIntervals; // (pay, sz) sorted by pay
                while (b < end && b + 0x10u <= PS2_RAM_SIZE)
                {
                    const uint32_t sz = rd32(b);
                    if ((sz & 0xFu) || b + 0x10u + sz > end)
                        break;
                    ++blocks;
                    if (rd8(b + 4u))
                    {
                        const uint32_t pay = b + 0x10u;
                        usedIntervals.push_back({pay, sz});
                        ++ub[lg(sz)], ubs[lg(sz)] += sz, usedBytes += sz, ++usedN;
                        const uint32_t tag = rd32(b + 4u) >> 16;
                        auto &t = tagAcc[tag];
                        t.first += sz, ++t.second;
                        if (sz >= 0x10000u)
                            usedBig.push_back({sz, pay, tag});
                        const auto it = g_live.find(pay);
                        if (it == g_live.end())
                            unknownBytes += sz, ++unknownN;
                        else
                        {
                            CallerAcc &c1 = by1[it->second.ra[0]];
                            c1.bytes += sz, ++c1.n, c1.biggest = std::max(c1.biggest, sz);
                            CallerAcc &c2 = by12[{it->second.ra[0], it->second.ra[1]}];
                            c2.bytes += sz, ++c2.n, c2.biggest = std::max(c2.biggest, sz);
                        }
                    }
                    else
                        ++fb[lg(sz)], fbs[lg(sz)] += sz, freeBytes += sz, ++freeN;
                    b += 0x10u + sz;
                }
                line("heap blocks=%u used=%u/%.2fMB free=%u/%.2fMB tracked_live=%zu unknown_used=%u/%.2fMB (allocated before tracking or moved untracked)", blocks, usedN, usedBytes / 1048576.0,
                     freeN, freeBytes / 1048576.0, g_live.size(), unknownN, unknownBytes / 1048576.0);
                for (uint32_t k = 0; k < 32; ++k)
                    if (fb[k] || ub[k])
                        line("heap_hist size>=2^%u (%uB..) free n=%u %.2fMB | used n=%u %.2fMB", k, 1u << k, fb[k], fbs[k] / 1048576.0, ub[k], ubs[k] / 1048576.0);
                std::sort(usedBig.begin(), usedBig.end(), [](const Blk &x, const Blk &y) { return x.size > y.size; });
                for (size_t i = 0; i < usedBig.size() && i < 20; ++i)
                {
                    const auto it = g_live.find(usedBig[i].addr);
                    const LiveRec z{0, {0, 0, 0}, 0};
                    const LiveRec &r = it == g_live.end() ? z : it->second;
                    line("heap_big_used #%zu addr=0x%08x size=%.3fMB tag=0x%04x callers=%08x,%08x,%08x allocframe=%u", i + 1, usedBig[i].addr, usedBig[i].size / 1048576.0, usedBig[i].tag, r.ra[0],
                         r.ra[1], r.ra[2], r.frame);
                }
                for (auto &[tag, v] : tagAcc)
                    line("heap_tag 0x%04x used %.2fMB n=%u", tag, v.first / 1048576.0, v.second);
                std::vector<std::pair<uint64_t, uint32_t>> o1;
                for (auto &[ra, c] : by1)
                    o1.push_back({c.bytes, ra});
                std::sort(o1.rbegin(), o1.rend());
                for (size_t i = 0; i < o1.size() && i < 25; ++i)
                    line("heap_by_caller1 #%zu ra=%08x %.2fMB n=%u biggest=%.3fMB", i + 1, o1[i].second, o1[i].first / 1048576.0, by1[o1[i].second].n, by1[o1[i].second].biggest / 1048576.0);
                std::vector<std::pair<uint64_t, std::pair<uint32_t, uint32_t>>> o2;
                for (auto &[k, c] : by12)
                    o2.push_back({c.bytes, k});
                std::sort(o2.rbegin(), o2.rend());
                for (size_t i = 0; i < o2.size() && i < 15; ++i)
                    line("heap_by_caller12 #%zu ra=%08x<-%08x %.2fMB n=%u", i + 1, o2[i].second.first, o2[i].second.second, o2[i].first / 1048576.0, by12[o2[i].second].n);
                // ---- [sa] txd pixels: walk loaded CTxdStore dictionaries and sum RwRaster pixel/palette heap blocks
                {
                    const uint32_t txdPool = rd32(kGp + 0x0F64u);
                    const uint32_t objs = txdPool && inRam(txdPool, 12u) ? rd32(txdPool) : 0u; // [sa] bugs3: inRam = inSpan (no wrap) in these guards
                    const uint32_t bmap = txdPool && inRam(txdPool, 12u) ? rd32(txdPool + 4u) : 0u;
                    const uint32_t nSlots = txdPool && inRam(txdPool, 12u) ? std::min<uint32_t>(rd32(txdPool + 8u), 4096u) : 0u;
                    std::unordered_set<uint32_t> seenBlk;
                    struct TxdSz { uint64_t bytes; uint32_t slot, texCount; };
                    std::vector<TxdSz> perTxd;
                    uint64_t totalPixBytes = 0, heapPixBytes = 0, arenaPixBytes = 0;
                    uint32_t loadedTxds = 0, totalRasters = 0;
                    std::vector<std::pair<uint32_t, uint32_t>> arenaIntervals;
                    if (gtasa::texarena::enabled())
                    {
                        const uint32_t aStart = rd32(gtasa::texarena::arenaHeapObj());
                        const uint32_t aEnd = rd32(gtasa::texarena::arenaHeapObj() + 4u);
                        uint32_t ab = aStart;
                        while (ab >= gtasa::texarena::arenaStart() && ab < aEnd && ab + 0x10u <= gtasa::texarena::kArenaEnd)
                        {
                            const uint32_t sz = rd32(ab);
                            if ((sz & 0xFu) || ab + 0x10u + sz > aEnd)
                                break;
                            if (rd8(ab + 4u))
                                arenaIntervals.push_back({ab + 0x10u, sz});
                            ab += 0x10u + sz;
                        }
                    }
                    auto countBlk = [&](uint32_t ptr, uint64_t &txdBytes) {
                        if (!inRam(ptr, 4u))
                            return;
                        const auto &ivs = gtasa::texarena::inArena(ptr) ? arenaIntervals : usedIntervals;
                        const bool isArena = gtasa::texarena::inArena(ptr);
                        auto it = std::upper_bound(ivs.begin(), ivs.end(), ptr,
                                                   [](uint32_t p, const std::pair<uint32_t, uint32_t> &iv) { return p < iv.first; });
                        if (it == ivs.begin())
                            return;
                        --it;
                        if (ptr >= it->first + it->second)
                            return;
                        if (!seenBlk.insert(it->first).second)
                            return;
                        txdBytes += it->second;
                        (isArena ? arenaPixBytes : heapPixBytes) += it->second;
                    };
                    for (uint32_t slot = 0; slot < nSlots && objs && bmap; ++slot)
                    {
                        if (rd8(bmap + slot) & 0x80u)
                            continue;
                        const uint32_t dict = rd32(objs + slot * 12u);
                        if (!dict || !inRam(dict, 16u))
                            continue;
                        ++loadedTxds;
                        const uint32_t head = dict + 8u;
                        uint32_t node = rd32(head);
                        uint32_t texN = 0;
                        uint64_t txdBytes = 0;
                        while (node && node != head && inRam(node, 8u) && texN < 4096u)
                        {
                            const uint32_t tex = node - 8u;
                            const uint32_t next = rd32(node);
                            const uint32_t raster = inRam(tex, 4u) ? rd32(tex) : 0u;
                            if (raster && inRam(raster, 0x30u))
                            {
                                ++totalRasters;
                                const uint32_t cpPixels = rd32(raster + 4u);
                                const uint32_t palette = rd32(raster + 8u);
                                countBlk(cpPixels, txdBytes);
                                countBlk(palette, txdBytes);
                            }
                            ++texN;
                            node = next;
                        }
                        totalPixBytes += txdBytes;
                        perTxd.push_back({txdBytes, slot, texN});
                    }
                    std::sort(perTxd.begin(), perTxd.end(), [](const TxdSz &a, const TxdSz &b) { return a.bytes > b.bytes; });
                    const double streamUsed = std::max<double>(1.0, rd32(kMemUsed));
                    const double heapU = std::max<double>(1.0, usedBytes);
                    const double avgKb = loadedTxds ? (totalPixBytes / 1024.0) / loadedTxds : 0.0;
                    const uint64_t maxB = perTxd.empty() ? 0ull : perTxd[0].bytes;
                    const uint32_t maxSlot = perTxd.empty() ? 0u : perTxd[0].slot;
                    line("txd_pixels loaded=%u rasters=%u blocks=%zu total=%.2fMB (heap=%.2fMB arena=%.2fMB, %.1f%% heap_used, %.1f%% stream) avg=%.1fKB max=%.3fMB(slot=%u)",
                         loadedTxds, totalRasters, seenBlk.size(), totalPixBytes / 1048576.0, heapPixBytes / 1048576.0, arenaPixBytes / 1048576.0,
                         100.0 * heapPixBytes / heapU, 100.0 * totalPixBytes / streamUsed, avgKb, maxB / 1048576.0, maxSlot);
                    for (size_t i = 0; i < perTxd.size() && i < 8; ++i)
                        line("txd_pixels_top #%zu slot=%u tex=%u %.3fMB", i + 1, perTxd[i].slot, perTxd[i].texCount, perTxd[i].bytes / 1048576.0);
                }
            }
            std::lock_guard<std::mutex> lk(g_probeMu);
            g_probeOut = out;
        }

        // ends the run with a crash report that names the cause (SA_HEAPGUARD; `heapgiveup` control command tests it)
        [[noreturn]] void heapGiveUp(const char *msg)
        {
            std::fprintf(stderr, "[sa-heap] %s; ending the run with a report (SA_HEAPGUARD=0 keeps retrying)\n", msg);
            gtasa::diag::health::error("drawdist", msg);
            heapCheckNow("giving up", true);
            evDump(32);
            gtasa::diag::reportUnexpectedExit(msg);
            std::fflush(stderr);
            std::_Exit(3);
        }
        // [sa] The allocators (0x1005E0..0x101A00) retry forever: MakeSpaceFor, then after 10 tries this handler (it moves every building's
        // geometry down), then the try again. When no free block is big enough even after that (fragmented heap, the streamed models fill
        // the rest) the game thread never returns to the frame loop: the "no game frame for 8 s" freeze, thread alternating inside
        // MoveMemory (0x100FD0). This logs each failing allocation (caller, size register, heap numbers) and, when the same frame goes
        // through the handler more than SA_HEAPGUARD times (default 150, 0 = the old endless retry), writes a crash report that says so
        // and ends the run instead of freezing.
        PS2_GUEST_CC void heapExhaustedHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (g_ecExhausted.resumed(ctx)) // [sa] back from the escalation call below after an EE checkpoint cut it short (EntryCall)
            {
                g_behindHeap.fetch_add(1);
                g_origHeapExhausted(rdram, ctx, runtime);
                return;
            }
            const uint32_t ra = GPR_U32(ctx, 31);
            const bool alloc = ra < kAllocatorCodeEnd;
            if (alloc)
            {
                const uint32_t n = g_heapExhausted.fetch_add(1) + 1;
                if (g_exhaustedFrame == g_frameNo)
                    ++g_exhaustedRun;
                else
                {
                    g_exhaustedFrame = g_frameNo;
                    g_exhaustedRun = 1;
                }
                evPush(3, GPR_U32(ctx, 4), GPR_U32(ctx, 5), ra);
                if (n <= 12u || (n & 63u) == 0u || g_exhaustedRun == 2u || (g_exhaustedRun & 31u) == 0u)
                {
                    uint32_t fr = 0, largest = 0;
                    const bool ok = limits::heapFreeNow(fr, largest);
                    std::fprintf(stderr,
                                 "[sa-heap] exhausted #%u f%u run %u: ra=0x%08x a0=0x%x a1=0x%x s0=0x%x s1=0x%x s2(size?)=0x%x | stream %.1f/%.1f MB, heap free %.2f MB, largest %.2f MB%s\n",
                                 n, g_frameNo, g_exhaustedRun, ra, GPR_U32(ctx, 4), GPR_U32(ctx, 5), GPR_U32(ctx, 16), GPR_U32(ctx, 17), GPR_U32(ctx, 18),
                                 rd32(kMemUsed) / 1048576.0, rd32(kMemAvailable) / 1048576.0, fr / 1048576.0, largest / 1048576.0, ok ? "" : " (list unreadable)");
                    if (g_heapCheckEvery > 0 && (g_exhaustedRun == 1u || g_exhaustedRun == 2u))
                        heapCheckNow("exhausted", false);
                }
                // escalation (SA_HEAPFREE=0 off): the allocator keeps asking after a few tries; drop the models behind the camera too (the game's own
                // DeleteRwObjectsBehindCamera 0x2C5C20, what MakeSpaceFor falls back to), a bigger share each 4th call
                if (g_heapEscalate && g_exhaustedRun >= 4u && (g_exhaustedRun & 3u) == 0u && g_origBehind && !g_ecExhausted.anyPending())
                {
                    if (!g_ecExhausted.call(g_origBehind, kFnDeleteBehindCamera, std::min(0x200000u * (g_exhaustedRun / 4u), 0x1000000u), rdram, ctx, runtime, nullptr))
                        return; // the scheduler resumes the call; its return comes back to this hook
                    g_behindHeap.fetch_add(1);
                }
                if (g_heapGuardRuns > 0 && g_exhaustedRun > static_cast<uint32_t>(g_heapGuardRuns))
                {
                    char msg[256];
                    std::snprintf(msg, sizeof msg, "game heap exhausted: an allocation (caller 0x%x, size register 0x%x) found no free block after %u tries in one frame",
                                  ra, GPR_U32(ctx, 18), g_exhaustedRun);
                    heapGiveUp(msg);
                }
            }
            g_origHeapExhausted(rdram, ctx, runtime);
        }

        // CVisibilityPlugins::Initialise (0x2908E0) sizes the alpha lists once at start-up
        PS2_GUEST_CC void listInitHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t list = GPR_U32(ctx, 4);
            const uint32_t count = GPR_U32(ctx, 5);
            if (list == kAlphaEntityList && g_alphaListSize != static_cast<int>(count))
            {
                std::fprintf(stderr, "[sa-drawdist] alpha entity list: %u -> %d entries\n", count, g_alphaListSize);
                SET_GPR_U32(ctx, 5, static_cast<uint32_t>(g_alphaListSize));
                g_alphaCap.store(g_alphaListSize);
            }
            else if (g_alphaExtra && list == kAlphaUnderwaterList && count == 100u)
            {
                std::fprintf(stderr, "[sa-drawdist] underwater alpha list: 100 -> 500 entries\n");
                SET_GPR_U32(ctx, 5, 500u);
            }
            else if (g_alphaExtra && list == kAlphaList3 && count == 50u)
            {
                std::fprintf(stderr, "[sa-drawdist] alpha list 3: 50 -> 200 entries\n");
                SET_GPR_U32(ctx, 5, 200u);
            }
            g_origListInit(rdram, ctx, runtime);
        }

        // [sa] Raise CStreaming::ms_rwObjectInstances (0x7FE970) from 1000 to g_rwInstancesSize:
        // ovl_fileload 0x894454 calls CLinkList<CEntity*>::Init(0x7FE970, 1000) at 0x895F10, which holds n in $s0
        // and calls operator new[](n * 12 + 16) at 0x895F38 (ra 0x895F40). Pre-process $s0 and $a0, then tail-call.
        PS2_GUEST_CC void newArrayHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (g_rwInstancesSize != kRwInstancesGame &&
                GPR_U32(ctx, 31) == kRaRwInstancesNew &&
                GPR_U32(ctx, 17) == kRwInstances &&
                GPR_U32(ctx, 16) == static_cast<uint32_t>(kRwInstancesGame) &&
                GPR_U32(ctx, 4) == static_cast<uint32_t>(kRwInstancesGame * 12 + 16))
            {
                const uint32_t bytes = static_cast<uint32_t>(g_rwInstancesSize) * 12u + 16u;
                std::fprintf(stderr, "[sa-drawdist] rwObjectInstances: %d -> %d entries (%u KB)\n",
                             kRwInstancesGame, g_rwInstancesSize, bytes / 1024u);
                SET_GPR_S32(ctx, 16, g_rwInstancesSize);
                SET_GPR_U32(ctx, 4, bytes);
            }
            g_origNewArray(rdram, ctx, runtime);
        }

        PS2_GUEST_CC void listInsertHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t list = GPR_U32(ctx, 4);
            g_origListInsert(rdram, ctx, runtime);
            if (GPR_U32(ctx, 2) == 0u)
            {
                if (list == kAlphaEntityList)
                    g_alphaFull.fetch_add(1);
                else if (list == kAlphaUnderwaterList)
                    g_alphaFullUw.fetch_add(1);
            }
        }

        PS2_GUEST_CC void removeModelHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t id = GPR_U32(ctx, 4);
            if (g_probe && id < kStreamIds && !g_probeLruOut.empty())
                ++(g_inLru ? g_probeLruOut : g_probeOtherOut)[id];
            if (g_inLru && id < kStreamIds)
                g_lruOutAt[id] = g_frameNo ? g_frameNo : 1u;
            g_origRemoveModel(rdram, ctx, runtime);
        }

        PS2_GUEST_CC void requestModelHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t id = GPR_U32(ctx, 4);
            if (g_probe && id < kStreamIds && !g_probeReq.empty())
            {
                ++g_probeReqAll[id];
                if ((g_ram[kStreamInfo + 12u * id + 6u] & 7u) == 0u) // not loaded, not asked for yet: a load starts
                {
                    ++g_probeReq[id];
                    if (g_lruOutAt[id])
                        ++g_probeReReq[id];
                }
            }
            if (id < kStreamIds && g_lruOutAt[id])
            {
                if (g_reRequest.size() == kStreamIds && g_reRequest[id] < 65535u)
                    ++g_reRequest[id];
                if (g_frameNo - g_lruOutAt[id] <= kThrashFrames)
                {
                    g_thrash.fetch_add(1, std::memory_order_relaxed);
                    g_thrashScore += 16;
                }
                g_lruOutAt[id] = 0;
            }
            g_origRequestModel(rdram, ctx, runtime);
            if (id < kScanIds && g_ram && (g_ram[kStreamInfo + 12u * id + 6u] & 7u) == 2u)
            {
                bool known = false;
                for (const PendingReq &r : g_pending)
                    if (r.id == id)
                    {
                        known = true;
                        break;
                    }
                if (!known && g_pending.size() < 4096)
                {
                    g_pending.push_back({id, g_frameNo, std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()});
                    g_reqNew.fetch_add(1);
                }
            }
        }

        PS2_GUEST_CC void behindCameraHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            g_behindCamera.fetch_add(1);
            if (g_inHeapMakeSpace)
                g_behindHeap.fetch_add(1);
            if (g_guardOn.load() && userLod() > 1.0f)
            {
                g_guardFrac = std::max(0.0f, g_guardFrac - 0.25f);
                g_guardHold = 180; // ~3 s at 60 fps (6 s at 30)
                g_guardSteps.fetch_add(1);
            }
            g_origBehind(rdram, ctx, runtime);
        }

        bool hook(PS2Runtime &runtime, uint32_t addr, PS2Runtime::RecompiledFunction fn, PS2Runtime::RecompiledFunction &orig)
        {
            return sa_hook::replace(runtime, addr, fn, orig, "drawdist", "drawdist");
        }
    }

    void setLodPercent(int percent) { g_lodPct.store(std::clamp(percent, kMinPercent, kMaxPercent)); }
    void setFarPercent(int percent) { g_farPct.store(std::clamp(percent, kMinPercent, kMaxPercent)); }
    void setGuard(bool on) { g_guardOn.store(on); }
    uint64_t frameCount() { return g_frames.load(); }
    void setExtraModelMemory(int mb) { g_extraMb.store(std::clamp(mb, 0, kMaxExtraMb)); }
    void setAutoModelMemory(bool on) { g_autoOn.store(on); }

    double streamCapMb() { return g_streamCapBytes.load() / 1048576.0; }

    std::string modelMemoryNote()
    {
        char b[360];
        const int asked = g_extraMb.load(), cap = ramCapMb();
        const int wanted = std::max(asked, g_autoOn.load() ? g_autoMb.load() : 0);
        const bool running = g_frames.load() > 0 || g_loggedBudget;
        const int eff = running ? g_effMb.load() : std::min(asked, cap);
        const double budget = g_budgetNow.load() / 1048576.0, used = g_memUsed.load() / 1048576.0;
        // [sa] with 256 MB the texture arena (sa_texarena.h) keeps 96 MB for texture pixels, which the budget does not count: the
        // heap then gets the 128 MB tier (+80). Advising "choose 256 MB" there named the value already chosen
        const char *more = gtasa::texarena::enabled() ? "the texture arena holds 96 MB of the 256 MB for textures, not counted here"
                           : cap < 80                      ? "choose System > Memory and limits > Game memory 128 MB and restart"
                                                           : "choose System > Memory and limits > Game memory 256 MB and restart";
        if (!running && asked > cap)
            std::snprintf(b, sizeof b, "Set +%d MB; Game memory holds it at +%d MB (%s).", asked, cap, more);
        else if (!running)
            std::snprintf(b, sizeof b, "Set +%d MB, applied when the game starts.", asked);
        else if (asked > cap)
            std::snprintf(b, sizeof b, "Asked +%d MB, using +%d MB: Game memory holds it at +%d MB (%s). Budget %.1f MB, %.1f in use.",
                          asked, eff, cap, more, budget, used);
        else if (g_heapBound.load() && eff < wanted)
            std::snprintf(b, sizeof b, "Asked +%d MB, using +%d MB: the heap holds no more (%d MB kept free%s). Budget %.1f MB, %.1f in use.", wanted, eff,
                          headroomMb(), g_streamCapOn.load() && cap < 160 && !gtasa::texarena::enabled() ? "; Game memory 256 MB gives it more room" : "", budget, used);
        else if (g_autoOn.load() && g_autoMb.load() > asked)
            std::snprintf(b, sizeof b, "Set +%d MB; the game raised it to +%d MB because streaming was memory-bound at this view distance. Budget %.1f MB, %.1f in use.",
                          asked, eff, budget, used);
        else
            std::snprintf(b, sizeof b, "Using +%d MB. Budget %.1f MB, %.1f in use.", eff, budget, used);
        std::string out = b;
        if (const double capMb = streamCapMb(); running && capMb > 0.0)
        {
            const int capExtra = static_cast<int>(capMb - g_gameBudget / 1048576.0);
            char c[160];
            std::snprintf(c, sizeof c, " The heap holds streaming up to %.1f MB (+%d MB) with %d MB kept free.", capMb, std::max(capExtra, 0), headroomMb());
            out += c;
        }
        return out;
    }

    void install(PS2Runtime &runtime)
    {
        gtasa::diag::health::add("drawdist", "detail (LOD) / view distance, streaming guard (SA_DRAWDIST=0: off)",
                                 sa_env::defaultOn("SA_DRAWDIST"));
        if (sa_env::off("SA_DRAWDIST"))
        {
            std::fprintf(stderr, "[sa-drawdist] off (SA_DRAWDIST=0)\n");
            return;
        }
        g_ram = runtime.memory().getRDRAM();
        const bool wideLists = renderlistsWideOn();
        g_visibleCap = wideLists ? static_cast<int>(std::min(::gtasa::wideids::kVisListCapacity, ::gtasa::wideids::kLodListCapacity)) : 1000;
        g_lodListEnd = wideLists ? kLodListEnd : std::min(kLodListEnd, kLodListBase + 1019u * 8u);
        if (const auto e = sa_env::optInt("SA_RENDERLISTS_CAP"))
            g_visibleCap = std::clamp(*e, 1, g_visibleCap);
        if (sa_env::off("SA_DRAWDIST_GUARD"))
            g_guardOn.store(false);
        if (const auto e = sa_env::opt("SA_DRAWDIST_THRASH"))
            g_thrashGuard.store(*e);
        g_lruOutAt.assign(kStreamIds, 0u);
        g_reRequest.assign(kStreamIds, 0);
        if (sa_env::is1("SA_MEMPROBE"))
        {
            g_probe = true;
            g_probeReqAll.assign(kStreamIds, 0);
            g_probeReq.assign(kStreamIds, 0);
            g_probeReReq.assign(kStreamIds, 0);
            g_probeLruOut.assign(kStreamIds, 0);
            g_probeOtherOut.assign(kStreamIds, 0);
            std::fprintf(stderr, "[sa] memprobe: on (SA_MEMPROBE=1): the `memprobe` control command reports heap / stream attribution\n");
        }
        g_lodPct.store(sa_env::intClamped("SA_LOD_DIST", g_lodPct.load(), kMinPercent, kMaxPercent));
        g_farPct.store(sa_env::intClamped("SA_VIEW_DIST", g_farPct.load(), kMinPercent, kMaxPercent));
        if (const auto e = sa_env::optInt("SA_MODEL_MEM"))
            setExtraModelMemory(*e);
        if (const auto e = sa_env::opt("SA_MODEL_MEM_AUTO"))
            g_autoOn.store(*e);
        if (sa_env::off("SA_STREAM_CAP"))
        {
            g_streamCapOn.store(false); // old behaviour: 4 MB headroom, no formula
            g_headroomMb.store(4);
        }
        if (const auto e = sa_env::optInt("SA_STREAM_HEADROOM"))
            g_headroomMb.store(std::clamp(*e, 0, 128));
        if (sa_env::off("SA_STREAM_HARD_CAP"))
            g_hardCapOn.store(false);
        if (sa_env::off("SA_STREAM_PRESSURE"))
            g_pressureOn.store(false);
        if (const auto e = sa_env::optInt("SA_ALPHA_LIST"))
            g_alphaListSize = std::clamp(*e, 20, 4000);
        if (sa_env::off("SA_ALPHA_EXTRA"))
            g_alphaExtra = false;
        if (const auto e = sa_env::optInt("SA_RW_INSTANCES"))
        {
            const int v = *e;
            g_rwInstancesSize = (v <= 0) ? kRwInstancesGame : std::clamp(v, kRwInstancesGame, 65535);
        }
        if (const auto e = sa_env::optInt("SA_HEAPCHECK"))
        {
            const int v = *e;
            g_paranoid = v < 0;
            g_heapCheckEvery = v < 0 ? 1 : v;
        }
        if (const auto e = sa_env::optInt("SA_HEAPMOVE_REFS"))
            g_moveRefs = static_cast<uint32_t>(*e);
        if (sa_env::off("SA_HEAPFREE"))
            g_heapEscalate = false;
        if (sa_env::is1("SA_HEAPMOVE_SHARED"))
            g_moveShared = true;
        if (sa_env::is1("SA_HEAPMOVESCAN"))
            g_moveScan = true;
        if (sa_env::off("SA_HEAPMOVE"))
            g_heapMove = false;
        if (const auto e = sa_env::optInt("SA_HEAPGUARD"))
            g_heapGuardRuns = std::max(0, *e);
        // the render list first: the adders' bounds are worth having on their own
        const bool ok = hook(runtime, kFnConstructRenderList, &constructHook, g_origConstruct) &&
                        hook(runtime, kFnAddEntityToRenderList, &addEntityHook, g_origAddEntity) &&
                        hook(runtime, kFnAddToLodRenderList, &addLodHook, g_origAddLod) &&
                        hook(runtime, kFnSetFarClipPlane, &farClipHook, g_origFarClip) &&
                        hook(runtime, kFnDeleteBehindCamera, &behindCameraHook, g_origBehind) &&
                        hook(runtime, kFnLinkListInsert, &listInsertHook, g_origListInsert) &&
                        hook(runtime, kFnRemoveLeastUsed, &removeLruHook, g_origRemoveLru) &&
                        hook(runtime, kFnMakeSpaceFor, &makeSpaceHook, g_origMakeSpace) &&
                        hook(runtime, kFnHeapExhausted, &heapExhaustedHook, g_origHeapExhausted) &&
                        hook(runtime, kFnMoveMemory, &moveMemoryHook, g_origMoveMemory) &&
                        hook(runtime, kFnHeapFreeCore, &heapFreeCoreHook, g_origHeapFreeCore) &&
                        hook(runtime, kFnStreamRead, &streamReadHook, g_origStreamRead) &&
                        (!(g_probe || (g_paranoid && sa_env::isSet("SA_HEAPALLOC"))) || hook(runtime, kFnHeapAlloc, &heapAllocHook, g_origHeapAlloc)) &&
                        hook(runtime, kFnRemoveModel, &removeModelHook, g_origRemoveModel) &&
                        (!g_colRemoveOn || ((g_fnColRemoveVolumes = runtime.lookupFunction(kFnColRemoveVolumes)) != nullptr &&
                                            hook(runtime, kFnColStoreRemoveCol, &removeColHook, g_origRemoveCol))) &&
                        hook(runtime, kFnRequestModel, &requestModelHook, g_origRequestModel) &&
                        ((g_alphaListSize == kAlphaListGame && !g_alphaExtra) || hook(runtime, kFnLinkListInit, &listInitHook, g_origListInit)) &&
                        (g_rwInstancesSize == kRwInstancesGame || hook(runtime, kFnOperatorNewArray, &newArrayHook, g_origNewArray));
        if (sa_env::defaultOn("SA_HEAPLOCK_TRACK") && hook(runtime, kFnHeapUnlock, &heapUnlockHook, g_origHeapUnlock) &&
            !hook(runtime, kFnHeapLock, &heapLockHook, g_origHeapLock))
            runtime.replaceFunction(kFnHeapUnlock, g_origHeapUnlock); // both or neither
        gtasa::diag::addFreezeInfo([] { return heapLockText(); });
        std::fprintf(stderr, "[sa-drawdist] %s: LOD distance %d%%, view distance %d%%, streaming guard %s, heap headroom %d MB (SA_STREAM_CAP=%d)\n",
                     ok ? "on" : "partly on", g_lodPct.load(), g_farPct.load(), g_guardOn.load() ? "on" : "off", headroomMb(), g_streamCapOn.load() ? 1 : 0);

        // memprobe: probeReport runs on the game thread (next frame); the answer is the report, lines joined by " ;; " (needs SA_MEMPROBE=1)
        ps2control::addCommand("memprobe", [](const std::string &, ps2control::Reply reply) {
            if (!g_probe)
                return reply("error SA_MEMPROBE=1 is not set for this run");
            {
                std::lock_guard<std::mutex> lk(g_probeMu);
                g_probeOut.clear();
            }
            g_probeWant.store(1);
            for (int i = 0; i < 400; ++i) // up to 20 s
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                std::lock_guard<std::mutex> lk(g_probeMu);
                if (!g_probeOut.empty())
                    return reply(g_probeOut);
            }
            reply("error no frame within 20 s");
        });
        // streamwhy: what is loaded and why it stays (streamWhy; read on the control thread, works while the game thread is stuck)
        ps2control::addCommand("streamwhy", [](const std::string &, ps2control::Reply reply) { reply(g_ram ? streamWhy() : std::string("error no game yet")); });
        ps2control::addCommand("heapgiveup",[](const std::string &, ps2control::Reply reply) {
            reply("ok ending the run with the heap-exhausted report (test of SA_HEAPGUARD's exit)");
            heapGiveUp("heapgiveup command (test)");
        });
        // drawdist [reset] -> ok lod=<effective>/<setting> far=<setting> lodmult=<camera> farclip=<units> vis=<n>/<max> ...
        ps2control::addCommand("drawdist", [](const std::string &args, ps2control::Reply reply) {
            if (args.rfind("reset", 0) == 0)
            {
                sa_atomic::storeZero(g_maxVisible, g_maxVisibleLods, g_maxInvisible, g_maxLodList, g_maxMemUsed,
                                     g_droppedEntities, g_droppedLods, g_behindCamera, g_guardSteps, g_maxAlphaUsed, g_alphaFull,
                                     g_alphaFullUw, g_lruRemoved, g_maxFading, g_makeSpaceStream, g_makeSpaceHeap, g_lruHeap,
                                     g_behindHeap, g_heapExhausted, g_cappedFrames, g_thrash, g_thrashSteps, g_reqNew, g_reqDone,
                                     g_reqDropped, g_latSumFrames, g_latSumMs, g_latMaxFrames, g_latMaxMs, g_boundFrames);
            }
            char buf[2000];
            std::snprintf(buf, sizeof(buf),
                          "ok lod=%.2f/%.2f far=%.2f lodmult=%.3f farclip=%.1f vis=%d/%d lodvis=%d/%d lodlist=%d/%d invis=%d fading=%d/%d "
                          "alpha=%d/%d/%d full=%u/%u extra=%dMB mem=%.2f/%.2f/%.2fMB lru=%u behind=%u guard=%u dropped=%u/%u frames=%llu",
                          g_lodEff.load(), userLod(), userFar(), g_lodMult.load(), g_farClip.load(), g_visible.load(),
                          g_maxVisible.load(), g_visibleLods.load(), g_maxVisibleLods.load(), g_lodList.load(), g_maxLodList.load(),
                          g_invisible.load(), g_fading.load(), g_maxFading.load(), g_alphaUsed.load(), g_maxAlphaUsed.load(), g_alphaCap.load(),
                          g_alphaFull.load(), g_alphaFullUw.load(), g_extraMb.load(), g_memUsed.load() / 1048576.0, g_maxMemUsed.load() / 1048576.0,
                          g_memAvail.load() / 1048576.0, g_lruRemoved.load(), g_behindCamera.load(), g_guardSteps.load(), g_droppedEntities.load(),
                          g_droppedLods.load(), static_cast<unsigned long long>(g_frames.load()));
            // [sa] stream=<MakeSpaceFor for the budget> heapfull=<from operator new>/<models it removed>/<behind-camera deletions>
            // /<give-ups> target=<game + setting> headroom=<MB> capped=<frames the budget was held below the target> heap=<free>/<largest>
            const size_t n = std::strlen(buf);
            std::snprintf(buf + n, sizeof(buf) - n, " makespace=%u heapfull=%u/%u/%u/%u target=%.2fMB headroom=%dMB streamcap=%.2fMB capped=%u heap=%.2f/%.2fMB",
                          g_makeSpaceStream.load(), g_makeSpaceHeap.load(), g_lruHeap.load(), g_behindHeap.load(), g_heapExhausted.load(),
                          g_budgetTarget.load() / 1048576.0, headroomMb(), streamCapMb(), g_cappedFrames.load(), g_heapFree.load() / 1048576.0,
                          g_heapLargest.load() / 1048576.0);
            const size_t n2 = std::strlen(buf);
            // [sa] thrash=<models asked for again within 30 frames of their LRU removal>/<guard steps it caused>/<on>
            std::snprintf(buf + n2, sizeof(buf) - n2, " thrash=%u/%u/%d", g_thrash.load(), g_thrashSteps.load(), g_thrashGuard.load() ? 1 : 0);
            // [sa] model memory: setting / auto raise / RAM-mode cap / effective extra (MB), frames memory-bound; streaming requests: new / loaded /
            // dropped, latency request -> loaded (mean/max frames, mean/max ms), pending now and the oldest's age; residency (loaded+pending) of
            // vehicle / ped / other models and txds
            const size_t n3 = std::strlen(buf);
            const uint32_t done = g_reqDone.load();
            std::snprintf(buf + n3, sizeof(buf) - n3,
                          " mm=%d/%d/%d/%d bound=%u auto=%d sreq=%u/%u/%u lat=%.1f/%u,%.0f/%ums pend=%u oldest=%u res_veh=%d+%d res_ped=%d+%d res_mdl=%d+%d res_txd=%d+%d",
                          g_extraMb.load(), g_autoMb.load(), g_capMb.load(), g_effMb.load(), g_boundFrames.load(), g_autoOn.load() ? 1 : 0,
                          g_reqNew.load(), done, g_reqDropped.load(), done ? static_cast<double>(g_latSumFrames.load()) / done : 0.0, g_latMaxFrames.load(),
                          done ? static_cast<double>(g_latSumMs.load()) / done : 0.0, g_latMaxMs.load(), g_pendNow.load(), g_oldestPendFrames.load(),
                          g_resVeh.load(), g_pendVeh.load(), g_resPed.load(), g_pendPed.load(), g_resMdl.load(), g_pendMdl.load(), g_resTxd.load(), g_pendTxd.load());
            // [sa] eviction calls made by the hooks (EntryCall): all / cut short by an EE checkpoint and resumed / cut short and dropped (SA_EVICT_RESUME=0)
            const size_t n4 = std::strlen(buf);
            std::snprintf(buf + n4, sizeof(buf) - n4, " evict_calls=%u evict_cut=%u evict_dropped=%u evict_thrown=%u resume=%d colremove=%u/%u/%d pressure=%u/%u/%d", g_evictCalls.load(), g_evictCut.load(),
                          g_evictDropped.load(), g_evictThrown.load(), g_evictResume ? 1 : 0, g_colRemoveCalls.load(), g_colFreed.load(), g_colRemoveOn ? 1 : 0,
                          g_pressureFrames.load(), g_pressureBehind.load(), g_pressureOn.load() ? 1 : 0);
            reply(buf);
        });
        // popscan [0|1|reset|dump FILE]: render-list membership blinks (see popFrame)
        ps2control::addCommand("popscan", [](const std::string &args, ps2control::Reply reply) {
            if (args.rfind("dump", 0) == 0 && args.size() > 5)
            {
                std::vector<PopEvt> ev;
                while (g_popLock.exchange(1)) {}
                ev = g_popEvents;
                g_popLock.store(0);
                if (FILE *f = std::fopen(args.c_str() + 5, "w"))
                {
                    for (const PopEvt &e : ev)
                        std::fprintf(f, "%u %c%c model=%d ent=%x e=(%.1f %.1f %.1f) cam=(%.1f %.1f %.1f) d=%.1f\n", e.frame, e.a, e.b, e.model, e.ent,
                                     e.ex, e.ey, e.ez, e.cx, e.cy, e.cz, std::sqrt((e.ex - e.cx) * (e.ex - e.cx) + (e.ey - e.cy) * (e.ey - e.cy)));
                    while (g_popLock.exchange(1)) {}
                    const auto tr = g_popTrace;
                    g_popLock.store(0);
                    for (size_t i = 0; i < tr.size(); ++i)
                        std::fprintf(f, "T %zu vis=%d lodvis=%d total=%d blinks=%d ra=%x\n", i, tr[i][0], tr[i][1], tr[i][2], tr[i][3], static_cast<unsigned>(tr[i][4]));
                    std::fclose(f);
                }
            }
            else if (args.rfind("reset", 0) == 0)
            {
                while (g_popLock.exchange(1)) {}
                g_popEvents.clear();
                g_popTrace.clear();
                sa_atomic::storeZero(g_popLock, g_popBlinks, g_popSwaps, g_popFrames);
                for (auto &r : g_popKind)
                    for (auto &c : r)
                        c.store(0);
            }
            else if (!args.empty())
                g_popOn.store(args[0] != '0');
            char buf[400];
            std::snprintf(buf, sizeof(buf), "ok on=%d calls=%u blinks=%u swaps=%u  from-to: V>L=%u V>R=%u V>-=%u L>V=%u L>-=%u R>V=%u R>-=%u ->V=%u ->L=%u ->R=%u",
                          g_popOn.load() ? 1 : 0, g_popFrames.load(), g_popBlinks.load(), g_popSwaps.load(), g_popKind[1][2].load(), g_popKind[1][3].load(),
                          g_popKind[1][0].load(), g_popKind[2][1].load(), g_popKind[2][0].load(), g_popKind[3][1].load(), g_popKind[3][0].load(),
                          g_popKind[0][1].load(), g_popKind[0][2].load(), g_popKind[0][3].load());
            reply(buf);
        });
        // drawdist thrash 0|1: the thrash guard off / on (A/B in one run)
        // [sa] drawpressure N (test of SA_STREAM_PRESSURE): the next N frames take the streaming-pressure path as if the LRU were empty
        ps2control::addCommand("drawpressure", [](const std::string &args, ps2control::Reply reply) {
            const int n = std::clamp(std::atoi(args.c_str()), 0, 100000);
            g_pressureForce.store(n);
            reply("ok drawpressure " + std::to_string(n) + (g_pressureOn.load() ? "" : " (SA_STREAM_PRESSURE=0: off)"));
        });
        ps2control::addCommand("drawthrash", [](const std::string &args, ps2control::Reply reply) {
            if (!args.empty())
                g_thrashGuard.store(args[0] != '0');
            reply(g_thrashGuard.load() ? "ok 1" : "ok 0");
        });
    }

    void registerSettings()
    {
        using settings::Type;
        const std::vector<settings::Choice> choices = settings::distanceSteps("100% (original)");
        const settings::Rows imageDistance{"Image", "Distance"}; // util/settings_rows.h
        settings::Spec s = imageDistance.spec("graphics.lod_distance", "Detail distance",
                                              "How far buildings and objects keep full detail. Costs memory.",
                                              Type::Choice);
        s.choices = choices;
#if defined(__ANDROID__) || defined(SA_IOS)
        s.defaultValue = 100;
#else
        s.defaultValue = 125; // [sa] defaults.version 3: a computer starts a little past the PS2 (100 percent)
        s.legacyDefault = 100;
        s.changedIn = 3;
#endif
        s.env = "SA_LOD_DIST";
        s.onChange = [](int v) { setLodPercent(v); };
        settings::add(s);

        s = imageDistance.spec("graphics.view_distance", "View distance",
                               "How far you can see. Costs frame rate.",
                               Type::Choice);
        s.choices = choices;
#if defined(__ANDROID__) || defined(SA_IOS)
        s.defaultValue = 100;
#else
        s.defaultValue = 125; // [sa] defaults.version 3: a computer starts a little past the PS2 (100 percent)
        s.legacyDefault = 100;
        s.changedIn = 3;
#endif
        s.env = "SA_VIEW_DIST";
        s.onChange = [](int v) { setFarPercent(v); };
        settings::add(s);

        // [sa] default: what the heap has room for (+24 MB with System > Memory and limits > Game memory 64 MB: 8 MB of the 55.3 MB heap stayed
        // free with the budget full, LOD distance 300%, the HD vehicle pack; above +6 MB needs the 64 MB heap)
        s = imageDistance.spec("graphics.model_memory", "Model memory",
                               "Memory for buildings, trees and cars. More means less pop-in.",
                               Type::Choice, limits::defaultExtraModelMemoryMb(), "SA_MODEL_MEM");
        s.choices = {{"Original (PS2)", 0}, {"+2 MB", 2},   {"+4 MB", 4},   {"+6 MB", 6},   {"+8 MB", 8},
                     {"+12 MB", 12},        {"+16 MB", 16}, {"+20 MB", 20}, {"+24 MB", 24}, {"+28 MB", 28},
                     {"+40 MB (128 MB game memory)", 40}, {"+56 MB (128 MB game memory)", 56}, {"+80 MB (128 MB game memory)", 80},
                     {"+120 MB (256 MB game memory)", 120}, {"+160 MB (256 MB game memory)", 160}};
        s.onChange = [](int v) { setExtraModelMemory(v); };
        s.helpExtra = [] { return modelMemoryNote(); }; // [sa] what is really in force (RAM mode cap, heap headroom, auto raise)
        settings::add(s);

        imageDistance.toggle("graphics.model_memory_auto", "Raise model memory when needed",
                             "Adds model memory when the game runs short.",
                             1, "SA_MODEL_MEM_AUTO", [](int v) { setAutoModelMemory(v != 0); });
    }

    uint32_t rwCamera() { return g_rwCamera.load(std::memory_order_relaxed); }
    int heapLockDepth() { return g_origHeapLock ? g_lockDepth.load(std::memory_order_relaxed) : -1; }
    std::string heapLockText()
    {
        if (!g_origHeapLock)
            return "heap lock tracker: off (SA_HEAPLOCK_TRACK=0 or not hooked)\n";
        char b[512];
        std::snprintf(b, sizeof b,
                      "heap lock (gp+0xA4): %s, depth %d, takes %llu, wanted while taken %u; last taken at frame %u (now %u) by ra 0x%08x "
                      "(in the allocator), allocator's caller 0x%08x, sp 0x%08x, EE thread %d\n",
                      g_lockDepth.load() > 0 ? "TAKEN" : "free", g_lockDepth.load(), static_cast<unsigned long long>(g_lockTakes.load()),
                      g_lockContended.load(), g_lockFrame.load(), g_frameNo, g_lockRa.load(), g_lockCaller.load(), g_lockSp.load(), g_lockThread.load());
        return b;
    }
    int alphaListCapacity() { return g_alphaCap.load(std::memory_order_relaxed); }

    RenderListStats renderListStats()
    {
        RenderListStats s;
        s.wide = renderlistsWideOn();
        s.vis = g_visible.load();
        s.visMax = g_maxVisible.load();
        s.visCap = g_visibleCap;
        s.lod = g_visibleLods.load();
        s.lodMax = g_maxVisibleLods.load();
        s.lodCap = g_visibleCap;
        s.invis = g_invisible.load();
        s.invisMax = g_maxInvisible.load();
        s.invisCap = static_cast<int>(::gtasa::wideids::kInvListCapacity);
        s.scratch = g_lodList.load();
        s.scratchMax = g_maxLodList.load();
        s.scratchCap = static_cast<int>((g_lodListEnd - kLodListBase) / 8u);
        s.droppedEntities = g_droppedEntities.load();
        s.droppedLods = g_droppedLods.load();
        return s;
    }

    bool ensureOverlayHeadroom(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        g_ecOverlay.resumed(ctx); // [sa] back from an eviction call cut short (EntryCall): LoadOverlay's registers are back, look again
        if (!g_hardCapOn.load() || g_gameBudget == 0 || !g_origRemoveLru)
            return true;
        const int headroom = headroomMb();
        if (headroom <= 0)
            return true;
        const uint32_t minFree = static_cast<uint32_t>(headroom) * 1048576u;
        uint32_t beforeFree = 0, beforeLargest = 0;
        if (!limits::heapFreeNow(beforeFree, beforeLargest))
            return true;
        const uint32_t budget = g_budgetNow.load();
        if (beforeFree >= minFree && (budget == 0 || rd32(kMemUsed) <= budget))
            return true;
        uint32_t n = 0;
        if (!evictForHeadroom(g_ecOverlay, rdram, ctx, runtime, budget, minFree, 256, true, n))
            return false;
        uint32_t afterFree = beforeFree, afterLargest = beforeLargest;
        limits::heapFreeNow(afterFree, afterLargest);
        if (n > 0 || afterFree > beforeFree)
        {
            g_overlayEvicts.fetch_add(n);
            std::fprintf(stderr, "[sa-drawdist] overlay headroom: evicted %u models, heap free %.2f -> %.2f MB (min %d MB)\n",
                         n, beforeFree / 1048576.0, afterFree / 1048576.0, headroom);
        }
        return true;
    }
}
