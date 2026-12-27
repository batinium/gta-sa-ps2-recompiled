#include "runtime/ps2_perf.h" // [gta-recomp]
#include "runtime/ps2_memory.h"
#include "runtime/ps2_side_executor.h" // [sa]
#include "runtime/ps2_address.h"
#include "runtime/gs/gs_frontend.h"
#include "ps2_log.h"
#include <atomic>
#include <bit> // [gta-recomp] std::rotl (chain images)
#include <chrono> // [gta-recomp] chain census
#include <cstdio>
#include <cstdlib>
#include <map>
#include <cstring>
#include <set>
#include <tuple>
#include <limits>
#include <stdexcept>
#include <algorithm>
#include <string>
#include <vector>
#include <memory>
#include "runtime/ps2_render_stall.h" // [gta-recomp] host-only stall scope
#include "runtime/ps2_render_worker.h" // [gta-recomp]
#include "runtime/ps2_render_memory.h" // [sa]
#include "runtime/ps2_chain_observer.h" // [gta-recomp]
#include "runtime/ps2_chain_mark.h" // [sa]
#include "runtime/ps2_chain_async.h" // [sa]
#include "runtime/ps2_write_watch_ranges.h" // [sa]
#include "runtime/ps2_write_watch.h"   // [gta-recomp]
#include "runtime/ps2_host_std.h"
#include "util/env.h" // [sa] sa_env (PS2X_GIF_CHAIN_ASYNC)
#include "ThreadNaming.h"     // [gta-recomp] the asynchronous VIF1 chain walk's thread
#include <condition_variable> // [gta-recomp] (the same)
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>

namespace
{
    void heldPacketsClear(); // [sa] with flushMaskedPath3Packets
    std::vector<uint8_t> *g_path3Owner = nullptr; // the buffer the submitted data is all of, when it may be kept (render worker)
    // [gta-recomp] PS2X_CHAIN_CENSUS=1: what a frame's VIF1 chain is made of (docs/RSL_SUBMISSION.md phase 0) - every
    // tag by the RAM region it sits in, its id and the region its data comes from, counted (tags, quadwords) and
    // reported per chain every 5 s. The regions are VCS's (game-internals.md 6a / 6b / 6i).
    bool chainCensus()
    {
        static const bool on = std::getenv("PS2X_CHAIN_CENSUS") != nullptr;
        return on;
    }

    const char *censusRegion(uint32_t address)
    {
        address &= 0x1FFFFFFFu;
        if (address >= 0x10000000u)
            return "spr";
        if (address < 0x480000u)
            return "text";
        if (address < 0x520F90u)
            return "data";
        if (address < 0x6EDC70u)
            return "pktbuf"; // the two halves of the per-frame packet buffer
        if (address < 0xCB7A80u)
            return "bss";
        if (address < 0x112A660u)
            return "cells"; // streamed world cells
        if (address < 0x1200000u)
            return "heap";
        if (address < 0x1800000u)
            return "models"; // the model heap
        return "high";
    }

    void censusTag(uint32_t tagAddr, uint32_t id, uint32_t dataAddr, uint32_t qwc, bool chainStart)
    {
        static const char *const kIds[] = {"refe", "cnt", "next", "ref", "refs", "call", "ret", "end"};
        struct Count
        {
            uint64_t tags = 0, qwords = 0;
        };
        static std::map<std::string, Count> counts;
        static uint64_t chains = 0;
        static auto last = ps2x::hostNow();
        if (chainStart)
        {
            ++chains;
            const auto now = ps2x::hostNow();
            if (now - last >= std::chrono::seconds(5) && chains > 1u)
            {
                last = now;
                const double n = static_cast<double>(chains - 1u);
                std::vector<std::pair<std::string, Count>> rows(counts.begin(), counts.end());
                std::sort(rows.begin(), rows.end(), [](const auto &a, const auto &b) { return a.second.qwords > b.second.qwords; });
                uint64_t tags = 0, qwords = 0;
                for (const auto &[key, c] : rows)
                {
                    tags += c.tags;
                    qwords += c.qwords;
                }
                std::fprintf(stderr, "[chain] %llu chains: %.0f tags, %.0f payload qwords per chain (tag in / id / data from)\n",
                             static_cast<unsigned long long>(chains - 1u), tags / n, qwords / n);
                for (const auto &[key, c] : rows)
                    std::fprintf(stderr, "[chain]   %-26s %8.1f tags %9.1f qwords\n", key.c_str(), c.tags / n, c.qwords / n);
                counts.clear();
                chains = 1;
            }
        }
        std::string key = std::string(censusRegion(tagAddr)) + " " + kIds[id & 7u] + " " + (qwc ? censusRegion(dataAddr) : "-");
        Count &c = counts[key];
        ++c.tags;
        c.qwords += qwc;
    }



    // [gta-recomp] VIF1 FIFO data went to the render worker since its GIF arbiter last drained (game thread)
    bool g_renderWorkerNeedsDrain = false;

    // [gta-recomp] A DMA chain walk: the channel's registers in, its copy (and the registers it leaves) out
    struct ChainWalk
    {
        uint32_t channelBase = 0, chcr = 0, tagAddr = 0, asr0 = 0, asr1 = 0;
        bool noImages = false; // PS2X_CHAIN_ASYNC=verify: every pixel REF copied (a byte compare of two walks)
        struct Image // [sa] an interned pixel REF in chainBuf: where, the VIFcode it replaced
        {
            size_t at;
            uint32_t code;
            GSImageBytes *image;
        };
        bool noteImages = false; // [sa] verify, the asynchronous walk: they are put back as bytes for the compare (expandImages)
        std::vector<Image> images;
        bool observe = false;  // [sa] the tag observers are asked (decided at the kick: ps2chain::setObserverActive)
        bool gifAsync = false; // [sa] a GIF chain kicked with gifChainAsync: its buffer in the size of the last one
        bool noteSources = false; // [sa] verify: where each payload came from (offset in chainBuf, guest address)
        std::vector<std::pair<size_t, uint32_t>> sources;
        std::vector<uint8_t> chainBuf;
        std::vector<ps2hle::ChainSegment> segments;
    };

    // [gta-recomp] The asynchronous VIF1 chain walk (PS2X_CHAIN_ASYNC). The PS2's DMA reads the frame's chain while the
    // EE goes on with the next frame; here the walk (following the tags, copying several MB a frame, interning texture
    // images) ran on the game thread at the kick. It runs on a thread of its own from the kick, while the game goes on.
    //
    // [sa] The rule that makes it safe: the DMA is done when the walk is done, and not before. Until then CHCR.STR is set,
    // D_STAT has no bit for the channel and the DMAC interrupt is not raised. The first version said "done" at the kick:
    // RenderWare's DMA queue (0x34D028, also its DMAC handler) then at once gave back the references of the textures and
    // geometry in the chain, took the flip and released the packet buffer, while the walk was still reading them (clothes.nm
    // reused the memory: corrupt VIF1 streams). On the PS2 the DMA takes many times longer than the walk does here, and the
    // game may only touch what the chain refers to after that interrupt (or after it saw STR clear), so with the true
    // completion there is no list of special cases to keep: frees, overlay loads, buffer swaps and refcounts all hang on it.
    // - The walk's thread posts an EeEventType::Dmac event; the game thread completes the channel there (registers, D_STAT,
    //   cause) and runs the DMAC handlers, as for every other DMA - but not while the guest has interrupts off.
    // - An access to the channel's registers or to D_CTRL / D_ENABLE waits for the walk and completes it first. D_STAT does not
    //   wait: the game reads and clears it for its scratchpad channels all through a frame, and as on the hardware it just has
    //   no bit for a channel that is still busy.
    // - One walk at a time; a kick while one is in flight waits for it. Only kicks of the game's DMA queue are deferred
    //   (ps2chain::addAsyncKickPc); code that starts a DMA and looks at guest memory next keeps the walk at the kick.
    // - The render worker gets a place in its queue at the kick, so the copy is processed in the order it was kicked.
    // [sa] The GIF channel's texture chain that RenderWare kicks right before a VIF1 chain goes the same way (PS2X_GIF_CHAIN_ASYNC):
    // its own walk in flight beside the VIF1 one (asyncGif()), its own end, D_STAT bit and interrupt.
    // [sa] One thing does not hang on that interrupt: a game may rewrite a texture in place while a chain that refers to it is in
    // flight (RenderWare frees and moves a raster only without references, but its raster lock does not look at them). The game
    // names those writes (ps2chain::beginTextureWrite): they wait for the walk, and a chain kicked during one is walked at the kick.
    struct AsyncChain
    {
        ChainWalk w;
        std::function<void(ChainWalk &)> walk;
        std::function<void(const ChainWalk &)> complete; // [sa] game thread: the registers it leaves, D_STAT, the cause
        uint64_t serial = 0;                             // [sa] the Dmac event's value
        ps2chain::KickRecord record;                     // [sa] ps2chain::kickRecord
        std::mutex m;
        std::condition_variable cv;
        bool done = false;
        uint64_t ns = 0; // the walk's host time (PS2X_CHAIN_ASYNC_LOG)
        size_t bytes = 0; // [sa] what the walk copied (the render worker takes the buffer before the channel completes)
        std::chrono::steady_clock::time_point kick = ps2x::hostNow();
        bool side = false;        // [sa] a side executor's (ps2_side_executor.h)
        bool early = false;       // [sa] asyncChainEarly: the channel completed at the kick
        bool verify = false;      // PS2X_CHAIN_ASYNC=verify: `ref` is the same walk made at the kick
        std::vector<uint8_t> ref;
        std::vector<std::pair<size_t, uint32_t>> refSources; // [sa] ChainWalk::sources of it
        void finish()
        {
            {
                std::lock_guard<std::mutex> lock(m);
                done = true;
            }
            cv.notify_all();
        }
        bool isDone()
        {
            std::lock_guard<std::mutex> lock(m);
            return done;
        }
        void wait()
        {
            std::unique_lock<std::mutex> lock(m);
            cv.wait(lock, [&] { return done; });
        }
    };

    // [sa] PS2X_CHAIN_ASYNC: unset / 1 = on (the rule above); 0 = every chain walked on the game thread at the kick.
    // verify = the walk made at the kick as well (and drawn), the asynchronous one compared with it byte for byte, the tag observers' marks (PC models) included.
    // The kick's walk copies every texture from RAM; the asynchronous one takes them from the image store as usual, and its
    // references are put back as bytes first (expandImages). A difference is memory somebody changed between the kick and the
    // end of the walk, or a stored image that is not what RAM holds (write watch, hash). nomodels = at the kick
    // while the tag observers are active (PC car / ped models); they read the game's state in the chain's KickRecord only. PS2X_CHAIN_ASYNC_DELAY_US=<n>: tests - each asynchronous walk starts that much later (the PS2's DMA time).
    enum class AsyncMode
    {
        Off,
        On,
        Verify,
        NoModels,
    };
    AsyncMode asyncChainMode()
    {
        static const AsyncMode mode = [] {
            const char *e = std::getenv("PS2X_CHAIN_ASYNC");
            const AsyncMode m = !e || !*e                      ? AsyncMode::On
                                : *e == '0'                    ? AsyncMode::Off
                                : std::strcmp(e, "verify") == 0 ? AsyncMode::Verify
                                : std::strcmp(e, "nomodels") == 0 ? AsyncMode::NoModels
                                                               : AsyncMode::On;
            static const char *const kNames[] = {"off", "on (PS2X_CHAIN_ASYNC=0 turns it off)", "on, verified against the walk at the kick",
                                                 "on, but at the kick while PC models are in use"};
            std::fprintf(stderr, "[chain] asynchronous VIF1 chain walk %s\n", kNames[static_cast<int>(m)]);
            return m;
        }();
        return mode;
    }
    // [sa] PS2X_CHAIN_ASYNC_EARLY=1: the first version's rule, which is wrong - the channel is done at the kick, nobody waits for
    // the walk but the next access to the channel's registers. A test of the tests: they must find differences / damage then.
    bool asyncChainEarly()
    {
        static const bool early = std::getenv("PS2X_CHAIN_ASYNC_EARLY") != nullptr;
        return early;
    }
    // [sa] PS2X_GIF_CHAIN_ASYNC: =1 (default: unset = off) = the GIF channel's chain of the game's DMA queue (PATH3 textures, kicked right before the
    // VIF1 chain) is walked beside the game as well, by the same rule; 0 = at the kick, as before. Off with PS2X_CHAIN_ASYNC=0.
    // ps2chain::setGifAsync (`gifchain on|off`) changes it while the game runs: read once a kick, when the channel's registers have
    // already waited for its last walk, so the two ways never meet.
    std::atomic<bool> &gifAsyncSwitch()
    {
        static std::atomic<bool> on{sa_env::is1("PS2X_GIF_CHAIN_ASYNC")}; // default OFF (no measurable gain, docs/PERFORMANCE.md)
        return on;
    }
    bool gifAsyncPossible() { return asyncChainMode() != AsyncMode::Off && !asyncChainEarly(); }
    bool gifChainAsync() { return gifAsyncSwitch().load(std::memory_order_relaxed) && gifAsyncPossible(); }
    std::atomic<uint64_t> g_gifKicks{0}, g_gifAsyncKicks{0}; // ps2chain::gifCounts
    // [sa] verify: the interned pixel REFs of a walk as the copied bytes they stand for, and the references given back
    void expandImages(ChainWalk &w)
    {
        if (w.images.empty())
            return;
        std::vector<uint8_t> out;
        size_t from = 0, extra = 0;
        for (const ChainWalk::Image &i : w.images)
            extra += i.image->bytes.size();
        out.reserve(w.chainBuf.size() + extra);
        for (const ChainWalk::Image &i : w.images) // at: the tag's first VIFcode, the reference's code, its pointer (8 bytes)
        {
            out.insert(out.end(), w.chainBuf.begin() + from, w.chainBuf.begin() + i.at + 4u);
            const uint8_t *code = reinterpret_cast<const uint8_t *>(&i.code);
            out.insert(out.end(), code, code + 4u);
            out.insert(out.end(), i.image->bytes.begin(), i.image->bytes.end());
            from = i.at + 16u;
            i.image->release();
        }
        out.insert(out.end(), w.chainBuf.begin() + from, w.chainBuf.end());
        w.images.clear();
        w.chainBuf = std::move(out);
    }
    std::atomic<uint64_t> g_verifyCompared{0}, g_verifyDiffered{0}; // [sa] ps2chain::asyncVerifyCounts
    std::atomic<uint64_t> g_verifyGif{0}, g_verifyGifDiffered{0};   // [sa] the GIF channel's among them
    void noteAsyncVerify(const std::vector<uint8_t> &ref, const std::vector<uint8_t> &async, bool gif,
                         const std::vector<std::pair<size_t, uint32_t>> &sources) // render worker
    {
        static uint64_t chains = 0, differ = 0, bytes = 0;
        static auto reportAt = ps2x::hostNow();
        ++chains;
        if (gif)
            g_verifyGif.fetch_add(1, std::memory_order_relaxed);
        g_verifyCompared.fetch_add(1, std::memory_order_relaxed);
        size_t diff = ref.size() != async.size() ? std::max(ref.size(), async.size()) - std::min(ref.size(), async.size()) : 0u;
        size_t first = SIZE_MAX;
        const size_t common = std::min(ref.size(), async.size());
        for (size_t i = 0; i < common; i += 16u)
            {
                const size_t n = std::min<size_t>(16u, common - i);
                if (std::memcmp(ref.data() + i, async.data() + i, n) != 0)
                {
                    diff += n;
                    if (first == SIZE_MAX)
                        first = i;
                }
            }
        if (diff)
        {
            ++differ;
            g_verifyDiffered.fetch_add(1, std::memory_order_relaxed);
            if (gif)
                g_verifyGifDiffered.fetch_add(1, std::memory_order_relaxed);
            bytes += diff;
            static int logged = 0;
            if (logged++ < 20)
            {
                std::fprintf(stderr, "[chain] verify: asynchronous walk differs%s: %zu bytes (sizes %zu / %zu), first at +0x%zx:", gif ? " (GIF)" : "", diff, ref.size(),
                             async.size(), first == SIZE_MAX ? common : first);
                const size_t at = first == SIZE_MAX ? common : first;
                const auto after = std::upper_bound(sources.begin(), sources.end(), at,
                                                    [](size_t v, const std::pair<size_t, uint32_t> &s) { return v < s.first; });
                if (after != sources.begin()) // whose memory it is: the payload's guest address
                    std::fprintf(stderr, " guest 0x%08x + 0x%zx:", std::prev(after)->second, at - std::prev(after)->first);
                for (const std::vector<uint8_t> *v : {&ref, &async})
                {
                    std::fprintf(stderr, " |");
                    for (size_t i = at >= 32u ? at - 32u : 0u; i < std::min(v->size(), at + 32u); i += 4u)
                    {
                        uint32_t word = 0;
                        std::memcpy(&word, v->data() + i, std::min<size_t>(4u, v->size() - i));
                        std::fprintf(stderr, " %08x", word);
                    }
                }
                std::fprintf(stderr, "\n");
            }
        }
        if (ps2x::hostNow() - reportAt > std::chrono::seconds(5))
        {
            reportAt = ps2x::hostNow();
            std::fprintf(stderr, "[chain] verify: %llu asynchronous walks compared, %llu differed (%llu bytes); GIF chains: %llu, %llu\n", (unsigned long long)chains,
                         (unsigned long long)differ, (unsigned long long)bytes, (unsigned long long)g_verifyGif.load(std::memory_order_relaxed),
                         (unsigned long long)g_verifyGifDiffered.load(std::memory_order_relaxed));
        }
    }

    // [sa] ps2chain::setAsyncDoneHook
    std::mutex g_doneHookMutex;
    void (*g_doneHook)(void *, uint64_t) = nullptr;
    void *g_doneHookUser = nullptr;
    void notifyDone(uint64_t serial)
    {
        std::lock_guard<std::mutex> lock(g_doneHookMutex);
        if (g_doneHook)
            g_doneHook(g_doneHookUser, serial);
    }

    class ChainWalker
    {
    public:
        void start(std::shared_ptr<AsyncChain> job)
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            if (!m_started)
            {
                m_started = true;
                std::thread([this] { run(); }).detach();
            }
            m_next.push_back(std::move(job));
            lock.unlock();
            m_cv.notify_one();
        }

