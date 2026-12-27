// EXPERIMENT (SA_PARDRAW, sa_pardraw.cpp): the second copy of guest RAM and which pages of it or of the game's RAM were
// written. Pages are write protected; the first write to one faults, opens it and is noted. An open page stays open and is
// reported every time (the caller compares it) until it was left alone for a while: a comparison costs far less than a fault. How long depends on the page: when it
// is written again soon after it was closed the time doubles, else it starts again.
// (Windows' own write watch, used first, faults again for every page after each question: 2 ms a frame.)
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace gtasa::pardraw
{
    constexpr uint32_t kPageShift = 12u, kPage = 1u << kPageShift;

    // `bytes` of zeroed memory mapped twice: `view` for the guest code (tracked), `plain` for our own writes to it (not
    // tracked). False: not available
    bool allocateView(size_t bytes, uint8_t *&view, uint8_t *&plain);
    uint8_t *allocatePlain(size_t bytes);

    // Reads of files into watched memory (runtime/ps2_guest_read.h; the first start() switches them over): how many, and how many of
    // them met a protected page, which the system refuses to write. SA_READ_GUARD=0: such a read goes straight there and fails, as before.
    struct FileReads
    {
        std::atomic<uint64_t> all{0}, met{0};
    };
    extern FileReads g_fileReads;

    class PageTracker
    {
    public:
        bool start(uint8_t *base, size_t bytes);
        // the 4 KB pages that may have been written since the last collect, in order (replaces the content)
        void collect(std::vector<uint32_t> &pages);
        void changed(uint32_t page) { m_idle[page / (m_hostPage >> kPageShift)].store(0u, std::memory_order_relaxed); } // the caller found it written
        bool onFault(uintptr_t address); // a write to a protected page; false: not ours
        bool holds(const void *at, size_t bytes) const; // all of it is watched memory
        uint32_t closedIn(const void *at, size_t bytes) const; // protected host pages in memory it holds
        uint64_t faults() const { return m_faults.load(std::memory_order_relaxed); }
        uint32_t open() const { return static_cast<uint32_t>(m_open.size()); }

    private:
        enum State : uint8_t
        {
            Closed = 0,
            Fresh = 1, // opened by a write, not collected yet
            Open = 2
        };
        uint8_t *m_base = nullptr;
        size_t m_bytes = 0;
        uint32_t m_hostPage = kPage;
        std::vector<std::atomic<uint8_t>> m_state, m_idle, m_limit; // per host page; idle: collects without a change, limit: closed after that many
        std::vector<uint32_t> m_open;                      // host pages, in order
        std::vector<uint32_t> m_closedAt;                  // per host page: the collect that closed it
        uint32_t m_collects = 0;
        std::atomic<uint64_t> m_faults{0};
        bool m_first = true;
    };
}
