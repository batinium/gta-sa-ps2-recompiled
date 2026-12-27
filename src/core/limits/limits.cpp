// See limits.h. Moved out of San Andreas' sa_limits.cpp (2026-12-22) for Bully; San Andreas' lines and `limits` answer are as before.
#include "core/limits/limits.h"

#include "platform/memory.h"         // free RAM for the 256 MB fallback
#include "ps2_runtime.h"
#include "runtime/ps2_control.h"
#include "runtime/ps2_memory.h"
#include "runtime/ps2_write_watch.h" // usableBytes (Windows commit fallback)
#include "util/env.h"
#include "util/settings_rows.h" // settings::Rows

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <utility>

namespace core::limits
{
    namespace
    {
        constexpr int kMostPools = 64;

        const uint8_t *g_ram = nullptr;
        std::unique_ptr<Game> g_game;
        Rows g_rows;

        std::atomic<int> g_ramMb{256};
        std::atomic<int> g_level{1};
        bool g_ramDecided = false;
        bool g_installed = false;

        std::atomic<uint32_t> g_heapStart{0}, g_heapEnd{0};
        std::atomic<uint32_t> g_heapFree{0}, g_heapLargest{0}, g_heapMinFree{0xFFFFFFFFu}, g_heapFreeBlocks{0};
        std::atomic<bool> g_heapLowShown{false};
        std::atomic<uint64_t> g_frames{0};

        std::atomic<int> g_created[kMostPools], g_requested[kMostPools];
        std::atomic<int> g_used[kMostPools], g_peak[kMostPools];
        std::atomic<uint32_t> g_fullHits[kMostPools];
        uint64_t g_lastToast[kMostPools] = {};

        std::mutex g_replyMutex;
        std::vector<std::pair<ps2control::Reply, std::string>> g_pendingReplies; // (reply, args) answered on the game thread (a consistent heap walk)

        bool inBlock(uint32_t a, uint32_t n) { return a + n <= PS2_RAM_SIZE && a + n >= a; }
        uint32_t guestWord(uint32_t a)
        {
            a &= 0x1FFFFFFFu;
            if (!g_ram || !inBlock(a, 4))
                return 0;
            uint32_t v;
            std::memcpy(&v, g_ram + a, 4);
            return v;
        }

        int poolTotal() { return g_game ? std::min<int>(static_cast<int>(g_game->pools.size()), kMostPools) : 0; }

        void pollPools()
        {
            for (int i = 0; i < poolTotal(); ++i)
            {
                const PoolView v = poolNow(i);
                if (!v.size)
                    continue;
                const int used = countUsed(v);
                g_used[i].store(used);
                if (used > g_peak[i].load())
                    g_peak[i].store(used);
                if (used >= v.size && !g_game->pools[i].reportsFromNew) // the others report from their allocator
                    reportFull(i, 0u, false);
            }
        }

        void pollHeap()
        {
            if (!g_game || !g_game->mainHeap)
                return;
            const HeapStats s = walkFreeList(g_game->mainHeap, g_game->heapShape);
            if (!s.ok)
                return;
            g_heapFree.store(s.free);
            g_heapLargest.store(s.largest);
            g_heapFreeBlocks.store(s.blocks);
            if (s.free < g_heapMinFree.load())
                g_heapMinFree.store(s.free);
            const bool low = s.free < 1048576u;
            if (low && !g_heapLowShown.exchange(true))
            {
                std::fprintf(stderr, "[%s] game heap low: %.2f MB free (largest block %.2f MB)%s\n", g_game->tag, s.free / 1048576.0,
                             s.largest / 1048576.0, g_game->heapLowWhy);
                if (g_game->heapLowToast && (!g_game->heapLowToastDue || g_game->heapLowToastDue()))
                    g_game->heapLowToast();
                if (g_game->problem)
                    g_game->problem("game heap low (under 1 MB free)", false);
            }
            else if (!low && s.free > 2u * 1048576u)
                g_heapLowShown.store(false);
        }