    private:
        void run()
        {
            ThreadNaming::SetCurrentThreadName("ChainWalk");
            static const bool log = std::getenv("PS2X_CHAIN_ASYNC_LOG") != nullptr;
            uint64_t walks = 0, totalNs = 0;
            auto reportAt = ps2x::hostNow();
            for (;;)
            {
                std::shared_ptr<AsyncChain> job;
                {
                    std::unique_lock<std::mutex> lock(m_mutex);
                    m_cv.wait(lock, [&] { return !m_next.empty(); });
                    job = std::move(m_next.front());
                    m_next.pop_front();
                }
                static const long delayUs = std::getenv("PS2X_CHAIN_ASYNC_DELAY_US") ? std::atol(std::getenv("PS2X_CHAIN_ASYNC_DELAY_US")) : 0;
                if (delayUs > 0) // [sa] tests
                    std::this_thread::sleep_for(std::chrono::microseconds(delayUs));
                const auto start = ps2x::hostNow();
                try
                {
                    job->walk(job->w);
                }
                catch (const std::exception &e) // [sa] (on the game thread: an address error exception of the guest's store)
                {
                    static int reported = 0;
                    if (reported++ < 8)
                        std::fprintf(stderr, "[chain] asynchronous walk stopped at tag 0x%08x: %s\n", job->w.tagAddr, e.what());
                }
                job->bytes = job->w.chainBuf.size(); // [sa]
                job->ns = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(ps2x::hostNow() - start).count());
                ++walks;
                totalNs += job->ns;
                if (job->side)
                    g_ps2Side->noteWalkDone();
                else
                    notifyDone(job->serial); // [sa] before finish(): nobody waits for the walk and then finds the hook still running
                job->finish();
                if (log && ps2x::hostNow() - reportAt > std::chrono::seconds(5))
                {
                    reportAt = ps2x::hostNow();
                    std::fprintf(stderr, "[chain] asynchronous walks: %llu, %.2f ms each\n", (unsigned long long)walks,
                                 walks ? totalNs / 1e6 / double(walks) : 0.0);
                    walks = totalNs = 0;
                }
            }
        }
        std::mutex m_mutex;
        std::condition_variable m_cv;
        std::deque<std::shared_ptr<AsyncChain>> m_next; // [sa] in the order they were kicked: a GIF chain and the VIF1 chain after it
        bool m_started = false;
    };

    ChainWalker &chainWalker()
    {
        static ChainWalker *w = new ChainWalker(); // never destroyed: its detached thread outlives static destruction
        return *w;
    }

    // the walk in flight, until its channel completes: the game thread's and a side executor's (ps2_side_executor.h), each for itself
    std::shared_ptr<AsyncChain> g_asyncChains[2], g_asyncGifs[2]; // [sa] the GIF channel's
    std::shared_ptr<AsyncChain> &asyncChain() { return g_asyncChains[t_ps2SideThread ? 1 : 0]; }
    std::shared_ptr<AsyncChain> &asyncGif() { return g_asyncGifs[t_ps2SideThread ? 1 : 0]; }
    uint64_t g_asyncSerial = 0;               // [sa] game thread
    thread_local bool g_kickDeferrable = false; // [sa] ps2chain::setKickDeferrable
    std::vector<uint32_t> g_asyncKickPcs;     // [sa] filled before the game runs
    std::atomic<bool (*)()> g_walkNow{nullptr}, g_observerActive{nullptr}; // [sa] ps2_chain_async.h
    std::atomic<ps2chain::KickRecord (*)(uint32_t)> g_kickRecordSource{nullptr};
    ps2chain::KickRecord g_kickRecord;                  // [sa] game thread: of the chain being kicked
    bool g_referenceWalk = false;                       // [sa] game thread: ps2chain::referenceWalk
    thread_local const AsyncChain *t_walking = nullptr; // [sa] the walk's thread: kickRecord

    // [sa] game thread, PS2X_CHAIN_ASYNC_LOG=1: what became of the VIF1 chain kicks, every 5 s
    struct AsyncStats
    {
        uint64_t kicks = 0, async = 0, now = 0, observed = 0, other = 0, byEvent = 0, byWait = 0, waitNs = 0, openNs = 0;
        uint64_t gifKicks = 0, gifAsync = 0, gifBytes = 0; // the GIF channel's chains; the bytes of the asynchronous ones
        uint64_t gifNowBytes = 0, gifNowMax = 0, writes = 0, writeWaits = 0, writeWaitNs = 0, held = 0; // of those at the kick; beginTextureWrite
        std::map<uint32_t, uint64_t> waitedAt; // the register asked for; 0 = the game's hooks (finishAsyncWalk)
    } g_asyncStats;
    void noteAsyncStats()
    {
        static const bool log = std::getenv("PS2X_CHAIN_ASYNC_LOG") != nullptr;
        static auto reportAt = ps2x::hostNow();
        if (!log || ps2x::hostNow() - reportAt <= std::chrono::seconds(5))
            return;
        const double seconds = std::chrono::duration<double>(ps2x::hostNow() - reportAt).count(); // (since the last report)
        reportAt = ps2x::hostNow();
        const AsyncStats &a = g_asyncStats;
        std::fprintf(stderr, "[chain] VIF1 chain kicks: %llu, %llu asynchronous (completed by their event %llu, waited for %llu: %.2f ms in all; "
                             "the game ran on %.2f ms each); at the kick: %llu game waiting or sleeping, %llu models, %llu other; waited at",
                     (unsigned long long)a.kicks, (unsigned long long)a.async, (unsigned long long)a.byEvent, (unsigned long long)a.byWait,
                     a.waitNs / 1e6, a.async ? a.openNs / 1e6 / double(a.async) : 0.0, (unsigned long long)a.now, (unsigned long long)a.observed, (unsigned long long)a.other);
        for (const auto &[address, n] : a.waitedAt)
            std::fprintf(stderr, address ? " 0x%08x x%llu" : " %08x (hook) x%llu", address, (unsigned long long)n);
        std::fprintf(stderr, "; GIF chain kicks: %llu, %llu asynchronous (%.0f KB each; at the kick %.1f KB each, %.1f KB at most)", (unsigned long long)a.gifKicks, (unsigned long long)a.gifAsync,
                     a.gifAsync ? a.gifBytes / 1024.0 / double(a.gifAsync) : 0.0,
                     a.gifKicks > a.gifAsync ? a.gifNowBytes / 1024.0 / double(a.gifKicks - a.gifAsync) : 0.0, a.gifNowMax / 1024.0);
        std::fprintf(stderr, "; texture writes: %llu, %llu waited (%.2f ms in all, %.3f ms a second), %llu chains at the kick for one\n", (unsigned long long)a.writes,
                     (unsigned long long)a.writeWaits, a.writeWaitNs / 1e6, a.writeWaitNs / 1e6 / seconds, (unsigned long long)a.held);
        g_asyncStats = {};
    }

    // the walk in flight done and its channel completed (game thread); slot: asyncChain() or asyncGif()
    void finishAsyncChain(std::shared_ptr<AsyncChain> &slot, bool byEvent, uint32_t address = 0u)
    {
        if (!slot)
            return;
        const bool gif = &slot == &asyncGif(); // [sa]
        std::shared_ptr<AsyncChain> job = std::move(slot);
        slot.reset();
        const auto start = ps2x::hostNow();
        if (!gif) // (the counts are the VIF1 channel's, the waits both channels')
            g_asyncStats.openNs += static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(start - job->kick).count());
        if (!byEvent)
            ++g_asyncStats.waitedAt[address];
        {
            ps2perf::PhaseScope wait(ps2perf::Phase::Render);
            // [gta-recomp] Attribute the wait separately from the game thread's enclosing render phase.
            ps2_render_worker::StallScope trace(gif ? "async-gif-finish" : "async-vif-finish");
            job->wait();
        }
        if (gif)
            g_asyncStats.gifBytes += job->bytes;
        else
            ++(byEvent ? g_asyncStats.byEvent : g_asyncStats.byWait);
        if (!byEvent)
            g_asyncStats.waitNs += static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(ps2x::hostNow() - start).count());
        job->complete(job->w);
    }

    void dropAsyncChain() // [sa] guest memory goes away: no walk of it left, and none completes
    {
        for (std::shared_ptr<AsyncChain> *slot : {&g_asyncGifs[0], &g_asyncChains[0], &g_asyncGifs[1], &g_asyncChains[1]})
        {
            if (*slot)
                (*slot)->wait();
            slot->reset();
        }
    }

    // [sa] registers that tell how the VIF1 channel's DMA is doing, or change it: channel D1; D_CTRL; D_ENABLER / W
    inline bool asyncChainRegister(uint32_t address)
    {
        return (address & 0xFFFFFF00u) == 0x10009000u || address == 0x1000E000u || address == 0x1000F520u ||
               address == 0x1000F590u;
    }
    // [sa] the same for the GIF channel (D2), and GIF_STAT, whose FQC tells that its DMA has brought data
    inline bool asyncGifRegister(uint32_t address)
    {
        return (address & 0xFFFFFF00u) == 0x1000A000u || address == 0x10003020u || address == 0x1000E000u || address == 0x1000F520u ||
               address == 0x1000F590u;
    }
    inline void finishForRegister(uint32_t address) // [sa] in the order of their kicks
    {
        if (asyncGif() && asyncGifRegister(address))
            finishAsyncChain(asyncGif(), false, address);
        if (asyncChain() && asyncChainRegister(address))
            finishAsyncChain(asyncChain(), false, address);
    }

    // [gta-recomp] Game-thread reads / writes of what the render worker changes wait for it (runtime/ps2_render_worker.h)
    inline void renderFenceIo(uint32_t address)
    {
        if (address >= 0x10003000u && address < 0x10003800u)
            ps2_render_worker::fence(ps2_render_worker::FenceReason::GifRegister);
        else if (address >= 0x10003C00u && address < 0x10004000u)
            ps2_render_worker::fence(ps2_render_worker::FenceReason::Vif1Register);
        else if (address >= 0x10005000u && address < 0x10007000u)
            ps2_render_worker::fence(ps2_render_worker::FenceReason::Fifo);
    }

    inline void inRange(uint32_t offset, size_t bytes, size_t regionSize, const char *op, uint32_t address)
    {
        if (static_cast<uint64_t>(offset) + static_cast<uint64_t>(bytes) > static_cast<uint64_t>(regionSize))
        {
            throw std::runtime_error(std::string(op) + " out-of-bounds at address: 0x" + std::to_string(address));
        }
    }

    template <typename T>
    inline T loadScalar(const uint8_t *base, uint32_t offset, size_t regionSize, const char *op, uint32_t address)
    {
        inRange(offset, sizeof(T), regionSize, op, address);
        T value{};
        std::memcpy(&value, base + offset, sizeof(T));
        return value;
    }

    template <typename T>
    inline void storeScalar(uint8_t *base, uint32_t offset, size_t regionSize, T value, const char *op, uint32_t address)
    {
        inRange(offset, sizeof(T), regionSize, op, address);
        std::memcpy(base + offset, &value, sizeof(T));
    }

    inline bool isGsPrivReg(uint32_t addr)
    {
        return Ps2AddressInRange(addr, PS2_GS_PRIV_REG_BASE, PS2_GS_PRIV_REG_SIZE);
    }

    inline bool isIoRegister(uint32_t addr)
    {
        return Ps2AddressInRange(addr, PS2_IO_BASE, PS2_IO_SIZE);
    }

    inline uint64_t *gsRegPtr(GSRegisters &gs, uint32_t addr)
    {
        // Support both 64-bit base offsets and +4 dword aliases.
        uint32_t off = (addr - PS2_GS_PRIV_REG_BASE) & ~0x7u;
        switch (off)
        {
        case 0x0000:
            return &gs.pmode;
        case 0x0010:
            return &gs.smode1;
        case 0x0020:
            return &gs.smode2;
        case 0x0030:
            return &gs.srfsh;
        case 0x0040:
            return &gs.synch1;
        case 0x0050:
            return &gs.synch2;
        case 0x0060:
            return &gs.syncv;
        case 0x0070:
            return &gs.dispfb1;
        case 0x0080:
            return &gs.display1;
        case 0x0090:
            return &gs.dispfb2;
        case 0x00A0:
            return &gs.display2;
        case 0x00B0:
            return &gs.extbuf;
        case 0x00C0:
            return &gs.extdata;
        case 0x00D0:
            return &gs.extwrite;
        case 0x00E0:
            return &gs.bgcolor;
        // CSR (offset 0x1000) is intentionally not handled here: it is
        // std::atomic<uint64_t> and no longer converts to uint64_t*. Callers must
        // check for offset 0x1000 themselves and go through writeCsrHalf/
        // writeCsrFull/gs.csr.load() instead of gsRegPtr().
        case 0x1010:
            return &gs.imr;
        case 0x1040:
            return &gs.busdir;
        case 0x1080:
            return &gs.siglblid;
        default:
            return nullptr;
        }
    }

    constexpr uint32_t kGsCsrRegOffset = 0x1000u;
    thread_local bool t_csrNoFence = false; // [sa] ps2SetCsrReadNoFence

    // Atomically apply a 32-bit write to one half (off=0 low dword, off=4 high
    // dword) of the GS CSR register. Bits 0..1 of the low dword (SIGNAL/FINISH) are
    // write-one-to-clear; everything else is a plain merge. Uses compare_exchange
    // so the whole read-modify-write is a single atomic step -- this register is
    // also touched by the vsync worker (FIELD bit) and the GIF (SIGNAL/FINISH) on
    // other threads, so a load-then-store here would race with them.
    inline void writeCsrHalf(std::atomic<uint64_t> &csr, uint32_t off, uint32_t value)
    {
        constexpr uint32_t kW1cMask = 0x3u;
        uint64_t expected = csr.load();
        uint64_t desired;
        do
        {
            if (off == 0u)
            {
                uint32_t oldLow = static_cast<uint32_t>(expected & 0xFFFFFFFFull);
                uint32_t mergedLow = (oldLow & kW1cMask) | (value & ~kW1cMask);
                desired = (expected & 0xFFFFFFFF00000000ull) | static_cast<uint64_t>(mergedLow);
                desired &= ~static_cast<uint64_t>(value & kW1cMask);
            }
            else
            {
                uint64_t mask = 0xFFFFFFFFull << (off * 8u);
                desired = (expected & ~mask) | (static_cast<uint64_t>(value) << (off * 8u));
            }
        } while (!csr.compare_exchange_weak(expected, desired));
    }

    // Same as writeCsrHalf but for a full 64-bit CSR write (bits 0..1 are still
    // write-one-to-clear against the current value).
    inline void writeCsrFull(std::atomic<uint64_t> &csr, uint64_t value)
    {
        constexpr uint64_t kW1cMask = 0x3ull;
        uint64_t expected = csr.load();
        uint64_t desired;
        do
        {
            desired = (expected & kW1cMask) | (value & ~kW1cMask);
            desired &= ~(value & kW1cMask);
        } while (!csr.compare_exchange_weak(expected, desired));
    }

    constexpr std::array<uint32_t, 4> kEeTimerBases = {
        0x10000000u,
        0x10000800u,
        0x10001000u,
        0x10001800u,
    };
    constexpr uint32_t kEeTimerCountOffset = 0x00u;
    constexpr uint32_t kEeTimerModeOffset = 0x10u;
    constexpr uint32_t kEeTimerCompareOffset = 0x20u;
    constexpr uint32_t kEeTimerHoldOffset = 0x30u;
    constexpr uint32_t kEeTimerModeClksMask = 0x3u;
    constexpr uint32_t kEeTimerModeConfigMask = 0x3FFu;
    constexpr uint32_t kEeTimerModeStatusMask = 0xC00u;
    constexpr uint32_t kEeTimerModeZret = 1u << 6;
    constexpr uint32_t kEeTimerModeCue = 1u << 7;
    constexpr uint32_t kEeTimerModeCmpe = 1u << 8;
    constexpr uint32_t kEeTimerModeOvfe = 1u << 9;
    constexpr uint32_t kEeTimerModeEquf = 1u << 10;
    constexpr uint32_t kEeTimerModeOvff = 1u << 11;
    constexpr uint64_t kEeClockHz = 294912000ull;
    constexpr std::array<uint64_t, 4> kEeTimerClockHz = {
        147456000ull,
        9216000ull,
        576000ull,
        15734ull,
    };

    inline bool decodeEeTimerRegister(uint32_t address, size_t &timerIndex, uint32_t &offset)
    {
        for (size_t index = 0; index < kEeTimerBases.size(); ++index)
        {
            const uint32_t candidateOffset = address - kEeTimerBases[index];
            if (candidateOffset == kEeTimerCountOffset ||
                candidateOffset == kEeTimerModeOffset ||
                candidateOffset == kEeTimerCompareOffset ||
                (index < 2u && candidateOffset == kEeTimerHoldOffset))
            {
                timerIndex = index;
                offset = candidateOffset;
                return true;
            }
        }
        return false;
    }

    constexpr uint64_t ticksUntilMatch(uint32_t count, uint32_t target)
    {
        const uint32_t distance = (target - count) & 0xFFFFu;
        return distance == 0u ? 0x10000ull : static_cast<uint64_t>(distance);
    }

    struct DmaTagView
    {
        uint16_t qwc = 0;
        uint8_t id = 0;
        bool irq = false;
        uint32_t addr = 0;
        uint32_t upper = 0;
    };

    inline DmaTagView decodeDmaTag(uint64_t tag)
    {
        DmaTagView out{};
        out.qwc = static_cast<uint16_t>(tag & 0xFFFFu);
        out.id = static_cast<uint8_t>((tag >> 28u) & 0x7u);
        out.irq = ((tag >> 31u) & 0x1ull) != 0ull;
        out.addr = static_cast<uint32_t>((tag >> 32u) & 0x7FFFFFFFu);
        out.upper = static_cast<uint32_t>((tag >> 16u) & 0xFFFFu);
        return out;
    }

    inline uint32_t gifTagNloop(uint64_t tagLo)
    {
        return static_cast<uint32_t>(tagLo & 0x7FFFu);
    }

    inline uint8_t gifTagFlg(uint64_t tagLo)
    {
        return static_cast<uint8_t>((tagLo >> 58u) & 0x3u);
    }

    inline uint32_t gifTagNreg(uint64_t tagLo)
    {
        uint32_t nreg = static_cast<uint32_t>((tagLo >> 60u) & 0xFu);
        return nreg == 0u ? 16u : nreg;
    }

}

namespace // [gta-recomp] runtime/ps2_chain_observer.h - observers are added before the game runs, never removed
{
    constexpr int kMaxObservers = 4;
    std::atomic<ps2chain::TagObserver> g_tagObservers[kMaxObservers] = {};
    std::atomic<ps2chain::QueuedObserver> g_chainQueued[kMaxObservers] = {};
    std::atomic<ps2chain::ProcessingObserver> g_chainProcessing[kMaxObservers] = {};
    std::atomic<ps2chain::MarkHandler> g_markHandler{nullptr};
    thread_local uint32_t t_streamOffset = 0;

    template <typename T>
    void addTo(std::atomic<T> (&list)[kMaxObservers], T fn)
    {
        for (auto &slot : list)
            if (!slot.load(std::memory_order_relaxed))
            {
                slot.store(fn, std::memory_order_relaxed);
                return;
            }
    }
}

void ps2chain::addTagObserver(TagObserver observer) { addTo(g_tagObservers, observer); } // [gta-recomp]

void ps2chain::addChainObservers(QueuedObserver queued, ProcessingObserver processing) // [gta-recomp]
{
    addTo(g_chainQueued, queued);
    addTo(g_chainProcessing, processing);
}

void ps2chain::setMarkHandler(MarkHandler handler) { g_markHandler.store(handler, std::memory_order_relaxed); } // [gta-recomp]
namespace
{
    std::atomic<ps2chain::DirectHandler> g_directHandler{nullptr}; // [gta-recomp]
}
void ps2chain::setDirectHandler(DirectHandler handler) { g_directHandler.store(handler, std::memory_order_relaxed); } // [gta-recomp]
void ps2chain::notifyDirect(const uint8_t *data, uint32_t bytes) // [gta-recomp]
{
    if (const DirectHandler h = g_directHandler.load(std::memory_order_relaxed))
        h(data, bytes);
}

uint32_t ps2chain::streamOffset() { return t_streamOffset; }            // [gta-recomp]
void ps2chain::setStreamOffset(uint32_t offset) { t_streamOffset = offset; } // [gta-recomp]

namespace
{
    thread_local ps2chain::VifRecorder *t_vifRecorder = nullptr; // [gta-recomp]
}
void ps2chain::setVifRecorder(VifRecorder *recorder) { t_vifRecorder = recorder; } // [gta-recomp]
ps2chain::VifRecorder *ps2chain::vifRecorder() { return t_vifRecorder; }        // [gta-recomp]

bool ps2chain::tagObserved() { return g_tagObservers[0].load(std::memory_order_relaxed) != nullptr; } // [gta-recomp]

namespace
{
    std::atomic<bool> g_chainImagesWithObserver{false}; // [gta-recomp] (ps2_chain_observer.h)
}
void ps2chain::setChainImagesWithObserver(bool on) { g_chainImagesWithObserver.store(on, std::memory_order_relaxed); } // [gta-recomp]
std::atomic<bool> g_asyncWithObserver{false}; // [gta-recomp] ps2chain::setAsyncWithObserver
void ps2chain::setAsyncWithObserver(bool on) { g_asyncWithObserver.store(on, std::memory_order_relaxed); } // [gta-recomp]
void ps2chain::waitAsyncWalk() // [gta-recomp] (game thread; the channel completes later)
{
    for (const std::shared_ptr<AsyncChain> &job : {asyncGif(), asyncChain()}) // [sa] (both)
    {
        if (!job || job->isDone())
            continue;
        ps2perf::PhaseScope wait(ps2perf::Phase::Render);
        // [gta-recomp] The game can also wait for a walk before a register access, independently of completion.
        ps2_render_worker::StallScope trace(job == asyncGif() ? "async-gif-fence" : "async-vif-fence");
        job->wait();
    }
}
// [sa] the asynchronous chain walk's side of the runtime and the game (ps2_chain_async.h)
void ps2chain::addAsyncKickPc(uint32_t guestPc) { g_asyncKickPcs.push_back(guestPc); }
bool ps2chain::asyncKickPc(uint32_t guestPc) { return std::find(g_asyncKickPcs.begin(), g_asyncKickPcs.end(), guestPc) != g_asyncKickPcs.end(); }
void ps2chain::setKickDeferrable(bool on) { g_kickDeferrable = on; }
void ps2chain::setAsyncDoneHook(void (*hook)(void *, uint64_t), void *user)
{
    std::lock_guard<std::mutex> lock(g_doneHookMutex);
    g_doneHook = hook;
    g_doneHookUser = user;
}
ps2chain::VerifyCounts ps2chain::asyncVerifyCounts()
{
    return {g_verifyCompared.load(std::memory_order_relaxed), g_verifyDiffered.load(std::memory_order_relaxed),
            g_verifyGif.load(std::memory_order_relaxed), g_verifyGifDiffered.load(std::memory_order_relaxed)};
}
void ps2chain::setGifAsync(bool on) { gifAsyncSwitch().store(on, std::memory_order_relaxed); }
ps2chain::GifCounts ps2chain::gifCounts()
{
    return {gifAsyncSwitch().load(std::memory_order_relaxed), gifAsyncPossible(), g_gifKicks.load(std::memory_order_relaxed),
            g_gifAsyncKicks.load(std::memory_order_relaxed)};
}
namespace
{
    bool pendingWalk(const std::shared_ptr<AsyncChain> &job) { return job && !job->early; }
}
bool ps2chain::asyncWalkPending() { return pendingWalk(asyncGif()) || pendingWalk(asyncChain()); }
void ps2chain::finishAsyncWalk()
{
    for (std::shared_ptr<AsyncChain> *slot : {&asyncGif(), &asyncChain()}) // in the order of their kicks
        if (pendingWalk(*slot))
            finishAsyncChain(*slot, false);
}
void ps2chain::completeAsyncWalk(uint64_t serial)
{
    for (std::shared_ptr<AsyncChain> *slot : {&asyncGif(), &asyncChain()})
        if (pendingWalk(*slot) && (*slot)->serial == serial)
            finishAsyncChain(*slot, true);
}
// [sa] ps2chain::beginTextureWrite (game thread)
namespace
{
    std::vector<uint32_t> g_textureWrites; // the writes going on
    // [sa] PS2X_CHAIN_TEXTURE_WRITES: unset = follows the GIF walk (on while `gifchain` is on, so an unset configuration behaves as main does);
    // =1 forces the wait for the VIF1 walk too; =0 off
    bool textureWriteRule()
    {
        static const std::optional<bool> forced = sa_env::opt("PS2X_CHAIN_TEXTURE_WRITES");
        return forced ? *forced : gifChainAsync();
    }
}
void ps2chain::beginTextureWrite(uint32_t key)
{
    if (!textureWriteRule())
        return;
    if (std::find(g_textureWrites.begin(), g_textureWrites.end(), key) == g_textureWrites.end())
        g_textureWrites.push_back(key); // first: what is kicked from here on is walked at the kick
    ++g_asyncStats.writes;
    for (const std::shared_ptr<AsyncChain> *slot : {&asyncGif(), &asyncChain()})
        if (*slot && !(*slot)->isDone())
        {
            const auto start = ps2x::hostNow();
            (*slot)->wait(); // it has read its last byte; the channel completes by its event, as ever
            ++g_asyncStats.writeWaits;
            g_asyncStats.writeWaitNs += static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(ps2x::hostNow() - start).count());
        }
}
void ps2chain::endTextureWrite(uint32_t key) { g_textureWrites.erase(std::remove(g_textureWrites.begin(), g_textureWrites.end(), key), g_textureWrites.end()); }
bool ps2chain::textureWriteOpen() { return !g_textureWrites.empty(); }
void ps2chain::setWalkNowPredicate(bool (*walkNow)()) { g_walkNow.store(walkNow, std::memory_order_relaxed); }
void ps2chain::stopAsyncWalks()
{
    setAsyncDoneHook(nullptr, nullptr);
    dropAsyncChain();
}
void ps2chain::setObserverActive(bool (*active)()) { g_observerActive.store(active, std::memory_order_relaxed); }
void ps2chain::setKickRecordSource(KickRecord (*source)(uint32_t)) { g_kickRecordSource.store(source, std::memory_order_relaxed); }
const ps2chain::KickRecord &ps2chain::kickRecord() { return t_walking ? t_walking->record : g_kickRecord; }
bool ps2chain::referenceWalk() { return !t_walking && g_referenceWalk; }
bool ps2chain::chainImagesWithObserver() { return g_chainImagesWithObserver.load(std::memory_order_relaxed); } // [gta-recomp]

uint32_t ps2chain::notifyTag(uint32_t tagAddr, uint32_t id, uint32_t tagTarget, uint32_t dataAddr, uint32_t qwc, uint64_t vifCodes,
                             uint32_t flatOffset, bool chainStart) // [gta-recomp]
{
    uint32_t replace = 0u;
    for (auto &slot : g_tagObservers)
        if (const TagObserver o = slot.load(std::memory_order_relaxed))
        {
            const uint32_t r = o(tagAddr, id, tagTarget, dataAddr, qwc, vifCodes, flatOffset, chainStart);
            if (!replace)
                replace = r;
        }
    return replace;
}

void ps2chain::notifyQueued(const void *key, uint32_t sizeBytes) // [gta-recomp]
{
    for (auto &slot : g_chainQueued)
        if (const QueuedObserver o = slot.load(std::memory_order_relaxed))
            o(key, sizeBytes);
}

void ps2chain::notifyProcessing(const void *key, bool begin) // [gta-recomp]
{
    for (auto &slot : g_chainProcessing)
        if (const ProcessingObserver o = slot.load(std::memory_order_relaxed))
            o(key, begin);
}

namespace
{
    // [gta-recomp] Where VIF command boundaries fall in a copied chain (lengths only: the interpreter's rules), so a MARK is
    // only put where the interpreter will run it - not inside a command's data. VCS has VIF commands whose data runs on
    // across a DMA tag: a DIRECT ending one tag's payload carries on into the CALLed packet after it (FULLY_NATIVE.md step 4).
    struct VifBoundaries
    {
        uint32_t remain = 0;     // data bytes the current command is still owed
        uint32_t cycle = 0x0101; // STCYCL, for UNPACK sizes (carried from chain to chain)

        static uint32_t unpackBytes(uint32_t cmd, uint32_t cycle)
        {
            const uint32_t opcode = (cmd >> 24) & 0x7Fu, vn = (opcode >> 2) & 3u, vl = opcode & 3u, num = (cmd >> 16) & 0xFFu;
            const uint32_t components = vn + 1u;
            const uint32_t bitsPerComponent = vl == 0u ? 32u : vl == 1u ? 16u : vl == 2u ? 8u : (vn == 3u ? 4u : 16u);
            const uint32_t bitsPerVector = (vl == 3u && vn == 3u) ? 16u : components * bitsPerComponent;
            const uint32_t bytesPerVector = (bitsPerVector + 7u) / 8u;
            const uint32_t writes = num == 0u ? 256u : num;
            uint32_t cl = cycle & 0xFFu, wl = (cycle >> 8) & 0xFFu;
            cl = cl ? cl : 1u;
            wl = wl ? wl : 1u;
            uint32_t sources = writes;
            if (cl < wl)
                sources = (writes / wl) * cl + std::min(writes % wl, cl);
            return (sources * bytesPerVector + 3u) & ~3u;
        }

        void feed(const uint8_t *p, size_t n)
        {
            while (n)
            {
                if (remain)
                {
                    const size_t k = std::min<size_t>(remain, n);
                    remain -= static_cast<uint32_t>(k);
                    p += k;
                    n -= k;
                    continue;
                }
                if (n < 4u)
                    return; // (never: tags and payloads are whole words)
                uint32_t cmd;
                std::memcpy(&cmd, p, 4);
                p += 4;
                n -= 4;
                const uint32_t opcode = (cmd >> 24) & 0x7Fu, imm = cmd & 0xFFFFu, num = (cmd >> 16) & 0xFFu;
                if ((opcode & 0x60u) == 0x60u)
                    remain = unpackBytes(cmd, cycle);
                else if (opcode == 0x01u)
                    cycle = imm;
                else if (opcode == 0x20u)
                    remain = 4u;
                else if (opcode == 0x30u || opcode == 0x31u)
                    remain = 16u;
                else if (opcode == 0x4Au)
                    remain = (num ? num : 256u) * 8u;
                else if (opcode == 0x50u || opcode == 0x51u)
                    remain = (imm ? imm : 65536u) * 16u;
                else if (opcode == ps2chain::kVifChainImage) // [gta-recomp] the interned payload's reference
                    remain = 8u;
            }
        }
    };
    uint32_t g_chainCycle = 0x0101; // VifBoundaries::cycle at the end of the last VIF1 chain
    bool g_chainCycleKnown = true;  // [sa] false: chains went by unparsed (setObserverActive); the next one parsed makes no marks

