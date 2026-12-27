// [shared] A game's limit adjuster, the part that does not know the game (docs/SHARED_CODE.md): how much of the runtime's RAM the game
// gets (game.ram_mb), the pool level (game.limits), the pools counted (used / peak / size), a full pool reported (the first few
// refusals written out, the rest counted, a toast at most every 900 game frames), the game's main heap walked (free, largest block,
// a line and a toast when it runs low) and the `limits` control command. San Andreas (src/game/sa_limits.cpp) and Bully
// (games/bully/limits.cpp) hand in their pools, their heap and their own words in a Game; the hooks that make the heaps and pools
// bigger stay theirs (they are addresses of the game).
#pragma once

#include "settings/settings.h"

#include <cstdint>
#include <string>
#include <vector>

class PS2Runtime;

namespace core::limits
{
    // A full pool is asked again and again (San Andreas' issue 49: 194,000 times in one load): the first kFullLogLines refusals of each
    // pool are written out, the rest are only counted (`limits`: FULLx<n>). `hit` counts from 1.
    constexpr uint32_t kFullLogLines = 3;
    constexpr bool fullHitLogged(uint32_t hit) { return hit >= 1u && hit <= kFullLogLines; }
    // A pool's toast: the first refusal, then at most one in 900 game frames. `lastPlusOne` is the frame of the last one + 1 (0: none
    // yet), so that refusals before the first frame (the loading screen) do not each make one.
    constexpr bool fullToastDue(uint64_t frame, uint64_t lastPlusOne) { return lastPlusOne == 0u || frame + 1u > lastPlusOne + 900u; }

    // ---- the game's memory: the top of the RAM its heaps may grow to (core/guest/heap.h answers EndOfHeap with it) ----
    struct RamRules
    {
        const char *tag = "limits"; // the log lines' "[tag]"
        const char *env = nullptr;  // the variable that overrides game.ram_mb (SA_RAM_MB, BULLY_RAM_MB)
        const char *file = "";      // the settings file named in the log ("sa.ini")
        const char *where = "";     // where the menu has the row ("General > Memory > Game memory"); "": the game has none
        bool (*keepWhole)() = nullptr; // true: 256 MB stays even with little free memory (Bully: script mods' Lua wants it)
    };
    // 256 when the runtime's RAM block has it (the default on every device), else 128.
    int defaultRamMb();
    // Main thread, once, before the game's heap is made: game.ram_mb (or the variable) made what this computer can give: 32, 64, 128 or
    // 256. 256 needs the whole block: Windows commits it up front, so a machine that could not give 256 MB or has under 1.5 GB of free
    // RAM runs 128 (SA_RAM_FALLBACK=0: no such check). Logged when it differs from what was asked for.
    int decideRamMb(const RamRules &rules);
    // What decideRamMb chose (game.ram_mb before that).
    int ramMb();
    // game.limits: 0 = the PS2's pools, 1 = raised (default), 2 = high.
    int level();

    // ---- a heap's free list (Rockstar's CMemoryHeap shape: a list of free blocks, each with its size and the next one) ----
    struct FreeListShape
    {
        uint32_t first = 0; // the heap's word that points at the first free block
        uint32_t end = 0;   // the list ends at heap + this (its sentinel)
        uint32_t size = 0;  // a block's size
        uint32_t next = 0x10u; // a block's next
    };
    struct HeapStats
    {
        uint32_t free = 0, largest = 0, blocks = 0;
        bool ok = false; // false: the list did not end where it should (the numbers are not to be used)
    };
    // The list walked now: free bytes, the largest block, the number of blocks (game thread: the list does not change under it).
    HeapStats walkFreeList(uint32_t heap, const FreeListShape &shape);

    // ---- pools: CPool (+0 the objects, +4 a flag byte per slot, 0x80 = free; +8 the size) in both games ----
    struct PoolView
    {
        uint32_t objects = 0, flags = 0;
        int size = 0;
    };
    // The pool whose pointer is stored at `pointerAt`; size 0 when there is none (yet) or it does not look like one.
    PoolView poolAt(uint32_t pointerAt);
    int countUsed(const PoolView &v);