        std::string limitsLine()
        {
            std::string out;
            char b[256];
            std::snprintf(b, sizeof(b), "ok ram=%dMB level=%d heap=0x%08x-0x%08x (%.2fMB) free=%.2fMB largest=%.2fMB minfree=%.2fMB blocks=%u",
                          g_ramMb.load(), level(), g_heapStart.load(), g_heapEnd.load(), (g_heapEnd.load() - g_heapStart.load()) / 1048576.0,
                          g_heapFree.load() / 1048576.0, g_heapLargest.load() / 1048576.0,
                          g_heapMinFree.load() == 0xFFFFFFFFu ? 0.0 : g_heapMinFree.load() / 1048576.0, g_heapFreeBlocks.load());
            out = b;
            if (g_game && g_game->afterBlocks)
                out += g_game->afterBlocks();
            std::snprintf(b, sizeof(b), " frames=%llu", static_cast<unsigned long long>(g_frames.load()));
            out += b;
            if (g_game && g_game->afterFrames)
                out += g_game->afterFrames();
            for (int i = 0; i < poolTotal(); ++i)
            {
                const PoolView v = poolNow(i);
                std::string name = g_game->pools[i].name;
                std::replace(name.begin(), name.end(), ' ', '_');
                std::snprintf(b, sizeof(b), " %s=%d/%d/%d%s", name.c_str(), g_used[i].load(), g_peak[i].load(), v.size,
                              g_fullHits[i].load() ? (" FULLx" + std::to_string(g_fullHits[i].load())).c_str() : "");
                out += b;
            }
            if (g_game && g_game->tail)
                out += g_game->tail();
            return out;
        }
    }

    int defaultRamMb() { return PS2_RAM_SIZE >= 0x10000000u ? 256 : 128; }

    int decideRamMb(const RamRules &rules)
    {
        if (g_ramDecided)
            return g_ramMb.load();
        g_ramDecided = true;
        if (rules.env)
            if (const auto e = sa_env::optInt(rules.env))
                g_ramMb.store(*e);
        const int want = g_ramMb.load();
        // 256: the whole block of this build (PS2X_EE_RAM_MB 256, 0..0x0FFFFFFF: ends at the IO window, never beyond); 128 / 64 as before
        int mb = want >= 256 && PS2_RAM_SIZE >= 0x10000000u ? 256 : want >= 128 && PS2_RAM_SIZE >= 0x08000000u ? 128 : want >= 64 && PS2_RAM_SIZE >= 0x04000000u ? 64 : 32;
        // 256 needs the whole block: Windows commits it up front (MEM_COMMIT charges the system's commit limit), so a machine that could
        // not give 256 MB (ps2writewatch::usableBytes) or has under 1.5 GB of free RAM runs the 128 MB heap instead. SA_RAM_FALLBACK=0: no
        // such check.
        if (mb == 256 && sa_env::defaultOn("SA_RAM_FALLBACK"))
        {
            const size_t usable = ps2writewatch::usableBytes();
            const uint64_t avail = platform::memoryInfo().availableBytes;
            if (usable && usable < 0x10000000u)
            {
                std::fprintf(stderr, "[%s] game memory 256 MB: only %zu MB of the RAM block could be committed, using 128 MB\n", rules.tag, usable >> 20);
                mb = 128;
            }
            else if (avail && avail < (1536ull << 20) && !(rules.keepWhole && rules.keepWhole()))
            {
                std::fprintf(stderr, "[%s] game memory 256 MB: only %llu MB of memory free, using 128 MB\n", rules.tag, (unsigned long long)(avail >> 20));
                mb = 128;
            }
        }
        if (mb != want)
            std::fprintf(stderr, "[%s] game memory %d MB asked for, %d MB used\n", rules.tag, want, mb);
        else if (mb == 128 && defaultRamMb() == 256)
        {
            if (*rules.where)
                std::fprintf(stderr, "[%s] game memory 128 MB (set in %s / %s); the default on this computer is 256 MB: %s\n", rules.tag, rules.file,
                             rules.env ? rules.env : "", rules.where);
            else
                std::fprintf(stderr, "[%s] game memory 128 MB (%s); the default on this computer is 256 MB\n", rules.tag, rules.env ? rules.env : "");
        }
        g_ramMb.store(mb);
        return mb;
    }