    // [gta-recomp] Chain images. RSL games upload a texture as two REFs: its transfer header (FLUSHE, DIRECTHL 6: the GIF
    // registers and the IMAGE tag) and its pixels (NOP, DIRECTHL n: n qwords straight from the texture in RAM). LCS
    // uploads before nearly every draw (~3,500 pixel REFs, ~5 MB a frame in Fort Staunton, the same few hundred textures
    // each frame), and those bytes crossed three threads every frame: copied into the chain by the game thread, read
    // and copied into the GS stage's queue by the render worker, hashed and copied again by the GS stage - the GS stage
    // was the limit in heavy views, ~25% of it on the first pass over the pixels. Now a pixel REF is interned here, by its
    // RAM range: kept while the write watch says its pages are unchanged (without the write watch - Linux, Android - by
    // the hash of the bytes), it goes into the chain as kVifChainImage and a reference, and the GS keeps the reference
    // (its hash known) instead of a copy. VCS (a tag observer installed: its RSL world replay) keeps its own path.
    // PS2X_CHAIN_IMAGES=0: copied as before.
    struct ChainImage
    {
        GSImageBytes *image = nullptr;
        uint32_t firstPage = 0;
        std::vector<uint32_t> gens; // the pages' write-watch generations when interned
        uint64_t lastUse = 0;
        uint64_t checkedKick = 0; // [gta-recomp] the chain kick that last found it current (ChainImageStore::kick)
    };

    // [gta-recomp] A texture sent again within one VIF1 chain kick is the same bytes: the whole chain is walked and copied
    // here at once, on the thread that kicked it, with no guest code running in between - so its first use in the kick
    // stands for the rest. LCS sends ~3,500 pixel REFs a frame (one chain) for ~1,500 textures; without the write watch
    // (Linux, Android) each reuse hashed the texture in RAM again on the game thread. With the write watch the answer is
    // the same by construction (the generations only move at the kick's fold). PS2X_CHAIN_IMAGE_MEMO=0: checked at
    // every use and looked up in the map alone (ChainImageStore::entryFor), as before.
    bool chainImageMemo()
    {
        static const bool on = [] {
            const char *e = std::getenv("PS2X_CHAIN_IMAGE_MEMO");
            return !(e && *e == '0');
        }();
        return on;
    }

    bool chainImagesEnabled()
    {
        static const bool on = [] {
            const char *e = std::getenv("PS2X_CHAIN_IMAGES");
            return !(e && *e == '0');
        }();
        return on;
    }

    bool chainImagesVerify() // PS2X_CHAIN_IMAGES=verify: a reused image's bytes compared with RAM now (PS2X_HW_UPSTATS reports)
    {
        static const bool on = [] {
            const char *e = std::getenv("PS2X_CHAIN_IMAGES");
            return e && *e == 'v';
        }();
        return on;
    }

    // [stories] PS2X_CHAIN_IMAGE_MB=<n>: what the interned images may hold before the least recently used half goes (64). A game
    // that streams a texture back in at another address interns it again, so the store fills up to this however few places are
    // visited: 0.4 to 0.7 MB a minute in Liberty City. A memory check sets it low to have that behind it (memory_check.py).
    size_t chainImageCapBytes()
    {
        static const size_t cap = [] {
            const char *e = std::getenv("PS2X_CHAIN_IMAGE_MB");
            const long v = e && *e ? std::atol(e) : 0;
            return static_cast<size_t>(v > 0 ? v : 64) << 20;
        }();
        return cap;
    }

    // The interned images' hash (their content key in the GS too: GSImageBytes::hash). Eight lanes of one multiply per
    // 8 bytes - about 2.5x the HW backend's upload hash - because without the write watch (Linux, Android) every reuse hashes the texture
    // in RAM again, on the game thread. A texture uploaded both interned and not gets two keys: a duplicate in the
    // texture cache, nothing worse.
    uint64_t chainImageHash(const uint8_t *data, uint32_t size)
    {
        constexpr uint64_t K = 0x9FB21C651E98DF25ull;
        uint64_t h[8] = {0x9E3779B97F4A7C15ull ^ size, 0xC2B2AE3D27D4EB4Full, 0x165667B19E3779F9ull, 0x27D4EB2F165667C5ull,
                         0x85EBCA77C2B2AE63ull, 0xD6E8FEB86659FD93ull, 0xA0761D6478BD642Full, 0xE7037ED1A0B428DBull};
        uint32_t i = 0;
        for (; i + 64u <= size; i += 64u)
            for (int l = 0; l < 8; ++l)
            {
                uint64_t v;
                std::memcpy(&v, data + i + l * 8u, 8);
                h[l] = std::rotl((h[l] ^ v) * K, 31);
            }
        for (int l = 0; i + 8u <= size; i += 8u, ++l)
        {
            uint64_t v;
            std::memcpy(&v, data + i, 8);
            h[l] = std::rotl((h[l] ^ v) * K, 31);
        }
        for (; i < size; ++i)
            h[0] = (h[0] ^ data[i]) * 0x100000001B3ull;
        uint64_t x = 0x2545F4914F6CDD1Dull;
        for (uint64_t lane : h)
        {
            x = (x ^ lane) * 0xBF58476D1CE4E5B9ull;
            x ^= x >> 31;
            x *= 0x94D049BB133111EBull;
            x ^= x >> 29;
        }
        return x;
    }

    struct ChainImageStore // one walk at a time: the game thread's at a kick, or the walk's thread until the channel completes
    {
        std::unordered_map<uint64_t, ChainImage> byRange;
        size_t bytes = 0;
        uint64_t uses = 0, reused = 0, made = 0, differed = 0, verified = 0, memo = 0; // PS2X_HW_UPSTATS
        uint64_t kick = 1; // [gta-recomp] bumped by beginKick at every VIF1 chain kick (ChainImage::checkedKick)

        void beginKick() { ++kick; }

        // [gta-recomp] byRange's entries by key, direct-mapped in front of the map (its nodes stay put until evict, which
        // empties this): the map's lookup was 2.3% of LCS's game thread (division, cold node). With the memo switch.
        struct Recent
        {
            uint64_t key = 0;
            ChainImage *entry = nullptr;
        };
        std::vector<Recent> recent = std::vector<Recent>(4096);

        ChainImage &entryFor(uint64_t key)
        {
            if (!chainImageMemo())
                return byRange[key];
            Recent &r = recent[static_cast<size_t>((key * 0x9E3779B97F4A7C15ull) >> 52)];
            if (r.entry && r.key == key)
                return *r.entry;
            ChainImage &e = byRange[key];
            r = {key, &e};
            return e;
        }

        bool unwatched = false; // [sa] the chain of a side executor: its RAM is a copy the write watch does not know
        GSImageBytes *intern(const uint8_t *rdram, uint32_t phys, uint32_t size)
        {
            const bool watched = ps2writewatch::enabled() && !unwatched;
            const uint64_t key = uint64_t(phys) | (uint64_t(size) << 32);
            ChainImage &e = entryFor(key);
            ++uses;
            const uint32_t first = phys >> ps2writewatch::kPageShift;
            const uint32_t pages = ((phys + size - 1u) >> ps2writewatch::kPageShift) - first + 1u;
            if (!unwatched && !(e.image && e.checkedKick == kick && chainImageMemo())) // [sa] before the generations are read, and the bytes
                ps2writewatch::touch(first, pages);
            if (e.image)
            {
                bool same = false;
                if (e.checkedKick == kick && chainImageMemo()) // [gta-recomp] already found current in this kick
                {
                    same = true;
                    ++memo;
                }
                else if (watched)
                {
                    same = e.firstPage == first && e.gens.size() == pages;
                    for (uint32_t i = 0; i < pages && same; ++i)
                        same = ps2writewatch::unchangedSince(first + i, e.gens[i]);
                }
                else
                    same = chainImageHash(rdram + phys, size) == e.image->hash;
                if (same && chainImagesVerify())
                {
                    ++verified;
                    if (std::memcmp(rdram + phys, e.image->bytes.data(), size) != 0)
                    {
                        if (differed++ < 20u)
                            std::fprintf(stderr, "[chain] image at 0x%08x (%u bytes) changed with its pages unchanged\n", phys, size);
                        same = false;
                    }
                }
                if (same)
                {
                    e.lastUse = uses;
                    e.checkedKick = kick;
                    e.image->retain();
                    ++reused;
                    return e.image;
                }
                bytes -= e.image->bytes.size();
                e.image->release();
                e.image = nullptr;
            }
            auto *image = new GSImageBytes();
            image->bytes.assign(rdram + phys, rdram + phys + size);
            image->hash = chainImageHash(image->bytes.data(), size);
            e.image = image;
            e.firstPage = first;
            e.gens.resize(unwatched ? 0u : pages); // (none: the next watched kick makes it again)
            for (uint32_t i = 0; i < e.gens.size(); ++i)
                e.gens[i] = ps2writewatch::generation(first + i);
            e.lastUse = uses;
            e.checkedKick = kick;
            bytes += size;
            ++made;
            if (bytes > chainImageCapBytes())
                evict();
            image->retain();
            return image;
        }

        void evict() // the least recently used half
        {
            std::fill(recent.begin(), recent.end(), Recent{}); // [gta-recomp] (entryFor: erased nodes)
            uint64_t oldest = uses, newest = 0;
            for (const auto &[k, e] : byRange)
            {
                oldest = std::min(oldest, e.lastUse);
                newest = std::max(newest, e.lastUse);
            }
            const uint64_t cut = oldest + (newest - oldest) / 2u;
            for (auto it = byRange.begin(); it != byRange.end();)
            {
                if (it->second.lastUse <= cut)
                {
                    if (it->second.image)
                    {
                        bytes -= it->second.image->bytes.size();
                        it->second.image->release();
                    }
                    it = byRange.erase(it);
                }
                else
                    ++it;
            }
        }
    };

    ChainImageStore &chainImageStore()
    {
        static ChainImageStore *s = new ChainImageStore(); // never destroyed (the GS may hold references at exit)
        return *s;
    }
}

GSImageBytes *ps2chain::newChainImage(const uint8_t *data, uint32_t size) // [gta-recomp]
{
    auto *image = new GSImageBytes();
    image->bytes.assign(data, data + size);
    image->hash = chainImageHash(image->bytes.data(), size);
    return image;
}

uint64_t ps2chain::chainImageHashOf(const uint8_t *data, uint32_t size) { return chainImageHash(data, size); } // [sa]

uint32_t ps2chain::notifyMark(PS2Memory &memory, uint32_t imm, const uint8_t *next, uint32_t avail) // [gta-recomp]
{
    if (const MarkHandler h = g_markHandler.load(std::memory_order_relaxed))
        return h(memory, imm, next, avail);
    return 0u;
}

// Helpers for GS VRAM addressing (PSMCT32 path).
static inline uint32_t gs_vram_offset(uint32_t basePage, uint32_t x, uint32_t y, uint32_t fbw)
{
    // basePage is in 2048-byte units; fbw is in blocks of 64 pixels.
    uint32_t strideBytes = fbw * 64 * 4;
    return basePage * 2048 + y * strideBytes + x * 4;
}

PS2Memory::PS2Memory()
    : m_rdram(nullptr), m_scratchpad(nullptr), iop_ram(nullptr), m_seenGifCopy(false), m_gsVRAM(nullptr)
{
    ps2SetScratchpadHostPtr(nullptr);
}

PS2Memory::~PS2Memory()
{
    if (m_rdram)
    {
        dropAsyncChain(); // [sa]
        ps2writewatch::release(m_rdram); // [gta-recomp] runtime/ps2_write_watch.h
        m_rdram = nullptr;
    }

    if (m_scratchpad)
    {
        ps2SetScratchpadHostPtr(nullptr);
        delete[] m_scratchpad;
        m_scratchpad = nullptr;
    }

    if (m_gsVRAM)
    {
        delete[] m_gsVRAM;
        m_gsVRAM = nullptr;
    }

    if (m_vu1Code)
    {
        delete[] m_vu1Code;
        m_vu1Code = nullptr;
    }
    if (m_vu1Data)
    {
        delete[] m_vu1Data;
        m_vu1Data = nullptr;
    }
    if (m_vu0Code)
    {
        delete[] m_vu0Code;
        m_vu0Code = nullptr;
    }
    if (m_vu0Data)
    {
        delete[] m_vu0Data;
        m_vu0Data = nullptr;
    }

    if (iop_ram)
    {
        delete[] iop_ram;
        iop_ram = nullptr;
    }
}

bool PS2Memory::initialize(size_t ramSize)
{
    auto cleanup = [this]()
    {
        dropAsyncChain(); // [sa]
        ps2writewatch::release(m_rdram); // [gta-recomp]
        delete[] m_scratchpad;
        delete[] iop_ram;
        delete[] m_gsVRAM;
        delete[] m_vu0Code;
        delete[] m_vu0Data;
        delete[] m_vu1Code;
        delete[] m_vu1Data;
        m_rdram = nullptr;
        m_scratchpad = nullptr;
        ps2SetScratchpadHostPtr(nullptr);
        iop_ram = nullptr;
        m_gsVRAM = nullptr;
        m_vu0Code = nullptr;
        m_vu0Data = nullptr;
        m_vu1Code = nullptr;
        m_vu1Data = nullptr;
    };

    cleanup();
    m_seenGifCopy = false;
    m_dmaStartCount.store(0, std::memory_order_relaxed);
    m_gifCopyCount.store(0, std::memory_order_relaxed);
    m_gsWriteCount.store(0, std::memory_order_relaxed);
    m_vifWriteCount.store(0, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(m_completedDmacMutex);
        m_completedDmacCauses.clear();
        m_completedDmacPending.store(false, std::memory_order_relaxed); // [gta-recomp]
    }
    m_codeRegions.clear();
    m_path3Masked = false;
    ps2_render_worker::gsDrain(); // [sa] packets sent as places in these buffers (gsPath3ByRef)
    m_path3MaskedFifo.clear();
    heldPacketsClear(); // [sa]
    m_vif1PendingPath2ImageQwc = 0u;
    m_vif1PendingPath2DirectHl = false;
    m_vif1DirectRemainQwc = 0u;
    resetEeTimers();

    try
    {
        // Allocate main RAM
        m_rdram = ps2writewatch::allocate(ramSize); // [gta-recomp] zeroed; watched for writes (runtime/ps2_write_watch.h)

        // Allocate scratchpad
        m_scratchpad = new uint8_t[PS2_SCRATCHPAD_SIZE];
        std::memset(m_scratchpad, 0, PS2_SCRATCHPAD_SIZE);
        ps2SetScratchpadHostPtr(m_scratchpad);

        // Initialize EE TLB entries (R5900 has 48 entries).
        m_tlbEntries.assign(48, TLBEntry{0, 0, 0, false});

        // Allocate IOP RAM
        iop_ram = new uint8_t[2 * 1024 * 1024]; // 2MB

        // Initialize IOP RAM with zeros
        std::memset(iop_ram, 0, 2 * 1024 * 1024);

        // Initialize I/O registers
        m_ioRegisters.clear();

        // Initialize GS registers
        memset(&gs_regs, 0, sizeof(gs_regs));
        // memset zero-fills std::atomic<uint64_t>::csr's bytes, which is not itself
        // a guaranteed-valid atomic store; make the zero-initialization explicit.
        gs_regs.csr.store(0);
        gs_regs.dispfb1 = (0ULL << 0) | (10ULL << 9) | (0ULL << 15) | (0ULL << 32) | (0ULL << 43);
        gs_regs.display1 = (0ULL << 0) | (0ULL << 12) | (0ULL << 23) | (0ULL << 27) | (639ULL << 32) | (447ULL << 44);
        gs_regs.dispfb2 = gs_regs.dispfb1;
        gs_regs.display2 = gs_regs.display1;

        // Allocate GS VRAM (4MB)
        m_gsVRAM = new uint8_t[PS2_GS_VRAM_SIZE];
        std::memset(m_gsVRAM, 0, PS2_GS_VRAM_SIZE);

        m_vu0Code = new uint8_t[PS2_VU0_CODE_SIZE];
        m_vu0Data = new uint8_t[PS2_VU0_DATA_SIZE];
        std::memset(m_vu0Code, 0, PS2_VU0_CODE_SIZE);
        std::memset(m_vu0Data, 0, PS2_VU0_DATA_SIZE);

        m_vu1Code = new uint8_t[PS2_VU1_CODE_SIZE];
        m_vu1Data = new uint8_t[PS2_VU1_DATA_SIZE];
        std::memset(m_vu1Code, 0, PS2_VU1_CODE_SIZE);
        std::memset(m_vu1Data, 0, PS2_VU1_DATA_SIZE);
        markVU0CodeModified();
        markVU1CodeModified();

        // Initialize VIF registers
        memset(&vif0_regs, 0, sizeof(vif0_regs));
        memset(&vif1_regs, 0, sizeof(vif1_regs));

        // Initialize DMA registers
        memset(dma_regs, 0, sizeof(dma_regs));

        return true;
    }
    catch (const std::exception &e)
    {
        std::cerr << "Error initializing PS2 memory: " << e.what() << std::endl;
        cleanup();
        return false;
    }
}

void PS2Memory::resetEeTimers() noexcept
{
    m_eeTimers = {};
}

uint32_t PS2Memory::advanceEeTimers(uint64_t eeCycles) noexcept
{
    if (eeCycles == 0u)
    {
        return 0u;
    }

    constexpr uint32_t kGifStat = 0x10003020u;
    constexpr uint32_t kGifFqcMask = 0x1F000000u;
    auto gifStatIt = m_ioRegisters.find(kGifStat);
    if (gifStatIt != m_ioRegisters.end())
        gifStatIt->second &= ~kGifFqcMask;

    uint32_t interruptMask = 0u;
    for (size_t index = 0; index < m_eeTimers.size(); ++index)
    {
        EeTimer &timer = m_eeTimers[index];
        if ((timer.mode & kEeTimerModeCue) == 0u)
        {
            continue;
        }

        const uint64_t clockHz = kEeTimerClockHz[timer.mode & kEeTimerModeClksMask];
        const uint64_t wholeSeconds = eeCycles / kEeClockHz;
        const uint64_t remainingCycles = eeCycles % kEeClockHz;
        const uint64_t scaled = remainingCycles * clockHz + timer.clockRemainder;
        const uint64_t ticks = wholeSeconds * clockHz + scaled / kEeClockHz;
        timer.clockRemainder = scaled % kEeClockHz;
        if (ticks == 0u)
        {
            continue;
        }

        const uint32_t oldCount = timer.count & 0xFFFFu;
        const uint32_t compare = timer.compare & 0xFFFFu;
        const uint64_t compareDistance = ticksUntilMatch(oldCount, compare);
        const uint64_t overflowDistance = 0x10000ull - oldCount;
        const bool zeroReturn = (timer.mode & kEeTimerModeZret) != 0u;
        const bool compareReached = ticks >= compareDistance;
        bool overflowReached = false;

        if (zeroReturn)
        {
            overflowReached = ticks >= overflowDistance && overflowDistance <= compareDistance;
            if (compareReached)
            {
                const uint64_t remaining = ticks - compareDistance;
                timer.count = compare == 0u
                                  ? static_cast<uint32_t>(remaining & 0xFFFFu)
                                  : static_cast<uint32_t>(remaining % compare);
            }
            else
            {
                timer.count = static_cast<uint32_t>((oldCount + ticks) & 0xFFFFu);
            }
        }
        else
        {
            overflowReached = ticks >= overflowDistance;
            timer.count = static_cast<uint32_t>((oldCount + ticks) & 0xFFFFu);
        }

        if (compareReached && (timer.mode & kEeTimerModeCmpe) != 0u && (timer.mode & kEeTimerModeEquf) == 0u)
        {
            timer.mode |= kEeTimerModeEquf;
            interruptMask |= 1u << index;
        }
        if (overflowReached && (timer.mode & kEeTimerModeOvfe) != 0u && (timer.mode & kEeTimerModeOvff) == 0u)
        {
            timer.mode |= kEeTimerModeOvff;
            interruptMask |= 1u << index;
        }
    }
    return interruptMask;
}

uint64_t PS2Memory::cyclesUntilNextEeTimerInterrupt() const noexcept
{
    uint64_t nearest = std::numeric_limits<uint64_t>::max();
    for (const EeTimer &timer : m_eeTimers)
    {
        if ((timer.mode & kEeTimerModeCue) == 0u)
        {
            continue;
        }

        const uint32_t count = timer.count & 0xFFFFu;
        const uint32_t compare = timer.compare & 0xFFFFu;
        const uint64_t compareDistance = ticksUntilMatch(count, compare);
        const uint64_t overflowDistance = 0x10000ull - count;
        uint64_t eventTicks = std::numeric_limits<uint64_t>::max();

        if ((timer.mode & kEeTimerModeCmpe) != 0u &&
            (timer.mode & kEeTimerModeEquf) == 0u)
        {
            eventTicks = compareDistance;
        }
        const bool overflowCanOccur = (timer.mode & kEeTimerModeZret) == 0u ||
                                      overflowDistance <= compareDistance;
        if (overflowCanOccur &&
            (timer.mode & kEeTimerModeOvfe) != 0u &&
            (timer.mode & kEeTimerModeOvff) == 0u)
        {
            eventTicks = std::min(eventTicks, overflowDistance);
        }
        if (eventTicks == std::numeric_limits<uint64_t>::max())
        {
            continue;
        }

        const uint64_t clockHz = kEeTimerClockHz[timer.mode & kEeTimerModeClksMask];
        const uint64_t numerator = eventTicks * kEeClockHz - timer.clockRemainder;
        const uint64_t cycles = (numerator + clockHz - 1u) / clockHz;
        nearest = std::min(nearest, std::max<uint64_t>(1u, cycles));
    }
    return nearest;
}

bool PS2Memory::isScratchpad(uint32_t address) const
{
    return ps2IsScratchpadAddress(address);
}

uint8_t *PS2Memory::mapVuMemory(uint32_t physAddr, uint32_t size, uint32_t &offset, uint32_t &limit)
{
    return const_cast<uint8_t *>(static_cast<const PS2Memory *>(this)->mapVuMemory(physAddr, size, offset, limit));
}

const uint8_t *PS2Memory::mapVuMemory(uint32_t physAddr, uint32_t size, uint32_t &offset, uint32_t &limit) const
{
    auto mapRange = [&](uint32_t base, uint32_t rangeSize, const uint8_t *ptr) -> const uint8_t *
    {
        if (!ptr || physAddr < base)
        {
            return nullptr;
        }
        const uint32_t local = physAddr - base;
        if (local >= rangeSize || size > (rangeSize - local))
        {
            return nullptr;
        }
        offset = local;
        limit = rangeSize;
        return ptr;
    };

    if (const uint8_t *ptr = mapRange(PS2_VU0_CODE_BASE, PS2_VU0_CODE_SIZE, m_vu0Code))
    {
        return ptr;
    }
    if (const uint8_t *ptr = mapRange(PS2_VU0_DATA_BASE, PS2_VU0_DATA_SIZE, m_vu0Data))
    {
        return ptr;
    }
    // [gta-recomp] VU1 memory belongs to the render worker while it runs: the game waits for it (no-op on the worker)
    if (const uint8_t *ptr = mapRange(PS2_VU1_CODE_BASE, PS2_VU1_CODE_SIZE, m_vu1Code))
    {
        ps2_render_worker::fence(ps2_render_worker::FenceReason::Vu1Memory);
        return ptr;
    }
    const uint8_t *vu1Data = mapRange(PS2_VU1_DATA_BASE, PS2_VU1_DATA_SIZE, m_vu1Data);
    if (vu1Data)
        ps2_render_worker::fence(ps2_render_worker::FenceReason::Vu1Memory);
    return vu1Data;
}