    struct Pool
    {
        const char *name;
        uint32_t pointerAt;       // where the game keeps the CPool*
        bool reportsFromNew;      // the game's allocator hook reports a refusal (reportFull); else the count does
        bool fixedSize = false;   // no setting makes it bigger: a full one is only written to the log, without the hint
    };

    // What the game hands in. Every function may be null (nothing of it).
    struct Game
    {
        const char *tag = "limits";  // "[tag] ..." in the log
        const char *problemName = "limits"; // the report row (problem below)
        std::vector<Pool> pools;
        uint32_t mainHeap = 0;       // the heap `limits` shows and heap-low watches (0: none)
        FreeListShape heapShape;
        // a full pool: the log's tail when the menu can raise the pools (" - F2 ... raises the pools (restart)")
        const char *raiseHint = "";
        bool (*canRaise)() = nullptr;  // the pools are not at their highest level
        void (*fullToast)(const char *pool, int size) = nullptr; // the toast of a full pool
        // the heap: the log's tail after "N MB free (largest block M MB)", the toast (when heapLowToastDue says) and the report's note
        const char *heapLowWhy = "";
        void (*heapLowToast)() = nullptr;
        bool (*heapLowToastDue)() = nullptr;
        void (*problem)(const std::string &what, bool error) = nullptr; // a row of the game's own problem report (San Andreas' plugin health)
        bool (*ready)() = nullptr;   // the game runs (a frame will answer the command)
        // the `limits` line: ok ram=.. level=.. heap=.. free=.. largest=.. minfree=.. blocks=..<afterBlocks> frames=..<afterFrames> <pools><tail>
        std::string (*afterBlocks)() = nullptr;
        std::string (*afterFrames)() = nullptr;
        std::string (*tail)() = nullptr;
        // game thread, after the shared counting: each frame (forCommand false) and before a `limits` answer (true)
        void (*poll)(uint64_t frame, bool forCommand) = nullptr;
        // game thread: the answer to `limits <args>` when the game has its own (San Andreas: `ids`); "" = the line
        std::string (*answer)(const std::string &args) = nullptr;
        // `limits reset`: the game's own peaks
        void (*reset)() = nullptr;
    };
    // Main thread, once, after the ELF is loaded: the pools and heap to watch, and the `limits` command.
    void install(PS2Runtime &runtime, Game game);
    // Game thread, once per game frame: pools counted every 30, the heap walked every 60, `limits` answered.
    void frame();
    uint64_t shownFrames();

    // The game made its main heap [start, end).
    void setHeap(uint32_t start, uint32_t end);
    uint32_t heapStart();
    uint32_t heapEnd();
    uint32_t heapFree(); // at the last walk (0: none yet)
    // The main heap walked now (game thread): false before it exists or when the list does not end where it should.
    bool heapFreeNow(uint32_t &freeBytes, uint32_t &largestBytes);

    // The game's allocator gave none (game thread); false: this refusal is only counted (fullHitLogged).
    bool reportFull(int pool, uint32_t caller, bool fromNew);
    // The game asked a pool for `asked` slots and got `size`.
    void noteCreated(int pool, int asked, int size);
    PoolView poolNow(int i);
    int poolUsed(int i); // at the last count
    const char *poolName(int i);
    int watchedPools();

    // F2 General > Memory: Game memory (game.ram_mb) and the pool level (game.limits), both after a restart. The texts are the game's
    // (TR_NOOP in its file). A row without a label is not made: everybody gets `def` (San Andreas since 0.1.3), only `env` changes it.
    struct Row
    {
        const char *env = nullptr; // the variable that overrides it
        const char *label = "", *help = "";
        std::vector<settings::Choice> choices;
        int def = 0;
    };
    struct Rows
    {
        Row ram;   // game.ram_mb
        Row level; // game.limits
    };
    void registerSettings(const Rows &rows);
}