    int ramMb() { return g_ramMb.load(); }
    int level() { return std::clamp(g_level.load(), 0, 2); }

    HeapStats walkFreeList(uint32_t heap, const FreeListShape &shape)
    {
        HeapStats s;
        if (!g_ram || !heap)
            return s;
        const uint32_t end = heap + shape.end;
        uint32_t p = guestWord(heap + shape.first);
        for (int n = 0; n < 2000000 && p && p != end; ++n)
        {
            if (!inBlock(p & 0x1FFFFFFFu, std::max(shape.size, shape.next) + 8u)) // San Andreas: 0x18
                return s;
            const uint32_t size = guestWord(p + shape.size);
            s.free += size;
            s.largest = std::max(s.largest, size);
            ++s.blocks;
            p = guestWord(p + shape.next);
        }
        s.ok = p == end;
        return s;
    }

    PoolView poolAt(uint32_t pointerAt)
    {
        PoolView v;
        const uint32_t p = guestWord(pointerAt);
        if (!p || !inBlock(p & 0x1FFFFFFFu, 0x14))
            return v;
        v.objects = guestWord(p);
        v.flags = guestWord(p + 4);
        v.size = static_cast<int>(guestWord(p + 8));
        if (v.size < 0 || v.size > 1000000 || !inBlock(v.flags & 0x1FFFFFFFu, static_cast<uint32_t>(v.size)))
            v.size = 0;
        return v;
    }

    int countUsed(const PoolView &v)
    {
        int n = 0;
        const uint8_t *f = g_ram + (v.flags & 0x1FFFFFFFu);
        for (int i = 0; i < v.size; ++i)
            n += (f[i] & 0x80u) == 0u;
        return n;
    }

    PoolView poolNow(int i) { return i >= 0 && i < poolTotal() ? poolAt(g_game->pools[i].pointerAt) : PoolView{}; }
    int poolUsed(int i) { return i >= 0 && i < poolTotal() ? g_used[i].load() : 0; }
    const char *poolName(int i) { return i >= 0 && i < poolTotal() ? g_game->pools[i].name : ""; }
    int watchedPools() { return poolTotal(); }

    void noteCreated(int i, int asked, int size)
    {
        if (i < 0 || i >= kMostPools)
            return;
        g_requested[i].store(asked);
        g_created[i].store(size);
    }

    bool reportFull(int i, uint32_t caller, bool fromNew)
    {
        if (i < 0 || i >= poolTotal())
            return false;
        const uint32_t hit = g_fullHits[i].fetch_add(1) + 1;
        const uint64_t now = g_frames.load();
        const bool toast = fullToastDue(now, g_lastToast[i]);
        if (!fullHitLogged(hit) && !toast)
            return false;
        const PoolView v = poolNow(i);
        const bool fixed = g_game->pools[i].fixedSize, raise = !fixed && g_game->canRaise && g_game->canRaise();
        if (fullHitLogged(hit))
        {
            std::fprintf(stderr, "[%s] %s pool full (%d of %d in use)%s caller 0x%08x: the game cannot create one more%s%s\n", g_game->tag,
                         g_game->pools[i].name, v.size ? countUsed(v) : -1, v.size, fromNew ? "," : "", caller, raise ? g_game->raiseHint : "",
                         hit == kFullLogLines ? " (further ones are counted, not logged: `limits`)" : "");
            std::fflush(stderr);
            if (g_game->problem)
                g_game->problem(std::string(g_game->pools[i].name) + " pool full: the game could not create one more", true);
        }
        if (toast)
        {
            g_lastToast[i] = now + 1u;
            if (g_game->fullToast && !fixed)
                g_game->fullToast(g_game->pools[i].name, v.size);
        }
        return fullHitLogged(hit);
    }