uint32_t PS2Memory::translateAddress(uint32_t virtualAddress)
{
    if (isScratchpad(virtualAddress))
    {
        return ps2ScratchpadOffset(virtualAddress);
    }

    // EE uncached aliases of main RAM (per PS2 memory map):
    //   0x20000000-0x3FFFFFFF -> 32MB mirror of RDRAM
    // This includes the accelerated window rooted at 0x30100000.
    if (Ps2IsUncachedRamMirrorAddress(virtualAddress))
    {
        return virtualAddress & PS2_RAM_MASK;
    }

    // KSEG0/KSEG1 direct-mapped window.
    if (Ps2IsKseg01Address(virtualAddress))
    {
        return Ps2DirectMappedPhysicalAddress(virtualAddress);
    }

    // In this runtime, low segments are treated as physical-style addresses already.
    if (virtualAddress < 0x80000000)
    {
        return virtualAddress;
    }

    // KSEG2/KSEG3 are TLB mapped.
    if (Ps2IsKseg23Address(virtualAddress))
    {
        for (const auto &entry : m_tlbEntries)
        {
            if (entry.valid)
            {
                // PageMask uses bits [24:13]. Build an address-level mask (plus 4KB base page bits).
                const uint32_t mask = entry.mask & 0x01FFE000u;
                const uint32_t compareMask = ~(mask | 0xFFFu);
                if ((virtualAddress & compareMask) == (entry.vpn & compareMask))
                {
                    // TLB hit
                    const uint32_t pageOffsetMask = mask | 0xFFFu;
                    const uint32_t physBase = entry.pfn << 12;
                    return physBase | (virtualAddress & pageOffsetMask);
                }
            }
        }
        throw std::runtime_error("TLB miss for address: 0x" + std::to_string(virtualAddress));
    }

    return virtualAddress;
}

bool PS2Memory::tlbRead(uint32_t index, uint32_t &vpn, uint32_t &pfn, uint32_t &mask, bool &valid) const
{
    if (index >= m_tlbEntries.size())
    {
        return false;
    }

    const TLBEntry &entry = m_tlbEntries[index];
    vpn = entry.vpn;
    pfn = entry.pfn;
    mask = entry.mask;
    valid = entry.valid;
    return true;
}

bool PS2Memory::tlbWrite(uint32_t index, uint32_t vpn, uint32_t pfn, uint32_t mask, bool valid)
{
    if (index >= m_tlbEntries.size())
    {
        return false;
    }

    TLBEntry &entry = m_tlbEntries[index];
    entry.vpn = vpn & 0xFFFFF000u;
    entry.pfn = pfn & 0x000FFFFFu;
    entry.mask = mask & 0x01FFE000u;
    entry.valid = valid;
    return true;
}

int32_t PS2Memory::tlbProbe(uint32_t vpn) const
{
    const uint32_t normalizedVpn = vpn & 0xFFFFF000u;
    for (uint32_t i = 0; i < static_cast<uint32_t>(m_tlbEntries.size()); ++i)
    {
        const TLBEntry &entry = m_tlbEntries[i];
        if (!entry.valid)
        {
            continue;
        }

        const uint32_t mask = entry.mask & 0x01FFE000u;
        const uint32_t compareMask = ~(mask | 0xFFFu);
        if ((normalizedVpn & compareMask) == (entry.vpn & compareMask))
        {
            return static_cast<int32_t>(i);
        }
    }

    return -1;
}

uint8_t PS2Memory::read8(uint32_t address)
{
    const bool scratch = isScratchpad(address);
    uint32_t physAddr = translateAddress(address);

    if (scratch)
    {
        return m_scratchpad[physAddr];
    }
    if (physAddr < PS2_RAM_SIZE)
    {
        return m_rdram[physAddr];
    }
    uint32_t vuOffset = 0;
    uint32_t vuLimit = 0;
    if (const uint8_t *vuMem = mapVuMemory(physAddr, sizeof(uint8_t), vuOffset, vuLimit))
    {
        (void)vuLimit;
        return vuMem[vuOffset];
    }
    else if (isIoRegister(physAddr))
    {
        uint32_t regAddr = physAddr & ~0x3;
        uint32_t value = readIORegister(regAddr);
        uint32_t shift = (physAddr & 3) * 8;
        return static_cast<uint8_t>((value >> shift) & 0xFF);
    }

    return 0;
}

uint16_t PS2Memory::read16(uint32_t address)
{
    if (address & 1)
    {
        throw std::runtime_error("Unaligned 16-bit read at address: 0x" + std::to_string(address));
    }

    const bool scratch = isScratchpad(address);
    uint32_t physAddr = translateAddress(address);

    if (scratch)
    {
        return loadScalar<uint16_t>(m_scratchpad, physAddr, PS2_SCRATCHPAD_SIZE, "read16 scratchpad", address);
    }
    if (physAddr < PS2_RAM_SIZE)
    {
        return loadScalar<uint16_t>(m_rdram, physAddr, PS2_RAM_SIZE, "read16 rdram", address);
    }
    uint32_t vuOffset = 0;
    uint32_t vuLimit = 0;
    if (const uint8_t *vuMem = mapVuMemory(physAddr, sizeof(uint16_t), vuOffset, vuLimit))
    {
        return loadScalar<uint16_t>(vuMem, vuOffset, vuLimit, "read16 vu", address);
    }
    else if (isIoRegister(physAddr))
    {
        uint32_t regAddr = physAddr & ~0x3;
        uint32_t value = readIORegister(regAddr);
        uint32_t shift = (physAddr & 2) * 8;
        return static_cast<uint16_t>((value >> shift) & 0xFFFF);
    }

    return 0;
}

uint32_t PS2Memory::read32(uint32_t address)
{
    if (address & 3)
    {
        throw std::runtime_error("Unaligned 32-bit read at address: 0x" + std::to_string(address));
    }

    if (isGsPrivReg(address))
    {
        if (PS2Memory *const front = ps2FrontOf(this)) // [sa] a side executor's
            return front->read32(address);
        uint32_t off = address & 7;
        const uint32_t regOff = (address - PS2_GS_PRIV_REG_BASE) & ~0x7u;
        if ((regOff == kGsCsrRegOffset && !t_csrNoFence) || regOff == 0x1080u) // [gta-recomp] CSR / SIGLBLID: set by GS work ([sa] t_csrNoFence)
            ps2_render_worker::fence(ps2_render_worker::FenceReason::GsPrivileged);
        if (regOff == kGsCsrRegOffset)
        {
            uint64_t val = gs_regs.csr.load();
            return (uint32_t)(val >> (off * 8));
        }
        uint64_t *reg = gsRegPtr(gs_regs, address);
        if (!reg)
            return 0;
        uint64_t val = *reg;
        return (uint32_t)(val >> (off * 8));
    }

    const bool scratch = isScratchpad(address);
    uint32_t physAddr = translateAddress(address);

    if (scratch)
    {
        return loadScalar<uint32_t>(m_scratchpad, physAddr, PS2_SCRATCHPAD_SIZE, "read32 scratchpad", address);
    }
    if (physAddr < PS2_RAM_SIZE)
    {
        return loadScalar<uint32_t>(m_rdram, physAddr, PS2_RAM_SIZE, "read32 rdram", address);
    }
    uint32_t vuOffset = 0;
    uint32_t vuLimit = 0;
    if (const uint8_t *vuMem = mapVuMemory(physAddr, sizeof(uint32_t), vuOffset, vuLimit))
    {
        return loadScalar<uint32_t>(vuMem, vuOffset, vuLimit, "read32 vu", address);
    }
    else if (isIoRegister(physAddr))
    {
        return readIORegister(physAddr);
    }

    return 0;
}

void ps2SetCsrReadNoFence(bool on) { t_csrNoFence = on; } // [sa] ps2_memory.h

// [gta-recomp] ps2_memory.h: the store on the render worker, after what was posted before it (the entry exists:
// reserveIORegister, so the map is not changed in shape while the game thread reads it)
void PS2Memory::postIORegisterStore(uint32_t address, uint32_t value)
{
    if (!ps2_render_worker::enabled() || ps2_render_worker::onWorker())
    {
        writeIORegister(address, value);
        return;
    }
    ps2_render_worker::post([this, address, value] { m_ioRegisters[address] = value; });
}

uint64_t PS2Memory::read64(uint32_t address)
{
    if (address & 7)
    {
        throw std::runtime_error("Unaligned 64-bit read at address: 0x" + std::to_string(address));
    }

    if (isGsPrivReg(address))
    {
        if (PS2Memory *const front = ps2FrontOf(this)) // [sa] a side executor's
            return front->read64(address);
        const uint32_t regOff = (address - PS2_GS_PRIV_REG_BASE) & ~0x7u;
        if ((regOff == kGsCsrRegOffset && !t_csrNoFence) || regOff == 0x1080u) // [gta-recomp] CSR / SIGLBLID: set by GS work ([sa] t_csrNoFence)
            ps2_render_worker::fence(ps2_render_worker::FenceReason::GsPrivileged);
        if (regOff == kGsCsrRegOffset)
        {
            return gs_regs.csr.load();
        }
        uint64_t *reg = gsRegPtr(gs_regs, address);
        return reg ? *reg : 0;
    }

    const bool scratch = isScratchpad(address);
    uint32_t physAddr = translateAddress(address);

    if (scratch)
    {
        return loadScalar<uint64_t>(m_scratchpad, physAddr, PS2_SCRATCHPAD_SIZE, "read64 scratchpad", address);
    }
    if (physAddr < PS2_RAM_SIZE)
    {
        return loadScalar<uint64_t>(m_rdram, physAddr, PS2_RAM_SIZE, "read64 rdram", address);
    }
    uint32_t vuOffset = 0;
    uint32_t vuLimit = 0;
    if (const uint8_t *vuMem = mapVuMemory(physAddr, sizeof(uint64_t), vuOffset, vuLimit))
    {
        return loadScalar<uint64_t>(vuMem, vuOffset, vuLimit, "read64 vu", address);
    }

    // 64-bit IO read: compose from the two adjacent 32-bit IO register slots
    // to avoid any side-effects from read32 handlers.
    if (isIoRegister(address))
    {
        uint32_t lo = m_ioRegisters.count(address) ? m_ioRegisters[address] : 0u;
        uint32_t hi = m_ioRegisters.count(address + 4) ? m_ioRegisters[address + 4] : 0u;
        return static_cast<uint64_t>(lo) | (static_cast<uint64_t>(hi) << 32);
    }
    return (uint64_t)read32(address) | ((uint64_t)read32(address + 4) << 32);
}

__m128i PS2Memory::read128(uint32_t address)
{
    if (address & 15)
    {
        throw std::runtime_error("Unaligned 128-bit read at address: 0x" + std::to_string(address));
    }

    const bool scratch = isScratchpad(address);
    uint32_t physAddr = translateAddress(address);

    if (scratch)
    {
        inRange(physAddr, sizeof(__m128i), PS2_SCRATCHPAD_SIZE, "read128 scratchpad", address);
        return _mm_loadu_si128(reinterpret_cast<__m128i *>(&m_scratchpad[physAddr]));
    }
    if (physAddr < PS2_RAM_SIZE)
    {
        inRange(physAddr, sizeof(__m128i), PS2_RAM_SIZE, "read128 rdram", address);
        return _mm_loadu_si128(reinterpret_cast<__m128i *>(&m_rdram[physAddr]));
    }
    uint32_t vuOffset = 0;
    uint32_t vuLimit = 0;
    if (const uint8_t *vuMem = mapVuMemory(physAddr, sizeof(__m128i), vuOffset, vuLimit))
    {
        inRange(vuOffset, sizeof(__m128i), vuLimit, "read128 vu", address);
        return _mm_loadu_si128(reinterpret_cast<const __m128i *>(vuMem + vuOffset));
    }

    // 128-bit reads are primarily for quad-word loads in the EE, which are only valid for RAM areas
    // Return zeroes for unsupported areas
    return _mm_setzero_si128();
}

void PS2Memory::write8(uint32_t address, uint8_t value)
{
    const bool scratch = isScratchpad(address);
    uint32_t physAddr = translateAddress(address);

    if (scratch)
    {
        m_scratchpad[physAddr] = value;
    }
    else if (physAddr < PS2_RAM_SIZE)
    {
        m_rdram[physAddr] = value;
    }
    else
    {
        uint32_t vuOffset = 0;
        uint32_t vuLimit = 0;
        if (uint8_t *vuMem = mapVuMemory(physAddr, sizeof(uint8_t), vuOffset, vuLimit))
        {
            (void)vuLimit;
            vuMem[vuOffset] = value;
            if (vuMem == m_vu0Code)
                markVU0CodeModified();
            else if (vuMem == m_vu1Code)
                markVU1CodeModified();
            return;
        }
    }
    if (isIoRegister(physAddr))
    {
        // IO registers - handle byte writes by modifying the appropriate byte in the word
        uint32_t regAddr = physAddr & ~0x3;
        uint32_t shift = (physAddr & 3) * 8;
        uint32_t mask = ~(0xFF << shift);
        uint32_t newValue = (m_ioRegisters[regAddr] & mask) | ((uint32_t)value << shift);
        writeIORegister(regAddr, newValue);
    }
}

void PS2Memory::write16(uint32_t address, uint16_t value)
{
    if (address & 1)
    {
        throw std::runtime_error("Unaligned 16-bit write at address: 0x" + std::to_string(address));
    }

    const bool scratch = isScratchpad(address);
    uint32_t physAddr = translateAddress(address);

    if (scratch)
    {
        storeScalar<uint16_t>(m_scratchpad, physAddr, PS2_SCRATCHPAD_SIZE, value, "write16 scratchpad", address);
    }
    else if (physAddr < PS2_RAM_SIZE)
    {
        storeScalar<uint16_t>(m_rdram, physAddr, PS2_RAM_SIZE, value, "write16 rdram", address);
    }
    else
    {
        uint32_t vuOffset = 0;
        uint32_t vuLimit = 0;
        if (uint8_t *vuMem = mapVuMemory(physAddr, sizeof(uint16_t), vuOffset, vuLimit))
        {
            storeScalar<uint16_t>(vuMem, vuOffset, vuLimit, value, "write16 vu", address);
            if (vuMem == m_vu0Code)
                markVU0CodeModified();
            else if (vuMem == m_vu1Code)
                markVU1CodeModified();
            return;
        }
    }
    if (isIoRegister(physAddr))
    {
        uint32_t regAddr = physAddr & ~0x3;
        uint32_t shift = (physAddr & 2) * 8;
        uint32_t mask = ~(0xFFFF << shift);
        uint32_t newValue = (m_ioRegisters[regAddr] & mask) | ((uint32_t)value << shift);
        writeIORegister(regAddr, newValue);
    }
}

void PS2Memory::write32(uint32_t address, uint32_t value)
{
    if (address & 3)
    {
        throw std::runtime_error("Unaligned 32-bit write at address: 0x" + std::to_string(address));
    }

    if (isGsPrivReg(address))
    {
        if (PS2Memory *const front = ps2FrontOf(this)) // [sa] a side executor's
            return front->write32(address, value);
        uint32_t off = address & 7;
        const uint32_t regOff = (address - PS2_GS_PRIV_REG_BASE) & ~0x7u;
        if (regOff == kGsCsrRegOffset)
        {
            ps2_render_worker::fence(ps2_render_worker::FenceReason::GsPrivileged); // [gta-recomp] after the GS work's own bits
            // CSR: bits 0..1 of the low dword are write-one-to-clear status bits.
            // Done as a single atomic RMW -- see writeCsrHalf's comment.
            writeCsrHalf(gs_regs.csr, off, value);
        }
        else if (uint64_t *reg = gsRegPtr(gs_regs, address))
        {
            uint64_t mask = 0xFFFFFFFFULL << (off * 8);
            uint64_t newVal = (*reg & ~mask) | ((uint64_t)value << (off * 8));
            *reg = newVal;
        }
        return;
    }

    const bool scratch = isScratchpad(address);
    uint32_t physAddr = translateAddress(address);

    if (scratch)
    {
        storeScalar<uint32_t>(m_scratchpad, physAddr, PS2_SCRATCHPAD_SIZE, value, "write32 scratchpad", address);
    }
    else if (physAddr < PS2_RAM_SIZE)
    {
        // Check if this might be code modification
        markModified(address, 4);

        storeScalar<uint32_t>(m_rdram, physAddr, PS2_RAM_SIZE, value, "write32 rdram", address);
    }
    else
    {
        uint32_t vuOffset = 0;
        uint32_t vuLimit = 0;
        if (uint8_t *vuMem = mapVuMemory(physAddr, sizeof(uint32_t), vuOffset, vuLimit))
        {
            storeScalar<uint32_t>(vuMem, vuOffset, vuLimit, value, "write32 vu", address);
            if (vuMem == m_vu0Code)
                markVU0CodeModified();
            else if (vuMem == m_vu1Code)
                markVU1CodeModified();
            return;
        }
    }
    if (isIoRegister(physAddr))
    {
        writeIORegister(physAddr, value);
    }
}

void PS2Memory::write64(uint32_t address, uint64_t value)
{
    if (address & 7)
    {
        throw std::runtime_error("Unaligned 64-bit write at address: 0x" + std::to_string(address));
    }

    if (isGsPrivReg(address))
    {
        if (PS2Memory *const front = ps2FrontOf(this)) // [sa] a side executor's
            return front->write64(address, value);
        const uint32_t regOff = (address - PS2_GS_PRIV_REG_BASE) & ~0x7u;
        if (regOff == kGsCsrRegOffset)
        {
            ps2_render_worker::fence(ps2_render_worker::FenceReason::GsPrivileged); // [gta-recomp] after the GS work's own bits
            // CSR: bits 0..1 are write-one-to-clear status bits. Done as a single
            // atomic RMW -- see writeCsrFull's comment.
            writeCsrFull(gs_regs.csr, value);
        }
        else if (uint64_t *reg = gsRegPtr(gs_regs, address))
        {
            *reg = value;
        }
        return;
    }

    const bool scratch = isScratchpad(address);
    uint32_t physAddr = translateAddress(address);

    if (scratch)
    {
        storeScalar<uint64_t>(m_scratchpad, physAddr, PS2_SCRATCHPAD_SIZE, value, "write64 scratchpad", address);
    }
    else if (physAddr < PS2_RAM_SIZE)
    {
        markModified(address, 8);
        storeScalar<uint64_t>(m_rdram, physAddr, PS2_RAM_SIZE, value, "write64 rdram", address);
    }
    else
    {
        uint32_t vuOffset = 0;
        uint32_t vuLimit = 0;
        if (uint8_t *vuMem = mapVuMemory(physAddr, sizeof(uint64_t), vuOffset, vuLimit))
        {
            storeScalar<uint64_t>(vuMem, vuOffset, vuLimit, value, "write64 vu", address);
            if (vuMem == m_vu0Code)
                markVU0CodeModified();
            else if (vuMem == m_vu1Code)
                markVU1CodeModified();
            return;
        }
    }
    if (isIoRegister(physAddr))
    {
        write32(address, (uint32_t)value);
        write32(address + 4, (uint32_t)(value >> 32));
    }
}

void PS2Memory::write128(uint32_t address, __m128i value)
{
    if (address & 15)
    {
        throw std::runtime_error("Unaligned 128-bit write at address: 0x" + std::to_string(address));
    }

    const bool scratch = isScratchpad(address);
    uint32_t physAddr = translateAddress(address);

    if (!scratch && physAddr == 0x10004000u) // VIF0_FIFO
    {
        alignas(16) uint8_t fifoData[16];
        _mm_storeu_si128(reinterpret_cast<__m128i *>(fifoData), value);
        processVIF0Data(fifoData, sizeof(fifoData));
        return;
    }
    if (!scratch && physAddr == 0x10005000u) // VIF1_FIFO
    {
        if (ps2_render_worker::enabled()) // [gta-recomp] in order with the chains on the render worker
        {
            if (ps2SideMuted(this)) // [sa]
                return;
            g_renderWorkerNeedsDrain = true;
            ps2_render_worker::post([self = ps2FrontOf(this) ? ps2FrontOf(this) : this, value] // [sa] a side executor's go to the main memory
                                    {
                alignas(16) uint8_t fifoData[16];
                _mm_storeu_si128(reinterpret_cast<__m128i *>(fifoData), value);
                self->processVIF1Data(fifoData, sizeof(fifoData)); });
            return;
        }
        alignas(16) uint8_t fifoData[16];
        _mm_storeu_si128(reinterpret_cast<__m128i *>(fifoData), value);
        processVIF1Data(fifoData, sizeof(fifoData));
        return;
    }

    if (scratch)
    {
        inRange(physAddr, sizeof(__m128i), PS2_SCRATCHPAD_SIZE, "write128 scratchpad", address);
        _mm_storeu_si128(reinterpret_cast<__m128i *>(&m_scratchpad[physAddr]), value);
    }
    else if (physAddr < PS2_RAM_SIZE)
    {
        markModified(address, 16);
        inRange(physAddr, sizeof(__m128i), PS2_RAM_SIZE, "write128 rdram", address);
        _mm_storeu_si128(reinterpret_cast<__m128i *>(&m_rdram[physAddr]), value);
    }
    else
    {
        uint32_t vuOffset = 0;
        uint32_t vuLimit = 0;
        if (uint8_t *vuMem = mapVuMemory(physAddr, sizeof(__m128i), vuOffset, vuLimit))
        {
            inRange(vuOffset, sizeof(__m128i), vuLimit, "write128 vu", address);
            _mm_storeu_si128(reinterpret_cast<__m128i *>(vuMem + vuOffset), value);
            if (vuMem == m_vu0Code)
                markVU0CodeModified();
            else if (vuMem == m_vu1Code)
                markVU1CodeModified();
            return;
        }
    }
    if (isIoRegister(physAddr))
    {
        // Non-RAM 128-bit stores are modeled as two 64-bit stores.
        uint64_t lo = _mm_extract_epi64(value, 0);
        uint64_t hi = _mm_extract_epi64(value, 1);

        write64(address, lo);
        write64(address + 8, hi);
    }
}

