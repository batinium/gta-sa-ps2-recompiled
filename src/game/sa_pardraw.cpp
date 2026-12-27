// Faster frames (graphics.draw_ahead, on by default on computers): a frame's drawing half on a second thread while the game thread runs
// the next tick.
//
// The main loop (0x246610) ticks the game, builds the list of what is visible, then draws: RwCameraClear .. RwCameraShowRaster.
// With it on, the game thread stops at RwCameraClear, hands the rest of the frame to the drawing thread and goes on
// behind RwCameraShowRaster with the next tick. The drawing thread runs the same recompiled functions with
//   - its own copy of guest RAM (the view), brought up to date with the game's RAM at each hand-over,
//   - its own registers (a copy of the game thread's at the hand-over) and the game's stack as it is in the view,
//   - its own PS2Runtime (runtime/ps2_side_executor.h): DMA registers, scratchpad; VIF1 / GIF work goes to the render worker as before,
//     and the interrupts drawing waits for (DMA done, flip) run nested on this thread. The textures of its
//     draw lists are compared by content: the write watch knows the game's RAM only.
// What drawing wrote to its copy is found by comparing the written pages with a third copy (the twin, the view as it was handed
// over) and goes into the game's RAM at the next hand-over, so the next tick but one sees it: byte by byte, in address order,
// never over a byte the tick changed meanwhile (counted as a conflict; the tick's value stays); words that hold a number or an
// address go over whole or not at all.
// What both halves use has an owner, by a rule (docs: FRAME_SHARED_STATE.md lists all of it):
//   - the tick's: drawing's writes are dropped (kTicksOwn), and what drawing would do to it the game thread does at the hand-over: mission
//     markers, the ring of drawn entities, airstrip blips, boats with a wake;
//   - emptied by drawing: empty for the tick from the hand-over on (forecast);
//   - whole or not at all: HUD messages, fade, crosshairs (kGroups): where the tick wrote, drawing's change of the group is dropped;
//   - drawing's own: ready collision planes, matrices, memory, pool entries (the arena);
//   - split: shadow polygons, scan marks; RenderWare's dirty list is empty on both sides at the hand-over;
//   - not in parallel: photo, script menus, water cannons, a multiplayer session (drawsAlone); calls only the tick may
//     make (Trip): the frame is not merged and the next ones are the game's own.
// Anything on the game thread that wants to draw by itself meanwhile (loading screens) first waits for the drawing thread and
// takes over its state.
//
// The setting works only where it helps (struct Ahead): a frame cap the game reaches by itself leaves every frame to the game thread, as without
// the setting: no delay, no work for nothing. When frames start to take longer than the cap allows, some are drawn ahead and timed against the ones
// before; without a gain (little to draw: handing over costs more than it saves) the game goes on alone and tries again later. Too few processor cores or too
// little memory: off from the start (whyNotHere).
//
// The net: drawing that goes round (kManyPoints) or does not come back for 6 s is stopped at its next safe point, its frame is
// thrown away and the game draws by itself until it is started again. The same for a frame that cannot be merged (Trip, the heap): it is
// made good (300 of them in two minutes, `pardraw drop`), but none is expected. A tick longer than kPatienceMs: the game draws by itself for
// a while. Each writes a line.
//
// Every computer build has it. SA_PARDRAW_BUILD=0 (python tools/build.py) leaves it out: the recompiled code has one scratchpad then.
//
// SA_PARDRAW=0: off. auto: as the setting. 1: every frame that can be drawn ahead is (tests).
// SA_PARDRAW=verify: nothing in parallel. Each frame is drawn twice, on the view with its output thrown away, then by the game
// as always, and the two are compared byte for byte.
// SA_PARDRAW=sync: the copies are kept as for 1 but the game draws as always: what the hand-over costs.
// Control command `pardraw`: times and counts since the last call; `pardraw file NAME`: which addresses conflicted / differed.
// `pardraw barriers`: who made the tick wait for the drawing, by time lost; `pardraw slow`: the slowest 1 in 100 frames against the middle ones.
// `pardraw markers N`: log marker state at the next N handovers (0 stops, at most 120).
// SA_PARDRAW_MARKER_HANDOVER=0: use the earlier marker replay behavior after serial frames.
#include "game/sa_pardraw.h"
#include "game/sa_addr.h"
#include "game/sa_guest.h"
#include "core/guest/hook.h"
#include "core/guest/whole_call.h"
#include "game/sa_lodlights.h"
#include "game/sa_net.h"
#include "game/sa_pardraw_mem.h"
#include "game/sa_pardraw_marker.h"
#include "game/sa_ramview.h"
#include "game/sa_timing.h"
#include "platform/cpu.h"
#include "platform/memory.h"
#include "ui/gametext.h"
#include "util/clock.h"
#include "util/env.h"
#include "util/strfmt.h"

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ee_scheduler.h"
#include "runtime/ps2_chain_async.h"
#include "runtime/ps2_control.h"
#include "runtime/ps2_frame_stamp.h"
#include "runtime/ps2_host_std.h"
#include "runtime/ps2_render_worker.h"
#include "runtime/ps2_side_executor.h"
#include "settings/settings.h"
#include "util/settings_rows.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <charconv>
#include <chrono>
#include <climits>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace gtasa::pardraw
{
    namespace
    {
        enum class Mode
        {
            Off,
            Parallel,
            Verify,
            SyncOnly
        } g_mode = Mode::Off;
        bool g_detail = false; // SA_PARDRAW_DETAIL=1: addresses for `pardraw file`

        PS2Runtime *g_main = nullptr;
        std::unique_ptr<PS2Runtime> g_side;
        Ps2SideExecutor g_exec;
        uint8_t *g_game = nullptr, *g_view = nullptr, *g_viewPlain = nullptr, *g_twin = nullptr;
        PageTracker g_gameTrack, g_viewTrack;
        std::vector<uint32_t> g_gamePages, g_viewPages, g_extra; // g_extra: pages to bring up to date besides the written ones
        PS2Runtime::RecompiledFunction g_origClear = nullptr, g_origBegin = nullptr, g_origTimer = nullptr, g_origQueue = nullptr,
                                       g_origFlush = nullptr;

        // ---- the drawing thread --------------------------------------------------------------------------------------------
        std::mutex g_mutex;
        std::condition_variable g_cv;
        ps2x::Thread g_thread;
        std::atomic<int> g_job{0}; // 1: run; 0: idle (done)
        std::atomic<bool> g_soon{false}; // the next frame comes within a millisecond or so: the drawing thread gets up and helps with the copying
        R5900Context g_ctx;        // the frame's registers
        ps2x::FpControl g_fp{};
        uint32_t g_handlerStack = 0;
        std::vector<uint32_t> g_causes; // DMA channels that finished, not handled yet
        bool g_flip = false, g_inHandler = false, g_frameDone = false;
        std::vector<EeIrqHandler> g_dmaHandlers[10], g_flipHandlers;
        struct Change
        {
            uint32_t at, was, now;
        };
        std::vector<Change> g_changes;
        uint32_t g_deadStackLow = 0, g_deadStackHigh = 0; // the game's stack below the main loop's frame

        // the net (see above)
        constexpr int kPatienceMs = 1500, kSerialFrames = 240;
        constexpr uint64_t kManyPoints = 5000000u; // safe points: no frame has that many, it goes round
        constexpr int kMostWaits = 4;              // times kPatienceMs: the drawing only waits (for the picture's side, mostly)
        std::atomic<bool> g_stop{false};          // the drawing thread: out at the next safe point
        std::atomic<uint32_t> g_stoppedAt{0u};    // where it was (guest)
        std::atomic<uint64_t> g_beat{0u};         // when the game thread last began to draw or gave a frame away (ns)
        std::atomic<int> g_serialLeft{0};         // frames the game draws by itself before the next try
        int g_stops = 0;
        uint32_t g_tripsEver = 0;
        struct Stopped
        {
        };
        std::atomic<uint64_t> g_points{0}; // safe points passed in this frame
        std::set<uint32_t> g_path; // the safe points passed between the stop and the way out
        int g_steps = 0;

        uint32_t g_faults = 0;
        bool g_faultedFrame = false;
        bool g_discard = false; // the frame's changes are not merged
        std::atomic<int> g_dropNext{0}; // `pardraw drop`: throw the next frame away, as a test; 2: and it counts
        std::atomic<int> g_discardsEver{0};
        struct Deferred
        {
            uint32_t fn, a0, a1;
        };
        std::vector<Deferred> g_deferred; // the drawing thread's calls for the game thread
        std::vector<uint32_t> g_shadowsToFree; // the tick's, see shadowFree
        constexpr uint32_t kArenaBytes = 512u << 10;
        uint32_t g_arena = 0, g_arenaNext = 0;
        std::map<uint32_t, std::vector<uint32_t>> g_arenaFree; // pool entries given back, by size (the drawing thread's while it draws)
        std::vector<uint32_t> g_arenaBack; // those the tick gave back
        std::vector<uint32_t> g_arenaTaken, g_arenaGiven; // blocks this frame's drawing took and gave back: settled when it is known whether the frame counts
        // Lists the tick empties and fills before each drawing, which drawing then uses up: what it did to them is dropped
        struct Range
        {
            uint32_t low, high;
        };
        std::vector<Range> g_tickOwned;
        constexpr Range kTicksOwn[] = {{addr::kMarkers, addr::kMarkers + addr::kMarkerCount * addr::kMarkerSize},
                                       {addr::kDrawnRing, addr::kDrawnRing + 12u},
                                       {addr::kDrawnPlace, addr::kDrawnPlace + 4u},
                                       {addr::kPlaneList, addr::kPlaneListEnd},
                                       {addr::kWakeBoats, addr::kWakeBoats + 16u},
                                       {addr::kLineTestOptions, addr::kLineTestOptionsEnd},
                                       {addr::kMemoryMark, addr::kMemoryMark + 4u},
                                       {addr::kMemoryMarkCopy1, addr::kMemoryMarkCopy1 + 4u},
                                       {addr::kMemoryMarkCopy2, addr::kMemoryMarkCopy2 + 4u},
                                       {addr::kMemoryMarks, addr::kMemoryMarksEnd},
                                       {addr::kLastColArea, addr::kLastColArea + 4u},
                                       {addr::kTextWork1, addr::kTextWork1End},
                                       {addr::kTextWork2, addr::kTextWork2End}};
        // State both halves change in several words at a time: where the tick changed any of it, none of drawing's counts
        struct Group
        {
            int group;
            Range at;
        };
        constexpr uint32_t kCam = addr::kTheCamera;
        constexpr Group kGroups[] = {{0, {addr::kHudState, addr::kHudStateEnd}}, {0, {addr::kHudTexts, addr::kHudTextsEnd}},
                                     {1, {addr::kGarageMessage, addr::kGarageMessageEnd}}, {2, {addr::kCrossHairs, addr::kCrossHairsEnd}},
                                     {3, {kCam + 0x50u, kCam + 0x54u}}, {3, {kCam + 0xC08u, kCam + 0xC1Cu}}, {3, {kCam + 0xC3Cu, kCam + 0xC40u}},
                                     {3, {kCam + 0xC44u, kCam + 0xC54u}}, {3, {addr::kFadeValue & ~3u, (addr::kFadeValue & ~3u) + 4u}}};
        std::vector<uint8_t> g_groupsWere; // all of kGroups at the hand-over
        uint32_t g_groupDropped = 0;       // bit per group: the tick changed it
        // What drawing asks for and the game thread does at the hand-over, besides g_deferred
        std::vector<std::pair<uint32_t, uint32_t>> g_drawn; // (link, entity) of the ring of drawn entities, in the order of drawing
        struct Place // a call with its registers and the start of the caller's stack (arguments, small buffers)
        {
            R5900Context ctx;
            std::array<uint8_t, 0x600> stack; // (a helicopter's light hands over an address far up in its frame)
            uint32_t fn = addr::kFnPlaceMarker, size = 0; // size: how much of `stack` is filled (the caller may be near the end of memory)
        };
        std::vector<Place> g_places; // C3dMarkers::PlaceMarker for a checkpoint
        bool g_markerHandover = true, g_serialMarkerCapture = false; // game thread only
        std::atomic<unsigned> g_markerTrace{0u}; // remaining handovers, set by the control command
        std::vector<Place> g_calls;  // sounds and messages
        bool g_uploadsLost = false;  // a frame was thrown away: GS memory does not hold what the game's texture cache says
        std::vector<std::pair<uint32_t, uint32_t>> g_planes; // (collision data, planes in the arena), for this frame
        // While a frame is out: the memory blocks the tick gave back. What drawing did to them is dropped, they may hold something else by now
        std::vector<Range> g_freed;
        Range g_moved{0u, 0u}; // heapMove: changes of drawing in here belong g_movedBy further on
        uint32_t g_movedBy = 0;
        bool g_packetsWithView = false, g_gameDrew = false; // the packet buffers: the view has the newest / the game thread drew since the last hand-over
        std::set<uint32_t> g_drawDirtied; // root frames drawing put into RenderWare's dirty list (and took out again)
        bool g_inFlight = false; // game thread: a frame was handed over and not taken back
        bool g_started = false;
        std::atomic<bool> g_pause{false}; // `pardraw pause`: the game draws by itself, to compare in one run

        // ---- counters ------------------------------------------------------------------------------------------------------
        struct Count
        {
            uint64_t frames = 0, frameNs = 0, tickNs = 0, drawNs = 0, joinNs = 0, applyNs = 0, rwSyncNs = 0, collectNs = 0, copyNs = 0, diffNs = 0;
            uint64_t gamePages = 0, viewPages = 0, changed = 0, conflicts = 0, dropped = 0, stray = 0, leaks = 0, early = 0, barriers = 0, serial = 0, alone = 0, places = 0, planes = 0, discarded = 0, deferred = 0, differ = 0, differOwn = 0, worstDiffer = 0, groupsTwice = 0, groupsLost = 0;
        } g_n;
        bool g_wasOut = false; // the frame that began at the last hand-over was drawn ahead
        uint64_t g_handing = 0; // ns the last hand-over took
        uint64_t g_lastHandOver = 0, g_handedOver = 0; // when the game thread came to it, when it went on

        // `pardraw slow`: what the slowest frames had that the others did not. One row a frame, from one start of drawing to the next
        enum Part
        {
            kFrame, // us, the whole of it
            kDraw,  // the drawing that was taken back in it
            kJoin,  // waited for it at the hand-over
            kWait,  // and inside the tick (a barrier)
            kApply,
            kSync, // RenderWare's dirty list, twice
            kCalls,
            kCollect,
            kCopy,
            kPackets, // the packet memory to the game's RAM
            kBarriers,
            kEarly,
            kSerial, // the game drew by itself
            kPages,
            kFaults,
            kChanged,
            kBlocks, // large blocks the tick took, freed or moved
            kParts
        };
        constexpr const char *kPartNames[kParts] = {"frame", "draw", "join", "wait", "apply", "sync", "calls", "collect", "copy", "packets", "barriers", "early", "serial", "pages", "faults", "changed", "blocks"};
        using Row = std::array<float, kParts>;
        Row g_row{};
        std::vector<Row> g_rows; // the game thread's
        std::mutex g_rowsMutex;
        uint64_t g_rowStart = 0, g_rowFaults = 0;
        std::atomic<uint64_t> g_drawnIn{0}; // ns, the last frame's drawing
        struct Timed // adds the time it lives to a part of the row
        {
            Part part;
            uint64_t start = static_cast<uint64_t>(sa_clock::nowNs());
            ~Timed() { g_row[part] += static_cast<float>(static_cast<uint64_t>(sa_clock::nowNs()) - start) / 1000.0f; }
        };
        void nextRow()
        {
            const uint64_t now = static_cast<uint64_t>(sa_clock::nowNs()), faults = g_gameTrack.faults() + g_viewTrack.faults();
            g_row[kFrame] = static_cast<float>(now - g_rowStart) / 1000.0f;
            g_row[kFaults] = static_cast<float>(faults - g_rowFaults);
            if (g_rowStart)
            {
                std::lock_guard<std::mutex> lock(g_rowsMutex);
                if (g_rows.size() < 20000u)
                    g_rows.push_back(g_row);
            }
            g_row = Row{};
            g_rowStart = now;
            g_rowFaults = faults;
        }
        std::map<uint32_t, uint32_t> g_where; // address -> conflicts / differences
        std::map<std::pair<uint32_t, uint32_t>, uint32_t> g_shared; // (function, caller) -> calls while drawing
        std::map<std::pair<uint32_t, uint32_t>, uint32_t> g_entityWrites; // (pool, offset in the entity) -> words drawing changed
        std::map<uint32_t, std::array<uint32_t, 3>> g_mixed; // address -> a word both changed, in other bytes: before, the tick's, drawing's
        std::map<uint32_t, uint32_t> g_wrote; // address -> frames drawing changed it

        uint32_t ram32(const uint8_t *ram, uint32_t a);
        void runGuest(R5900Context &ctx, const bool &stop)
        {
            while (!stop && ctx.pc != 0u && !g_exec.unwind)
            {
                if (!g_side->hasFunction(ctx.pc)) // a call through garbage: this frame ends here
                {
                    if (g_faults++ < 8u)
                        std::fprintf(stderr, "[sa-pardraw] the drawing thread went to 0x%08x (ra 0x%08x): frame given up\n", ctx.pc, getRegU32(&ctx, 31));
                    g_frameDone = g_faultedFrame = true;
                    return;
                }
                const PS2Runtime::RecompiledFunction fn = g_side->lookupFunction(ctx.pc);
                fn(g_view, &ctx, g_side.get());
                if (g_exec.unwind) // out of a loop, see takeInterrupts
                {
                    if (g_exec.noThrow)
                        return;
                    throw Stopped{};
                }
            }
        }

        void finishWalk() // the drawing thread's draw list walk, if one runs, is waited for; its DMA interrupt is pending then
        {
            ps2chain::finishAsyncWalk();
            g_side->drainCompletedDmacHandlers(g_view);
        }

        // A safe point of the drawing thread with something pending: its interrupts, nested
        void takeInterrupts(Ps2SideExecutor &side)
        {
            g_points.store(g_points.load(std::memory_order_relaxed) + 1u, std::memory_order_relaxed);
            if (g_stop.load(std::memory_order_relaxed) && !std::uncaught_exceptions())
            {
                g_stoppedAt.store(g_ctx.pc, std::memory_order_relaxed);
                g_path.insert(g_ctx.pc); // where it goes round, if it does
                if (++g_steps < 4000)
                    return side.pending.store(true);
                if (side.noThrow)
                {
                    side.unwind = true; // see runGuest
                    return side.pending.store(true);
                }
                throw Stopped{};
            }
            if (!side.pending.load(std::memory_order_relaxed) || g_inHandler || !(g_ctx.cop0_status & 0x10000u))
                return;
            g_inHandler = true;
            static const bool never = false;
            auto run = [](const EeIrqHandler &h, uint32_t cause) {
                R5900Context ctx{};
                ctx.r[0] = _mm_setzero_si128();
                ctx.pc = h.handler;
                SET_GPR_U32(&ctx, 4, cause);
                SET_GPR_U32(&ctx, 5, h.argument);
                SET_GPR_U32(&ctx, 28, h.gp);
                SET_GPR_U32(&ctx, 29, g_handlerStack);
                SET_GPR_U32(&ctx, 31, 0u);
                runGuest(ctx, never);
            };
            while (!g_causes.empty() || g_flip || side.walkDone.load())
            {
                if (side.walkDone.exchange(false)) // its draw list has been read: the DMA ends here
                    finishWalk();
                if (!g_causes.empty())
                {
                    const uint32_t cause = g_causes.front();
                    g_causes.erase(g_causes.begin());
                    if (cause < 10u)
                        for (const EeIrqHandler &h : g_dmaHandlers[cause])
                            run(h, cause);
                    continue;
                }
                if (!g_flip)
                    continue;
                g_flip = false;
                for (const EeIrqHandler &h : g_flipHandlers)
                    run(h, h.cause);
            }
            side.pending.store(false);
            if (side.walkDone.load()) // just now
                side.pending.store(true);
            g_inHandler = false;
        }

        void dmaDone(Ps2SideExecutor &side, uint32_t cause)
        {
            if (cause < 10u && !g_dmaHandlers[cause].empty())
            {
                g_causes.push_back(cause);
                side.pending.store(true, std::memory_order_relaxed);
            }
        }

        // The DMA packet buffers: only drawing fills them and only the DMA reads them, so in the parallel run they live in the
        // view alone, until the game thread draws by itself
        bool isPacketMemory(uint32_t a) { return a >= addr::kPacketMemory && a < addr::kPacketMemoryEnd; }

        // Work over many pages while the other of the two threads only waits: it takes part if it is there. The pieces are taken one by one
        struct Help
        {
            void (*piece)(uint32_t) = nullptr;
            uint32_t pieces = 0;
            std::atomic<uint32_t> next{0};
            void run()
            {
                for (uint32_t i; (i = next.fetch_add(1u, std::memory_order_relaxed)) < pieces;)
                    piece(i);
            }
        } g_helpJob;
        std::atomic<bool> g_helpOpen{false};
        std::atomic<int> g_helpers{0};
        void helpOut() // the waiting thread, in its spin loop
        {
            if (!g_helpOpen.load(std::memory_order_acquire))
                return;
            g_helpers.fetch_add(1);
            if (g_helpOpen.load())
                g_helpJob.run();
            g_helpers.fetch_sub(1);
        }
        void together(uint32_t pieces, void (*piece)(uint32_t))
        {
            g_helpJob.piece = piece;
            g_helpJob.pieces = pieces;
            g_helpJob.next.store(0u);
            g_helpOpen.store(true);
            g_helpJob.run();
            g_helpOpen.store(false);
            while (g_helpers.load()) // its last piece
                std::this_thread::yield();
        }
        constexpr uint32_t kPiece = 32u; // pages

        // what drawing wrote: the view's written pages against the twin, which then holds the same again
        std::vector<std::vector<Change>> g_parts;
        void findChangesIn(uint32_t piece);
        void findChanges()
        {
            g_viewTrack.collect(g_viewPages);
            g_changes.clear();
            const uint32_t pieces = (static_cast<uint32_t>(g_viewPages.size()) + kPiece - 1u) / kPiece;
            if (g_parts.size() < pieces)
                g_parts.resize(pieces);
            together(pieces, &findChangesIn);
            for (uint32_t i = 0; i < pieces; ++i)
                g_changes.insert(g_changes.end(), g_parts[i].begin(), g_parts[i].end());
        }
        void findChangesIn(uint32_t piece)
        {
            std::vector<Change> &changes = g_parts[piece];
            changes.clear();
            for (size_t i = piece * kPiece; i < std::min<size_t>(g_viewPages.size(), (piece + 1u) * kPiece); ++i)
            {
                const uint32_t page = g_viewPages[i];
                const uint32_t base = page << kPageShift;
                if (g_mode == Mode::Parallel && isPacketMemory(base)) // stays with the view (see packetsToGame)
                {
                    g_viewTrack.changed(page); // not compared: it stays open
                    continue;
                }
                if (std::memcmp(g_viewPlain + base, g_twin + base, kPage) == 0)
                    continue;
                g_viewTrack.changed(page);
                for (uint32_t o = 0; o < kPage; o += 16u)
                {
                    if (std::memcmp(g_viewPlain + base + o, g_twin + base + o, 16u) == 0)
                        continue;
                    for (uint32_t a = base + o; a < base + o + 16u; a += 4u)
                    {
                        Change c{a, 0u, 0u};
                        std::memcpy(&c.was, g_twin + a, 4);
                        std::memcpy(&c.now, g_viewPlain + a, 4);
                        if (c.was == c.now)
                            continue;
                        if (g_mode == Mode::Parallel && std::any_of(g_tickOwned.begin(), g_tickOwned.end(), [a](const Range &r) { return a >= r.low && a < r.high; }))
                        {
                            std::memcpy(g_viewPlain + a, &c.was, 4);
                            continue;
                        }
                        if (!(a >= g_deadStackLow && a < g_deadStackHigh))
                            changes.push_back(c);
                    }
                }
                std::memcpy(g_twin + base, g_viewPlain + base, kPage);
            }
        }

        void toArena(uint32_t block);
        void settleArena(bool counts);
        std::vector<std::pair<uint32_t, uint32_t>> g_matrices; // the drawing thread's, see staticMatrix: (entity, matrix)
        void dropMatrices() // and collision planes
        {
            for (const auto &[data, planes] : g_planes)
            {
                const uint32_t none = 0u;
                std::memcpy(g_view + ((data + addr::kColPlanes) & PS2_RAM_MASK), &none, 4);
                toArena(planes);
            }
            g_planes.clear();
            for (const auto &[entity, matrix] : g_matrices)
            {
                const uint32_t none = 0u;
                std::memcpy(g_view + ((entity + addr::net::kEntMatrix) & PS2_RAM_MASK), &none, 4);
                toArena(matrix);
            }
            g_matrices.clear();
        }

        void twinToView();
        void drawFrame()
        {
            const uint64_t start = static_cast<uint64_t>(sa_clock::nowNs());
            twinToView();
            ps2x::setFpControl(g_fp);
            g_frameDone = g_faultedFrame = false;
            const int dropped = g_dropNext.exchange(0, std::memory_order_relaxed);
            g_discard = dropped != 0;
            g_points.store(0u, std::memory_order_relaxed);
            g_drawDirtied.clear();
            try
            {
                runGuest(g_ctx, g_frameDone);
            }
            catch (const Stopped &)
            {
                if (g_exec.unwind)
                    ps2ClearCheckpointUnwind();
                g_exec.unwind = false;
                g_faultedFrame = true;
                std::string path, stack;
                for (const uint32_t pc : g_path)
                    if (path.size() < 600u)
                        path += sa_str::fmt(" %x", pc);
                const uint32_t sp = getRegU32(&g_ctx, 29) & PS2_RAM_MASK;
                for (uint32_t a = sp & ~7u; a < sp + 0x800u && a + 4u < PS2_RAM_SIZE && stack.size() < 400u; a += 8u)
                    if (const uint32_t v = ram32(g_viewPlain, a); v >= addr::kGuestRamLow && v < addr::kPacketMemory && (v & 3u) == 0u && (ram32(g_viewPlain, v - 8u) >> 26) == 3u)
                        stack += sa_str::fmt(" %x", v); // behind a jal
                std::fprintf(stderr, "[sa-pardraw] drawing stopped after %d more safe points at:%s; called from:%s\n", g_steps, path.c_str(), stack.c_str());
                g_path.clear();
                g_steps = 0;
                g_inHandler = false;
                g_stop.store(false, std::memory_order_relaxed);
            }
            { // frames drawing moved: out of RenderWare's dirty list here, the tick has its own list by now
                static const bool never = false;
                R5900Context sync = g_ctx;
                sync.pc = addr::byfile::rwcheck::kFnFrameSyncDirty;
                SET_GPR_U32(&sync, 31, 0u);
                if (!g_faultedFrame)
                    runGuest(sync, never);
            }
            g_ctx.cop0_status |= 0x10000u;
            for (int n = 0; n < 4096; ++n) // what was sent has been read and has its interrupts when the frame ends, a given up one too
            {
                finishWalk();
                if (g_causes.empty() && !ps2chain::asyncWalkPending())
                    break;
                g_exec.pending.store(true);
                takeInterrupts(g_exec);
            }
            dropMatrices();
            const uint64_t drawn = static_cast<uint64_t>(sa_clock::nowNs());
            g_n.drawNs += drawn - start;
            g_drawnIn.store(drawn - start, std::memory_order_relaxed);
            findChanges();
            if (g_faultedFrame || g_discard) // half a frame's changes are worse than none: the view goes back to what it was
            {
                // but for what tells what is sent and shown: it was. (Taken back, the game waited for a DMA or a flip that was long over.)
                // Nor the packets themselves: the first ones lie in the page of the texture cache's table, right behind it.
                const uint32_t packets = ram32(g_twin, addr::kTexCache + addr::kTexCacheEntries) + ram32(g_twin, addr::kTexCache + addr::kTexCacheAll) * addr::kTexCacheEntrySize;
                // And the GS registers as they were set last.
                std::erase_if(g_changes, [packets](const Change &c) {
                    if ((c.at >= addr::kSendState && c.at < addr::kSendStateEnd) || (c.at >= addr::kSkyRegisters && c.at < addr::kSkyRegistersEnd) || (c.at >= packets && c.at < addr::kPacketMemory && packets > addr::kPacketMemory - 0x1000u) ||
                        (c.at >= addr::kPacketMemoryEnd && c.at < addr::kPacketsTop))
                        return false;
                    std::memcpy(g_viewPlain + c.at, &c.was, 4);
                    std::memcpy(g_twin + c.at, &c.was, 4);
                    return true;
                });
                g_deferred.clear();
                g_calls.clear();
                g_drawn.clear();
                g_places.clear();
                g_uploadsLost = true;
                ++g_n.discarded;
                if (g_detail && ram32(g_viewPlain, addr::kPacketQueueNext) != ram32(g_viewPlain, addr::kPacketQueueEnd))
                    std::fprintf(stderr, "[sa-pardraw] packets of the frame that was thrown away are still waiting\n");
                if (dropped != 1 && g_discardsEver.fetch_add(1) == 0)
                {
                    g_serialLeft.store(INT_MAX);
                    std::fprintf(stderr, "[sa-pardraw] a frame had to be thrown away: the game draws by itself from here on\n");
                }
            }
            settleArena(!g_faultedFrame && !g_discard);
            g_n.diffNs += static_cast<uint64_t>(sa_clock::nowNs()) - drawn;
        }

        void drawThread()
        {
            t_ramView = g_view;
            g_exec.enterThread();
            for (;;)
            {
                const auto waitAwake = [](uint64_t ns) {
                    const uint64_t until = static_cast<uint64_t>(sa_clock::nowNs()) + ns;
                    while (!g_job.load(std::memory_order_acquire) && static_cast<uint64_t>(sa_clock::nowNs()) < until)
                    {
                        helpOut();
                        std::this_thread::yield();
                    }
                };
                waitAwake(300'000u);
                while (!g_job.load(std::memory_order_acquire))
                {
                    {
                        std::unique_lock<std::mutex> lock(g_mutex);
                        g_cv.wait(lock, [] { return g_job.load(std::memory_order_acquire) != 0 || g_soon.load(std::memory_order_relaxed); });
                    }
                    if (g_soon.exchange(false, std::memory_order_relaxed))
                        waitAwake(3'000'000u);
                }
                drawFrame();
                {
                    std::lock_guard<std::mutex> lock(g_mutex);
                    g_ps2SideBusy.store(false, std::memory_order_release);
                    g_job.store(0, std::memory_order_release);
                }
                g_cv.notify_all();
            }
        }

        // The game thread: says when a tick takes too long. What it waits for, if it waits, comes with the serial order
        void watchTick()
        {
            bool said = false;
            for (;;)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                const uint64_t beat = g_beat.load(std::memory_order_relaxed), now = static_cast<uint64_t>(sa_clock::nowNs());
                const bool late = beat && now > beat + static_cast<uint64_t>(kPatienceMs) * 1000000u;
                if (late && !said && g_serialLeft.load() < kSerialFrames)
                {
                    g_serialLeft.store(kSerialFrames);
                    std::fprintf(stderr, "[sa-pardraw] a tick takes longer than %d ms (drawing is %s): the game draws by itself for a while after it\n", kPatienceMs,
                                 g_job.load() ? "still at work" : "done");
                }
                said = late;
            }
        }

        std::vector<uint32_t> g_ownCauses; // the game thread's, see ownInterrupts
        // What the game thread did not handle itself the drawing thread does (both sides stand still)
        uint32_t g_endsLost = 0; // hand-overs given up, see cameraClear
        void handOverInterrupts()
        {
            g_causes.insert(g_causes.end(), g_ownCauses.begin(), g_ownCauses.end());
            g_ownCauses.clear();
            if (!g_causes.empty())
                g_exec.pending.store(true);
        }

        void startDraw(const R5900Context &ctx)
        {
            handOverInterrupts();
            g_ctx = ctx;
            g_fp = ps2x::fpControl();
            g_exec.copyState();
            g_exec.muteKicks = g_mode == Mode::Verify;
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                g_ps2SideBusy.store(true, std::memory_order_release);
                g_soon.store(false, std::memory_order_relaxed);
                g_job.store(1, std::memory_order_release);
            }
            g_cv.notify_all();
        }

        void joinDraw()
        {
            for (int spin = 0; spin < 20000 && g_job.load(std::memory_order_acquire); ++spin)
            {
                helpOut();
                std::this_thread::yield();
            }
            if (!g_job.load(std::memory_order_acquire))
                return;
            std::unique_lock<std::mutex> lock(g_mutex);
            const auto idle = [] { return g_job.load(std::memory_order_acquire) == 0; };
            for (int waits = 0; waits < kMostWaits && g_points.load() < kManyPoints; ++waits)
                if (g_cv.wait_for(lock, std::chrono::milliseconds(kPatienceMs), idle))
                    return;
            const uint64_t points = g_points.load(); // few: it waits for something; very many: it goes round
            g_stop.store(true);
            g_exec.pending.store(true);
            g_cv.wait(lock, idle);
            ++g_stops; // (drawFrame ended the working ahead)
            std::fprintf(stderr, "[sa-pardraw] drawing takes too long (%llu safe points, guest pc near 0x%08x, ra 0x%08x): frame thrown away\n",
                         static_cast<unsigned long long>(points), g_stoppedAt.load(), getRegU32(&g_ctx, 31));
        }

        // ---- the game thread ------------------------------------------------------------------------------------------------
        uint32_t differentBytes(uint32_t bits) // 0xFF for each byte with a bit set
        {
            bits |= bits >> 4;
            bits |= bits >> 2;
            bits |= bits >> 1;
            return (bits & (~0u / 0xFFu)) * 0xFFu;
        }

        // the drawing thread's changes into the game's RAM; a byte the tick changed too keeps the tick's value
        // Values drawing is known to leave behind (a queue it empties, a "used this frame" mark it clears): the tick gets them at
        // the hand-over, as if drawing were done. The merge then measures the tick's writes against them.
        struct Forecast
        {
            uint32_t at, was, is;
        };
        std::vector<Forecast> g_forecast;

        void forecast()
        {
            g_forecast.clear();
            auto set = [](uint32_t at, uint32_t keep) {
                uint32_t v;
                std::memcpy(&v, g_game + at, 4);
                if ((v & keep) == v)
                    return;
                g_forecast.push_back({at, v, v & keep});
                v &= keep;
                std::memcpy(g_game + at, &v, 4);
            };
            set(addr::kShadowsToDraw, 0u);
            for (uint32_t i = 0; i < addr::kStaticShadows; ++i)
                set(addr::kStaticShadow + i * addr::kStaticShadowSize + 0x38u, 0xFF00FFFFu); // +0x3A: asked for since the last drawing
            set(addr::kBrightLights, 0u);
            set(addr::kShinyTexts, 0u);
            set(addr::kPickupTexts, 0xFFFF0000u);
            const auto unmark = [&set](uint32_t first, uint32_t size, uint32_t mark, uint32_t count) {
                for (uint32_t i = 0, n = std::min(ram32(g_game, count), 1024u); i < n; ++i)
                {
                    const uint32_t at = first + i * size + mark;
                    set(at & ~3u, ~(1u << (8u * (at & 3u))));
                }
            };
            unmark(addr::kWaterTriangles, addr::kWaterTriangleSize, addr::kWaterTriangleMark, addr::kWaterTriangleCount);
            unmark(addr::kWaterQuads, addr::kWaterQuadSize, addr::kWaterQuadMark, addr::kWaterQuadCount);
            std::sort(g_forecast.begin(), g_forecast.end(), [](const Forecast &a, const Forecast &b) { return a.at < b.at; });
        }

        // The shadows' polygon groups come from one free list that both halves take from: before the hand-over it is cut in two,
        // drawing keeps the first part and the tick gets the rest; the merge joins what is left of both.
        uint32_t ram32(const uint8_t *ram, uint32_t a)
        {
            uint32_t v;
            std::memcpy(&v, ram + (a & PS2_RAM_MASK), 4);
            return v;
        }
        void setGame32(uint32_t a, uint32_t v) { std::memcpy(g_game + (a & PS2_RAM_MASK), &v, 4); }

        uint32_t g_tickGroups = 0; // the tick's part
        void cutShadowGroups()
        {
            uint32_t n = 0, at = ram32(g_game, addr::kShadowGroupsFree), count = 0;
            for (uint32_t e = at; e && count < 4096u; e = ram32(g_game, e + addr::kShadowGroupNext))
                ++count;
            g_tickGroups = 0;
            for (; at && count < 4096u; at = ram32(g_game, at + addr::kShadowGroupNext))
                if (++n >= (count + 1u) / 2u)
                {
                    g_tickGroups = ram32(g_game, at + addr::kShadowGroupNext);
                    setGame32(at + addr::kShadowGroupNext, 0u);
                    break;
                }
        }

        // Every group is in the free list or in one shadow, once. Where it is not (a group in two lists makes a ring, and drawing goes round in
        // it for good; one in none is lost) the shadow's list ends there and the free list is made again of all the others.
        void checkShadowGroups()
        {
            std::array<uint8_t, addr::kShadowGroupCount> owner{}; // shadow + 1, or kFree
            constexpr uint8_t kFree = 0xFFu;
            const auto index = [](uint32_t at) {
                const uint32_t o = at - addr::kShadowGroups;
                return o % addr::kShadowGroupSize == 0u && o / addr::kShadowGroupSize < addr::kShadowGroupCount ? o / addr::kShadowGroupSize : addr::kShadowGroupCount;
            };
            uint32_t found = 0, twice = 0;
            const auto walk = [&](uint32_t link, uint8_t who) { // the word that leads to the next one
                for (uint32_t at; (at = ram32(g_game, link)) != 0u; link = at + addr::kShadowGroupNext)
                {
                    const uint32_t i = index(at);
                    if (i == addr::kShadowGroupCount || owner[i])
                    {
                        static int logged = 0;
                        if (logged++ < 30)
                            std::fprintf(stderr, "[sa-pardraw] shadow group 0x%08x is in two lists: %d and %d (255 = free), given up by the tick: %d; the view's first: 0x%08x\n", at,
                                         i == addr::kShadowGroupCount ? -1 : owner[i] - (owner[i] != kFree), who - (who != kFree),
                                         std::find(g_shadowsToFree.begin(), g_shadowsToFree.end(), addr::kStaticShadow + (who - 1u) * addr::kStaticShadowSize) != g_shadowsToFree.end(),
                                         ram32(g_viewPlain, addr::kStaticShadow + (who - 1u) * addr::kStaticShadowSize + 4u));
                        setGame32(link, 0u);
                        ++twice;
                        return;
                    }
                    owner[i] = who;
                    ++found;
                }
            };
            for (uint32_t i = 0; i < addr::kStaticShadows; ++i)
                walk(addr::kStaticShadow + i * addr::kStaticShadowSize + 4u, static_cast<uint8_t>(i + 1u));
            walk(addr::kShadowGroupsFree, kFree);
            if (!twice && found == addr::kShadowGroupCount)
                return;
            g_n.groupsTwice += twice;
            g_n.groupsLost += addr::kShadowGroupCount - found;
            uint32_t first = 0;
            for (uint32_t i = addr::kShadowGroupCount; i-- > 0u;)
                if (!owner[i] || owner[i] == kFree)
                {
                    const uint32_t at = addr::kShadowGroups + i * addr::kShadowGroupSize;
                    setGame32(at + addr::kShadowGroupNext, first);
                    first = at;
                }
            setGame32(addr::kShadowGroupsFree, first);
        }

        void joinShadowGroups()
        {
            auto giveBack = [](uint32_t first) { // a chain in front of the free list
                uint32_t last = first, n = 0;
                if (!first)
                    return;
                while (const uint32_t next = ram32(g_game, last + addr::kShadowGroupNext))
                {
                    last = next;
                    if (++n > 4096u)
                        return;
                }
                setGame32(last + addr::kShadowGroupNext, ram32(g_game, addr::kShadowGroupsFree));
                setGame32(addr::kShadowGroupsFree, first);
            };
            giveBack(ram32(g_viewPlain, addr::kShadowGroupsFree));
            for (const uint32_t shadow : g_shadowsToFree) // the tick gave it up: whatever drawing left it with
                giveBack(ram32(g_viewPlain, shadow + 4u));
            checkShadowGroups();
            g_shadowsToFree.clear();
        }

        bool inRanges(const std::vector<Range> &ranges, uint32_t a)
        {
            return std::any_of(ranges.begin(), ranges.end(), [a](const Range &r) { return a >= r.low && a < r.high; });
        }

        // a word that holds a number or an address is taken whole or not at all: bytes of two numbers make a third one
        bool isFloat(uint32_t v) { return ((v >> 23) & 0xFFu) >= 0x50u && ((v >> 23) & 0xFFu) <= 0xA0u; }
        // The arrows and cylinders of the missions (C3dMarkers): the tick's alone. Drawing shows the active ones and takes their "used" and
        // "active" back, and ends the others; the game thread does both at the hand-over, the first behind the copy, the second before it.
        uint32_t markerAt(uint32_t i) { return addr::kMarkers + i * addr::kMarkerSize; }
        void endMarkers()
        {
            for (uint32_t i = 0; i < addr::kMarkerCount; ++i)
            {
                const uint32_t m = markerAt(i), model = ram32(g_game, m + addr::kMarkerModel);
                if (g_game[m + addr::kMarkerActive] || !model)
                    continue;
                setGame32(m + addr::kMarkerOwner, 0u);
                setGame32(m + addr::kMarkerTime, 0u);
                setGame32(m + addr::kMarkerType, addr::kMarkerFree); // and not used, not active
                setGame32(m + addr::kMarkerModel, 0u);
                const uint32_t frame = ram32(g_game, model + addr::kClumpFrame);
                g_deferred.push_back({addr::byfile::rwcheck::kFnAtomicDestroy, model, 0u});
                g_deferred.push_back({addr::kFnFrameDestroy, frame, 0u});
            }
        }
        void markersDrawn()
        {
            for (uint32_t i = 0; i < addr::kMarkerCount; ++i)
            {
                const uint32_t m = markerAt(i);
                if (!g_game[m + addr::kMarkerActive])
                    continue;
                if (!ram32(g_game, m + addr::kMarkerModel)) // cannot happen: nobody but the tick writes here
                {
                    static int logged = 0;
                    if (logged++ < 20)
                        std::fprintf(stderr, "[sa-pardraw] marker 0x%08x is shown without a model\n", m);
                }
                setGame32(m + addr::kMarkerType, ram32(g_game, m + addr::kMarkerType) & 0xFFFFu);
            }
        }

        // The ring of drawn entities (what to throw out when memory is full): drawing moves the link of everything it draws to the end.
        // The tick adds and removes links, so the moves are made here, for the entities that still have the link they were drawn with.
        void moveDrawn()
        {
            for (const auto &[link, entity] : g_drawn)
            {
                const uint32_t place = ram32(g_game, addr::kDrawnPlace);
                if (link == place || !entity || ram32(g_game, link) != entity || ram32(g_game, entity + addr::kEntDrawnLink) != link)
                    continue;
                const uint32_t a = ram32(g_game, link + 4u), b = ram32(g_game, link + 8u);
                if (!place || !a || !b)
                    continue;
                setGame32(b + 4u, a);
                setGame32(a + 8u, b);
                const uint32_t after = ram32(g_game, place + 8u);
                setGame32(link + 8u, after);
                setGame32(after + 4u, link);
                setGame32(link + 4u, place);
                setGame32(place + 8u, link);
                setGame32(addr::kDrawnPlace, link);
            }
            g_drawn.clear();
        }
        // Does it lead to its end (a ring: back to the head), the same way in both directions?
        void checkLinks(uint32_t head, uint32_t end, uint32_t next, uint32_t back, const char *name)
        {
            uint32_t at = head, n = 0;
            do
            {
                const uint32_t to = ram32(g_game, at + next);
                if (to < addr::kGuestRamLow || to >= PS2_RAM_SIZE || ram32(g_game, to + back) != at || ++n > 50000u)
                {
                    static int logged = 0;
                    if (logged++ < 10)
                        std::fprintf(stderr, "[sa-pardraw] the list of %s is broken after %u links: 0x%08x to 0x%08x\n", name, n, at, to);
                    return;
                }
                at = to;
            } while (at != end);
        }

        // Frames the game draws by itself, as ever: what they draw takes part in the tick's work (or the world is not this game's alone)
        uint32_t g_aloneWhy = 0; // since the last `pardraw`: bit 0 photo, 1 frozen picture, 2 its saves, 3 script menu, 5 multiplayer, 6.. water cannons
        bool drawsAlone()
        {
            uint32_t why = (g_game[addr::kTakePhoto] ? 1u : 0u) | (g_game[addr::kSnapShot] ? 2u : 0u) | (g_game[addr::kPhotoSaves] ? 4u : 0u) |
                           (g_game[addr::kScriptMenus] || g_game[addr::kScriptMenus + 1u] ? 8u : 0u) |
                           (net::sessionOn() ? 0x20u : 0u);
            for (uint32_t i = 0; i < addr::kWaterCannonCount; ++i)
                why |= ram32(g_game, addr::kWaterCannons + i * addr::kWaterCannonSize) ? 0x40u << i : 0u;
            g_aloneWhy |= why;
            return why != 0u;
        }

        void noteGroups()
        {
            g_groupsWere.clear();
            for (const Group &g : kGroups)
                g_groupsWere.insert(g_groupsWere.end(), g_game + g.at.low, g_game + g.at.high);
        }
        void findChangedGroups()
        {
            size_t at = 0;
            g_groupDropped = 0;
            for (const Group &g : kGroups)
            {
                const size_t size = g.at.high - g.at.low;
                if (at + size <= g_groupsWere.size() && std::memcmp(g_groupsWere.data() + at, g_game + g.at.low, size) != 0)
                    g_groupDropped |= 1u << g.group;
                at += size;
            }
        }
        bool ticksGroup(uint32_t a)
        {
            return g_groupDropped && std::any_of(std::begin(kGroups), std::end(kGroups), [a](const Group &g) { return (g_groupDropped >> g.group & 1u) && a >= g.at.low && a < g.at.high; });
        }
        bool isAddress(uint32_t v) { return v >= addr::kGuestRamLow && v < PS2_RAM_SIZE && (v & 3u) == 0u; }

        // CWorld's scan code: each scan takes the next one and marks the entities it met with it. Drawing scans too (shadows) and its
        // marks are merged, so the tick goes on behind both counts; an entity marked with a code still to come would be left
        // out of a later scan (a car without ground).
        uint32_t g_scanCodeWas = 0; // at the hand-over
        uint32_t scanCode(const uint8_t *ram) { return ram32(ram, addr::worldrender::foliage::kScanCode) & 0xFFFFu; }
        void joinScanCode()
        {
            const uint32_t tick = scanCode(g_game), draw = scanCode(g_viewPlain);
            const uint16_t next = static_cast<uint16_t>(std::min(tick + (draw > g_scanCodeWas ? draw - g_scanCodeWas : 0u), 0xFFFEu));
            std::memcpy(g_game + addr::worldrender::foliage::kScanCode, &next, sizeof next);
        }

        // The entity pools. A slot whose flag byte is another than at the hand-over was given back or used anew by the tick: what
        // drawing changed in there belongs to an entity that is gone.
        struct EntityPool
        {
            uint32_t pointer, size;
        };
        constexpr EntityPool kEntityPools[] = {{addr::kPedPoolPtr, addr::net::kPedPoolStride},       {addr::kPoolVehicle, addr::kVehicleElementSize},
                                               {addr::kPoolBuilding, addr::kBuildingElementSize}, {addr::kPoolObject, addr::kObjectElementSize},
                                               {addr::kPoolDummy, addr::kBuildingElementSize}};
        void findReusedSlots()
        {
            for (const EntityPool &p : kEntityPools)
            {
                const uint32_t pool = ram32(g_game, p.pointer), first = ram32(g_game, pool), flags = ram32(g_game, pool + 4u) & PS2_RAM_MASK;
                const uint32_t slots = ram32(g_game, pool + 8u);
                if (!pool || !flags || slots > 100000u || std::memcmp(g_game + flags, g_twin + flags, slots) == 0)
                    continue;
                for (uint32_t i = 0; i < slots; ++i)
                    if (g_game[flags + i] != g_twin[flags + i])
                        g_freed.push_back({first + i * p.size, first + (i + 1u) * p.size});
            }
        }
        void noteEntityWrite(uint32_t at)
        {
            for (uint32_t k = 0; k < std::size(kEntityPools); ++k)
            {
                const uint32_t pool = ram32(g_game, kEntityPools[k].pointer), first = ram32(g_game, pool);
                if (pool && at >= first && at < first + ram32(g_game, pool + 8u) * kEntityPools[k].size)
                    ++g_entityWrites[{k, (at - first) % kEntityPools[k].size}];
            }
        }

        // The heap's free blocks hold nothing but the links of their list: no change of drawing belongs in one, it would
        // break the list for everybody. A list that is broken already is said once, with the block.
        uint32_t freeBlocksOf(uint32_t heap, const char *when)
        {
            uint32_t n = 0, before = 0;
            for (uint32_t b = ram32(g_game, heap + 0x18u); b != heap + 0x20u; b = ram32(g_game, b + 0x10u))
            {
                const uint32_t size = b >= addr::kGuestRamLow && b < PS2_RAM_SIZE - 0x20u ? ram32(g_game, b) : 0u;
                if (!size || size >= PS2_RAM_SIZE - b || (before && ram32(g_game, b + 0x14u) != before) || ++n > 20000u)
                {
                    static int logged = 0;
                    if (logged++ < 6)
                        std::fprintf(stderr, "[sa-pardraw] the heap's free list (0x%08x) is broken %s, after %u blocks: block 0x%08x size 0x%x, the one before 0x%08x (%08x %08x %08x %08x, %08x %08x %08x %08x)\n", heap,
                                     when, n, b, size, before, ram32(g_game, before), ram32(g_game, before + 4u), ram32(g_game, before + 8u), ram32(g_game, before + 12u),
                                     ram32(g_game, before + 16u), ram32(g_game, before + 20u), ram32(g_game, before + 24u), ram32(g_game, before + 28u));
                    break;
                }
                g_freed.push_back({b, b + 16u + size});
                before = b;
            }
            return n;
        }

        void checkHeap(const char *when) // only says what it finds
        {
            const size_t had = g_freed.size();
            freeBlocksOf(addr::worldrender::drawdist::kMainHeap, when);
            freeBlocksOf(addr::worldrender::drawdist::kSmallHeap, when);
            g_freed.resize(had);
        }

        // The tick gives memory back: what drawing changed in there is dropped, and drawing's own wish to free it is settled
        void noteFreed(uint32_t low, uint32_t high)
        {
            if (g_inFlight)
                g_freed.push_back({low, high});
            else // calls of an earlier frame that still wait for the next hand-over
                std::erase_if(g_deferred, [&](const Deferred &d) {
                    const uint32_t block = (d.fn == addr::kFnPoolFree ? d.a1 : d.a0) & 0x1FFFFFFFu;
                    return (d.fn == addr::kFnPoolFree || d.fn == addr::kFnOperatorDelete || d.fn == addr::kFnHeapFree) && block >= low && block < high;
                });
        }

        void applyChanges()
        {
            findReusedSlots();
            findChangedGroups();
            const size_t freedInTick = g_freed.size();
            freeBlocksOf(addr::worldrender::drawdist::kMainHeap, "after the tick");
            freeBlocksOf(addr::worldrender::drawdist::kSmallHeap, "after the tick");
            // sorted, joined where they overlap: found by a search
            std::vector<Range> given(g_freed.begin(), g_freed.begin() + static_cast<ptrdiff_t>(freedInTick));
            std::sort(g_freed.begin(), g_freed.end(), [](const Range &a, const Range &b) { return a.low < b.low; });
            size_t kept = 0;
            for (const Range &f : g_freed)
                if (kept && f.low <= g_freed[kept - 1u].high)
                    g_freed[kept - 1u].high = std::max(g_freed[kept - 1u].high, f.high);
                else
                    g_freed[kept++] = f;
            g_freed.resize(kept);
            const auto isFreed = [](uint32_t a) {
                const auto f = std::upper_bound(g_freed.begin(), g_freed.end(), a, [](uint32_t at, const Range &x) { return at < x.low; });
                return f != g_freed.begin() && a < std::prev(f)->high;
            };
            // RenderWare's dirty list is empty on both sides at the hand-over and on the view at the end of the frame: its links
            // are the tick's alone. (The tick often writes back the very value that was there, which no comparison shows.)
            std::vector<uint32_t> links = {addr::byfile::rwcheck::kDirtyFrames, addr::byfile::rwcheck::kDirtyFrames + 4u};
            for (const uint32_t frame : g_drawDirtied)
                links.insert(links.end(), {frame + 8u, frame + 12u});
            links.push_back(addr::kShadowGroupsFree);
            links.push_back(addr::worldrender::foliage::kScanCode);
            for (const uint32_t shadow : g_shadowsToFree)
                links.push_back(shadow + 4u);
            std::sort(links.begin(), links.end());
            for (Change &c : g_changes)
            {
                const bool moved = c.at >= g_moved.low && c.at < g_moved.high;
                const bool dropped = moved ? inRanges(given, c.at) : isFreed(c.at);
                if (moved)
                {
                    g_extra.push_back(c.at >> kPageShift);
                    g_extra.push_back((c.at + g_movedBy) >> kPageShift);
                    c.at += g_movedBy;
                }
                if (g_detail)
                {
                    ++g_wrote[c.at];
                    noteEntityWrite(c.at);
                }
                uint32_t cur, was = c.was;
                std::memcpy(&cur, g_game + c.at, 4);
                const auto f = std::lower_bound(g_forecast.begin(), g_forecast.end(), c.at, [](const Forecast &x, uint32_t at) { return x.at < at; });
                if (f != g_forecast.end() && f->at == c.at)
                    was = f->is;
                if (std::binary_search(links.begin(), links.end(), c.at) || dropped || ticksGroup(c.at))
                {
                    ++g_n.dropped;
                    g_extra.push_back(c.at >> kPageShift);
                    continue;
                }
                const uint32_t mask = differentBytes(was ^ c.now);
                uint32_t take = mask & ~differentBytes(cur ^ was);
                if (cur != was && (isAddress(cur) || isAddress(c.was) || isAddress(c.now) || isFloat(cur) || isFloat(c.was) || isFloat(c.now)))
                    take = 0u;
                if (take != mask && ((cur ^ c.now) & mask) != 0u)
                {
                    ++g_n.conflicts;
                    if (g_detail)
                        ++g_where[c.at];
                }
                if (g_detail && take && cur != was)
                    g_mixed.insert_or_assign(c.at, std::array<uint32_t, 3>{was, cur, c.now});
                const uint32_t merged = (cur & ~take) | (c.now & take);
                if (merged != cur)
                    std::memcpy(g_game + c.at, &merged, 4);
                if (merged != c.now) // the view holds the other value: its page comes from the game's RAM
                    g_extra.push_back(c.at >> kPageShift);
            }
            joinShadowGroups();
            joinScanCode();
            std::erase_if(g_deferred, [&given](const Deferred &d) { // both gave it back
                const uint32_t block = (d.fn == addr::kFnPoolFree ? d.a1 : d.a0) & 0x1FFFFFFFu;
                return (d.fn == addr::kFnPoolFree || d.fn == addr::kFnOperatorDelete || d.fn == addr::kFnHeapFree) && inRanges(given, block);
            });
            g_n.changed += g_changes.size();
            g_freed.clear();
            std::sort(g_extra.begin(), g_extra.end());
            g_extra.erase(std::unique(g_extra.begin(), g_extra.end()), g_extra.end());
        }

        // The deferred calls run to their end without a checkpoint (CheckpointDefer), so the DMA interrupts they wait for are taken
        // here, nested, as on the drawing thread
        bool ownDmaDone(uint32_t cause)
        {
            if (g_deferredRuns)
                g_ownCauses.push_back(cause);
            return g_deferredRuns;
        }
        void ownInterrupts(uint8_t *rdram, PS2Runtime *runtime)
        {
            auto run = [&](const std::vector<EeIrqHandler> &handlers, uint32_t cause) {
                for (const EeIrqHandler &h : handlers)
                {
                    R5900Context ctx{};
                    SET_GPR_U32(&ctx, 4, cause);
                    SET_GPR_U32(&ctx, 5, h.argument);
                    SET_GPR_U32(&ctx, 28, h.gp);
                    SET_GPR_U32(&ctx, 29, g_handlerStack);
                    for (ctx.pc = h.handler; ctx.pc != 0u && runtime->hasFunction(ctx.pc);)
                        runtime->lookupFunction(ctx.pc)(rdram, &ctx, runtime);
                }
            };
            for (int n = 0; n < 64 && (!g_ownCauses.empty() || ps2chain::asyncWalkPending() || rdram[addr::kFlipPending]); ++n)
            {
                if (ps2chain::asyncWalkPending()) // sent and not waited for: its end would come when nobody knows whose it is
                {
                    ps2chain::finishAsyncWalk();
                    runtime->drainCompletedDmacHandlers(rdram);
                    continue;
                }
                if (g_ownCauses.empty())
                {
                    run(g_flipHandlers, 2u);
                    continue;
                }
                const uint32_t cause = g_ownCauses.front();
                g_ownCauses.erase(g_ownCauses.begin());
                run(ps2IrqHandlers(runtime->eeScheduler(), true, cause), cause);
            }
        }

        void callLater(Place &p, uint8_t *rdram, uint32_t sp, PS2Runtime *runtime)
        {
            const uint32_t was = getRegU32(&p.ctx, 29) & PS2_RAM_MASK, at = sp - 0x100u - static_cast<uint32_t>(p.stack.size()), now = at & PS2_RAM_MASK;
            std::memcpy(rdram + now, p.stack.data(), p.size);
            for (int r = 4; r < 12; ++r) // an argument that points into that stack
                if (const uint32_t a = getRegU32(&p.ctx, r) & PS2_RAM_MASK; a >= was && a < was + p.size)
                    SET_GPR_U32(&p.ctx, r, at + (a - was));
            SET_GPR_U32(&p.ctx, 29, at);
            core::hook::callGuest(runtime->lookupFunction(p.fn), p.fn, addr::kRaLoopClear1, rdram, &p.ctx, runtime);
            core::hook::finishGuestCall(addr::kRaLoopClear1, rdram, &p.ctx, runtime);
        }

        // A frame that was thrown away had sent its textures: the cache starts empty, every texture is sent again when it is drawn next
        // (without this the wrong pictures and palettes stayed for good)
        void emptyTextureCache(uint8_t *rdram, const R5900Context &at, PS2Runtime *runtime)
        {
            if (!std::exchange(g_uploadsLost, false))
                return;
            core::hook::CheckpointDefer defer(&runtime->eeScheduler());
            const uint32_t entries = ram32(g_game, addr::kTexCache + addr::kTexCacheEntries), ext = ram32(g_game, addr::kTexCacheExt);
            const uint32_t ring = ram32(g_game, addr::kTexCache + addr::kTexCacheRing);
            if (entries + ring * addr::kTexCacheEntrySize > addr::kPacketMemory && entries < addr::kPacketMemoryEnd)
                std::fprintf(stderr, "[sa-pardraw] the texture cache's table (0x%08x, %u entries) lies in the packet memory\n", entries, ring);
            for (uint32_t i = 0; entries && i < ring && i < 0x10000u; ++i)
            {
                const uint32_t entry = entries + i * addr::kTexCacheEntrySize, raster = ram32(g_game, entry & PS2_RAM_MASK);
                if (!isAddress(raster) || ram32(g_game, (raster + ext + addr::kTexCacheBack) & PS2_RAM_MASK) != entry)
                    continue;
                R5900Context ctx = at;
                SET_GPR_U32(&ctx, 29, getRegU32(&at, 29) - 0x100u);
                SET_GPR_U32(&ctx, 4, raster);
                core::hook::callGuest(runtime->lookupFunction(addr::kFnTexCacheRelease), addr::kFnTexCacheRelease, addr::kRaLoopClear1, rdram, &ctx, runtime);
                core::hook::finishGuestCall(addr::kRaLoopClear1, rdram, &ctx, runtime);
            }
        }

        void runDeferred(uint8_t *rdram, const R5900Context &at, PS2Runtime *runtime)
        {
            const Timed timed{kCalls};
            core::hook::CheckpointDefer defer(&runtime->eeScheduler());
            g_deferredRuns = true;
            const std::vector<Deferred> calls = std::move(g_deferred);
            g_deferred.clear();
            for (const Deferred &d : calls)
            {
                R5900Context ctx = at;
                SET_GPR_U32(&ctx, 29, getRegU32(&at, 29) - 0x100u);
                SET_GPR_U32(&ctx, 4, d.a0);
                SET_GPR_U32(&ctx, 5, d.a1);
                core::hook::callGuest(runtime->lookupFunction(d.fn), d.fn, addr::kRaLoopClear1, rdram, &ctx, runtime);
                core::hook::finishGuestCall(addr::kRaLoopClear1, rdram, &ctx, runtime);
            }
            for (Place &p : std::exchange(g_calls, {}))
                callLater(p, rdram, getRegU32(&at, 29), runtime);
            ownInterrupts(rdram, runtime);
            g_deferredRuns = false;
            for (const uint32_t entry : g_arenaBack)
                toArena(entry);
            g_arenaBack.clear();
            g_n.deferred += calls.size();
        }

        // The markers checkpoints asked for while they were drawn. Behind the copy: they are the next tick's, as they would be now
        void placeMarkers(uint8_t *rdram, uint32_t sp, PS2Runtime *runtime)
        {
            core::hook::CheckpointDefer defer(&runtime->eeScheduler());
            for (Place &p : g_places)
            {
                const uint32_t pos = getRegU32(&p.ctx, 6) & PS2_RAM_MASK;
                if (g_markerHandover)
                {
                    if (!checkpointMarker(rdram, pos, getRegU32(&p.ctx, 4)))
                        continue; // gone or reused meanwhile
                }
                else
                {
                    const uint32_t point = pos - addr::kCheckpointPos;
                    if (point < addr::kCheckpoints || point >= addr::kCheckpoints + addr::kCheckpointCount * addr::kCheckpointSize || !rdram[point + addr::kCheckpointUsed])
                        continue; // original handover
                }
                callLater(p, rdram, sp, runtime);
                ++g_n.places;
            }
            g_places.clear();
        }

        // Called on the game thread only, after takeBack has joined the drawing thread. The trace reads the
        // checkpoint arguments left by drawing and the current tick-owned marker table without changing either.
        bool traceMarkerHandover()
        {
            unsigned left = g_markerTrace.load(std::memory_order_relaxed);
            while (left && !g_markerTrace.compare_exchange_weak(left, left - 1u, std::memory_order_relaxed))
            {
            }
            return left != 0u;
        }
        void traceMarkerState(const char *phase, const char *mode, bool requests)
        {
            std::string line = sa_str::fmt("[sa-markers] ns=%llu frame=%u mode=%s phase=%s pending=%zu",
                                           static_cast<unsigned long long>(sa_clock::nowNs()), ram32(g_game, addr::kFrameCounter), mode, phase, g_places.size());
            if (requests)
            {
                for (size_t i = 0; i < std::min<size_t>(g_places.size(), 32u); ++i)
                {
                    const Place &p = g_places[i];
                    const uint32_t pos = getRegU32(&p.ctx, 6) & PS2_RAM_MASK;
                    const uint32_t first = addr::kCheckpoints + addr::kCheckpointPos;
                    const bool valid = pos >= first && (pos - first) % addr::kCheckpointSize == 0u && (pos - first) / addr::kCheckpointSize < addr::kCheckpointCount;
                    const uint32_t slot = valid ? pos - addr::kCheckpointPos : 0u;
                    // CCheckpoint::Render passes the slot's word at +4 as the marker ID.
                    line += sa_str::fmt(" req[%zu]={pos=%08x,id=%08x,type=%u,slot=%d,used=%u,slot_id=%08x}", i, pos, getRegU32(&p.ctx, 4), getRegU32(&p.ctx, 5),
                                        valid ? static_cast<int>((pos - first) / addr::kCheckpointSize) : -1,
                                        valid ? static_cast<unsigned>(g_game[slot + addr::kCheckpointUsed]) : 0u, valid ? ram32(g_game, slot + addr::kCheckpointId) : 0u);
                }
            }
            for (uint32_t i = 0; i < addr::kMarkerCount; ++i)
            {
                const uint32_t m = markerAt(i), model = ram32(g_game, m + addr::kMarkerModel);
                const unsigned used = g_game[m + addr::kMarkerUsed], active = g_game[m + addr::kMarkerActive];
                if (model || used || active)
                    line += sa_str::fmt(" marker[%u]={model=%08x,type=%u,used=%u,active=%u,owner=%08x}", i, model, ram32(g_game, m + addr::kMarkerType) & 0xffffu,
                                        used, active, ram32(g_game, m + addr::kMarkerOwner));
            }
            std::fprintf(stderr, "%s\n", line.c_str());
        }

        void packetsToGame()
        {
            const Timed timed{kPackets};
            if (g_mode == Mode::Parallel && g_packetsWithView && !g_gameDrew)
                std::memcpy(g_game + addr::kPacketMemory, g_viewPlain + addr::kPacketMemory, addr::kPacketMemoryEnd - addr::kPacketMemory);
            g_gameDrew = true;
        }

        // Nothing of the game thread's own waits to be sent or for an interrupt
        bool packetsSent()
        {
            return ram32(g_game, addr::kPacketQueueNext) == ram32(g_game, addr::kPacketQueueEnd) && !g_game[addr::kPacketQueueWaits] && !g_game[addr::kFlipPending];
        }

        // The game thread gets everything drawing did. In the middle of a tick (`handOver` false) the calls drawing left for it
        // wait for the hand-over: they remove models, which the tick may be doing just now.
        uint64_t g_waited = 0; // ns, the last time
        void takeBack(uint8_t *rdram, const R5900Context &at, PS2Runtime *runtime, bool handOver, bool packetsNow = true)
        {
            if (g_inFlight)
            {
                const uint64_t t0 = static_cast<uint64_t>(sa_clock::nowNs());
                joinDraw();
                const uint64_t t1 = static_cast<uint64_t>(sa_clock::nowNs());
                applyChanges();
                if (g_mode == Mode::Parallel)
                    gtasa::lodlights::takeLightsBack();
                if (g_detail && !handOver)
                    checkHeap("after a merge inside the tick");
                const uint64_t t2 = static_cast<uint64_t>(sa_clock::nowNs());
                g_n.joinNs += t1 - t0;
                g_n.applyNs += t2 - t1;
                g_row[handOver ? kJoin : kWait] += static_cast<float>(t1 - t0) / 1000.0f;
                g_row[kApply] += static_cast<float>(t2 - t1) / 1000.0f;
                g_row[kDraw] += static_cast<float>(g_drawnIn.load(std::memory_order_relaxed)) / 1000.0f;
                g_row[kChanged] += static_cast<float>(g_changes.size());
                g_waited = t1 - t0;
                g_inFlight = g_out = false;
            }
            // the rest of the tick runs with the game's own interrupts, which send what is queued. With nothing queued the packets (1.5 MB)
            // stay where they are, unless the game thread sends something itself (ownDrawing)
            if (!handOver && (packetsNow || !packetsSent()))
                packetsToGame();
        }

        std::vector<uint32_t> g_twinToView; // pages the view still has to take from the twin: the drawing thread's first step
        void twinToView()
        {
            for (const uint32_t page : g_twinToView)
                std::memcpy(g_viewPlain + (static_cast<size_t>(page) << kPageShift), g_twin + (static_cast<size_t>(page) << kPageShift), kPage);
            g_twinToView.clear();
        }

        std::vector<uint8_t> g_gameNew; // per page of g_gamePages: it was another than the twin's
        std::atomic<uint32_t> g_stalePackets{0}; // ever
        void bringUpToDate()
        {
            const uint64_t t0 = static_cast<uint64_t>(sa_clock::nowNs());
            g_gameTrack.collect(g_gamePages);
            const uint64_t t1 = static_cast<uint64_t>(sa_clock::nowNs());
            if (g_mode == Mode::Parallel && g_packetsWithView && !g_gameDrew)
                std::erase_if(g_gamePages, [](uint32_t page) {
                    const bool stray = isPacketMemory(page << kPageShift);
                    g_n.stray += stray;
                    return stray;
                });
            g_gameDrew = false;
            g_packetsWithView = true;
            g_gamePages.insert(g_gamePages.end(), g_extra.begin(), g_extra.end());
            std::sort(g_gamePages.begin(), g_gamePages.end());
            g_gamePages.erase(std::unique(g_gamePages.begin(), g_gamePages.end()), g_gamePages.end());
            g_gameNew.assign(g_gamePages.size(), 0u);
            together((static_cast<uint32_t>(g_gamePages.size()) + kPiece - 1u) / kPiece, [](uint32_t piece) {
                for (size_t i = piece * kPiece; i < std::min<size_t>(g_gamePages.size(), (piece + 1u) * kPiece); ++i)
                {
                    const size_t at = static_cast<size_t>(g_gamePages[i]) << kPageShift;
                    if (std::memcmp(g_twin + at, g_game + at, kPage) == 0) // (at the start both are empty)
                    {
                        // the twin of a packet page is as old as the last switch (findChanges): the view itself is asked
                        if (g_mode != Mode::Parallel || !isPacketMemory(static_cast<uint32_t>(at)) || std::memcmp(g_viewPlain + at, g_game + at, kPage) == 0)
                            continue;
                        g_stalePackets.fetch_add(1, std::memory_order_relaxed);
                    }
                    std::memcpy(g_twin + at, g_game + at, kPage);
                    g_gameTrack.changed(g_gamePages[i]);
                    g_gameNew[i] = 1u;
                }
            });
            for (size_t i = 0; i < g_gamePages.size(); ++i)
                if (g_gameNew[i])
                    g_twinToView.push_back(g_gamePages[i]);
            g_extra.clear();
            g_n.gamePages += g_gamePages.size();
            g_n.viewPages += g_viewPages.size();
            g_row[kCollect] += static_cast<float>(t1 - t0) / 1000.0f;
            g_row[kCopy] += static_cast<float>(static_cast<uint64_t>(sa_clock::nowNs()) - t1) / 1000.0f;
            g_row[kPages] += static_cast<float>(g_gamePages.size() + g_viewPages.size());
            g_n.collectNs += t1 - t0;
            g_n.copyNs += static_cast<uint64_t>(sa_clock::nowNs()) - t1;
        }

        // The four sorted lists of see-through things (CVisibilityPlugins): the list heads and the block of entries of each
        void findTickOwned()
        {
            g_tickOwned.clear();
            uint32_t low = ~0u, high = 0u;
            for (const uint32_t list : {addr::kAlphaLists, addr::kAlphaLists + 0x60u, addr::kAlphaLists + 0xC0u, addr::kAlphaLists + 0x120u})
            {
                low = std::min(low, list);
                high = std::max(high, list + 0x54u);
                const uint32_t entries = sa_guest::rd32(list + 0x50u);
                uint32_t count = 0;
                for (const uint32_t head : {list, list + 0x28u}) // in use, free: from the head's `next` to its tail
                    for (uint32_t e = sa_guest::rd32(head + 0x10u); e && e != head + 0x14u && count < 100000u; e = sa_guest::rd32(e + 0x10u))
                        ++count;
                if (entries)
                    g_tickOwned.push_back({entries, entries + count * 0x14u});
            }
            g_tickOwned.insert(g_tickOwned.end(), std::begin(kTicksOwn), std::end(kTicksOwn));
            g_tickOwned.push_back({low, high});
        }

        bool startExperiment(uint8_t *rdram, const R5900Context &at, PS2Runtime *runtime)
        {
            const bool watched = g_viewTrack.start(g_view, PS2_RAM_SIZE) && g_gameTrack.start(g_game, PS2_RAM_SIZE);
            if (!watched || !ps2_render_worker::enabled())
            {
                std::fprintf(stderr, "[sa-pardraw] off: needs the render worker\n");
                g_mode = Mode::Off;
                return false;
            }
            g_handlerStack = g_main->reserveAsyncCallbackStack(0x4000u);
            g_exec.mainDmacDone = ownDmaDone;
            g_thread = ps2x::Thread(ps2x::kGuestThreadStack, true, drawThread);
            std::thread(watchTick).detach();
            g_started = true;
            core::hook::CheckpointDefer defer(&runtime->eeScheduler());
            R5900Context ctx = at;
            SET_GPR_U32(&ctx, 29, getRegU32(&at, 29) - 0x100u);
            SET_GPR_U32(&ctx, 4, kArenaBytes);
            if (core::hook::callGuest(runtime->lookupFunction(addr::kFnHeapMalloc), addr::kFnHeapMalloc, addr::kRaLoopClear1, rdram, &ctx, runtime))
                g_arena = g_arenaNext = getRegU32(&ctx, 2);
            findTickOwned();
            for (const Range &r : g_tickOwned)
                std::fprintf(stderr, "[sa-pardraw] the tick's own: 0x%08x to 0x%08x\n", r.low, r.high);
            std::fprintf(stderr, "[sa-pardraw] the drawing thread's memory: 0x%08x\n", g_arena);
            return true;
        }

        // verify: the game thread waited, so whatever changed in the game's RAM was written by the drawing thread past its view
        uint8_t g_mainScratchpad[PS2_SCRATCHPAD_SIZE];
        void findLeaks()
        {
            std::vector<uint32_t> pages;
            g_gameTrack.collect(pages);
            static int logged = 0;
            if (std::memcmp(g_mainScratchpad, g_ps2ScratchpadHost, sizeof g_mainScratchpad) != 0 && ++g_n.leaks && logged < 40)
            {
                ++logged;
                std::fprintf(stderr, "[sa-pardraw] the drawing thread wrote the game's scratchpad\n");
            }
            for (const uint32_t page : pages)
            {
                const uint32_t base = page << kPageShift;
                if (std::memcmp(g_game + base, g_twin + base, kPage) == 0)
                    continue;
                for (uint32_t a = base; a < base + kPage; a += 4u)
                {
                    uint32_t is, was;
                    std::memcpy(&is, g_game + a, 4);
                    std::memcpy(&was, g_twin + a, 4);
                    const auto c = std::lower_bound(g_changes.begin(), g_changes.end(), a, [](const Change &x, uint32_t at) { return x.at < at; });
                    if (c != g_changes.end() && c->at == a)
                        was = c->was;
                    if (is != was && !(a >= g_deadStackLow && a < g_deadStackHigh) && ++g_n.leaks && logged < 40)
                    {
                        ++logged;
                        std::fprintf(stderr, "[sa-pardraw] the drawing thread wrote the game's RAM: 0x%08x 0x%08x to 0x%08x\n", a, was, is);
                    }
                }
            }
        }

        // RenderWare's dirty frames are brought up to date, so that both sides start with an empty list
        void emptyDirtyList(uint8_t *rdram, const R5900Context &at, PS2Runtime *runtime)
        {
            const uint64_t t0 = static_cast<uint64_t>(sa_clock::nowNs());
            core::hook::CheckpointDefer defer(&runtime->eeScheduler());
            R5900Context sync = at;
            core::hook::callGuest(runtime->lookupFunction(addr::byfile::rwcheck::kFnFrameSyncDirty), addr::byfile::rwcheck::kFnFrameSyncDirty, addr::kRaLoopClear1, rdram, &sync, runtime);
            core::hook::finishGuestCall(addr::kRaLoopClear1, rdram, &sync, runtime); // it calls itself: see finishGuestCall
            g_n.rwSyncNs += static_cast<uint64_t>(sa_clock::nowNs()) - t0;
            g_row[kSync] += static_cast<float>(static_cast<uint64_t>(sa_clock::nowNs()) - t0) / 1000.0f;
        }

        // The setting, not SA_PARDRAW=1: whether working ahead is worth it just now. Game thread, once a frame.
        // `need` is what a frame costs when the game draws it by itself: measured while it does, tick and drawing added up while frames are out.
        // A cap that leaves room for that: nothing is drawn ahead. No room: a trial, kBlocks short stretches in turns, one way and the other (a
        // street that gets busier or a load in the background is in both). Less than kGain better: not now, and again after 20 s, 40 s, then every minute.
        struct Ahead
        {
            enum State
            {
                Resting, // the game draws by itself
                Trial,
                Working
            };
            std::atomic<int> state{Resting};
            std::atomic<uint32_t> trialN{0};  // frames of this trial
            std::atomic<int> tries{0}, trials{0}; // in vain in a row, all
            std::atomic<float> serialMs{0.0f}, aheadMs{0.0f}; // of the last trial

            static constexpr uint32_t kBlock = 16, kSettle = 5, kBlocks = 12, kWarm = 2, kMost = kBlock * kBlocks; // the first kSettle of a block and kWarm blocks do not count
            static constexpr int kLate = 4, kRest = 240, kLongest = 3, kTold = 5;
            static constexpr double kFull = 0.92, kRoom = 0.75, kGain = 0.98;
            static constexpr uint64_t kAgainNs = 20'000'000'000ull, kCheckNs = 180'000'000'000ull; // a first try in vain; a success looked at again

            struct Times
            {
                std::array<float, kMost> ms{};
                uint32_t n = 0;
                float middle() // without the longest tenth
                {
                    std::sort(ms.begin(), ms.begin() + n);
                    const uint32_t most = std::max(n - n / 10u, 1u);
                    float sum = 0.0f;
                    for (uint32_t i = 0; i < most; ++i)
                        sum += ms[i];
                    return sum / static_cast<float>(most);
                }
            } serial, ahead;
            uint32_t late = 0;       // a bit a frame, the last 32
            int roomy = 0, over = 0; // frames in a row (but for two) that would have fitted
            uint64_t last = 0, tryAt = 0, checkAt = 0;

            void rest(uint64_t at)
            {
                state = Resting;
                late = 0;
                tryAt = at;
            }
            void judge(uint64_t now)
            {
                if (serial.n < kMost / 8u || ahead.n < kMost / 8u) // other reasons kept the game drawing, or a load came in between
                    return rest(now + kAgainNs / 4u);
                serialMs = serial.middle();
                aheadMs = ahead.middle();
                if (aheadMs < kGain * serialMs)
                {
                    state = Working;
                    tries = 0;
                    roomy = over = 0;
                    checkAt = now + kCheckNs;
                    return;
                }
                const int n = ++tries;
                rest(now + kAgainNs * static_cast<uint64_t>(std::min(n, kLongest)));
                if (n == kTold)
                    std::fprintf(stderr, "[sa-pardraw] no gain just now (%.2f ms a frame by itself, %.2f ms ahead, %d trials in a row): the game draws by itself, tried again every minute\n", serialMs.load(), aheadMs.load(), n);
            }
            // the time since the last call belongs to a frame that was drawn ahead (`out`) or not; spent: what handing it over took
            void frame(uint64_t now, bool out, uint64_t spentNs, uint64_t drawNs)
            {
                const uint64_t took = last ? now - last : 0u;
                last = now;
                if (!took || took > 250'000'000u) // loading
                    return;
                const double period = static_cast<double>(timing::framePeriodNs());
                double need = static_cast<double>(took) - static_cast<double>(std::min<uint64_t>(took, static_cast<uint64_t>(std::max<int64_t>(timing::lastPaceWaitNs(), 0))));
                if (out)
                    need += static_cast<double>(drawNs) - std::min(need, static_cast<double>(spentNs));
                if (state == Resting && !out)
                {
                    late = late << 1 | (need > kFull * period ? 1u : 0u);
                    if (std::popcount(late) >= kLate && now >= tryAt)
                    {
                        trialN = serial.n = ahead.n = 0;
                        ++trials;
                        state = Trial;
                    }
                }
                else if (state == Trial)
                {
                    const uint32_t n = trialN;
                    if (n >= kWarm * kBlock && n % kBlock >= kSettle)
                    {
                        Times &t = out ? ahead : serial;
                        t.ms[t.n++] = static_cast<float>(took) / 1e6f;
                    }
                    trialN = n + 1u;
                    if (n + 1u >= kMost)
                        judge(now);
                }
                else if (state == Working && out)
                {
                    over += need > kRoom * period;
                    if (over > 2)
                        roomy = over = 0;
                    if (++roomy >= kRest || now >= checkAt)
                        rest(now);
                }
            }
            bool wanted() const { return state == Working || (state == Trial && (trialN / kBlock) % 2u == 1u); }
        } g_ahead;
        bool g_auto = false; // the setting decides, see Ahead

        bool ownTurn() // the game draws this frame by itself, after something took too long
        {
            const int left = g_serialLeft.load(std::memory_order_relaxed);
            if (left > 0 && left != INT_MAX)
                g_serialLeft.store(left - 1, std::memory_order_relaxed);
            return left > 0;
        }

        // Only in the running world: the front menu, films and cutscenes (code and objects that come and go) are drawn as ever
        bool inWorld(const uint8_t *rdram)
        {
            static int frames = 0;
            const bool in = ram32(rdram, addr::kPlayersPed) && !rdram[addr::kMenuActive] && !ram32(rdram, addr::kCutsceneLoadStatus);
            frames = in ? std::min(frames + 1, 30) : 0;
            return frames >= 30;
        }

        // A looped clip without a length makes SetCurrentTime loop for ever (one freeze in a stress run, and not known from whom): it starts
        // at 0 instead, and says what it was. Everything behind the loop must still run: a clip gets its length there, when it is unpacked for
        // its first use (CAnimManager::UncompressAnimation), and its bones their key frames. Left out, the actors of a cutscene moved by what
        // the last clip had left in them.
        PS2Runtime::RecompiledFunction g_origAnimTime = nullptr;
        PS2_GUEST_CC void animTime(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t clip = GPR_U32(ctx, 4) & PS2_RAM_MASK, hierarchy = ram32(rdram, clip + addr::kAnimHierarchy);
            const uint32_t bits = ram32(rdram, hierarchy + addr::kAnimLength);
            float length;
            std::memcpy(&length, &bits, 4);
            const bool looped = ram32(rdram, clip + addr::kAnimFlags) & addr::kAnimLooped;
            if (!looped || ctx->f[12] < length || (length > 0.0f && std::fabs(ctx->f[12]) < length * 1.0e6f))
                return g_origAnimTime(rdram, ctx, runtime);
            static int logged = 0;
            if (logged++ < 40)
            {
                std::fprintf(stderr, "[sa-pardraw] a looped clip without a length: 0x%08x, hierarchy 0x%08x, length 0x%08x, time %g, from 0x%08x, drawing %s; hierarchy",
                             clip, hierarchy, bits, ctx->f[12], GPR_U32(ctx, 31), g_inFlight ? "out" : "not out");
                for (uint32_t o = 0; o < 0x20u; o += 4u)
                    std::fprintf(stderr, " %08x", ram32(rdram, hierarchy + o));
                std::fprintf(stderr, "\n");
            }
            ctx->f[12] = -1.0e-30f; // under every length, so it does not go round
            g_origAnimTime(rdram, ctx, runtime);
        }

        bool g_mustAlone = false; // the last frame was the game's own for one of these reasons
        bool mustDrawAlone(const uint8_t *rdram) { return !inWorld(rdram) || (drawsAlone() && ++g_n.alone); }

        PS2_GUEST_CC void cameraClear(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t ra = GPR_U32(ctx, 31);
            if (ps2IsSide(runtime) || g_mode == Mode::Off)
                return g_origClear(rdram, ctx, runtime);
            const bool loop = ra == addr::kRaLoopClear1 || ra == addr::kRaLoopClear2;
            if (loop)
                g_serialMarkerCapture = false;
            g_beat.store(static_cast<uint64_t>(sa_clock::nowNs()), std::memory_order_relaxed);
            if (ra == addr::kRaLoopClear1 || ra == addr::kRaLoopClear2)
            {
                nextRow();
                if (g_auto)
                    g_ahead.frame(static_cast<uint64_t>(sa_clock::nowNs()), std::exchange(g_wasOut, false), g_handing, g_drawnIn.load(std::memory_order_relaxed));
            }
            if ((ra != addr::kRaLoopClear1 && ra != addr::kRaLoopClear2) || (g_auto && !g_ahead.wanted()) || g_pause.load(std::memory_order_relaxed) || (g_mustAlone = mustDrawAlone(rdram)) || ownTurn() || (!g_started && !startExperiment(rdram, *ctx, runtime)))
            {
                if (g_inFlight)
                    ++g_n.early;
                ++g_row[kSerial];
                takeBack(rdram, *ctx, runtime, false);
                emptyTextureCache(rdram, *ctx, runtime);
                if (g_detail)
                    checkHeap("in a serial frame");
                // at the main loop nothing is half done: the calls drawing left are made now, not after the pause
                if (ra == addr::kRaLoopClear1 || ra == addr::kRaLoopClear2)
                {
                    if (traceMarkerHandover())
                        traceMarkerState("before", "serial", true);
                    moveDrawn();
                    g_places.clear(); // the checkpoints ask again, in this frame
                }
                if ((!g_deferred.empty() || !g_calls.empty()) && (ra == addr::kRaLoopClear1 || ra == addr::kRaLoopClear2) && !ps2chain::asyncWalkPending() && packetsSent())
                    runDeferred(rdram, *ctx, runtime);
                if (loop)
                    g_serialMarkerCapture = g_mode == Mode::Parallel && g_markerHandover;
                return g_origClear(rdram, ctx, runtime);
            }
            if ((g_gameDrew || !g_packetsWithView) && (ps2chain::asyncWalkPending() || !packetsSent())) // it sent something by itself (a wait in the tick): the queue must not go on on both sides
            {
                ++g_n.serial;
                ++g_row[kSerial];
                takeBack(rdram, *ctx, runtime, false);
                emptyTextureCache(rdram, *ctx, runtime);
                if (loop && g_markerHandover)
                {
                    g_places.clear();
                    g_serialMarkerCapture = true;
                }
                return g_origClear(rdram, ctx, runtime);
            }
            const uint64_t now = static_cast<uint64_t>(sa_clock::nowNs());
            if (g_lastHandOver)
            {
                g_n.frameNs += now - g_lastHandOver;
                g_n.tickNs += now - g_handedOver;
            }
            g_lastHandOver = now;
            ++g_n.frames;
            takeBack(rdram, *ctx, runtime, true);
            const bool traceMarkers = g_mode == Mode::Parallel && traceMarkerHandover();
            if (traceMarkers)
                traceMarkerState("before", "parallel", true);
            emptyTextureCache(rdram, *ctx, runtime);
            moveDrawn();
            emptyDirtyList(rdram, *ctx, runtime); // first: the calls below give frames back that the tick may have put in the list
            endMarkers();
            g_deferred.push_back({addr::kFnFillBoatList, 0u, 0u}); // the boats whose wake is drawn: the tick reads the list too
            runDeferred(rdram, *ctx, runtime);
            emptyDirtyList(rdram, *ctx, runtime);
            if (g_mode == Mode::Parallel && (g_game[addr::kPacketQueueWaits] || ps2chain::asyncWalkPending())) // the queue still waits for an end: the game's interrupt, not the drawing's. Handed over now, both sides counted it and the game waited for ever
            {
                if (g_endsLost++ < 20u)
                    std::fprintf(stderr, "[sa-pardraw] something is still being sent (%u, walk %d): the game draws this frame by itself\n", g_game[addr::kPacketQueueWaits], ps2chain::asyncWalkPending() ? 1 : 0);
                packetsToGame();
                g_places.clear();
                // This frame now draws natively. Capture its checkpoint calls just as in the other serial fallback.
                g_serialMarkerCapture = g_markerHandover;
                return g_origClear(rdram, ctx, runtime);
            }
            if (g_detail)
                checkHeap("after the merge");
            if (g_detail || g_n.frames % 256u == 0u)
            {
                checkLinks(addr::kDrawnRing, addr::kDrawnRing + 12u, 8u, 4u, "drawn entities"); // the last link is a fixed one, as the first
                checkLinks(addr::byfile::rwcheck::kDirtyFrames, addr::byfile::rwcheck::kDirtyFrames, 0u, 4u, "dirty frames");
            }
            if (scanCode(g_game) > 0xC000u) // the game's own wrap-around, early: both halves go on with new marks (see joinScanCode)
            {
                R5900Context clear = *ctx;
                core::hook::CheckpointDefer defer(&runtime->eeScheduler());
                core::hook::callGuest(runtime->lookupFunction(addr::kFnClearScanCodes), addr::kFnClearScanCodes, ra, rdram, &clear, runtime);
                const uint16_t one = 1u;
                std::memcpy(g_game + addr::worldrender::foliage::kScanCode, &one, sizeof one);
            }
            const uint32_t sp = GPR_U32(ctx, 29) & 0x1FFFFFFFu;
            g_deadStackHigh = sp;
            g_deadStackLow = sp > 0x10000u ? sp - 0x10000u : 0u;
            if (g_mode == Mode::Parallel)
                cutShadowGroups();
            if (g_mode == Mode::Parallel)
                gtasa::lodlights::handLightsOver();
            bringUpToDate();
            for (uint32_t c = 0; c < 10u; ++c)
                g_dmaHandlers[c] = ps2IrqHandlers(runtime->eeScheduler(), true, c);
            g_flipHandlers = ps2IrqHandlers(runtime->eeScheduler(), false, 2u);
            std::erase_if(g_flipHandlers, [](const EeIrqHandler &h) { return h.handler != addr::kFnFlipHandler; });
            if (g_mode == Mode::SyncOnly)
            {
                twinToView();
                return g_origClear(rdram, ctx, runtime);
            }
            if (g_mode == Mode::Parallel)
            {
                forecast();
                setGame32(addr::kShadowGroupsFree, g_tickGroups);
                markersDrawn();
                noteGroups();
                placeMarkers(rdram, GPR_U32(ctx, 29), runtime);
                if (traceMarkers)
                    traceMarkerState("after", "parallel", false);
            }
            g_scanCodeWas = scanCode(g_twin);
            if (g_mode == Mode::Verify)
                std::memcpy(g_mainScratchpad, g_ps2ScratchpadHost, sizeof g_mainScratchpad);
            ps2KeepFrameStamps(g_twin[addr::kFlipsQueued] + (g_twin[addr::kFlipPending] ? 1 : 0) + 1); // the frames that wait for their flip, and this one
            startDraw(*ctx);
            if (g_mode == Mode::Verify)
            {
                joinDraw();
                findLeaks();
                g_deferred.clear(); // the game asks for the same
                return g_origClear(rdram, ctx, runtime);
            }
            g_inFlight = g_out = g_wasOut = true;
            g_handedOver = static_cast<uint64_t>(sa_clock::nowNs());
            g_handing = g_handedOver - now;
            ctx->pc = addr::kPcLoopTimer; // not where the caller expects it: it returns, and the scheduler goes on there
        }

        // verify: the game drew the frame as well; every page either of them wrote must hold the same bytes
        void compareWithSerial(uint32_t sp)
        {
            g_gameTrack.collect(g_gamePages);
            std::vector<uint32_t> pages = g_gamePages;
            pages.insert(pages.end(), g_viewPages.begin(), g_viewPages.end());
            std::sort(pages.begin(), pages.end());
            pages.erase(std::unique(pages.begin(), pages.end()), pages.end());
            uint64_t differ = 0;
            for (const uint32_t page : pages)
            {
                const uint32_t base = page << kPageShift;
                if (std::memcmp(g_game + base, g_viewPlain + base, kPage) == 0)
                    continue;
                for (uint32_t a = base; a < base + kPage; a += 4u)
                    if (std::memcmp(g_game + a, g_viewPlain + a, 4) != 0 && !(a >= sp - 0x10000u && a < sp))
                    {
                        ++differ;
                        if (g_detail)
                            ++g_where[a];
                    }
            }
            if (g_detail)
                for (const Change &c : g_changes)
                    ++g_wrote[c.at];
            g_n.differ += differ;
            g_n.worstDiffer = std::max(g_n.worstDiffer, differ);
            g_n.changed += g_changes.size();
            g_extra = std::move(pages);
        }

        PS2_GUEST_CC void loopTimer(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ps2IsSide(runtime))
            {
                g_frameDone = true;
                ctx->pc = 0u; // every caller returns
                return;
            }
            if (g_mode == Mode::Verify && g_started && GPR_U32(ctx, 31) == addr::kRaLoopTimer)
                compareWithSerial(GPR_U32(ctx, 29) & 0x1FFFFFFFu);
            g_origTimer(rdram, ctx, runtime);
        }

        // The game thread draws or sends by itself while a frame is out: it waits for it and has everything again
        template <PS2Runtime::RecompiledFunction *Orig>
        PS2_GUEST_CC void ownDrawing(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (g_inFlight && !ps2IsSide(runtime))
            {
                ++g_n.early;
                ++g_row[kEarly];
                if (g_detail)
                    ++g_where[ctx->pc];
                takeBack(rdram, *ctx, runtime, false);
            }
            else if (g_mode == Mode::Parallel && g_packetsWithView && !g_gameDrew && !g_deferredRuns && !ps2IsSide(runtime)) // behind a barrier
                packetsToGame();
            if (g_deferredRuns && !ps2IsSide(runtime)) // removing a texture sends what is queued and waits for the interrupts of that
            {
                packetsToGame();
                ownInterrupts(rdram, runtime);
            }
            (*Orig)(rdram, ctx, runtime);
            if (g_deferredRuns && !ps2IsSide(runtime))
                ownInterrupts(rdram, runtime);
        }

        // Two things the world's tick does first, when the drawing has just begun: closing gaps in the memory (it moves a texture, a model's
        // geometry or collision) and taking in what streaming has read. Both wait for the whole drawing when there is something to do, a few
        // times a second. With a frame out they are done late in the same tick instead, right before the list of what is visible is made: the
        // drawing is over by then, or nearly, and nothing of the new frame points to a block yet. In between, scripts find the models they ask for
        // as ever (a wait for a model loads by itself).
        PS2Runtime::RecompiledFunction g_origLights = nullptr;
        template <uint32_t Address, uint32_t From>
        struct Late
        {
            static inline PS2Runtime::RecompiledFunction orig = nullptr;
            static inline bool asked = false;
            static PS2_GUEST_CC void hook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
            {
                if (!g_inFlight || ps2IsSide(runtime) || GPR_U32(ctx, 31) != From)
                    return orig(rdram, ctx, runtime);
                asked = true;
                ctx->pc = From;
            }
            static bool install(PS2Runtime &runtime) { return core::hook::replace(runtime, Address, &hook, orig, "pardraw"); }
        };
        using TidyLate = Late<addr::kFnTidyMemory, addr::kRaTidyInProcess>;
        using LoadLate = Late<addr::kFnLoadRequested, addr::kRaLoadInUpdate>;
        // CStreaming::Update ends with taking every request off the list that is not marked to stay: what the map and the drawing ask for has had its
        // turn by then (LoadRequestedModels ran just before) and is asked for again as long as it is missing. When the load is late that turn is
        // still to come, so those requests are noted here and made again right before it. The purge itself stays where it is: the rest of the
        // tick looks at how many requests there are (speech, a script that waits for its models). Without the note nothing of the map loaded
        // as long as frames were out: far versions next to the player, holes in the ground.
        PS2Runtime::RecompiledFunction g_origPurge = nullptr;
        std::vector<uint32_t> g_lateRequests;
        PS2_GUEST_CC void purgeRequests(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (LoadLate::asked && !ps2IsSide(runtime))
            {
                g_lateRequests.clear();
                const uint32_t base = ram32(rdram, addr::kStreamArrayBase), end = ram32(rdram, addr::kRequestedEnd);
                uint32_t at = ram32(rdram, addr::kRequestedStart);
                for (uint32_t n = 0; n < 32768u; ++n)
                {
                    int16_t next = 0;
                    std::memcpy(&next, rdram + ((at + 2u) & PS2_RAM_MASK), 2);
                    if (next < 0 || (at = base + 12u * static_cast<uint32_t>(next)) == end)
                        break;
                    if (!(rdram[(at + 6u) & PS2_RAM_MASK] & addr::kStreamKeepFlags))
                        g_lateRequests.push_back(static_cast<uint32_t>(next));
                }
            }
            g_origPurge(rdram, ctx, runtime);
        }
        std::vector<std::pair<uint32_t, uint32_t>> g_lateCalls; // (function, argument), the last one first
        uint32_t g_lateRa = 0, g_lateA0 = 0;
        // The main loop's call behind the tick. The late ones run before it as the game's own calls (they may wait, so not nested): each returns to
        // the start of this function, which then goes on with the next
        PS2_GUEST_CC void behindTick(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ps2IsSide(runtime))
                return g_origLights(rdram, ctx, runtime);
            if (g_mode == Mode::Parallel && g_started && !g_pause.load(std::memory_order_relaxed) && !g_soon.load(std::memory_order_relaxed))
            {
                {
                    std::lock_guard<std::mutex> lock(g_mutex);
                    g_soon.store(true, std::memory_order_relaxed);
                }
                g_cv.notify_all();
            }
            if (!g_lateRa && (TidyLate::asked || LoadLate::asked))
            {
                g_lateRa = GPR_U32(ctx, 31);
                g_lateA0 = GPR_U32(ctx, 4);
                g_lateCalls.push_back({addr::kFnPopMemId, 0u});
                if (std::exchange(LoadLate::asked, false))
                {
                    g_lateCalls.push_back({addr::kFnPurgeRequests, 0u});
                    g_lateCalls.push_back({addr::kFnLoadRequested, 0u});
                    for (size_t i = g_lateRequests.size(); i--;)
                        g_lateCalls.push_back({addr::kFnStreamRequest, g_lateRequests[i]});
                    g_lateRequests.clear();
                }
                if (std::exchange(TidyLate::asked, false))
                    g_lateCalls.push_back({addr::kFnTidyMemory, 0u});
                g_lateCalls.push_back({addr::kFnPushMemId, addr::kMemIdProcess});
            }
            if (!g_lateCalls.empty())
            {
                const auto [fn, argument] = g_lateCalls.back();
                g_lateCalls.pop_back();
                SET_GPR_U32(ctx, 4, argument);
                SET_GPR_U32(ctx, 5, 0u); // RequestModel's flags
                SET_GPR_U32(ctx, 31, addr::kFnSetLights);
                ctx->pc = fn;
                return;
            }
            if (g_lateRa)
            {
                SET_GPR_U32(ctx, 31, std::exchange(g_lateRa, 0u));
                SET_GPR_U32(ctx, 4, g_lateA0);
            }
            g_origLights(rdram, ctx, runtime);
        }

        // A texture's end waits until no packet that uses it is left: it flushes until the count in the raster is 0. Once (after 140
        // teleports) the count never got there. After so many flushes nothing can be on its way: the count is wrong and is cleared.
        PS2_GUEST_CC void flushPackets(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (const uint32_t ra = GPR_U32(ctx, 31); !ps2IsSide(runtime) && (ra == addr::kRaRasterWait1 || ra == addr::kRaRasterWait2))
            {
                static uint32_t waits = 0, at = 0;
                const uint32_t count = GPR_U32(ctx, 17) & PS2_RAM_MASK;
                waits = count == at ? waits + 1u : 0u; // both flushes of a round count
                at = count;
                if (ram32(rdram, count) && waits >= 200u)
                {
                    static int logged = 0;
                    if (logged++ < 20)
                        std::fprintf(stderr, "[sa-pardraw] a texture waits for packets that do not exist (count %u at 0x%08x): cleared\n", ram32(rdram, count), count);
                    const uint32_t none = 0u;
                    std::memcpy(rdram + count, &none, 4);
                    waits = 0;
                }
            }
            ownDrawing<&g_origFlush>(rdram, ctx, runtime);
        }

        std::vector<uint32_t> g_arenaSize(kArenaBytes / 16u); // bytes asked for, per 16-byte unit a block starts at
        uint32_t &arenaSize(uint32_t block) { return g_arenaSize[(block - g_arena) / 16u]; }
        bool isDrawsOwn(uint32_t a) { return g_arena && a >= g_arena && a < g_arena + kArenaBytes; }

        // Who asked the heap for a block or gave it back: the allocators the whole game goes through (CMemoryMgr) are looked through
        uint32_t heapCaller(const uint8_t *ram, const R5900Context &ctx)
        {
            const uint32_t ra = getRegU32(&ctx, 31), sp = getRegU32(&ctx, 29);
            if (ra > addr::kFnHeapMalloc && ra < addr::kFnHeapMallocEnd)
                return ram32(ram, sp + 0x40u);
            if (ra > addr::kFnHeapFree && ra < addr::kFnHeapFreeEnd)
                return ram32(ram, sp + 0x10u);
            return ra;
        }

        // Who made the tick wait for the drawing: the function, and the calls that led to it as far as the stack shows them
        std::map<std::string, std::pair<uint32_t, uint64_t>> g_barriersBy; // times, ns lost; since the last `pardraw barriers`
        std::mutex g_barriersMutex;
        // The tick waits for the drawing
        void barrier(uint32_t function, uint32_t size, uint8_t *ram, const R5900Context &ctx, PS2Runtime *runtime)
        {
            ++g_n.barriers;
            ++g_row[kBarriers];
            takeBack(ram, ctx, runtime, false, false);
            std::string from = sa_str::fmt("%x(%x) %x", function, size, heapCaller(ram, ctx));
            const uint32_t sp = getRegU32(&ctx, 29) & PS2_RAM_MASK;
            for (uint32_t a = sp & ~7u, n = 0; a < sp + 0x600u && a + 4u < PS2_RAM_SIZE && n < 7u; a += 8u)
                if (const uint32_t v = ram32(ram, a); v >= addr::kGuestRamLow && v < addr::kPacketMemory && (v & 3u) == 0u && ((ram32(ram, v - 8u) >> 26) == 3u || (ram32(ram, v - 8u) & 0xFC00003Fu) == 9u))
                    from += sa_str::fmt(" %x", v), ++n; // behind a jal
            std::lock_guard<std::mutex> lock(g_barriersMutex);
            auto &[times, lost] = g_barriersBy[from];
            ++times;
            lost += g_waited;
        }

        // The tick destroys a raster: RenderWare's texture cache in GS memory links all rasters that have a place there, and
        // drawing moves them in that list all the time. The frame is waited for (streaming only, a few ticks).
        PS2Runtime::RecompiledFunction g_origRasterDestroy = nullptr;
        PS2_GUEST_CC void rasterDestroy(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (g_inFlight && !ps2IsSide(runtime))
            {
                barrier(addr::kFnRasterDestroy, 0u, rdram, *ctx, runtime);
            }
            g_origRasterDestroy(rdram, ctx, runtime);
        }

        uint32_t fromArena(uint32_t bytes, uint32_t caller)
        {
            if (bytes > 0x100u) // collision planes come in every size: by powers of two
                bytes = std::bit_ceil(bytes);
            if (const auto it = g_arenaFree.find(bytes); it != g_arenaFree.end() && !it->second.empty())
            {
                const uint32_t at = it->second.back();
                it->second.pop_back();
                g_arenaTaken.push_back(at);
                return at;
            }
            const uint32_t at = g_arenaNext, next = at + ((bytes + 31u) & ~15u);
            if (!g_arena || next > g_arena + kArenaBytes)
            {
                static int logged = 0;
                if (logged++ < 20)
                    std::fprintf(stderr, "[sa-pardraw] the drawing thread's memory is used up (%u bytes wanted at 0x%08x)\n", bytes, caller);
                g_discard = true;
                return 0u;
            }
            g_arenaNext = next;
            arenaSize(at) = bytes;
            g_arenaTaken.push_back(at);
            return at;
        }

        void freeInArena(uint32_t block)
        {
            std::vector<uint32_t> &free = g_arenaFree[arenaSize(block)];
            if (std::find(free.begin(), free.end(), block) == free.end()) // (both halves may have given it back)
                free.push_back(block);
        }
        // While a frame is drawn nothing is handed out again: thrown away, the game goes on with what it had, and that frame's blocks are free
        void toArena(uint32_t block)
        {
            if (t_ps2SideThread)
                g_arenaGiven.push_back(block);
            else
                freeInArena(block);
        }
        void settleArena(bool counts)
        {
            for (const uint32_t block : counts ? g_arenaGiven : g_arenaTaken)
                freeInArena(block);
            g_arenaGiven.clear();
            g_arenaTaken.clear();
        }

        // An entity without a matrix gets one out of a list that everything shares (drawing asks for the things it casts shadows
        // of). The tick takes from the same list, so drawing's are its own, for this frame: the entity has none again afterwards.
        PS2Runtime::RecompiledFunction g_origMatrix = nullptr;
        PS2_GUEST_CC void staticMatrix(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t entity = GPR_U32(ctx, 4);
            if (g_mode != Mode::Parallel || !ps2IsSide(runtime) || Ps2FastRead32(rdram, (entity + addr::net::kEntMatrix) & PS2_RAM_MASK))
                return g_origMatrix(rdram, ctx, runtime);
            const uint32_t matrix = fromArena(addr::kMatrixSize, GPR_U32(ctx, 31));
            if (!matrix)
                return g_origMatrix(rdram, ctx, runtime);
            Ps2FastWrite32(rdram, matrix + addr::kMatrixOwner, entity);
            Ps2FastWrite32(rdram, (entity + addr::net::kEntMatrix) & PS2_RAM_MASK, matrix);
            g_matrices.emplace_back(entity, matrix);
            ctx->pc = GPR_U32(ctx, 31);
        }

        // The drawn entity's link goes to the end of the ring: at the hand-over, see moveDrawn
        PS2Runtime::RecompiledFunction g_origDrawn = nullptr, g_origPlace = nullptr, g_origPlanes = nullptr, g_origAirstrips = nullptr;
        PS2_GUEST_CC void drawnTouch(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (g_mode != Mode::Parallel || !ps2IsSide(runtime))
                return g_origDrawn(rdram, ctx, runtime);
            if (const uint32_t link = GPR_U32(ctx, 4))
                g_drawn.emplace_back(link, Ps2FastRead32(rdram, link & PS2_RAM_MASK));
            ctx->pc = GPR_U32(ctx, 31);
        }
        void rememberCall(std::vector<Place> &calls, uint32_t fn, const R5900Context *ctx, const uint8_t *ram)
        {
            Place &p = calls.emplace_back();
            p.ctx = *ctx;
            p.fn = fn;
            const uint32_t sp = GPR_U32(ctx, 29) & PS2_RAM_MASK;
            p.size = std::min<uint32_t>(static_cast<uint32_t>(p.stack.size()), PS2_RAM_SIZE - sp);
            std::memcpy(p.stack.data(), ram + sp, p.size);
        }
        void keepCall(std::vector<Place> &calls, uint32_t fn, R5900Context *ctx)
        {
            rememberCall(calls, fn, ctx, g_viewPlain);
            SET_GPR_U32(ctx, 2, 0u); // nobody looks at it
            ctx->pc = GPR_U32(ctx, 31);
        }
        PS2_GUEST_CC void placeMarker(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (g_mode != Mode::Parallel)
                return g_origPlace(rdram, ctx, runtime);
            if (!ps2IsSide(runtime))
            {
                // Serial drawing calls the original now. Keep checkpoint arguments for the next parallel handover too.
                if (g_serialMarkerCapture && checkpointRenderReturn(GPR_U32(ctx, 31)) &&
                    checkpointMarker(rdram, GPR_U32(ctx, 6) & PS2_RAM_MASK, GPR_U32(ctx, 4)))
                    rememberCall(g_places, addr::kFnPlaceMarker, ctx, rdram);
                return g_origPlace(rdram, ctx, runtime);
            }
            keepCall(g_places, addr::kFnPlaceMarker, ctx);
        }
        // Sounds and messages drawing asks for (the beep of a help text, the messages of a rampage), the corona and the spot on the ground of
        // a helicopter's searchlight: no result, so the game thread makes the call at the hand-over
        template <uint32_t Address>
        struct Later
        {
            static inline PS2Runtime::RecompiledFunction orig = nullptr;
            static PS2_GUEST_CC void hook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
            {
                if (g_mode == Mode::Parallel && ps2IsSide(runtime))
                    return keepCall(g_calls, Address, ctx);
                orig(rdram, ctx, runtime);
            }
            static bool install(PS2Runtime &runtime) { return core::hook::replace(runtime, Address, &hook, orig, "pardraw"); }
        };
        // A collision model's planes, kept for the last ones used: a shadow on the ground takes ready ones as they are and makes the others
        // for itself, until the end of the frame. The list and its order are the tick's.
        PS2_GUEST_CC void planesReady(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (g_mode != Mode::Parallel || !ps2IsSide(runtime))
                return g_origPlanes(rdram, ctx, runtime);
            const uint32_t data = GPR_U32(ctx, 4) & PS2_RAM_MASK, ra = GPR_U32(ctx, 31);
            if ((Ps2FastRead32(rdram, data + addr::kColTriangles) & 0xFFFFu) && !Ps2FastRead32(rdram, data + addr::kColPlanes))
            {
                R5900Context make = *ctx;
                core::hook::callGuest(runtime->lookupFunction(addr::kFnPlanesMake), addr::kFnPlanesMake, ra, rdram, &make, runtime);
                core::hook::finishGuestCall(ra, rdram, &make, runtime);
                const uint32_t planes = Ps2FastRead32(rdram, data + addr::kColPlanes);
                if (isDrawsOwn(planes))
                    g_planes.emplace_back(data, planes);
                ++g_n.planes;
            }
            ctx->pc = ra;
        }
        // The radar shows and hides the blips of the airstrips while it is drawn: the blips are the tick's
        PS2_GUEST_CC void airstripBlips(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (g_mode != Mode::Parallel || !ps2IsSide(runtime))
                return g_origAirstrips(rdram, ctx, runtime);
            g_deferred.push_back({addr::kFnAirstripBlips, 0u, 0u});
            ctx->pc = GPR_U32(ctx, 31);
        }

        // Calls drawing makes once in a while that take from what the tick owns and give something back (an effect, a code overlay): the frame
        // is shown but not merged, and the game draws the next ones by itself, so the call is made again there.
        constexpr int kTripFrames = 2;
        template <uint32_t Address>
        struct Trip
        {
            static inline PS2Runtime::RecompiledFunction orig = nullptr;
            static PS2_GUEST_CC void hook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
            {
                if (g_mode == Mode::Parallel && ps2IsSide(runtime) && !g_discard)
                {
                    g_discard = true;
                    int left = g_serialLeft.load();
                    while (left < kTripFrames && !g_serialLeft.compare_exchange_weak(left, kTripFrames))
                        ;
                    if (++g_tripsEver <= 20u)
                        std::fprintf(stderr, "[sa-pardraw] drawing called 0x%08x from 0x%08x: its frame is not merged\n", Address, GPR_U32(ctx, 31));
                }
                orig(rdram, ctx, runtime);
            }
            static bool install(PS2Runtime &runtime) { return core::hook::replace(runtime, Address, &hook, orig, "pardraw"); }
        };

        // Large blocks come and go when models and textures are loaded, thrown out and moved together. That touches lists and
        // addresses all over the game; following each of them was not enough (garbage in the draw lists after a hundred teleports
        // with the memory full). So the drawing is waited for first and the rest of such a tick runs as without drawing ahead.
        constexpr uint32_t kStreamingBlock = 0x400u;
        // Not streaming, whatever the size: what one thing in the world has for itself, made and given back while the game runs. Like every smaller
        // block: drawing has its own copy of it, and what it changes in a block given back is dropped (noteFreed).
        // (By the caller's address: a flag around the call was lost when the game's scheduler went elsewhere in the middle of it.)
        bool ownedByOne(uint32_t caller)
        {
            return std::find(std::begin(addr::kOneOwnerBlocks), std::end(addr::kOneOwnerBlocks), caller) != std::end(addr::kOneOwnerBlocks);
        }
        void waitForStreaming(uint32_t function, uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            uint32_t size = GPR_U32(ctx, 5); // alloc(heap, size); free(heap, block); resize(heap, block, size)
            if (function != addr::worldrender::drawdist::kFnHeapAlloc)
            {
                const uint32_t block = size & 0x1FFFFFFFu;
                if (block < addr::kGuestRamLow || block >= PS2_RAM_SIZE)
                    return;
                size = Ps2FastRead32(rdram, block - 16u);
            }
            if (size < kStreamingBlock || ownedByOne(heapCaller(rdram, *ctx)))
                return;
            ++g_row[kBlocks];
            if (!g_inFlight)
                return;
            barrier(function, size, rdram, *ctx, runtime);
        }

        // The heap itself, below all of its callers. The tick: every block it frees, moves or resizes is remembered, what drawing
        // changed in there is dropped. Drawing must not get here (its callers are replaced below); if it does, its frame's
        // changes are not used.
        template <uint32_t Address>
        struct HeapCore
        {
            static inline PS2Runtime::RecompiledFunction orig = nullptr;
            static PS2_GUEST_CC void hook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
            {
                if (ps2IsSide(runtime))
                {
                    if (g_mode == Mode::Parallel && !g_discard)
                    {
                        g_discard = true;
                        static int logged = 0;
                        if (logged++ < 20)
                            std::fprintf(stderr, "[sa-pardraw] drawing used the heap (0x%08x from 0x%08x): its frame is not merged\n", Address, GPR_U32(ctx, 31));
                    }
                }
                else
                    waitForStreaming(Address, rdram, ctx, runtime);
                if (const uint32_t block = GPR_U32(ctx, 5) & 0x1FFFFFFFu; !ps2IsSide(runtime) && Address != addr::worldrender::drawdist::kFnHeapAlloc && block >= addr::kGuestRamLow && block < PS2_RAM_SIZE)
                    noteFreed(block - 16u, std::min<uint32_t>(PS2_RAM_SIZE, block + sa_guest::rd32(block - 16u))); // the size is in the block's head
                if (const uint32_t block = GPR_U32(ctx, 5) & 0x1FFFFFFFu; Address != addr::worldrender::drawdist::kFnHeapAlloc && isDrawsOwn(block))
                {
                    static int logged = 0;
                    if (logged++ < 20)
                        std::fprintf(stderr, "[sa-pardraw] the heap got a block of drawing's own: 0x%08x (0x%08x from 0x%08x)\n", block, Address, GPR_U32(ctx, 31));
                    ctx->pc = GPR_U32(ctx, 31);
                    return;
                }
                orig(rdram, ctx, runtime);
            }
            static bool install(PS2Runtime &runtime) { return core::hook::replace(runtime, Address, &hook, orig, "pardraw"); }
        };

        // The heap moves a block to close a gap (streaming does, when memory is short), without a free; the caller then corrects the
        // pointers to it. Drawing knows the old place (a texture it just gave a place in GS memory, say): it is waited for here, before
        // the pointers change, and what it changed in the block goes to the new place.
        PS2Runtime::RecompiledFunction g_origHeapMove = nullptr;
        PS2_GUEST_CC void heapMove(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t given = GPR_U32(ctx, 5), block = given & 0x1FFFFFFFu;
            if (ps2IsSide(runtime) || block < addr::kGuestRamLow || block >= PS2_RAM_SIZE)
            {
                g_discard = g_discard || (g_mode == Mode::Parallel && ps2IsSide(runtime));
                return g_origHeapMove(rdram, ctx, runtime);
            }
            const uint32_t end = std::min<uint32_t>(PS2_RAM_SIZE, block + Ps2FastRead32(rdram, block - 16u));
            {
                core::hook::CheckpointDefer defer(&runtime->eeScheduler()); // not left half way
                g_origHeapMove(rdram, ctx, runtime);
            }
            const uint32_t now = GPR_U32(ctx, 2) & 0x1FFFFFFFu;
            if (!now || now == block)
                return;
            if (g_inFlight)
            {
                g_moved = {block, end};
                g_movedBy = now - block;
                barrier(addr::kFnHeapMove, 0u, rdram, *ctx, runtime);
                g_moved = {0u, 0u};
            }
            for (Deferred &d : g_deferred) // what drawing wants freed moves along
                if (uint32_t &b = d.fn == addr::kFnPoolFree ? d.a1 : d.a0; (d.fn == addr::kFnPoolFree || d.fn == addr::kFnOperatorDelete || d.fn == addr::kFnHeapFree) &&
                                                                          (b & 0x1FFFFFFFu) >= block && (b & 0x1FFFFFFFu) < end)
                    b += now - block;
        }

        // Functions that change what the whole game shares (the heap, the streaming lists), called by the drawing thread. Memory
        // comes from a block set aside at the start (it happens once per RenderWare pool, at its first use); what returns
        // nothing is done by the game thread at the next hand-over, in the order it was asked for.
        template <uint32_t Address, bool Allocates>
        struct Shared
        {
            static inline PS2Runtime::RecompiledFunction orig = nullptr;
            static PS2_GUEST_CC void hook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
            {
                if (!ps2IsSide(runtime))
                {
                    const uint32_t block = GPR_U32(ctx, 4) & 0x1FFFFFFFu;
                    if (Address == addr::kFnPoolFree && isDrawsOwn(GPR_U32(ctx, 5)))
                        g_arenaBack.push_back(GPR_U32(ctx, 5));
                    else if (Address == addr::kFnPoolFree)
                    {
                        const uint32_t entry = GPR_U32(ctx, 5) & PS2_RAM_MASK;
                        noteFreed(entry, std::min<uint32_t>(PS2_RAM_SIZE, entry + Ps2FastRead32(rdram, block)));
                    }
                    if ((Address == addr::kFnOperatorDelete || Address == addr::kFnHeapFree) && isDrawsOwn(block)) // drawing made it, the tick ends it
                    {
                        g_arenaBack.push_back(block);
                        ctx->pc = GPR_U32(ctx, 31);
                        return;
                    }
                    return orig(rdram, ctx, runtime);
                }
                const uint32_t ra = GPR_U32(ctx, 31), a0 = GPR_U32(ctx, 4);
                if (g_detail)
                    ++g_shared[{Address, ra}];
                if constexpr (Allocates)
                {
                    SET_GPR_U32(ctx, 2, fromArena(a0, ra));
                }
                else if (Address == addr::kFnPoolFree && isDrawsOwn(GPR_U32(ctx, 5)))
                    toArena(GPR_U32(ctx, 5));
                else if (isDrawsOwn(a0))
                    toArena(a0);
                else
                    g_deferred.push_back({Address, a0, GPR_U32(ctx, 5)});
                ctx->pc = ra;
            }
            static bool install(PS2Runtime &runtime) { return core::hook::replace(runtime, Address, &hook, orig, "pardraw"); }
        };

        // RenderWare empties its dirty list (a dozen functions fill it): drawing's frames in it are remembered.
        // And its pools handing out an entry: the tick uses the same pools, so drawing (a few times a session) gets its own memory
        PS2Runtime::RecompiledFunction g_origSync = nullptr, g_origPool = nullptr;
        PS2_GUEST_CC void frameSync(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ps2IsSide(runtime))
            {
                uint32_t link = Ps2FastRead32(rdram, addr::byfile::rwcheck::kDirtyFrames), n = 0;
                for (; link != addr::byfile::rwcheck::kDirtyFrames && link && n < 4096u; ++n, link = Ps2FastRead32(rdram, link & PS2_RAM_MASK))
                    g_drawDirtied.insert(link - 8u);
            }
            g_origSync(rdram, ctx, runtime);
        }
        PS2_GUEST_CC void poolAlloc(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (g_detail && ps2IsSide(runtime))
                ++g_shared[{GPR_U32(ctx, 4), GPR_U32(ctx, 31)}];
            if (g_mode == Mode::Parallel && ps2IsSide(runtime)) // the pool's own free() ignores what is not in its blocks
            {
                const uint32_t ra = GPR_U32(ctx, 31);
                SET_GPR_U32(ctx, 2, fromArena(Ps2FastRead32(rdram, GPR_U32(ctx, 4) & PS2_RAM_MASK), ra));
                ctx->pc = ra;
                return;
            }
            g_origPool(rdram, ctx, runtime);
        }

        // The tick gives back a static shadow's polygons: their free list is drawing's, so that waits for the hand-over
        PS2Runtime::RecompiledFunction g_origShadowFree = nullptr;
        core::hook::WholeSite g_shadowSite{"shadow freed"};
        PS2_GUEST_CC void shadowFree(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (!g_inFlight || ps2IsSide(runtime))
                return g_origShadowFree(rdram, ctx, runtime);
            const uint32_t shadow = GPR_U32(ctx, 4) & PS2_RAM_MASK;
            if (std::find(g_shadowsToFree.begin(), g_shadowsToFree.end(), shadow) == g_shadowsToFree.end())
            {
                g_shadowsToFree.push_back(shadow);
                setGame32(shadow + 4u, 0u);
            }
            else
                core::hook::callWhole(g_shadowSite, g_origShadowFree, rdram, ctx, runtime); // what it has now is the tick's
            ctx->pc = GPR_U32(ctx, 31);
        }

        void command(const std::string &args, ps2control::Reply reply)
        {
            if (args.rfind("markers ", 0) == 0)
            {
                unsigned count = 0u;
                const char *first = args.data() + 8u, *last = args.data() + args.size();
                const auto parsed = std::from_chars(first, last, count);
                if (parsed.ec != std::errc{} || parsed.ptr != last)
                    return reply("error use pardraw markers N (0-120)");
                count = std::min(count, 120u);
                g_markerTrace.store(count, std::memory_order_relaxed);
                return reply(sa_str::fmt("ok marker_handovers=%u", count));
            }
            if (args.rfind("file ", 0) == 0)
            {
                std::FILE *f = std::fopen(args.substr(5).c_str(), "w");
                if (!f)
                    return reply("error cannot write");
                for (const auto &[a, n] : g_where)
                    std::fprintf(f, "%08x %u\n", a, n);
                for (const auto &[a, n] : g_shared)
                    std::fprintf(f, "call %08x from %08x %u\n", a.first, a.second, n);
                for (const auto &[a, n] : g_wrote)
                    std::fprintf(f, "w %08x %u\n", a, n);
                for (const auto &[a, n] : g_entityWrites)
                    std::fprintf(f, "entity %u +%03x %u\n", a.first, a.second, n);
                for (const auto &[a, v] : g_mixed)
                    std::fprintf(f, "mixed %08x %08x %08x %08x\n", a, v[0], v[1], v[2]);
                std::fclose(f);
                return reply("ok");
            }
            if (args == "barriers")
            {
                std::vector<std::pair<uint64_t, std::string>> most;
                {
                    std::lock_guard<std::mutex> lock(g_barriersMutex);
                    for (const auto &[from, n] : g_barriersBy)
                        most.emplace_back(n.second, sa_str::fmt("%u x ", n.first) + from);
                    g_barriersBy.clear();
                }
                std::sort(most.rbegin(), most.rend());
                std::string text = "ok";
                for (size_t i = 0; i < std::min<size_t>(most.size(), 12u); ++i)
                    text += sa_str::fmt(" ;; %.1f ms: %s", static_cast<double>(most[i].first) / 1e6, most[i].second.c_str());
                return reply(text);
            }
            if (args == "slow") // since the last time: the middle of all frames, and the slowest 1 in 100 (means), part by part
            {
                std::vector<Row> rows;
                {
                    std::lock_guard<std::mutex> lock(g_rowsMutex);
                    rows.swap(g_rows);
                }
                if (rows.empty())
                    return reply("ok rows=0");
                std::sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) { return a[kFrame] < b[kFrame]; });
                const size_t worst = std::max<size_t>(1u, rows.size() / 100u);
                const auto means = [&rows](size_t from, size_t to) {
                    std::string text;
                    for (int k = 0; k < kParts; ++k)
                    {
                        double sum = 0.0;
                        for (size_t i = from; i < to; ++i)
                            sum += rows[i][k];
                        text += sa_str::fmt(" %s=%.*f", kPartNames[k], k >= kBarriers && k <= kSerial ? 2 : 0, sum / static_cast<double>(to - from));
                    }
                    return text;
                };
                return reply(sa_str::fmt("ok rows=%zu ;; middle:", rows.size()) + means(rows.size() / 4u, rows.size() - rows.size() / 4u) + " ;; slowest:" + means(rows.size() - worst, rows.size()));
            }
            if (args == "state") // what the send queue waits for, in both copies (read while they run)
            {
                const auto side = [](const uint8_t *ram) {
                    return sa_str::fmt("half=%u next=%08x end=%08x waits=%u flip=%u", ram[addr::kPacketHalf], ram32(ram, addr::kPacketQueueNext), ram32(ram, addr::kPacketQueueEnd),
                                       ram[addr::kPacketQueueWaits], ram[addr::kFlipPending]);
                };
                return reply("ok game: " + side(g_game) + " drawing: " + side(g_viewPlain) + sa_str::fmt(" causes=%zu own=%zu pending=%d walk=%d busy=%d out=%d", g_causes.size(), g_ownCauses.size(),
                                                                                                       g_exec.pending.load() ? 1 : 0, g_exec.walkDone.load() ? 1 : 0, g_job.load(), g_inFlight ? 1 : 0));
            }
            if (args == "drop" || args == "drop count")
            {
                g_dropNext.store(args == "drop" ? 1 : 2, std::memory_order_relaxed);
                return reply("ok");
            }
            if (args == "pause" || args == "go")
            {
                g_pause.store(args == "pause", std::memory_order_relaxed);
                return reply("ok");
            }
            const Count c = g_n;
            g_n = Count{};
            const double n = c.frames ? static_cast<double>(c.frames) : 1.0;
            auto us = [n](uint64_t ns) { return static_cast<double>(ns) / 1000.0 / n; };
            static const char *const kNames[] = {"off", "parallel", "verify", "sync"};
            reply("ok " + sa_str::fmt("mode=%s frames=%llu frame_us=%.0f tick_us=%.0f draw_us=%.0f diff_us=%.0f join_us=%.0f apply_us=%.0f rwsync_us=%.0f collect_us=%.0f "
                                      "copy_us=%.0f game_pages=%.0f view_pages=%.0f changed=%.1f conflicts=%.2f dropped=%.1f stray=%.1f leaks=%.1f early=%llu barriers=%llu serial=%llu alone=%llu alone_why=0x%x ends_lost=%u trips=%u places=%llu planes=%llu stops=%d discarded=%llu deferred=%.1f shadow_groups=%llu/%llu auto=%d state=%d trials=%d tries=%d serial_ms=%.2f ahead_ms=%.2f ever=%d stale_packets=%u differ=%.2f worst_differ=%llu page_faults=%llu/%llu open=%u/%u given_up=%u file_reads=%llu met_protected=%llu",
                                      kNames[static_cast<int>(g_mode)], static_cast<unsigned long long>(c.frames), us(c.frameNs), us(c.tickNs), us(c.drawNs), us(c.diffNs),
                                      us(c.joinNs), us(c.applyNs), us(c.rwSyncNs), us(c.collectNs), us(c.copyNs), c.gamePages / n, c.viewPages / n, c.changed / n,
                                      c.conflicts / n, c.dropped / n, c.stray / n, c.leaks / n, static_cast<unsigned long long>(c.early), static_cast<unsigned long long>(c.barriers), static_cast<unsigned long long>(c.serial), static_cast<unsigned long long>(c.alone), std::exchange(g_aloneWhy, 0u), g_endsLost, g_tripsEver, static_cast<unsigned long long>(c.places), static_cast<unsigned long long>(c.planes), g_stops, static_cast<unsigned long long>(c.discarded), c.deferred / n, static_cast<unsigned long long>(c.groupsTwice), static_cast<unsigned long long>(c.groupsLost), g_auto ? 1 : 0, g_ahead.state.load(), g_ahead.trials.load(), g_ahead.tries.load(), g_ahead.serialMs.load(), g_ahead.aheadMs.load(), g_discardsEver.load(), g_stalePackets.load(), c.differ / n, static_cast<unsigned long long>(c.worstDiffer),
                                      static_cast<unsigned long long>(g_gameTrack.faults()), static_cast<unsigned long long>(g_viewTrack.faults()),
                                      g_gameTrack.open(), g_viewTrack.open(), g_faults,
                                      static_cast<unsigned long long>(g_fileReads.all.load()), static_cast<unsigned long long>(g_fileReads.met.load())));
        }
    }

    bool handsOver() { return g_mode != Mode::Off && (!g_auto || g_ahead.wanted()) && !g_mustAlone && !g_pause.load(std::memory_order_relaxed) && g_serialLeft.load(std::memory_order_relaxed) <= 0; }

    bool flipOnSideSlow(uint8_t *rdram)
    {
        if (g_deferredRuns)
            return true; // ownInterrupts looks for it
        if (rdram[addr::kFlipPending] && !g_flip)
        {
            g_flip = true;
            g_exec.pending.store(true, std::memory_order_relaxed);
        }
        return true;
    }

    namespace
    {
        // Why this computer is left alone ("" when it is not), as the menu says it. Measured 2026-12-20
        constexpr int kFewestCores = 4;
        constexpr uint64_t kLeastMemory = 6ull << 30;
        const std::string &whyNotHere()
        {
            static const std::string why = [] {
                if (platform::usableCores() < kFewestCores)
                    return std::string(TR_NOOP("Off on this computer: it has too few processor cores."));
                if (const uint64_t ram = platform::memoryInfo().totalBytes; ram && ram < kLeastMemory)
                    return std::string(TR_NOOP("Off on this computer: it has too little memory."));
                if (platform::handheldPc())
                    return std::string(TR_NOOP("Off on handhelds."));
                return std::string();
            }();
            return why;
        }
        std::string aheadInWords() // for the menu
        {
            if (g_mode != Mode::Parallel)
                return settings::value("graphics.draw_ahead") != 0 ? whyNotHere() : std::string();
            if (g_serialLeft.load() == INT_MAX)
                return TR_NOOP("Off until the next start: it had a problem.");
            if (!g_auto)
                return {};
            if (g_ahead.state == Ahead::Working)
                return TR_NOOP("At work now.");
            return g_ahead.tries > 0 ? TR_NOOP("Resting: it makes nothing faster here right now.") : TR_NOOP("Resting: not needed right now.");
        }
    }

    void registerSettings()
    {
        if (!Ps2SideExecutor::perThreadScratchpad())
            return;
        const settings::Rows rows{"Graphics", "Performance"};
        settings::Spec s = rows.spec("graphics.draw_ahead", "Draw on a second core",
                                     "Uses a second processor core to draw a frame while the game works on the next one. Helps when the processor is too slow for your frame rate. Off in multiplayer.",
                                     settings::Type::Toggle, 1, "SA_PARDRAW");
        s.apply = settings::Apply::Restart;
        s.helpExtra = [] { return aheadInWords(); };
        settings::add(std::move(s));
    }

    std::string wanted()
    {
        const std::string want = sa_env::strOr("SA_PARDRAW", "");
        if (!want.empty() && want != "auto")
            return want;
        if (!Ps2SideExecutor::perThreadScratchpad() || (want.empty() && settings::value("graphics.draw_ahead") == 0) || !whyNotHere().empty())
            return "";
        return "auto";
    }

    void install(PS2Runtime &runtime)
    {
        const std::string want = wanted();
        g_auto = want == "auto";
        g_mode = want == "1" || g_auto ? Mode::Parallel : want == "verify" ? Mode::Verify : want == "sync" ? Mode::SyncOnly : Mode::Off;
        if (g_mode == Mode::Off)
        {
            if (Ps2SideExecutor::perThreadScratchpad() && settings::value("graphics.draw_ahead") != 0 && !whyNotHere().empty())
                std::fprintf(stderr, "[sa-pardraw] %s (%d logical processors, %.1f GB)\n", whyNotHere().c_str(), platform::usableCores(), static_cast<double>(platform::memoryInfo().totalBytes) / 1073741824.0);
            return;
        }
        if (!Ps2SideExecutor::perThreadScratchpad())
        {
            std::fprintf(stderr, "[sa-pardraw] off: this build has one scratchpad for all threads (built with SA_PARDRAW_BUILD=0)\n");
            g_mode = Mode::Off;
            return;
        }
        g_detail = sa_env::is1("SA_PARDRAW_DETAIL");
        g_markerHandover = sa_env::defaultOn("SA_PARDRAW_MARKER_HANDOVER");
        g_main = &runtime;
        g_game = runtime.memory().getRDRAM();
        g_twin = allocatePlain(PS2_RAM_SIZE);
        if (!allocateView(PS2_RAM_SIZE, g_view, g_viewPlain) || !g_twin)
        {
            std::fprintf(stderr, "[sa-pardraw] off: no memory for the copies\n");
            g_mode = Mode::Off;
            return;
        }
        g_side = std::make_unique<PS2Runtime>();
        g_exec.checkpoint = &takeInterrupts;
        g_exec.dmacDone = &dmaDone;
        g_exec.attach(*g_side, runtime, g_view);
        bool ok = core::hook::replace(runtime, addr::kFnCameraClear, &cameraClear, g_origClear, "pardraw");
        ok = core::hook::replace(runtime, addr::kFnTimerUpdate, &loopTimer, g_origTimer, "pardraw") && ok;
        ok = core::hook::replace(runtime, addr::kFnCameraBegin, &ownDrawing<&g_origBegin>, g_origBegin, "pardraw") && ok;
        ok = core::hook::replace(runtime, addr::kFnDmaQueue, &ownDrawing<&g_origQueue>, g_origQueue, "pardraw") && ok;
        ok = core::hook::replace(runtime, addr::kFnPacketFlush, &flushPackets, g_origFlush, "pardraw") && ok;
        ok = Shared<addr::kFnHeapMalloc, true>::install(runtime) && Shared<addr::worldrender::newids::kFnOperatorNew, true>::install(runtime) &&
             Shared<addr::worldrender::drawdist::kFnOperatorNewArray, true>::install(runtime) && Shared<addr::kFnOperatorDelete, false>::install(runtime) &&
             Shared<addr::kFnStreamRequest, false>::install(runtime) && Shared<addr::kFnStreamRemove, false>::install(runtime) && Shared<addr::kFnHeapFree, false>::install(runtime) && Shared<addr::kFnPoolFree, false>::install(runtime) && ok;
        ok = HeapCore<addr::worldrender::drawdist::kFnHeapAlloc>::install(runtime) && HeapCore<addr::worldrender::drawdist::kFnHeapFreeCore>::install(runtime) &&
             HeapCore<addr::kFnHeapResize>::install(runtime) && ok;
        ok = TidyLate::install(runtime) && LoadLate::install(runtime) && core::hook::replace(runtime, addr::kFnPurgeRequests, &purgeRequests, g_origPurge, "pardraw") &&
             core::hook::replace(runtime, addr::kFnSetLights, &behindTick, g_origLights, "pardraw") && ok;
        ok = core::hook::replace(runtime, addr::kFnHeapMove, &heapMove, g_origHeapMove, "pardraw") && ok;
        ok = core::hook::replace(runtime, addr::kFnStaticMatrix, &staticMatrix, g_origMatrix, "pardraw") && ok;
        ok = core::hook::replace(runtime, addr::kFnAnimSetTime, &animTime, g_origAnimTime, "pardraw") && ok;
        ok = core::hook::replace(runtime, addr::kFnRasterDestroy, &rasterDestroy, g_origRasterDestroy, "pardraw") && ok;
        ok = core::hook::replace(runtime, addr::byfile::rwcheck::kFnFrameSyncDirty, &frameSync, g_origSync, "pardraw") &&
             core::hook::replace(runtime, addr::kFnPoolAlloc, &poolAlloc, g_origPool, "pardraw") &&
             core::hook::replace(runtime, addr::kFnStaticShadowFree, &shadowFree, g_origShadowFree, "pardraw") && ok;
        ok = core::hook::replace(runtime, addr::kFnDrawnTouch, &drawnTouch, g_origDrawn, "pardraw") && core::hook::replace(runtime, addr::kFnPlaceMarker, &placeMarker, g_origPlace, "pardraw") &&
             core::hook::replace(runtime, addr::kFnPlanesReady, &planesReady, g_origPlanes, "pardraw") && core::hook::replace(runtime, addr::kFnAirstripBlips, &airstripBlips, g_origAirstrips, "pardraw") && ok;
        ok = Later<addr::kFnFrontendAudioThunk>::install(runtime) && Later<addr::kFnAddBigMessage>::install(runtime) && Later<addr::kFnAddPreviousBrief>::install(runtime) &&
             Later<addr::kFnRegisterCorona>::install(runtime) && Later<addr::kFnStoreShadow>::install(runtime) &&
             Trip<addr::kFnCreateFx1>::install(runtime) && Trip<addr::kFnCreateFx2>::install(runtime) && Trip<addr::worldrender::overrides::kLoadOverlay>::install(runtime) && ok;
        if (!ok)
            g_mode = Mode::Off;
        ps2control::addCommand("pardraw", command);
        std::fprintf(stderr, "[sa-pardraw] %s: %s\n", ok ? "on" : "off, a function was not found", want.c_str());
    }
}