    void setHeap(uint32_t start, uint32_t end)
    {
        g_heapStart.store(start);
        g_heapEnd.store(end);
    }
    uint32_t heapStart() { return g_heapStart.load(); }
    uint32_t heapEnd() { return g_heapEnd.load(); }
    uint32_t heapFree() { return g_heapFree.load(); }

    bool heapFreeNow(uint32_t &freeBytes, uint32_t &largestBytes)
    {
        if (!g_ram || !g_heapStart.load() || !g_game || !g_game->mainHeap)
            return false;
        const HeapStats s = walkFreeList(g_game->mainHeap, g_game->heapShape);
        if (!s.ok)
            return false;
        freeBytes = s.free;
        largestBytes = s.largest;
        return true;
    }

    uint64_t shownFrames() { return g_frames.load(); }

    void frame()
    {
        if (!g_game)
            return;
        const uint64_t f = g_frames.fetch_add(1) + 1;
        if (f % 30u == 0u)
            pollPools();
        if (f % 60u == 0u)
            pollHeap();
        if (g_game->poll)
            g_game->poll(f, false);
        std::vector<std::pair<ps2control::Reply, std::string>> replies;
        {
            std::lock_guard<std::mutex> lock(g_replyMutex);
            replies.swap(g_pendingReplies);
        }
        if (replies.empty())
            return;
        pollPools();
        pollHeap();
        if (g_game->poll)
            g_game->poll(f, true);
        std::string line;
        for (auto &r : replies)
        {
            std::string own = g_game->answer ? g_game->answer(r.second) : std::string();
            if (!own.empty())
            {
                r.first(own);
                continue;
            }
            if (line.empty())
                line = limitsLine();
            r.first(line);
        }
    }

    void install(PS2Runtime &runtime, Game game)
    {
        g_ram = runtime.memory().getRDRAM();
        g_game = std::make_unique<Game>(std::move(game));
        if (g_rows.level.env)
            if (const auto e = sa_env::optInt(g_rows.level.env))
                g_level.store(*e);
        for (int i = 0; i < kMostPools; ++i)
        {
            g_created[i].store(0);
            g_requested[i].store(0);
            g_used[i].store(0);
            g_peak[i].store(0);
            g_fullHits[i].store(0);
        }
        g_installed = true;
        // limits [reset] -> ok ram=.. heap=.. free=.. <pool>=used/peak/size ...
        ps2control::addCommand("limits", [](const std::string &args, ps2control::Reply reply) {
            if (args == "reset")
            {
                for (int i = 0; i < kMostPools; ++i)
                {
                    g_peak[i].store(0);
                    g_fullHits[i].store(0);
                }
                g_heapMinFree.store(0xFFFFFFFFu);
                if (g_game->reset)
                    g_game->reset();
            }
            if ((g_game->ready && !g_game->ready()) || g_frames.load() == 0) // no game frame yet: the last numbers
            {
                if (args == "ids")
                    return reply(std::string("error no game frame yet"));
                return reply(limitsLine());
            }
            std::lock_guard<std::mutex> lock(g_replyMutex);
            g_pendingReplies.emplace_back(std::move(reply), args);
        });
    }

    void registerSettings(const Rows &rows)
    {
        g_rows = rows;
        g_ramMb.store(rows.ram.def);
        g_level.store(rows.level.def);
        const settings::Rows memory{"Game", "Limits"};
        const auto row = [&memory](const char *key, const Row &r, void (*change)(int)) {
            if (!*r.label)
                return; // no choice in this game
            settings::Spec s = memory.spec(key, r.label, r.help, settings::Type::Choice, r.def, r.env ? r.env : "");
            s.choices = r.choices;
            s.apply = settings::Apply::Restart;
            s.onChange = change;
            settings::add(s);
        };
        row("game.ram_mb", rows.ram, [](int v) {
            if (!g_ramDecided)
                g_ramMb.store(v);
        });
        row("game.limits", rows.level, [](int v) {
            if (!g_installed)
                g_level.store(v);
        });
    }
}