bool PS2Memory::writeIORegister(uint32_t address, uint32_t value)
{
    finishForRegister(address); // [gta-recomp] the VIF1 (GIF) channel: its walk done and completed first
    size_t timerIndex = 0u;
    uint32_t timerOffset = 0u;
    if (decodeEeTimerRegister(address, timerIndex, timerOffset))
    {
        EeTimer &timer = m_eeTimers[timerIndex];
        switch (timerOffset)
        {
        case kEeTimerCountOffset:
            timer.count = value & 0xFFFFu;
            timer.clockRemainder = 0u;
            break;
        case kEeTimerModeOffset:
        {
            const uint32_t previousMode = timer.mode;
            const uint32_t status = (previousMode & kEeTimerModeStatusMask) & ~(value & kEeTimerModeStatusMask);
            timer.mode = (value & kEeTimerModeConfigMask) | status;
            if (((previousMode ^ timer.mode) & (kEeTimerModeClksMask | kEeTimerModeCue)) != 0u)
            {
                timer.clockRemainder = 0u;
            }
            break;
        }
        case kEeTimerCompareOffset:
            timer.compare = value & 0xFFFFu;
            break;
        case kEeTimerHoldOffset:
            timer.hold = value & 0xFFFFu;
            break;
        default:
            return false;
        }
        return true;
    }

    renderFenceIo(address); // [gta-recomp]
    if (isGsPrivReg(address))
    {
        ps2_render_worker::fence(ps2_render_worker::FenceReason::GsPrivileged); // [gta-recomp]
        // NB: unreachable from write8/16/32/64 today since those all funnel IO
        // register writes through addresses in PS2_IO_BASE's range, which is
        // disjoint from PS2_GS_PRIV_REG_BASE; kept correct for direct callers.
        m_ioRegisters[address] = value;
        const uint32_t off = address & 7u;
        const uint32_t regOff = (address - PS2_GS_PRIV_REG_BASE) & ~0x7u;
        if (regOff == kGsCsrRegOffset)
        {
            writeCsrHalf(gs_regs.csr, off, value);
        }
        else if (uint64_t *reg = gsRegPtr(gs_regs, address))
        {
            const uint64_t mask = 0xFFFFFFFFull << (off * 8u);
            *reg = (*reg & ~mask) | (static_cast<uint64_t>(value) << (off * 8u));
        }
        m_gsWriteCount.fetch_add(1, std::memory_order_relaxed);
        return true;
    }

    if (address >= 0x10002000 && address <= 0x10002030)
    {
        if (address == 0x10002010)
        {
            m_ioRegisters[address] = value & ~(1u << 31);
            if (value & (1u << 30))
            {
                m_ioRegisters[0x10002000] = 0;
                m_ioRegisters[0x10002020] = 0;
                m_ioRegisters[0x10002030] = 0;
            }
        }
        else
        {
            m_ioRegisters[address] = value;
        }
        return true;
    }

    if (address == 0x1000E010u)
    {
        const uint32_t current = m_ioRegisters.count(address) ? m_ioRegisters[address] : 0u;
        uint32_t status = current & 0x3FFu;
        uint32_t mask = (current >> 16) & 0x3FFu;

        // D_STAT low bits are W1C status, high bits [16..25] toggle masks on write-one.
        status &= ~(value & 0x3FFu);
        mask ^= ((value >> 16) & 0x3FFu);

        uint32_t next = (current & ~((0x3FFu) | (0x3FFu << 16) | (1u << 31)));
        next |= status | (mask << 16);
        if ((status & mask) != 0u)
            next |= (1u << 31);
        m_ioRegisters[address] = next;
        return true;
    }

    m_ioRegisters[address] = value;

    if (address >= 0x10003C00u && address < 0x10003E00u)
    {
        m_vifWriteCount.fetch_add(1, std::memory_order_relaxed);

        switch (address)
        {
        case 0x10003C10u:     // VIF1_FBRST
            if (value & 0x1u) // RST
            {
                const bool wasPath3Masked = m_path3Masked;
                std::memset(&vif1_regs, 0, sizeof(vif1_regs));
                m_vif1PendingPath2ImageQwc = 0u;
                m_vif1PendingPath2DirectHl = false;
                m_vif1DirectRemainQwc = 0u;
                m_path3Masked = false;
                if (wasPath3Masked)
                    flushMaskedPath3Packets();
            }
            if (value & 0x8u) // STC
            {
                vif1_regs.stat &= ~((1u << 8) | (1u << 9) | (1u << 10) | (1u << 11) | (1u << 12) | (1u << 13));
            }
            break;
        case 0x10003C30u:
            vif1_regs.mark = value & 0xFFFFu;
            vif1_regs.stat &= ~(1u << 6); // clear MRK flag on CPU write
            break;
        case 0x10003C40u:
            vif1_regs.cycle = value & 0xFFFFu;
            break;
        case 0x10003C50u:
            vif1_regs.mode = value & 0x3u;
            break;
        case 0x10003C60u:
            vif1_regs.num = value & 0xFFu;
            break;
        case 0x10003C70u:
            vif1_regs.mask = value;
            break;
        case 0x10003C80u:
            vif1_regs.code = value;
            break;
        case 0x10003C90u:
            vif1_regs.itops = value & 0x3FFu;
            break;
        case 0x10003CA0u:
            vif1_regs.base = value & 0x3FFu;
            break;
        case 0x10003CB0u:
            vif1_regs.ofst = value & 0x3FFu;
            break;
        case 0x10003CC0u:
            vif1_regs.tops = value & 0x3FFu;
            break;
        case 0x10003CD0u:
            vif1_regs.itop = value & 0x3FFu;
            break;
        case 0x10003CE0u:
            vif1_regs.top = value & 0x3FFu;
            break;
        default:
            break;
        }

        return true;
    }

    if (address >= 0x10003800u && address < 0x10003A00u)
    {
        m_vifWriteCount.fetch_add(1, std::memory_order_relaxed);
        return true;
    }

    if (address >= 0x10008000 && address < 0x1000F000)
    {
        if ((address & 0xFF) == 0x00 && (value & 0x100))
        {
            ps2perf::PhaseScope renderTime(ps2perf::Phase::Render); // [gta-recomp]
            const auto dctrlIt = m_ioRegisters.find(0x1000E000u);
            const bool dmacEnabled = (dctrlIt == m_ioRegisters.end()) || ((dctrlIt->second & 0x1u) != 0u);
            if (!dmacEnabled)
            {
                return true;
            }

            const uint32_t channelBase = address & 0xFFFFFF00;
            const uint32_t madr = m_ioRegisters[channelBase + 0x10];
            const uint32_t qwc = m_ioRegisters[channelBase + 0x20];
            {
                static const bool trace = std::getenv("PS2X_TRACE_VIF") != nullptr; // [gta-recomp]
                static int reported = 0;
                const uint32_t tadr = m_ioRegisters[channelBase + 0x30];
                static uint32_t rangeLo = 0, rangeHi = 0;
                static const bool rangeSet = [] {
                    const char *e = std::getenv("PS2X_TRACE_DMA_RANGE");
                    return e && std::sscanf(e, "%x,%x", &rangeLo, &rangeHi) == 2;
                }();
                static int rangeReported = 0;
                if (rangeSet && ((madr >= rangeLo && madr < rangeHi) || (tadr >= rangeLo && tadr < rangeHi)) && rangeReported++ < 60)
                    std::fprintf(stderr, "[dma-range] start ch=0x%08x chcr=0x%08x madr=0x%08x tadr=0x%08x qwc=%u\n", channelBase, value, madr,
                                 tadr, qwc);
                if (trace && (((madr | tadr) & 0x80000000u) != 0u) && reported++ < 40)
                    std::fprintf(stderr, "[dma] start ch=0x%08x chcr=0x%08x madr=0x%08x tadr=0x%08x qwc=%u\n", channelBase, value, madr, tadr, qwc);
            }
            m_dmaStartCount.fetch_add(1, std::memory_order_relaxed);

            if (tryProcessScratchpadDma(channelBase, value))
            {
                return true;
            }

            if ((channelBase == 0x1000A000u || channelBase == 0x10009000u || channelBase == 0x10008000u) && (m_gsVRAM || channelBase == 0x10008000u))
            {
                auto enqueueTransfer = [&](uint32_t srcAddr, uint32_t qwCount)
                {
                    if (qwCount == 0)
                        return;
                    const bool scratch = isScratchpad(srcAddr);
                    PendingTransfer pt;
                    pt.fromScratchpad = scratch;
                    pt.srcAddr = srcAddr;
                    pt.qwc = qwCount;
                    if (channelBase == 0x1000A000u)
                        m_pendingGifTransfers.push_back(pt);
                    else if (channelBase == 0x10009000u)
                        m_pendingVif1Transfers.push_back(pt);
                    else if (channelBase == 0x10008000u)
                        m_pendingVif0Transfers.push_back(pt);
                };

                uint32_t chcr = value;
                uint32_t mode = (chcr >> 2) & 0x3;

                if (mode == 0 && qwc > 0)
                {
                    enqueueTransfer(madr, qwc);
                }
                else if (mode == 1)
                {
                    // [gta-recomp] the walk as a function of the channel's registers (ChainWalk), so that it can run on
                    // the chain walk thread (PS2X_CHAIN_ASYNC, above) as well as here
                    ChainWalk walkState;
                    walkState.channelBase = channelBase;
                    walkState.chcr = chcr;
                    walkState.tagAddr = m_ioRegisters[channelBase + 0x30];
                    walkState.asr0 = m_ioRegisters[channelBase + 0x40];
                    walkState.asr1 = m_ioRegisters[channelBase + 0x50];
                    auto walkChain = [this](ChainWalk &w)
                    {
                    const uint32_t channelBase = w.channelBase;
                    uint32_t &chcr = w.chcr;
                    uint32_t &tagAddr = w.tagAddr;
                    uint32_t &asr0 = w.asr0;
                    uint32_t &asr1 = w.asr1;
                    uint32_t asp = (chcr >> 4) & 0x3u;
                    const bool tieEnabled = (chcr & (1u << 7)) != 0u;
                    // [gta-recomp] Was 4096: VCS kicks one VIF1 chain per frame with a CALL/RET pair per model, and
                    // views over the city exceed that - the tail of the chain (peds, vehicles, the HUD) was dropped, so
                    // they flickered out in busy views. Hardware has no limit; this only stops a corrupt looping chain.
                    static const int kMaxChainTags = std::getenv("PS2X_DMA_MAX_TAGS") ? std::atoi(std::getenv("PS2X_DMA_MAX_TAGS")) : (1 << 20);
                    // [gta-recomp] Reuse a chain buffer from earlier transfers: VCS's per-frame VIF1 chain gathers
                    // several MB; a fresh vector each time cost reallocation copies and OS page frees (~5% of a frame).
                    // (the render worker hands them back through its own pool)
                    // [gta-recomp] sized from the last chain (reserved once, not grown by reallocation)
                    static size_t lastChainBytes = 0;
                    static size_t lastGifBytes = 0; // [sa] (two walks of one channel never run at once)
                    const size_t wantBytes = channelBase == 0x10009000u ? lastChainBytes : w.gifAsync ? lastGifBytes : 0u;
                    std::vector<uint8_t> chainBuf = ps2_render_worker::enabled() ? ps2_render_worker::takeBuffer(wantBytes) : takeChainBuffer();
                    if (chainBuf.capacity() < wantBytes)
                        chainBuf.reserve(wantBytes + wantBytes / 4u);

                    auto appendData = [&](uint32_t srcAddr, uint32_t qwCount)
                    {
                        const uint64_t bytes64 = static_cast<uint64_t>(qwCount) * 16ull;
                        uint32_t bytes = (bytes64 > 0xFFFFFFFFull) ? 0xFFFFFFFFu : static_cast<uint32_t>(bytes64);
                        const bool scratch = isScratchpad(srcAddr);
                        uint32_t src = 0;
                        src = translateAddress(srcAddr);
                        const uint8_t *base2;
                        uint32_t maxSz2;
                        if (scratch)
                        {
                            base2 = m_scratchpad;
                            maxSz2 = PS2_SCRATCHPAD_SIZE;
                        }
                        else
                        {
                            base2 = m_rdram;
                            maxSz2 = PS2_RAM_SIZE;
                        }

                        while (bytes > 0)
                        {
                            if (src >= maxSz2)
                                src = 0;
                            uint32_t chunk = bytes;
                            if (src + chunk > maxSz2)
                                chunk = maxSz2 - src;
                            if (chunk == 0)
                                break;
                            chainBuf.insert(chainBuf.end(), base2 + src, base2 + src + chunk);
                            bytes -= chunk;
                            src += chunk;
                        }
                    };

                    auto appendVifTagData = [&](uint32_t localTagAddr)
                    {
                        uint32_t tagPhys = 0u;
                        const bool tagScratch = isScratchpad(localTagAddr);
                        tagPhys = translateAddress(localTagAddr);

                        const uint8_t *localBase = tagScratch ? m_scratchpad : m_rdram;
                        const uint32_t localMax = tagScratch ? PS2_SCRATCHPAD_SIZE : PS2_RAM_SIZE;
                        if (tagPhys + 16u > localMax)
                            return;

                        // CHCR.TTE sends the DMAtag's upper 64 bits to the channel before
                        // the tag payload. VIF chains use those bytes for two VIFcodes.
                        chainBuf.insert(chainBuf.end(), localBase + tagPhys + 8u, localBase + tagPhys + 16u);
                    };

                    const bool isVifChannel =
                        channelBase == 0x10009000u || channelBase == 0x10008000u;
                    const bool transferTagData = isVifChannel && (chcr & 0x40u) != 0u;

                    // [gta-recomp] No tag observer (LCS: VCS's RSL world replay is not installed): nobody asks for the page
                    // generations or the VIF command boundaries, so neither is worked out - the boundaries' parse of every
                    // copied byte (~4% of LCS's game thread in Fort Staunton, 25k tags / 8.8 MB a chain) and the write
                    // watch's fold (~2%). PS2X_CHAIN_BOUNDARIES=1: both always, as before.
                    static const bool alwaysBoundaries = [] {
                        const char *e = std::getenv("PS2X_CHAIN_BOUNDARIES");
                        return e && *e == '1';
                    }();
                    const bool observedChain = channelBase == 0x10009000u && (alwaysBoundaries || w.observe); // [sa] (w.observe)
                    // [gta-recomp] chain images (ChainImageStore): not with an observer (its marks and replays own the chain)
                    // unless it asks for them (LCS's RSL replay: setChainImagesWithObserver) - then never inside a marked packet
                    const bool chainImages = channelBase == 0x10009000u && (!observedChain || ps2chain::chainImagesWithObserver()) &&
                                             chainImagesEnabled() && !w.noImages; // [gta-recomp] (PS2X_CHAIN_ASYNC=verify)
                    if ((observedChain || chainImages) && ps2writewatch::enabled() && !ps2FrontOf(this)) // [gta-recomp] the pages written since the last chain (runtime/ps2_write_watch.h)
                        ps2writewatch::beginKick(); // [sa] (ChainImageStore::intern asks for the pages it needs; an observer that reads generations: watchEverything)
                    if (chainImages) // [gta-recomp] a new kick: images found current in the last one are checked again
                    {
                        chainImageStore().unwatched = ps2FrontOf(this) != nullptr; // [sa]
                        chainImageStore().beginKick();
                    }
                    int tagsProcessed = 0;
                    uint32_t lastTagUpper = (chcr >> 16) & 0xFFFFu;
                    // [gta-recomp] CALLed packets as segments of the flattened stream (runtime/ps2_hle_survey.h)
                    const bool trackSegments = channelBase == 0x10009000u && ps2hle::surveyEnabled();
                    std::vector<ps2hle::ChainSegment> segments;
                    size_t openSegments[2] = {};
                    int openDepth = 0;
                    // [gta-recomp] chain observer: a marked CALL waiting for its RET - where the MARK qword's length word is,
                    // where the packet's bytes start, the ASR depth the RET returns to
                    struct OpenMark
                    {
                        bool open = false;
                        size_t lengthAt = 0, begin = 0;
                        uint32_t depth = 0;
                    } openMark;
                    VifBoundaries vifAt;       // [gta-recomp] command boundaries in what is copied so far
                    if (channelBase == 0x10009000u) // [sa] (a GIF chain's walk may run beside a VIF1 chain's, which writes both)
                        vifAt.cycle = g_chainCycle;
                    const bool cycleKnown = channelBase == 0x10009000u && g_chainCycleKnown; // [sa]
                    size_t vifParsed = 0;
                    auto vifSync = [&]() {
                        vifAt.feed(chainBuf.data() + vifParsed, chainBuf.size() - vifParsed);
                        vifParsed = chainBuf.size();
                        return vifAt.remain == 0u;
                    };
                    size_t refLengthAt = 0; // a marked REF's length word, zeroed if its payload ends inside a command
                    auto appendMark = [&](uint32_t imm, uint32_t units)
                    {
                        uint32_t mark[4]; // [sa] runtime/ps2_chain_mark.h
                        ps2chain::markQword(imm, units, mark);
                        const auto *bytes = reinterpret_cast<const uint8_t *>(mark);
                        chainBuf.insert(chainBuf.end(), bytes, bytes + sizeof(mark));
                    };

                    while (tagsProcessed < kMaxChainTags)
                    {
                        const uint32_t currentTagAddr = tagAddr;
                        const uint32_t flatOffset = static_cast<uint32_t>(chainBuf.size()); // [gta-recomp] chain observer
                        const bool tagInSPR = isScratchpad(tagAddr);
                        uint32_t physTag = 0;
                        try
                        {
                            physTag = translateAddress(tagAddr);
                        }
                        catch (...)
                        {
                            break;
                        }
                        const uint8_t *tagBase;
                        uint32_t tagMax;
                        if (tagInSPR)
                        {
                            tagBase = m_scratchpad;
                            tagMax = PS2_SCRATCHPAD_SIZE;
                        }
                        else
                        {
                            tagBase = m_rdram;
                            tagMax = PS2_RAM_SIZE;
                        }
                        if (physTag + 16 > tagMax)
                            break;

                        const uint8_t *tp = tagBase + physTag;
                        uint64_t tag = loadScalar<uint64_t>(tp, 0, 16, "dma chain tag", tagAddr);
                        uint16_t tagQwc = static_cast<uint16_t>(tag & 0xFFFF);
                        uint32_t id = static_cast<uint32_t>((tag >> 28) & 0x7);
                        const bool irq = ((tag >> 31) & 0x1ull) != 0ull;
                        uint32_t addr = static_cast<uint32_t>((tag >> 32) & 0x7FFFFFFF);
                        {
                            static const bool trace = std::getenv("PS2X_TRACE_VIF") != nullptr; // [gta-recomp]
                            static int reported = 0;
                            if (trace && (tag >> 63) != 0u && reported++ < 40)
                                std::fprintf(stderr, "[dma] ch=0x%08x tag id=%u qwc=%u SPR addr=0x%08x (tag at 0x%08x)\n", channelBase, id,
                                             tagQwc, static_cast<uint32_t>(tag >> 32), tagAddr);
                        }
                        lastTagUpper = static_cast<uint32_t>((tag >> 16) & 0xFFFFu);
                        ++tagsProcessed;

                        uint32_t dataAddr = 0;
                        bool hasPayload = (tagQwc > 0);
                        bool endChain = false;
                        bool callPushed = false, retPopped = false; // [gta-recomp] chain observer

                        switch (id)
                        {
                        case 0:
                            dataAddr = addr;
                            tagAddr = tagAddr + 16;
                            endChain = true;
                            break;
                        case 1:
                            dataAddr = tagAddr + 16;
                            tagAddr = dataAddr + static_cast<uint32_t>(tagQwc) * 16u;
                            break;
                        case 2:
                            dataAddr = tagAddr + 16;
                            tagAddr = addr;
                            break;
                        case 3:
                        case 4:
                            dataAddr = addr;
                            tagAddr = tagAddr + 16;
                            break;
                        case 5:
                            dataAddr = tagAddr + 16;
                            {
                                const uint32_t retAddr = dataAddr + static_cast<uint32_t>(tagQwc) * 16u;
                                if (asp == 0u)
                                {
                                    asr0 = retAddr;
                                    asp = 1u;
                                    callPushed = true;
                                }
                                else if (asp == 1u)
                                {
                                    asr1 = retAddr;
                                    asp = 2u;
                                    callPushed = true;
                                }
                            }
                            tagAddr = addr;
                            break;
                        case 6:
                            dataAddr = tagAddr + 16;
                            if (asp == 2u)
                            {
                                tagAddr = asr1;
                                asp = 1u;
                                retPopped = true;
                            }
                            else if (asp == 1u)
                            {
                                tagAddr = asr0;
                                asp = 0u;
                                retPopped = true;
                            }
                            else
                            {
                                endChain = true;
                            }
                            break;
                        case 7:
                            dataAddr = tagAddr + 16;
                            endChain = true;
                            break;
                        default:
                            hasPayload = false;
                            endChain = true;
                            break;
                        }

                        // [gta-recomp] a pixel REF (NOP or FLUSHE, then a DIRECT / DIRECTHL of exactly its payload): interned
                        GSImageBytes *chainImage = nullptr;
                        uint32_t chainImageCode = 0u;
                        if (chainImages && transferTagData && id == 3u && hasPayload && tagQwc >= 32u && !isScratchpad(dataAddr) &&
                            !openMark.open) // [gta-recomp] (a marked packet's bytes are recorded / replayed as they are)
                        {
                            const uint64_t upper = loadScalar<uint64_t>(tp, 8, 16, "dma tag hi", currentTagAddr);
                            const uint32_t first = static_cast<uint32_t>(upper), second = static_cast<uint32_t>(upper >> 32);
                            const uint32_t firstOp = (first >> 24) & 0x7Fu, secondOp = (second >> 24) & 0x7Fu;
                            const uint32_t phys = translateAddress(dataAddr);
                            if ((firstOp == 0x00u || firstOp == 0x10u) /* NOP, FLUSHE */ && (first & 0x80000000u) == 0u &&
                                (secondOp == 0x50u || secondOp == 0x51u) && (second & 0x80000000u) == 0u && (second & 0xFFFFu) == tagQwc &&
                                phys + uint64_t(tagQwc) * 16u <= PS2_RAM_SIZE)
                            {
                                chainImage = chainImageStore().intern(m_rdram, phys, static_cast<uint32_t>(tagQwc) * 16u);
                                chainImageCode = (ps2chain::kVifChainImage << 24) | (secondOp == 0x51u ? 0x10000u : 0u) | tagQwc;
                                const uint8_t *firstBytes = reinterpret_cast<const uint8_t *>(&first);
                                if (w.noteImages) // [sa]
                                    w.images.push_back({chainBuf.size(), second, chainImage});
                                chainBuf.insert(chainBuf.end(), firstBytes, firstBytes + 4u);
                                const uint8_t *code = reinterpret_cast<const uint8_t *>(&chainImageCode);
                                chainBuf.insert(chainBuf.end(), code, code + 4u);
                                const uint64_t pointer = reinterpret_cast<uintptr_t>(chainImage);
                                const uint8_t *pointerBytes = reinterpret_cast<const uint8_t *>(&pointer);
                                chainBuf.insert(chainBuf.end(), pointerBytes, pointerBytes + 8u);
                            }
                        }
                        if (transferTagData && !chainImage)
                            appendVifTagData(currentTagAddr);

                        // [gta-recomp] chain observers (runtime/ps2_chain_observer.h); one may mark a REF's payload or a
                        // CALL's packet with a MARK whose handler does its work (not inside a marked packet)
                        uint32_t replace = 0u;
                        if (channelBase == 0x10009000u && w.observe) // [sa] (was: whenever an observer is installed)
                            replace = ps2chain::notifyTag(currentTagAddr, id, addr, hasPayload ? dataAddr : 0u, hasPayload ? tagQwc : 0u,
                                                          loadScalar<uint64_t>(tp, 8, 16, "dma tag hi", currentTagAddr), flatOffset,
                                                          tagsProcessed == 1);
                        // [gta-recomp] a MARK only where the interpreter runs it: at a VIF command boundary (VifBoundaries)
                        const bool atBoundary = observedChain ? vifSync() : true; // [gta-recomp] (observedChain)
                        { // PS2X_CHAIN_LOG_REFUSED=<n>: marks the observer asked for and the walker did not make
                            static const long logRefused = std::getenv("PS2X_CHAIN_LOG_REFUSED") ? std::atol(std::getenv("PS2X_CHAIN_LOG_REFUSED")) : 0;
                            static long refusedLogged = 0;
                            if (replace && (!transferTagData || openMark.open || !atBoundary) && refusedLogged < logRefused)
                            {
                                ++refusedLogged;
                                std::fprintf(stderr, "[chain] refused mark: tag@0x%08x id=%u target=0x%08x asp=%u: %s\n", currentTagAddr, id, addr, asp,
                                             !transferTagData ? "no TTE" : openMark.open ? "inside a marked packet" : "inside a VIF command");
                            }
                        }
                        if (!transferTagData || openMark.open || !atBoundary || !cycleKnown) // [sa] (cycleKnown)
                            replace = 0u;
                        const bool skip = (replace & ps2chain::kSkipWithMark) != 0u; // [gta-recomp] none of its bytes
                        if (replace && skip && id == 3u && hasPayload)
                            appendMark(replace, ps2chain::kSkippedLength);
                        else
                        {
                            if (replace && id == 3u && hasPayload)
                            {
                                appendMark(replace, static_cast<uint32_t>(tagQwc) * 2u);
                                refLengthAt = chainBuf.size() - 12u;
                            }
                            if (w.noteSources && hasPayload)
                                w.sources.emplace_back(chainBuf.size(), dataAddr);
                            if (hasPayload && !chainImage) // [gta-recomp] (chain images: the reference instead)
                                appendData(dataAddr, tagQwc);
                            if (replace && id == 3u && hasPayload && !vifSync())
                            {
                                const uint32_t none = 0u; // the payload ends inside a command: no length, the packet path
                                std::memcpy(chainBuf.data() + refLengthAt, &none, sizeof(none));
                            }
                        }
                        if (replace && id == 5u && hasPayload && !vifSync())
                            replace = 0u; // the CALL's own payload ends inside a command
                        if (replace && skip && id == 5u && callPushed)
                        {
                            appendMark(replace, ps2chain::kSkippedLength);
                            --asp; // on at the return address, as if the CALLed packet had returned
                            tagAddr = asp == 0u ? asr0 : asr1;
                        }
                        else if (replace && id == 5u && callPushed)
                        {
                            appendMark(replace, 0u); // the length when its RET comes
                            openMark = {true, chainBuf.size() - 12u, chainBuf.size(), asp - 1u};
                        }
                        else if (id == 6u && retPopped && openMark.open && openMark.depth == asp)
                        {
                            openMark.open = false;
                            const uint32_t units = static_cast<uint32_t>((chainBuf.size() - openMark.begin) / 8u);
                            // a packet ending inside a command keeps no length: the packet path (and never a recording)
                            if (units <= 0x00FFFFFFu && vifSync())
                                std::memcpy(chainBuf.data() + openMark.lengthAt, &units, sizeof(units));
                        }
                        if (trackSegments)
                        {
                            if (id == 5u && openDepth < 2)
                            {
                                openSegments[openDepth++] = segments.size();
                                segments.push_back({static_cast<uint32_t>(chainBuf.size()), static_cast<uint32_t>(chainBuf.size()), addr});
                            }
                            else if (id == 6u && openDepth > 0)
                                segments[openSegments[--openDepth]].end = static_cast<uint32_t>(chainBuf.size());
                        }
                        { // [gta-recomp] PS2X_LOG_MPG_SOURCES=1: each distinct VU1 microcode upload sent as a REF payload
                          // whose DMAtag carries the MPG VIFcode -> "src vu pairs" for tools/vu1_recomp.py
                            static const bool logSources = std::getenv("PS2X_LOG_MPG_SOURCES") != nullptr;
                            if (logSources && channelBase == 0x10009000u && transferTagData && hasPayload && (id == 3u || id == 0u || id == 4u))
                            {
                                const uint64_t upper = loadScalar<uint64_t>(tp, 8, 16, "dma tag hi", currentTagAddr);
                                for (int half = 0; half < 2; ++half)
                                {
                                    const uint32_t code = static_cast<uint32_t>(upper >> (half * 32));
                                    if (((code >> 24) & 0x7Fu) != 0x4Au)
                                        continue;
                                    const uint32_t pairs = ((code >> 16) & 0xFFu) ? ((code >> 16) & 0xFFu) : 256u;
                                    const uint32_t vu = (code & 0xFFFFu) * 8u;
                                    static std::set<std::tuple<uint32_t, uint32_t, uint32_t>> seen;
                                    if (seen.insert({dataAddr, vu, pairs}).second)
                                        std::fprintf(stderr, "[mpg-src] %08x %04x %u\n", dataAddr, vu, pairs);
                                }
                            }
                        }
                        { // [gta-recomp] PS2X_DUMP_CHAIN=<n>: list every tag of the n-th VIF1 chain kick
                            static const long dumpKick = std::getenv("PS2X_DUMP_CHAIN") ? std::atol(std::getenv("PS2X_DUMP_CHAIN")) : -1;
                            static long kickIndex = 0;
                            static uint32_t lastStartTag = 0xFFFFFFFFu;
                            if (dumpKick >= 0 && channelBase == 0x10009000u)
                            {
                                if (tagsProcessed == 1)
                                    ++kickIndex;
                                if (kickIndex == dumpKick)
                                    std::fprintf(stderr, "[chain] tag@0x%08x id=%u qwc=%u addr=0x%08x data=0x%08x upper=%08x %08x\n", currentTagAddr,
                                                 id, tagQwc, addr, dataAddr, static_cast<uint32_t>(loadScalar<uint64_t>(tp, 8, 16, "dma tag hi", currentTagAddr)),
                                                 static_cast<uint32_t>(loadScalar<uint64_t>(tp, 8, 16, "dma tag hi", currentTagAddr) >> 32));
                            }
                            (void)lastStartTag;
                        }
                        { // [gta-recomp] PS2X_TRACE_DMA_RANGE=lo,hi: report chain tags/payloads inside a guest range
                            static uint32_t rangeLo = 0, rangeHi = 0;
                            static const bool rangeSet = [] {
                                const char *e = std::getenv("PS2X_TRACE_DMA_RANGE");
                                return e && std::sscanf(e, "%x,%x", &rangeLo, &rangeHi) == 2;
                            }();
                            static int reported = 0;
                            const bool inRange = (dataAddr >= rangeLo && dataAddr < rangeHi) || (currentTagAddr >= rangeLo && currentTagAddr < rangeHi);
                            if (rangeSet && inRange && hasPayload && reported++ < 200000)
                                std::fprintf(stderr, "[dma-range] ch=0x%08x tag@0x%08x id=%u qwc=%u data=0x%08x\n", channelBase,
                                             currentTagAddr, id, tagQwc, dataAddr);
                        }
                        { // [gta-recomp] PS2X_DMA_HIST=1: VIF1 chain payload quadwords per 1 MB of guest RAM, every 5 s
                            static const bool hist = std::getenv("PS2X_DMA_HIST") != nullptr;
                            static uint64_t qwcByMb[32] = {};
                            static auto last = ps2x::hostNow();
                            if (hist && hasPayload && channelBase == 0x10009000u)
                            {
                                qwcByMb[(dataAddr >> 20) & 31u] += tagQwc;
                                const auto now = ps2x::hostNow();
                                if (now - last > std::chrono::seconds(5))
                                {
                                    last = now;
                                    std::fprintf(stderr, "[dma-hist]");
                                    for (uint32_t mb = 0; mb < 32u; ++mb)
                                        if (qwcByMb[mb])
                                            std::fprintf(stderr, " %02x:%llu", mb, static_cast<unsigned long long>(qwcByMb[mb]));
                                    std::fprintf(stderr, "\n");
                                    std::memset(qwcByMb, 0, sizeof(qwcByMb));
                                }
                            }
                        }
                        if (channelBase == 0x10009000u) // [gta-recomp] PS2X_CHAIN_CENSUS, chain observer
                        {
                            if (chainCensus())
                                censusTag(currentTagAddr, id, hasPayload ? dataAddr : 0u, hasPayload ? tagQwc : 0u, tagsProcessed == 1);
                        }
                        if (irq && tieEnabled)
                            endChain = true;
                        if (endChain)
                            break;
                    }
                    if (channelBase == 0x10009000u)
                        ps2perf::add(ps2perf::Counter::DmaTags, static_cast<uint64_t>(tagsProcessed)); // [gta-recomp]
                    if (chainImages) // [gta-recomp] PS2X_HW_UPSTATS=1: chain images every 5 s
                    {
                        static const bool stats = std::getenv("PS2X_HW_UPSTATS") != nullptr;
                        static auto last = ps2x::hostNow();
                        if (stats && ps2x::hostNow() - last > std::chrono::seconds(5))
                        {
                            last = ps2x::hostNow();
                            ChainImageStore &s = chainImageStore();
                            std::fprintf(stderr, "[chain] images: %llu reused (%llu already checked in their kick), %llu copied; %zu kept (%zu KB)%s; verify: %llu compared, %llu differed\n",
                                         (unsigned long long)s.reused, (unsigned long long)s.memo, (unsigned long long)s.made, s.byRange.size(), s.bytes >> 10,
                                         ps2writewatch::enabled() ? "" : " (no write watch: by hash)", (unsigned long long)s.verified,
                                         (unsigned long long)s.differed);
                            s.reused = s.made = s.memo = 0;
                        }
                    }
                    if (observedChain) // [gta-recomp] the write cycle the next chain starts with
                    {
                        vifSync();
                        g_chainCycle = vifAt.cycle;
                        g_chainCycleKnown = true;
                    }
                    else if (channelBase == 0x10009000u)
                        g_chainCycleKnown = false; // [sa]
                    static const bool dmaHist = std::getenv("PS2X_DMA_HIST") != nullptr; // [gta-recomp] once, not per chain
                    if (dmaHist && channelBase == 0x10009000u)
                    {
                        static int maxTags = 0, chains = 0;
                        static uint64_t sumTags = 0;
                        static auto lastTags = ps2x::hostNow();
                        maxTags = std::max(maxTags, tagsProcessed);
                        sumTags += static_cast<uint64_t>(tagsProcessed);
                        ++chains;
                        if (ps2x::hostNow() - lastTags > std::chrono::seconds(5))
                        {
                            lastTags = ps2x::hostNow();
                            std::fprintf(stderr, "[dma-tags] %d VIF1 chains, avg %llu tags, max %d\n", chains,
                                         static_cast<unsigned long long>(sumTags / std::max(chains, 1)), maxTags);
                            maxTags = chains = 0;
                            sumTags = 0;
                        }
                    }
                    if (tagsProcessed >= kMaxChainTags)
                    {
                        static int reported = 0;
                        if (reported++ < 8)
                            std::fprintf(stderr, "[dma] chain on 0x%08x stopped after %d tags (tag at 0x%08x)\n", channelBase,
                                         tagsProcessed, tagAddr);
                    }

                    chcr = (chcr & ~(0x3u << 4)) | ((asp & 0x3u) << 4);
                    chcr = (chcr & 0x0000FFFFu) | (lastTagUpper << 16);
                    if (channelBase == 0x10009000u) // [gta-recomp] the size the next VIF1 chain's buffer is taken / reserved for
                        lastChainBytes = chainBuf.size();
                    else if (channelBase == 0x1000A000u) // [sa]
                        lastGifBytes = chainBuf.size();
                    if (trackSegments)
                    {
                        while (openDepth > 0) // a packet that never returned runs to the end
                            segments[openSegments[--openDepth]].end = static_cast<uint32_t>(chainBuf.size());
                        w.segments = std::move(segments);
                    }
                    w.chainBuf = std::move(chainBuf);
                    }; // walkChain

                    // [sa] the tag observers: installed, and with something to mark
                    if (channelBase == 0x10009000u)
                    {
                        const auto source = g_kickRecordSource.load(std::memory_order_relaxed);
                        g_kickRecord = source ? source(walkState.tagAddr) : nullptr;
                    }
                    if (channelBase == 0x10009000u && ps2chain::tagObserved())
                    {
                        const auto active = g_observerActive.load(std::memory_order_relaxed);
                        walkState.observe = !active || active();
                    }
                    // [gta-recomp] PS2X_CHAIN_ASYNC (above): the VIF1 chain walked on its own thread, with the render worker
                    // and no survey / debug walk of the chain on this thread; TTE on (every tag adds its VIFcodes)
                    static const bool alwaysBoundariesAsync = [] {
                        const char *e = std::getenv("PS2X_CHAIN_BOUNDARIES");
                        return e && *e == '1';
                    }();
                    const bool gifChain = channelBase == 0x1000A000u; // [sa] PS2X_GIF_CHAIN_ASYNC
                    walkState.gifAsync = gifChain && gifChainAsync() && !ps2FrontOf(this); // (a side executor's: at the kick)
                    if (channelBase == 0x10009000u || gifChain)
                    {
                        const AsyncMode mode = asyncChainMode();
                        const bool can = g_kickDeferrable && !ps2SideMuted(this) && mode != AsyncMode::Off && ps2_render_worker::enabled() &&
                                         (gifChain ? walkState.gifAsync && (m_gifPacketCallback || m_gifArbiter)
                                                   : (chcr & 0x40u) != 0u && !ps2hle::surveyEnabled() && !alwaysBoundariesAsync && !chainCensus());
                        // [sa] an observed chain is walked here unless its observers keep to their KickRecord (setAsyncWithObserver)
                        const bool observed = walkState.observe &&
                                              (mode == AsyncMode::NoModels || ps2FrontOf(this) || !g_asyncWithObserver.load(std::memory_order_relaxed));
                        const auto walkNow = g_walkNow.load(std::memory_order_relaxed);
                        const bool asked = can && !observed && !asyncChainEarly() && walkNow && walkNow();
                        const bool held = can && !observed && !asyncChainEarly() && ps2chain::textureWriteOpen(); // [sa] (after walkNow, which may end one)
                        g_asyncStats.held += held;
                        const bool now = asked || held;
                        if (gifChain)
                        {
                            ++g_asyncStats.gifKicks;
                            g_asyncStats.gifAsync += can && !now;
                            g_gifKicks.fetch_add(1, std::memory_order_relaxed);
                            g_gifAsyncKicks.fetch_add(can && !now, std::memory_order_relaxed);
                        }
                        else
                        {
                            ++g_asyncStats.kicks;
                            ++(!can ? g_asyncStats.other : observed ? g_asyncStats.observed : now ? g_asyncStats.now : g_asyncStats.async);
                            noteAsyncStats();
                        }
                        if (can && !observed && !now)
                        {
                            if (!m_pendingGifTransfers.empty() || !m_pendingVif0Transfers.empty() || !m_pendingVif1Transfers.empty())
                                processPendingTransfers(); // what was queued before goes to the worker first
                            auto job = std::make_shared<AsyncChain>();
                            job->serial = ++g_asyncSerial;
                            if (!gifChain)
                                job->record = g_kickRecord;
                            job->early = asyncChainEarly();
                            job->side = ps2FrontOf(this) != nullptr;
                            if (mode == AsyncMode::Verify)
                            {
                                ChainWalk ref = walkState;
                                ref.noImages = true;
                                ref.noteSources = true;
                                walkState.noteImages = true;
                                const uint32_t cycle = g_chainCycle; // (a walk leaves them for the next chain: both start alike)
                                const bool known = g_chainCycleKnown;
                                g_referenceWalk = true;
                                walkChain(ref);
                                g_referenceWalk = false;
                                g_chainCycle = cycle;
                                g_chainCycleKnown = known;
                                job->verify = true;
                                job->ref = std::move(ref.chainBuf);
                                job->refSources = std::move(ref.sources);
                                if (!gifChain && !job->ref.empty()) // (it is the one processed: the worker swaps the two)
                                    ps2chain::notifyQueued(job->ref.data(), static_cast<uint32_t>(job->ref.size()));
                            }
                            job->w = std::move(walkState);
                            AsyncChain *const walking = job.get(); // (the job owns the function)
                            job->walk = [walkChain, walking, gifChain](ChainWalk &w) {
                                struct Walking
                                {
                                    explicit Walking(const AsyncChain *j) { t_walking = j; }
                                    ~Walking() { t_walking = nullptr; }
                                } scope(walking);
                                walkChain(w);
                                expandImages(w); // (verify)
                                if (!gifChain && !walking->verify && !w.chainBuf.empty())
                                    ps2chain::notifyQueued(w.chainBuf.data(), static_cast<uint32_t>(w.chainBuf.size()));
                            };
                            const uint32_t cause = gifChain ? 2u : 1u;
                            job->complete = [this, early = job->early, gifChain, cause, walking](const ChainWalk &w) {
                                if (gifChain) // [sa] as processPendingTransfers leaves GIF_STAT: FQC, 16 quadwords at most
                                {
                                    uint32_t &gifStat = m_ioRegisters[0x10003020u];
                                    gifStat = (gifStat & ~0x1F000000u) | (static_cast<uint32_t>(std::min<size_t>(16u, walking->bytes / 16u)) << 24u);
                                }
                                m_ioRegisters[w.channelBase + 0x30] = w.tagAddr;
                                m_ioRegisters[w.channelBase + 0x40] = w.asr0;
                                m_ioRegisters[w.channelBase + 0x50] = w.asr1;
                                m_ioRegisters[w.channelBase + 0x20] = 0;
                                m_ioRegisters[w.channelBase + 0x00] = w.chcr;
                                if (!early)
                                    completeDmacChannel(w.channelBase, cause); // STR clear, D_STAT, the cause
                            };
                            (gifChain ? asyncGif() : asyncChain()) = job;
                            if (gifChain)
                            {
                                g_renderWorkerNeedsDrain = false; // (the job below drains)
                                m_seenGifCopy = true;
                                m_gifCopyCount.fetch_add(1, std::memory_order_relaxed);
                            }
                            ps2_render_worker::post([self = ps2FrontOf(this) ? ps2FrontOf(this) : this, job, gifChain]
                                                    {
                                const auto waitStart = ps2x::hostNow();
                                job->wait(); // (not the worker's busy time)
                                ps2_render_worker::noteIdle(static_cast<uint64_t>(
                                    std::chrono::duration_cast<std::chrono::nanoseconds>(ps2x::hostNow() - waitStart).count()));
                                std::vector<uint8_t> data;
                                if (job->verify)
                                {
                                    noteAsyncVerify(job->ref, job->w.chainBuf, gifChain, job->refSources);
                                    data = std::move(job->ref); // the kick's walk is drawn
                                    ps2_render_worker::recycleBuffer(std::move(job->w.chainBuf));
                                }
                                else
                                    data = std::move(job->w.chainBuf);
                                if (gifChain)
                                {
                                    g_path3Owner = &data; // [sa] (HeldPacket)
                                    self->submitGifPacket(GifPathId::Path3, data.data(), static_cast<uint32_t>(data.size()), false);
                                    g_path3Owner = nullptr;
                                }
                                else if (!data.empty())
                                    self->processVif1ChainData(data.data(), static_cast<uint32_t>(data.size()), nullptr, !job->verify, true);
                                if (self->m_gifArbiter)
                                    self->m_gifArbiter->drain();
                                ps2_render_worker::recycleBuffer(std::move(data)); });
                            chainWalker().start(job);
                            m_ioRegisters[channelBase + 0x00] = chcr; // STR: busy until the walk is done
                            if (job->early)
                            {
                                m_ioRegisters[channelBase + 0x00] = chcr & ~0x100u;
                                m_ioRegisters[channelBase + 0x20] = 0;
                                completeDmacChannel(channelBase, cause);
                            }
                            return true;
                        }
                    }

                    if (ps2SideMuted(this)) // [sa] nobody takes the images' references
                        walkState.noImages = true;
                    walkChain(walkState);
                    m_ioRegisters[channelBase + 0x30] = walkState.tagAddr;
                    m_ioRegisters[channelBase + 0x40] = walkState.asr0;
                    m_ioRegisters[channelBase + 0x50] = walkState.asr1;
                    chcr = walkState.chcr;
                    m_ioRegisters[channelBase + 0x00] = chcr;
                    std::vector<uint8_t> &chainBuf = walkState.chainBuf;
                    if (gifChain) // [sa]
                    {
                        g_asyncStats.gifNowBytes += chainBuf.size();
                        g_asyncStats.gifNowMax = std::max<uint64_t>(g_asyncStats.gifNowMax, chainBuf.size());
                    }
                    const bool trackSegments = channelBase == 0x10009000u && ps2hle::surveyEnabled();
                    if (!chainBuf.empty())
                    {
                        PendingTransfer pt;
                        pt.fromScratchpad = false;
                        pt.srcAddr = 0;
                        pt.qwc = 0;
                        pt.chainData = std::move(chainBuf);
                        if (trackSegments)
                            pt.segments = std::move(walkState.segments);
                        if (channelBase == 0x1000A000)
                        {
                            m_pendingGifTransfers.push_back(std::move(pt));
                        }
                        else if (channelBase == 0x10009000u)
                        {
                            ps2chain::notifyQueued(pt.chainData.data(), static_cast<uint32_t>(pt.chainData.size())); // [gta-recomp]
                            m_pendingVif1Transfers.push_back(std::move(pt));
                        }
                        else if (channelBase == 0x10008000u)
                        {
                            m_pendingVif0Transfers.push_back(std::move(pt));
                        }
                    }
                    // else if (channelBase == 0x10009000u)
                    // {

                    // }
                }
                else if (qwc > 0)
                {
                    enqueueTransfer(madr, qwc);
                }

                const bool autoProcessTransfers =
                    (channelBase == 0x1000A000u) ? (m_gifPacketCallback || m_gifArbiter != nullptr) : true;
                if (autoProcessTransfers)
                {
                    processPendingTransfers();
                }
            }
        }
        return true;
    }

    if (address >= 0x10000000 && address < 0x10010000)
    {
        if (address >= 0x10000200 && address < 0x10000300)
        {
            return true;
        }
        if (address >= 0x10000000 && address < 0x10000100)
        {
            return true;
        }
    }

    return false;
}

bool PS2Memory::tryProcessScratchpadDma(uint32_t channelBase, uint32_t chcr)
{
    static constexpr uint32_t kSprFromChannel = 0x1000D000u;
    static constexpr uint32_t kSprToChannel = 0x1000D400u;
    if (channelBase != kSprFromChannel && channelBase != kSprToChannel)
        return false;

    const uint32_t mode = (chcr >> 2u) & 0x3u;
    if (mode != 0u && mode != 1u)
        return false;

    const bool fromScratchpad = channelBase == kSprFromChannel;
    auto copySprSegment = [&](uint32_t ramGuestAddr, uint32_t &scratchOffset, uint32_t byteCount) -> bool
    {
        if (byteCount == 0u)
            return true;
        uint32_t mainOffset = 0u;
        try
        {
            mainOffset = translateAddress(ramGuestAddr);
        }
        catch (const std::exception &)
        {
            return false;
        }
        if (mainOffset > PS2_RAM_SIZE || byteCount > PS2_RAM_SIZE - mainOffset)
            return false;

        uint32_t bytesLeft = byteCount;
        uint32_t copied = 0u;
        while (bytesLeft != 0u)
        {
            const uint32_t scratchChunk = PS2_SCRATCHPAD_SIZE - scratchOffset;
            const uint32_t chunk = std::min(bytesLeft, scratchChunk);
            if (fromScratchpad)
            {
                std::memcpy(m_rdram + mainOffset + copied, m_scratchpad + scratchOffset, chunk);
                markModified(mainOffset + copied, chunk);
            }
            else
            {
                std::memcpy(m_scratchpad + scratchOffset, m_rdram + mainOffset + copied, chunk);
            }
            copied += chunk;
            bytesLeft -= chunk;
            scratchOffset = (scratchOffset + chunk) & (PS2_SCRATCHPAD_SIZE - 1u);
        }
        return true;
    };

    if (mode == 0u)
    {
        const uint32_t qwc = m_ioRegisters[channelBase + 0x20u] & 0xFFFFu;
        const uint32_t byteCount = qwc * 16u;
        const uint32_t originalMadr = m_ioRegisters[channelBase + 0x10u] & 0x7FFFFFF0u;
        uint32_t scratchOffset = m_ioRegisters[channelBase + 0x80u] & 0x3FF0u;
        if (!copySprSegment(originalMadr, scratchOffset, byteCount))
            return false;

        m_ioRegisters[channelBase + 0x10u] = (originalMadr + byteCount) & 0x7FFFFFF0u;
        m_ioRegisters[channelBase + 0x20u] = 0u;
        m_ioRegisters[channelBase + 0x80u] = scratchOffset;
        completeDmacChannel(channelBase, fromScratchpad ? 8u : 9u);
        return true;
    }

    // [sa] Chain mode (mode == 1) for toSPR (ch9) and fromSPR (ch8): GTA SA streams animation frames/keyframes
    // into scratchpad with TTE=1 via toSPR chain mode before blending.
    const bool tieEnabled = (chcr & 0x80u) != 0u;
    const bool tteEnabled = (chcr & 0x40u) != 0u;
    uint32_t scratchOffset = m_ioRegisters[channelBase + 0x80u] & 0x3FF0u;
    uint32_t madr = m_ioRegisters[channelBase + 0x10u] & 0x7FFFFFF0u;

    if (fromScratchpad)
    {
        for (int tags = 0; tags < 65536; ++tags)
        {
            const uint64_t tag = loadScalar<uint64_t>(m_scratchpad + scratchOffset, 0, 16, "fromSPR chain tag",
                                                      PS2_SCRATCHPAD_BASE + scratchOffset);
            const uint16_t tagQwc = static_cast<uint16_t>(tag & 0xFFFFu);
            const uint32_t id = static_cast<uint32_t>((tag >> 28u) & 0x7u);
            const bool irq = ((tag >> 31u) & 0x1ull) != 0ull;
            const uint32_t addr = static_cast<uint32_t>((tag >> 32u) & 0x7FFFFFFFu);
            scratchOffset = (scratchOffset + 16u) & (PS2_SCRATCHPAD_SIZE - 1u);

            if (id != 0u && id != 1u && id != 7u)
                break;

            madr = addr & 0x7FFFFFF0u;
            const uint32_t bytes = static_cast<uint32_t>(tagQwc) * 16u;
            if (!copySprSegment(madr, scratchOffset, bytes))
                break;
            madr = (madr + bytes) & 0x7FFFFFF0u;
            if (id == 7u || (tieEnabled && irq))
                break;
        }
        m_ioRegisters[channelBase + 0x10u] = madr;
        m_ioRegisters[channelBase + 0x20u] = 0u;
        m_ioRegisters[channelBase + 0x80u] = scratchOffset;
        completeDmacChannel(channelBase, 8u);
        return true;
    }

    uint32_t tagAddr = m_ioRegisters[channelBase + 0x30u];
    uint32_t asr0 = m_ioRegisters[channelBase + 0x40u];
    uint32_t asr1 = m_ioRegisters[channelBase + 0x50u];
    uint32_t asp = (chcr >> 4u) & 0x3u;
    for (int tags = 0; tags < 65536; ++tags)
    {
        uint32_t physTag = 0u;
        try
        {
            physTag = translateAddress(tagAddr);
        }
        catch (const std::exception &)
        {
            break;
        }
        if (isScratchpad(tagAddr) || physTag + 16u > PS2_RAM_SIZE)
            break;

        const uint32_t currentTagAddr = tagAddr;
        const uint64_t tag = loadScalar<uint64_t>(m_rdram + physTag, 0, 16, "toSPR chain tag", currentTagAddr);
        const uint16_t tagQwc = static_cast<uint16_t>(tag & 0xFFFFu);
        const uint32_t id = static_cast<uint32_t>((tag >> 28u) & 0x7u);
        const bool irq = ((tag >> 31u) & 0x1ull) != 0ull;
        const uint32_t addr = static_cast<uint32_t>((tag >> 32u) & 0x7FFFFFFFu);

        uint32_t dataAddr = 0u;
        bool endChain = false;
        switch (id)
        {
        case 0u:
            dataAddr = addr;
            tagAddr = currentTagAddr + 16u;
            endChain = true;
            break;
        case 1u:
            dataAddr = currentTagAddr + 16u;
            tagAddr = dataAddr + static_cast<uint32_t>(tagQwc) * 16u;
            break;
        case 2u:
            dataAddr = currentTagAddr + 16u;
            tagAddr = addr;
            break;
        case 3u:
        case 4u:
            dataAddr = addr;
            tagAddr = currentTagAddr + 16u;
            break;
        case 5u:
            dataAddr = currentTagAddr + 16u;
            {
                const uint32_t retAddr = dataAddr + static_cast<uint32_t>(tagQwc) * 16u;
                if (asp == 0u)
                {
                    asr0 = retAddr;
                    asp = 1u;
                }
                else if (asp == 1u)
                {
                    asr1 = retAddr;
                    asp = 2u;
                }
            }
            tagAddr = addr;
            break;
        case 6u:
            dataAddr = currentTagAddr + 16u;
            if (asp == 2u)
            {
                tagAddr = asr1;
                asp = 1u;
            }
            else if (asp == 1u)
            {
                tagAddr = asr0;
                asp = 0u;
            }
            else
            {
                endChain = true;
            }
            break;
        case 7u:
            dataAddr = currentTagAddr + 16u;
            endChain = true;
            break;
        default:
            endChain = true;
            break;
        }

        if (tteEnabled && !copySprSegment(currentTagAddr, scratchOffset, 16u))
            break;
        if (tagQwc > 0u)
        {
            const uint32_t bytes = static_cast<uint32_t>(tagQwc) * 16u;
            madr = dataAddr & 0x7FFFFFF0u;
            if (!copySprSegment(madr, scratchOffset, bytes))
                break;
            madr = (madr + bytes) & 0x7FFFFFF0u;
        }
        if (endChain || (tieEnabled && irq))
            break;
    }

    m_ioRegisters[channelBase + 0x10u] = madr;
    m_ioRegisters[channelBase + 0x20u] = 0u;
    m_ioRegisters[channelBase + 0x30u] = tagAddr;
    m_ioRegisters[channelBase + 0x40u] = asr0;
    m_ioRegisters[channelBase + 0x50u] = asr1;
    m_ioRegisters[channelBase + 0x80u] = scratchOffset;
    completeDmacChannel(channelBase, 9u);
    return true;
}

void PS2Memory::completeDmacChannel(uint32_t channelBase, uint32_t cause)
{
    static constexpr uint32_t kDStat = 0x1000E010u;
    m_ioRegisters[channelBase] &= ~0x100u;

    uint32_t dstat = m_ioRegisters.count(kDStat) ? m_ioRegisters[kDStat] : 0u;
    dstat |= 1u << cause;
    const uint32_t status = dstat & 0x3FFu;
    const uint32_t mask = (dstat >> 16u) & 0x3FFu;
    if ((status & mask) != 0u)
        dstat |= 1u << 31u;
    else
        dstat &= ~(1u << 31u);
    m_ioRegisters[kDStat] = dstat;
    queueCompletedDmacCause(cause);
}

void PS2Memory::processPendingTransfers()
{
    ps2perf::PhaseScope renderTime(ps2perf::Phase::Render); // [gta-recomp]
    const bool hadGif = !m_pendingGifTransfers.empty();
    uint32_t observedGifQwc = 0u;
    for (const auto &transfer : m_pendingGifTransfers)
    {
        const uint64_t transferQwc = !transfer.chainData.empty()
                                         ? (transfer.chainData.size() / 16u)
                                         : transfer.qwc;
        observedGifQwc = static_cast<uint32_t>(std::min<uint64_t>(16u, static_cast<uint64_t>(observedGifQwc) + transferQwc));
    }
    if (observedGifQwc != 0u)
    {
        constexpr uint32_t kGifStat = 0x10003020u;
        constexpr uint32_t kGifFqcMask = 0x1F000000u;
        uint32_t &gifStat = m_ioRegisters[kGifStat];
        gifStat = (gifStat & ~kGifFqcMask) | (observedGifQwc << 24u);
    }

    // [gta-recomp] Render worker (runtime/ps2_render_worker.h): the GIF and VIF1 transfers - copied now when they would
    // read memory as they go - run on it in the order below (GIF, VIF1, then the GIF arbiter drains); VIF0 stays here.
    struct RenderBatch
    {
        std::vector<std::vector<uint8_t>> gif, vif1;
        std::vector<std::vector<ps2hle::ChainSegment>> vif1Segments;
        std::vector<uint8_t> vif1Chain; // was a chain (the HLE survey's chain end)
    };
    const bool toWorker = ps2_render_worker::enabled();
    std::shared_ptr<RenderBatch> batch;
    auto copyTransfer = [&](const PendingTransfer &p)
    {
        std::vector<uint8_t> data = ps2_render_worker::takeBuffer();
        uint32_t src = 0u;
        try
        {
            src = translateAddress(p.srcAddr);
        }
        catch (const std::exception &)
        {
            return data;
        }
        const uint8_t *base = p.fromScratchpad ? m_scratchpad : m_rdram;
        const uint32_t size = p.fromScratchpad ? PS2_SCRATCHPAD_SIZE : PS2_RAM_SIZE;
        uint64_t left = static_cast<uint64_t>(p.qwc) * 16u;
        while (left > 0u)
        {
            if (src >= size)
                src = 0u;
            const uint32_t chunk = static_cast<uint32_t>(std::min<uint64_t>(left, size - src));
            data.insert(data.end(), base + src, base + src + chunk);
            left -= chunk;
            src += chunk;
        }
        return data;
    };
    if (toWorker)
    {
        batch = std::make_shared<RenderBatch>();
        for (auto &p : m_pendingGifTransfers)
        {
            std::vector<uint8_t> data = !p.chainData.empty() ? std::move(p.chainData) : (p.qwc > 0u ? copyTransfer(p) : std::vector<uint8_t>{});
            if (data.size() < 16u)
                continue;
            m_seenGifCopy = true;
            m_gifCopyCount.fetch_add(1, std::memory_order_relaxed);
            batch->gif.push_back(std::move(data));
        }
        m_pendingGifTransfers.clear();
    }

    for (size_t idx = 0; idx < m_pendingGifTransfers.size(); ++idx)
    {
        auto &p = m_pendingGifTransfers[idx];
        if (!p.chainData.empty())
        {
            m_seenGifCopy = true;
            m_gifCopyCount.fetch_add(1, std::memory_order_relaxed);
            submitGifPacket(GifPathId::Path3, p.chainData.data(), static_cast<uint32_t>(p.chainData.size()), false);
        }
        else if (p.qwc > 0)
        {
            const uint64_t bytes64 = static_cast<uint64_t>(p.qwc) * 16ull;
            uint32_t sizeBytes = (bytes64 > 0xFFFFFFFFull) ? 0xFFFFFFFFu : static_cast<uint32_t>(bytes64);
            uint32_t srcPhys = 0;
            try
            {
                srcPhys = translateAddress(p.srcAddr);
            }
            catch (const std::exception &)
            {
                continue;
            }
            if (p.fromScratchpad)
            {
                uint32_t bytesLeft = sizeBytes;
                while (bytesLeft >= 16)
                {
                    if (srcPhys >= PS2_SCRATCHPAD_SIZE)
                        srcPhys = 0;
                    uint32_t chunk = bytesLeft;
                    if (srcPhys + chunk > PS2_SCRATCHPAD_SIZE)
                        chunk = PS2_SCRATCHPAD_SIZE - srcPhys;
                    if (chunk == 0)
                        break;
                    m_seenGifCopy = true;
                    m_gifCopyCount.fetch_add(1, std::memory_order_relaxed);
                    submitGifPacket(GifPathId::Path3, m_scratchpad + srcPhys, chunk, false);
                    bytesLeft -= chunk;
                    srcPhys += chunk;
                }
            }
            else
            {
                uint32_t bytesLeft = sizeBytes;
                while (bytesLeft >= 16)
                {
                    if (srcPhys >= PS2_RAM_SIZE)
                        srcPhys = 0;
                    uint32_t chunk = bytesLeft;
                    if (srcPhys + chunk > PS2_RAM_SIZE)
                        chunk = PS2_RAM_SIZE - srcPhys;
                    if (chunk == 0)
                        break;
                    m_seenGifCopy = true;
                    m_gifCopyCount.fetch_add(1, std::memory_order_relaxed);
                    submitGifPacket(GifPathId::Path3, m_rdram + srcPhys, chunk, false);
                    bytesLeft -= chunk;
                    srcPhys += chunk;
                }
            }
        }
    }
    for (auto &p : m_pendingGifTransfers)
        recycleChainBuffer(std::move(p.chainData));
    m_pendingGifTransfers.clear();

    const bool hadVif0 = !m_pendingVif0Transfers.empty();
    for (auto &p : m_pendingVif0Transfers)
    {
        if (!p.chainData.empty())
        {
            processVIF0Data(p.chainData.data(), static_cast<uint32_t>(p.chainData.size()));
        }
        else if (p.qwc > 0)
        {
            uint32_t srcPhys = 0;
            const uint64_t bytes64 = static_cast<uint64_t>(p.qwc) * 16ull;
            uint32_t sizeBytes = (bytes64 > 0xFFFFFFFFull) ? 0xFFFFFFFFu : static_cast<uint32_t>(bytes64);
            try
            {
                srcPhys = translateAddress(p.srcAddr);
            }
            catch (const std::exception &)
            {
                continue;
            }
            if (p.fromScratchpad)
            {
                uint32_t bytesLeft = sizeBytes;
                while (bytesLeft > 0)
                {
                    if (srcPhys >= PS2_SCRATCHPAD_SIZE)
                        srcPhys = 0;
                    uint32_t chunk = bytesLeft;
                    if (srcPhys + chunk > PS2_SCRATCHPAD_SIZE)
                        chunk = PS2_SCRATCHPAD_SIZE - srcPhys;
                    if (chunk == 0)
                        break;
                    processVIF0Data(m_scratchpad + srcPhys, chunk);
                    bytesLeft -= chunk;
                    srcPhys += chunk;
                }
            }
            else
            {
                uint32_t bytesLeft = sizeBytes;
                while (bytesLeft > 0)
                {
                    if (srcPhys >= PS2_RAM_SIZE)
                        srcPhys = 0;
                    uint32_t chunk = bytesLeft;
                    if (srcPhys + chunk > PS2_RAM_SIZE)
                        chunk = PS2_RAM_SIZE - srcPhys;
                    if (chunk == 0)
                        break;
                    processVIF0Data(srcPhys, chunk);
                    bytesLeft -= chunk;
                    srcPhys += chunk;
                }
            }
        }
    }
    for (auto &p : m_pendingVif0Transfers)
        recycleChainBuffer(std::move(p.chainData));
    m_pendingVif0Transfers.clear();

    const bool hadVif1 = !m_pendingVif1Transfers.empty();
    if (toWorker)
    {
        for (auto &p : m_pendingVif1Transfers)
        {
            const bool chain = !p.chainData.empty();
            std::vector<uint8_t> data = chain ? std::move(p.chainData) : (p.qwc > 0u ? copyTransfer(p) : std::vector<uint8_t>{});
            if (data.empty())
                continue;
            batch->vif1.push_back(std::move(data));
            batch->vif1Segments.push_back(std::move(p.segments));
            batch->vif1Chain.push_back(chain ? 1u : 0u);
        }
        m_pendingVif1Transfers.clear();
    }
    for (auto &p : m_pendingVif1Transfers)
    {
        if (!p.chainData.empty())
        {
            const std::vector<ps2hle::ChainSegment> *segments = p.segments.empty() ? nullptr : &p.segments;
            processVif1ChainData(p.chainData.data(), static_cast<uint32_t>(p.chainData.size()), segments, true, true);
            if (ps2hle::surveyEnabled())
                ps2hle::onChainEnd();
        }
        else if (p.qwc > 0)
        {
            uint32_t srcPhys = 0;
            const uint64_t bytes64 = static_cast<uint64_t>(p.qwc) * 16ull;
            uint32_t sizeBytes = (bytes64 > 0xFFFFFFFFull) ? 0xFFFFFFFFu : static_cast<uint32_t>(bytes64);
            try
            {
                srcPhys = translateAddress(p.srcAddr);
            }
            catch (const std::exception &)
            {
                continue;
            }
            if (p.fromScratchpad)
            {
                uint32_t bytesLeft = sizeBytes;
                while (bytesLeft > 0)
                {
                    if (srcPhys >= PS2_SCRATCHPAD_SIZE)
                        srcPhys = 0;
                    uint32_t chunk = bytesLeft;
                    if (srcPhys + chunk > PS2_SCRATCHPAD_SIZE)
                        chunk = PS2_SCRATCHPAD_SIZE - srcPhys;
                    if (chunk == 0)
                        break;
                    processVIF1Data(m_scratchpad + srcPhys, chunk);
                    bytesLeft -= chunk;
                    srcPhys += chunk;
                }
            }
            else
            {
                uint32_t bytesLeft = sizeBytes;
                while (bytesLeft > 0)
                {
                    if (srcPhys >= PS2_RAM_SIZE)
                        srcPhys = 0;
                    uint32_t chunk = bytesLeft;
                    if (srcPhys + chunk > PS2_RAM_SIZE)
                        chunk = PS2_RAM_SIZE - srcPhys;
                    if (chunk == 0)
                        break;
                    processVIF1Data(srcPhys, chunk);
                    bytesLeft -= chunk;
                    srcPhys += chunk;
                }
            }
        }
    }
    for (auto &p : m_pendingVif1Transfers)
        recycleChainBuffer(std::move(p.chainData));
    m_pendingVif1Transfers.clear();

    if (toWorker)
    {
        if (!ps2SideMuted(this) && (!batch->gif.empty() || !batch->vif1.empty() || g_renderWorkerNeedsDrain)) // [sa]
        {
            g_renderWorkerNeedsDrain = false;
            ps2_render_worker::post([self = ps2FrontOf(this) ? ps2FrontOf(this) : this, batch] // [sa] as above
                                    {
                for (auto &g : batch->gif)
                {
                    g_path3Owner = &g; // [sa] (HeldPacket)
                    self->submitGifPacket(GifPathId::Path3, g.data(), static_cast<uint32_t>(g.size()), false);
                    g_path3Owner = nullptr;
                }
                for (size_t i = 0; i < batch->vif1.size(); ++i)
                {
                    const std::vector<ps2hle::ChainSegment> *segments = batch->vif1Segments[i].empty() ? nullptr : &batch->vif1Segments[i];
                    self->processVif1ChainData(batch->vif1[i].data(), static_cast<uint32_t>(batch->vif1[i].size()), segments,
                                         batch->vif1Chain[i], batch->vif1Chain[i]);
                    if (batch->vif1Chain[i] && ps2hle::surveyEnabled())
                        ps2hle::onChainEnd();
                }
                if (self->m_gifArbiter)
                    self->m_gifArbiter->drain();
                for (auto &g : batch->gif)
                    ps2_render_worker::recycleBuffer(std::move(g));
                for (auto &v : batch->vif1)
                    ps2_render_worker::recycleBuffer(std::move(v)); });
        }
    }
    else if (m_gifArbiter)
        m_gifArbiter->drain();

    static constexpr uint32_t GIF_CHANNEL = 0x1000A000;
    static constexpr uint32_t VIF0_CHANNEL = 0x10008000;
    static constexpr uint32_t VIF1_CHANNEL = 0x10009000;
    static constexpr uint32_t D_STAT = 0x1000E010u;

    auto raiseDStatChannel = [&](uint32_t channelBit)
    {
        uint32_t dstat = m_ioRegisters.count(D_STAT) ? m_ioRegisters[D_STAT] : 0u;
        dstat |= (1u << channelBit);

        const uint32_t status = dstat & 0x3FFu;
        const uint32_t mask = (dstat >> 16) & 0x3FFu;
        if ((status & mask) != 0u)
            dstat |= (1u << 31);
        else
            dstat &= ~(1u << 31);

        m_ioRegisters[D_STAT] = dstat;
    };

    if (hadGif)
    {
        raiseDStatChannel(2u); // GIF channel
        queueCompletedDmacCause(2u);
        m_ioRegisters[GIF_CHANNEL + 0x00] &= ~0x100u;
        m_ioRegisters[GIF_CHANNEL + 0x20] = 0;
    }
    if (hadVif0)
    {
        raiseDStatChannel(0u); // VIF0 channel
        queueCompletedDmacCause(0u);
        m_ioRegisters[VIF0_CHANNEL + 0x00] &= ~0x100u;
        m_ioRegisters[VIF0_CHANNEL + 0x20] = 0;
    }
    if (hadVif1)
    {
        raiseDStatChannel(1u); // VIF1 channel
        queueCompletedDmacCause(1u);
        m_ioRegisters[VIF1_CHANNEL + 0x00] &= ~0x100u;
        m_ioRegisters[VIF1_CHANNEL + 0x20] = 0;
    }
}

void PS2Memory::processVif1ChainData(const uint8_t *data, uint32_t sizeBytes, const std::vector<ps2hle::ChainSegment> *segments,
                                      bool isChain, bool notifyObserver)
{
    m_vif1Segments = segments;
    m_vif1AllowChainImage = isChain && chainImagesEnabled(); // [sa] never decode kVifChainImage outside walked chains
    if (notifyObserver)
        ps2chain::notifyProcessing(data, true);
    processVIF1Data(data, sizeBytes);
    if (notifyObserver)
        ps2chain::notifyProcessing(data, false);
    m_vif1AllowChainImage = false;
    m_vif1Segments = nullptr;
}

void PS2Memory::recycleChainBuffer(std::vector<uint8_t> &&buffer)
{
    // [gta-recomp] With the render worker, chain buffers come from its pool (ps2_render_worker::takeBuffer): back there.
    // Returned here, the VIF0 / GIF transfers handled on the game thread filled this 4-buffer pool and freed the rest
    // every frame (VirtualFree, ~1.6% of the game thread driving) while the worker's pool allocated new ones.
    if (ps2_render_worker::enabled())
    {
        ps2_render_worker::recycleBuffer(std::move(buffer));
        return;
    }
    if (buffer.capacity() != 0u && m_chainBufferPool.size() < 4u)
        m_chainBufferPool.push_back(std::move(buffer));
}

void PS2Memory::queueCompletedDmacCause(uint32_t cause)
{
    std::lock_guard<std::mutex> lock(m_completedDmacMutex);
    m_completedDmacCauses.push_back(cause);
    m_completedDmacPending.store(true, std::memory_order_release); // [gta-recomp]
}

std::vector<uint32_t> PS2Memory::consumeCompletedDmacCauses()
{
    std::lock_guard<std::mutex> lock(m_completedDmacMutex);
    std::vector<uint32_t> causes;
    causes.swap(m_completedDmacCauses);
    m_completedDmacPending.store(false, std::memory_order_relaxed); // [gta-recomp]
    return causes;
}

// [sa] PATH3 arbitration model (PS2X_GIF_PATH3_ORDER, default 1; 0 = old behaviour). A PATH3 DMA chain that arrives while
// MSKPATH3 is set is queued split at EOP boundaries (one entry per GIF packet), and each MSKPATH3(0) of the VIF1 stream
// releases only the next packet (what the real GIF lets PATH3 move in that window), instead of the whole chain at once.
// Without it SA's texture ring (VRAM 11744..16384) is overwritten by later uploads before earlier PATH1 draws sample it.
bool PS2Memory::path3OrderEnabled()
{
    static const bool enabled = []
    {
        const char *e = std::getenv("PS2X_GIF_PATH3_ORDER");
        return !(e && e[0] == '0');
    }();
    return enabled;
}

namespace
{
    // [sa] fn(first byte, bytes) for every GIF packet (up to its EOP tag) of the data; a tag whose payload goes on in the next
    // chunk keeps the rest together
    template <typename Fn>
    void forEachGifPacket(const uint8_t *data, uint32_t sizeBytes, Fn fn)
    {
        uint32_t pos = 0u, start = 0u;
        while (pos + 16u <= sizeBytes)
        {
            uint64_t lo = 0u;
            std::memcpy(&lo, data + pos, 8u);
            const uint32_t nloop = static_cast<uint32_t>(lo & 0x7FFFu);
            const bool eop = ((lo >> 15) & 1u) != 0u;
            const uint32_t flg = static_cast<uint32_t>((lo >> 58) & 3u);
            uint32_t nregs = static_cast<uint32_t>((lo >> 60) & 0xFu);
            if (nregs == 0u)
                nregs = 16u;
            uint64_t payload = nloop;
            if (flg == 0u)
                payload = static_cast<uint64_t>(nloop) * nregs;
            else if (flg == 1u)
                payload = (static_cast<uint64_t>(nloop) * nregs + 1u) / 2u;
            const uint64_t next = static_cast<uint64_t>(pos) + 16u + payload * 16u;
            if (next > sizeBytes) // tag/payload continues in the next chunk: keep the rest together
                break;
            pos = static_cast<uint32_t>(next);
            if (eop)
            {
                fn(start, pos - start);
                start = pos;
            }
        }
        if (start < sizeBytes)
            fn(start, sizeBytes - start);
    }

    // [sa] The PATH3 packets held back by MSKPATH3, in order. Each was copied out of its chain into a vector of its own, again into
    // the GIF arbiter and a third time to the GS stage (~6% of the render worker in a city: SA sends its textures this way).
    // Now the chain's buffer is kept (PS2Memory::m_path3MaskedFifo) and a packet is a place in it; with nothing else queued
    // it goes to the GS from there, as a PATH2 packet does. PS2X_GIF_PATH3_IN_PLACE=0: the copies as before.
    struct HeldPacket
    {
        const uint8_t *data;
        uint32_t bytes;
        bool last; // of its chain buffer
    };
    std::vector<HeldPacket> g_held;
    std::vector<std::vector<uint8_t>> g_heldCopies; // path3InPlace() 2
    size_t g_heldFirst = 0u;
    void heldPacketsClear()
    {
        g_held.clear();
        g_heldCopies.clear();
        g_heldFirst = 0u;
    }
    int path3InPlace() // 0 off, 1 on, 2 (=verify) on, and every packet compared with a copy made the old way when it was held back
    {
        static const int mode = [] { const char *e = std::getenv("PS2X_GIF_PATH3_IN_PLACE"); return !e || !*e ? 1 : *e == '0' ? 0 : *e == 'v' ? 2 : 1; }();
        return mode;
    }
    void checkHeldPacket(const HeldPacket &packet)
    {
        static uint64_t s_checked = 0, s_differ = 0, s_bytes = 0;
        const bool same = !g_heldCopies.empty() && g_heldCopies.front().size() == packet.bytes &&
                          std::memcmp(g_heldCopies.front().data(), packet.data, packet.bytes) == 0;
        if (!g_heldCopies.empty())
            g_heldCopies.erase(g_heldCopies.begin());
        if (!same && ++s_differ <= 8u)
            std::fprintf(stderr, "[gif-path3] held packet of %u bytes differs\n", packet.bytes);
        s_bytes += packet.bytes;
        if ((++s_checked & 0xFFFFu) == 0u)
            std::fprintf(stderr, "[gif-path3] %llu held packets (%llu MB) checked, %llu differ\n", (unsigned long long)s_checked,
                         (unsigned long long)(s_bytes >> 20), (unsigned long long)s_differ);
    }
}

void PS2Memory::splitGifPacketsAtEop(const uint8_t *data, uint32_t sizeBytes, std::vector<std::vector<uint8_t>> &out)
{
    forEachGifPacket(data, sizeBytes, [&](uint32_t at, uint32_t bytes) { out.emplace_back(data + at, data + at + bytes); });
}

void PS2Memory::flushMaskedPath3Packets(bool drainImmediately, size_t maxPackets)
{
    if (m_path3Masked || g_heldFirst == g_held.size())
        return;

    const bool inPlace = path3InPlace() && drainImmediately && m_gifPacketCallback && (!m_gifArbiter || m_gifArbiter->empty());
    // [sa] the GS stage reads the packet from the chain's buffer too: the buffer goes back to the pool after it, on that thread
    const bool byRef = inPlace && ps2_render_worker::gsStage() && gsPath3ByRef() != 0;
    for (size_t released = 0u; g_heldFirst < g_held.size() && released < maxPackets; ++released)
    {
        const HeldPacket packet = g_held[g_heldFirst++];
        if (path3InPlace() == 2 && path3OrderEnabled())
            checkHeldPacket(packet);
        if (packet.bytes >= 16u)
        {
            if (inPlace)
            {
                gsSetCurrentGifPath(3u);
                gsSetGifDataStays(byRef && packet.bytes >= 256u); // (a few rows are copied as fast as they are named)
                m_gifPacketCallback(packet.data, packet.bytes);
                gsSetGifDataStays(false);
            }
            else if (m_gifArbiter)
                m_gifArbiter->submit(GifPathId::Path3, packet.data, packet.bytes, false);
            else if (m_gifPacketCallback)
                m_gifPacketCallback(packet.data, packet.bytes);
        }
        if (packet.last)
        {
            // also with the switch just turned off: packets of this buffer may still be named in the ring
            if (ps2_render_worker::gsStage())
                ps2_render_worker::runOnGsStage([buffer = std::make_shared<std::vector<uint8_t>>(std::move(m_path3MaskedFifo.front()))] {
                    ps2_render_worker::recycleBuffer(std::move(*buffer));
                });
            else
                recycleChainBuffer(std::move(m_path3MaskedFifo.front()));
            m_path3MaskedFifo.erase(m_path3MaskedFifo.begin());
        }
    }
    if (g_heldFirst == g_held.size())
        heldPacketsClear();

    if (m_gifArbiter && drainImmediately)
        m_gifArbiter->drain();
}

void PS2Memory::submitGifPacket(GifPathId pathId, const uint8_t *data, uint32_t sizeBytes, bool drainImmediately, bool path2DirectHl)
{
    if (ps2_render_worker::enabled() && !ps2_render_worker::onWorker()) // [gta-recomp] a game-thread path not moved to the worker
        ps2_render_worker::fence(ps2_render_worker::FenceReason::Other);
    if (!data || sizeBytes < 16)
        return;

    if (pathId == GifPathId::Path3)
    {
        if (m_path3Masked)
        {
            if (g_path3Owner && g_path3Owner->data() == data && g_path3Owner->size() == sizeBytes && path3InPlace()) // [sa] HeldPacket
                m_path3MaskedFifo.push_back(std::move(*g_path3Owner));
            else
                m_path3MaskedFifo.emplace_back(data, data + sizeBytes);
            const uint8_t *const kept = m_path3MaskedFifo.back().data();
            if (path3InPlace() == 2 && path3OrderEnabled())
                splitGifPacketsAtEop(kept, sizeBytes, g_heldCopies);
            if (path3OrderEnabled())
                forEachGifPacket(kept, sizeBytes, [&](uint32_t at, uint32_t bytes) { g_held.push_back({kept + at, bytes, false}); });
            else
                g_held.push_back({kept, sizeBytes, false});
            g_held.back().last = true;
            return;
        }
        flushMaskedPath3Packets(false); // PATH3 data queued earlier goes first
    }

    // [gta-recomp] A PATH2 packet drained at once into an empty arbiter queue is processed in place: what submit + drain
    // would do, without copying it (every VIF DIRECT, texture data included)
    if (m_gifArbiter && drainImmediately && pathId == GifPathId::Path2 && m_gifArbiter->empty() && m_gifPacketCallback)
    {
        gsSetCurrentGifPath(2u);
        m_gifPacketCallback(data, sizeBytes);
        gsSetCurrentGifPath(3u);
        return;
    }
    if (m_gifArbiter)
        m_gifArbiter->submit(pathId, data, sizeBytes, path2DirectHl);
    else if (m_gifPacketCallback)
        m_gifPacketCallback(data, sizeBytes);

    if (m_gifArbiter && drainImmediately)
        m_gifArbiter->drain();
}

void PS2Memory::processGIFPacket(uint32_t srcPhysAddr, uint32_t qwCount)
{
    if (!m_rdram || qwCount == 0)
        return;
    const uint64_t bytes64 = static_cast<uint64_t>(qwCount) * 16ull;
    uint32_t sizeBytes = (bytes64 > 0xFFFFFFFFull) ? 0xFFFFFFFFu : static_cast<uint32_t>(bytes64);
    uint32_t bytesLeft = sizeBytes;
    while (bytesLeft >= 16)
    {
        if (srcPhysAddr >= PS2_RAM_SIZE)
            srcPhysAddr = 0;
        uint32_t chunk = bytesLeft;
        if (srcPhysAddr + chunk > PS2_RAM_SIZE)
            chunk = PS2_RAM_SIZE - srcPhysAddr;
        if (chunk == 0)
            break;

        m_seenGifCopy = true;
        m_gifCopyCount.fetch_add(1, std::memory_order_relaxed);
        submitGifPacket(GifPathId::Path3, m_rdram + srcPhysAddr, chunk);

        bytesLeft -= chunk;
        srcPhysAddr += chunk;
    }
}

void PS2Memory::processGIFPacket(const uint8_t *data, uint32_t sizeBytes)
{
    if (m_gifArbiter)
        submitGifPacket(GifPathId::Path3, data, sizeBytes);
    else if (m_gifPacketCallback && data && sizeBytes >= 16)
        m_gifPacketCallback(data, sizeBytes);
}

bool PS2Memory::tryProcessNativeGifImageUploadChain(GS &gs, uint32_t tadr, uint32_t chcr)
{
    if (ps2_render_worker::enabled()) // [gta-recomp] the GS belongs to the render worker: the chain goes there instead
        return false;
    static constexpr uint32_t GIF_CHANNEL = 0x1000A000u;
    static constexpr uint32_t D_STAT = 0x1000E010u;
    static constexpr uint32_t D_CTRL = 0x1000E000u;

    if (!m_rdram || !m_gsVRAM || m_path3Masked)
        return false;
    if (m_gifArbiter && !m_gifArbiter->empty())
        return false;
    if ((chcr & 0x100u) == 0u || ((chcr >> 2u) & 0x3u) != 1u)
        return false;
    if ((chcr & (1u << 7u)) != 0u || ((chcr >> 4u) & 0x3u) != 0u)
        return false;

    const auto dctrlIt = m_ioRegisters.find(D_CTRL);
    if (dctrlIt != m_ioRegisters.end() && ((dctrlIt->second & 0x1u) == 0u))
        return false;

    auto resolveContiguous = [&](uint32_t guestAddr, uint32_t bytes, const uint8_t *&out) -> bool
    {
        try
        {
            const bool scratch = isScratchpad(guestAddr);
            const uint32_t phys = translateAddress(guestAddr);
            const uint8_t *base = scratch ? m_scratchpad : m_rdram;
            const uint32_t limit = scratch ? PS2_SCRATCHPAD_SIZE : PS2_RAM_SIZE;
            if (!base || phys > limit || bytes > limit - phys)
                return false;
            out = base + phys;
            return true;
        }
        catch (const std::exception &)
        {
            return false;
        }
    };

    auto loadDmaTagAt = [&](uint32_t guestAddr, DmaTagView &out) -> bool
    {
        const uint8_t *ptr = nullptr;
        if (!resolveContiguous(guestAddr, 16u, ptr))
            return false;
        out = decodeDmaTag(loadScalar<uint64_t>(ptr, 0u, 16u, "native gif dma tag", guestAddr));
        return true;
    };

    auto decodeSetupPayload = [&](const uint8_t *payload, uint64_t (&regs)[4]) -> bool
    {
        const uint64_t tagLo = loadScalar<uint64_t>(payload, 0u, 80u, "native gif setup tag", 0u);
        const uint64_t tagHi = loadScalar<uint64_t>(payload, 8u, 80u, "native gif setup regs", 0u);
        if (gifTagNloop(tagLo) != 4u ||
            gifTagFlg(tagLo) != GIF_FMT_PACKED ||
            gifTagNreg(tagLo) != 1u ||
            (tagHi & 0xFull) != 0x0Eull)
        {
            return false;
        }

        static constexpr uint8_t kExpectedRegs[4] = {
            GS_REG_BITBLTBUF,
            GS_REG_TRXPOS,
            GS_REG_TRXREG,
            GS_REG_TRXDIR,
        };

        uint32_t offset = 16u;
        for (uint32_t i = 0; i < 4u; ++i)
        {
            regs[i] = loadScalar<uint64_t>(payload, offset, 80u, "native gif setup value", 0u);
            const uint64_t reg = loadScalar<uint64_t>(payload, offset + 8u, 80u, "native gif setup register", 0u);
            if ((reg & 0xFFu) != kExpectedRegs[i])
                return false;
            offset += 16u;
        }

        const uint32_t trxdirMode = static_cast<uint32_t>(regs[3] & 0x3ull);
        const uint32_t rrw = static_cast<uint32_t>(regs[2] & 0xFFFull);
        const uint32_t rrh = static_cast<uint32_t>((regs[2] >> 32u) & 0xFFFull);
        return trxdirMode == 0u && rrw != 0u && rrh != 0u;
    };

    DmaTagView setupTag{};
    if (!loadDmaTagAt(tadr, setupTag) ||
        setupTag.id != 1u ||
        setupTag.qwc != 5u ||
        setupTag.irq)
    {
        return false;
    }

    const uint8_t *setupPayload = nullptr;
    const uint32_t setupPayloadAddr = tadr + 16u;
    if (!resolveContiguous(setupPayloadAddr, 5u * 16u, setupPayload))
        return false;

    uint64_t setupRegs[4] = {};
    if (!decodeSetupPayload(setupPayload, setupRegs))
        return false;

    uint32_t imageTagDmaAddr = setupPayloadAddr + 5u * 16u;
    DmaTagView imageTagDma{};
    if (!loadDmaTagAt(imageTagDmaAddr, imageTagDma) ||
        imageTagDma.id != 1u ||
        imageTagDma.qwc != 1u ||
        imageTagDma.irq)
    {
        return false;
    }

    const uint8_t *imageGifTag = nullptr;
    if (!resolveContiguous(imageTagDmaAddr + 16u, 16u, imageGifTag))
        return false;

    const uint64_t imageTagLo = loadScalar<uint64_t>(imageGifTag, 0u, 16u, "native gif image tag", imageTagDmaAddr + 16u);
    if (gifTagFlg(imageTagLo) != GIF_FMT_IMAGE)
        return false;

    const uint32_t imageQwc = gifTagNloop(imageTagLo);
    if (imageQwc == 0u)
        return false;

    const uint64_t imageBytes64 = static_cast<uint64_t>(imageQwc) * 16ull;
    if (imageBytes64 > 0xFFFFFFFFull)
        return false;
    const uint32_t imageBytes = static_cast<uint32_t>(imageBytes64);

    const uint32_t payloadTagAddr = imageTagDmaAddr + 32u;
    DmaTagView payloadTag{};
    if (!loadDmaTagAt(payloadTagAddr, payloadTag) ||
        payloadTag.qwc != imageQwc ||
        payloadTag.irq)
    {
        return false;
    }

    uint32_t imageDataAddr = 0u;
    uint32_t finalTadr = payloadTagAddr;
    uint32_t lastTagUpper = payloadTag.upper;
    if (payloadTag.id == 3u || payloadTag.id == 4u)
    {
        imageDataAddr = payloadTag.addr;
        const uint32_t terminalTagAddr = payloadTagAddr + 16u;
        DmaTagView terminalTag{};
        if (!loadDmaTagAt(terminalTagAddr, terminalTag) ||
            terminalTag.qwc != 0u ||
            terminalTag.irq ||
            (terminalTag.id != 0u && terminalTag.id != 7u))
        {
            return false;
        }
        finalTadr = (terminalTag.id == 0u) ? (terminalTagAddr + 16u) : terminalTagAddr;
        lastTagUpper = terminalTag.upper;
    }
    else if (payloadTag.id == 7u)
    {
        imageDataAddr = payloadTagAddr + 16u;
        finalTadr = payloadTagAddr;
    }
    else
    {
        return false;
    }

    const uint8_t *imageData = nullptr;
    if (!resolveContiguous(imageDataAddr, imageBytes, imageData))
        return false;

    m_dmaStartCount.fetch_add(1, std::memory_order_relaxed);
    m_seenGifCopy = true;
    m_gifCopyCount.fetch_add(1, std::memory_order_relaxed);
    gs.uploadImageNative(setupRegs[0], setupRegs[1], setupRegs[2], setupRegs[3], imageData, imageBytes);

    m_ioRegisters[GIF_CHANNEL + 0x30u] = finalTadr;
    m_ioRegisters[GIF_CHANNEL + 0x40u] = 0u;
    m_ioRegisters[GIF_CHANNEL + 0x50u] = 0u;
    m_ioRegisters[GIF_CHANNEL + 0x00u] = ((chcr & 0x0000FFFFu) | (lastTagUpper << 16u)) & ~0x100u;
    m_ioRegisters[GIF_CHANNEL + 0x20u] = 0u;

    uint32_t dstat = m_ioRegisters.count(D_STAT) ? m_ioRegisters[D_STAT] : 0u;
    dstat |= (1u << 2u);
    const uint32_t status = dstat & 0x3FFu;
    const uint32_t mask = (dstat >> 16u) & 0x3FFu;
    if ((status & mask) != 0u)
        dstat |= (1u << 31u);
    else
        dstat &= ~(1u << 31u);
    m_ioRegisters[D_STAT] = dstat;
    queueCompletedDmacCause(2u);
    return true;
}

bool PS2Memory::tryProcessNativeGifPackedChain(GS &gs, uint32_t tadr, uint32_t chcr)
{
    if (ps2_render_worker::enabled()) // [gta-recomp] the GS belongs to the render worker: the chain goes there instead
        return false;
    static constexpr uint32_t GIF_CHANNEL = 0x1000A000u;
    static constexpr uint32_t D_STAT = 0x1000E010u;
    static constexpr uint32_t D_CTRL = 0x1000E000u;

    if (!m_rdram || !m_gsVRAM || m_path3Masked)
        return false;
    if (m_gifArbiter && !m_gifArbiter->empty())
        return false;
    if ((chcr & 0x100u) == 0u || ((chcr >> 2u) & 0x3u) != 1u)
        return false;
    if ((chcr & (1u << 7u)) != 0u || ((chcr >> 4u) & 0x3u) != 0u)
        return false;

    const auto dctrlIt = m_ioRegisters.find(D_CTRL);
    if (dctrlIt != m_ioRegisters.end() && ((dctrlIt->second & 0x1u) == 0u))
        return false;

    auto resolveContiguous = [&](uint32_t guestAddr, uint32_t bytes, const uint8_t *&out) -> bool
    {
        try
        {
            const bool scratch = isScratchpad(guestAddr);
            const uint32_t phys = translateAddress(guestAddr);
            const uint8_t *base = scratch ? m_scratchpad : m_rdram;
            const uint32_t limit = scratch ? PS2_SCRATCHPAD_SIZE : PS2_RAM_SIZE;
            if (!base || phys > limit || bytes > limit - phys)
                return false;
            out = base + phys;
            return true;
        }
        catch (const std::exception &)
        {
            return false;
        }
    };

    const uint8_t *tagPtr = nullptr;
    if (!resolveContiguous(tadr, 16u, tagPtr))
        return false;

    const DmaTagView tag = decodeDmaTag(loadScalar<uint64_t>(tagPtr, 0u, 16u, "native packed gif dma tag", tadr));
    if (tag.id != 7u || tag.qwc == 0u || tag.irq)
        return false;

    const uint64_t payloadBytes64 = static_cast<uint64_t>(tag.qwc) * 16ull;
    if (payloadBytes64 > 0xFFFFFFFFull)
        return false;
    const uint32_t payloadBytes = static_cast<uint32_t>(payloadBytes64);

    const uint8_t *payload = nullptr;
    if (!resolveContiguous(tadr + 16u, payloadBytes, payload))
        return false;
    if (!gs.processNativePackedGIFPacket(payload, payloadBytes))
        return false;

    m_dmaStartCount.fetch_add(1, std::memory_order_relaxed);
    m_seenGifCopy = true;
    m_gifCopyCount.fetch_add(1, std::memory_order_relaxed);

    m_ioRegisters[GIF_CHANNEL + 0x30u] = tadr;
    m_ioRegisters[GIF_CHANNEL + 0x40u] = 0u;
    m_ioRegisters[GIF_CHANNEL + 0x50u] = 0u;
    m_ioRegisters[GIF_CHANNEL + 0x00u] = ((chcr & 0x0000FFFFu) | (tag.upper << 16u)) & ~0x100u;
    m_ioRegisters[GIF_CHANNEL + 0x20u] = 0u;

    uint32_t dstat = m_ioRegisters.count(D_STAT) ? m_ioRegisters[D_STAT] : 0u;
    dstat |= (1u << 2u);
    const uint32_t status = dstat & 0x3FFu;
    const uint32_t mask = (dstat >> 16u) & 0x3FFu;
    if ((status & mask) != 0u)
        dstat |= (1u << 31u);
    else
        dstat &= ~(1u << 31u);
    m_ioRegisters[D_STAT] = dstat;
    queueCompletedDmacCause(2u);
    return true;
}

int PS2Memory::pollDmaRegisters()
{
    return 0;
}

uint32_t PS2Memory::readIORegister(uint32_t address)
{
    // [sa] the VIF1 (GIF) channel (CHCR polled for STR too): its walk done and completed first
    finishForRegister(address);
    size_t timerIndex = 0u;
    uint32_t timerOffset = 0u;
    if (decodeEeTimerRegister(address, timerIndex, timerOffset))
    {
        const EeTimer &timer = m_eeTimers[timerIndex];
        switch (timerOffset)
        {
        case kEeTimerCountOffset:
            return timer.count & 0xFFFFu;
        case kEeTimerModeOffset:
            return timer.mode & (kEeTimerModeConfigMask | kEeTimerModeStatusMask);
        case kEeTimerCompareOffset:
            return timer.compare & 0xFFFFu;
        case kEeTimerHoldOffset:
            return timer.hold & 0xFFFFu;
        default:
            return 0u;
        }
    }

    renderFenceIo(address); // [gta-recomp]
    if (isGsPrivReg(address))
    {
        ps2_render_worker::fence(ps2_render_worker::FenceReason::GsPrivileged); // [gta-recomp]
        // NB: unreachable from read8/16/32/64 today, same reasoning as the write
        // path above; kept correct for direct callers.
        const uint32_t off = address & 7u;
        const uint32_t regOff = (address - PS2_GS_PRIV_REG_BASE) & ~0x7u;
        if (regOff == kGsCsrRegOffset)
        {
            return static_cast<uint32_t>((gs_regs.csr.load() >> (off * 8u)) & 0xFFFFFFFFull);
        }
        if (uint64_t *reg = gsRegPtr(gs_regs, address))
        {
            return static_cast<uint32_t>((*reg >> (off * 8u)) & 0xFFFFFFFFull);
        }
        return 0u;
    }

    if (address >= 0x10002000 && address <= 0x10002030)
    {
        uint32_t val = 0;
        switch (address)
        {
        case 0x10002000:
            val = m_ioRegisters[address];
            break;
        case 0x10002010:
            val = m_ioRegisters[address] & ~(1u << 31);
            break;
        case 0x10002020:
        case 0x10002030:
            val = m_ioRegisters[address];
            break;
        default:
            val = 0;
            break;
        }
        return val;
    }

    if (address == 0x10003020u) // GIF_STAT
    {
        uint32_t stat = m_ioRegisters.count(address) ? m_ioRegisters[address] : 0u;
        const uint32_t mode = m_ioRegisters.count(0x10003010u) ? m_ioRegisters[0x10003010u] : 0u;
        const uint32_t ctrl = m_ioRegisters.count(0x10003000u) ? m_ioRegisters[0x10003000u] : 0u;

        // M3R and IMT mirror GIF_MODE, PSE mirrors GIF_CTRL, and M3P is the
        // effective PATH3 mask controlled by the VIF1 MSKPATH3 command.
        stat = (stat & ~0xFu) |
               (mode & 0x1u) |
               (m_path3Masked ? 0x2u : 0u) |
               (mode & 0x4u) |
               (ctrl & 0x8u);
        return stat;
    }

    if (address >= 0x10000000 && address < 0x10010000)
    {
        if (address >= 0x10008000 && address < 0x1000F000)
        {
            if ((address & 0xFF) == 0x00)
            {
                uint32_t channelStatus = m_ioRegisters[address] & ~0x100u;
                m_ioRegisters[address] = channelStatus;
                return channelStatus;
            }
        }

        if (address >= 0x10000200 && address < 0x10000300)
        {
            return 0;
        }

        if (address >= 0x1000F200 && address <= 0x1000F260)
        {
            if (address == 0x1000F230)
            {
                return 0x60000;
            }
            if (address == 0x1000F240)
            {
                return 0xF0000002;
            }
            return 0;
        }
    }

    auto it = m_ioRegisters.find(address);
    if (it != m_ioRegisters.end())
    {
        return it->second;
    }

    return 0;
}

void PS2Memory::registerCodeRegion(uint32_t start, uint32_t end)
{
    if (end <= start)
    {
        std::cerr << "Ignoring invalid code region: start=0x" << std::hex << start
                  << " end=0x" << end << std::dec << std::endl;
        return;
    }

    if ((end - start) > PS2_RAM_SIZE)
    {
        std::cerr << "Ignoring oversized code region: start=0x" << std::hex << start
                  << " end=0x" << end << std::dec << std::endl;
        return;
    }

    for (const auto &existing : m_codeRegions)
    {
        if (existing.start == start && existing.end == end)
        {
            return;
        }
    }

    CodeRegion region;
    region.start = start;
    region.end = end;

    size_t sizeInWords = (end - start + 3u) / 4u;
    region.modified.resize(sizeInWords, false);

    m_codeRegions.push_back(region);
    RUNTIME_LOG("Registered code region: " << std::hex << start << " - " << end << std::dec);
}

bool PS2Memory::isAddressInRegion(uint32_t address, const CodeRegion &region)
{
    return (address >= region.start && address < region.end);
}

bool PS2Memory::isCodeAddress(uint32_t address) const
{
    for (const auto &region : m_codeRegions)
    {
        if (address >= region.start && address < region.end)
        {
            return true;
        }
    }
    return false;
}

void PS2Memory::markModified(uint32_t address, uint32_t size)
{
    if (size == 0)
    {
        return;
    }

    const uint64_t writeEnd = static_cast<uint64_t>(address) + static_cast<uint64_t>(size);
    for (auto &region : m_codeRegions)
    {
        const uint64_t regionStart = region.start;
        const uint64_t regionEnd = region.end;
        if (writeEnd <= regionStart || static_cast<uint64_t>(address) >= regionEnd)
        {
            continue;
        }

        uint32_t overlapStart = static_cast<uint32_t>(std::max<uint64_t>(address, regionStart));
        uint32_t overlapEnd = static_cast<uint32_t>(std::min<uint64_t>(writeEnd, regionEnd));

        for (uint32_t addr = overlapStart; addr < overlapEnd; addr += 4)
        {
            size_t bitIndex = (addr - region.start) / 4;
            if (bitIndex < region.modified.size())
            {
                region.modified[bitIndex] = true;
                RUNTIME_LOG("Marked code at " << std::hex << addr << std::dec << " as modified");
            }
        }
    }
}

bool PS2Memory::isCodeModified(uint32_t address, uint32_t size)
{
    if (size == 0)
    {
        return false;
    }

    const uint64_t writeEnd = static_cast<uint64_t>(address) + static_cast<uint64_t>(size);
    for (const auto &region : m_codeRegions)
    {
        const uint64_t regionStart = region.start;
        const uint64_t regionEnd = region.end;
        if (writeEnd <= regionStart || static_cast<uint64_t>(address) >= regionEnd)
        {
            continue;
        }

        uint32_t overlapStart = static_cast<uint32_t>(std::max<uint64_t>(address, regionStart));
        uint32_t overlapEnd = static_cast<uint32_t>(std::min<uint64_t>(writeEnd, regionEnd));

        for (uint32_t addr = overlapStart; addr < overlapEnd; addr += 4)
        {
            size_t bitIndex = (addr - region.start) / 4;
            if (bitIndex < region.modified.size() && region.modified[bitIndex])
            {
                return true; // Found modified code
            }
        }
    }

    return false; // No modifications found
}

void PS2Memory::clearModifiedFlag(uint32_t address, uint32_t size)
{
    if (size == 0)
    {
        return;
    }

    const uint64_t writeEnd = static_cast<uint64_t>(address) + static_cast<uint64_t>(size);
    for (auto &region : m_codeRegions)
    {
        const uint64_t regionStart = region.start;
        const uint64_t regionEnd = region.end;
        if (writeEnd <= regionStart || static_cast<uint64_t>(address) >= regionEnd)
        {
            continue;
        }

        uint32_t overlapStart = static_cast<uint32_t>(std::max<uint64_t>(address, regionStart));
        uint32_t overlapEnd = static_cast<uint32_t>(std::min<uint64_t>(writeEnd, regionEnd));

        for (uint32_t addr = overlapStart; addr < overlapEnd; addr += 4)
        {
            size_t bitIndex = (addr - region.start) / 4;
            if (bitIndex < region.modified.size())
            {
                region.modified[bitIndex] = false;
            }
        }
    }
}
