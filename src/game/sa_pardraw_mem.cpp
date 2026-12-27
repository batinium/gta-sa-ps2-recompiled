// SA_PARDRAW: see sa_pardraw_mem.h
#include "game/sa_pardraw_mem.h"

#include "runtime/ps2_guest_read.h"
#include "util/env.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <csignal>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace gtasa::pardraw
{
    namespace
    {
        constexpr int kMaxTrackers = 4;
        PageTracker *g_trackers[kMaxTrackers] = {};
        std::atomic<int> g_trackerCount{0};

        bool anyFault(uintptr_t address)
        {
            const int n = g_trackerCount.load(std::memory_order_acquire);
            for (int i = 0; i < n; ++i)
                if (g_trackers[i]->onFault(address))
                    return true;
            return false;
        }

        bool readIsGuarded(const void *at, size_t bytes)
        {
            const int n = g_trackerCount.load(std::memory_order_acquire);
            for (int i = 0; i < n; ++i)
                if (g_trackers[i]->holds(at, bytes))
                {
                    static const bool on = sa_env::defaultOn("SA_READ_GUARD");
                    g_fileReads.all.fetch_add(1u, std::memory_order_relaxed);
                    if (g_trackers[i]->closedIn(at, bytes))
                        g_fileReads.met.fetch_add(1u, std::memory_order_relaxed);
                    return on;
                }
            return false;
        }

#if defined(_WIN32)
        LONG CALLBACK onException(EXCEPTION_POINTERS *info)
        {
            const EXCEPTION_RECORD &r = *info->ExceptionRecord;
            if (r.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r.NumberParameters >= 2 && r.ExceptionInformation[0] == 1u && anyFault(r.ExceptionInformation[1]))
                return EXCEPTION_CONTINUE_EXECUTION;
            return EXCEPTION_CONTINUE_SEARCH;
        }
        void catchFaults() { AddVectoredExceptionHandler(1u, &onException); }
        bool protect(uint8_t *at, size_t bytes, bool writable)
        {
            DWORD old = 0;
            return VirtualProtect(at, bytes, writable ? PAGE_READWRITE : PAGE_READONLY, &old) != 0;
        }
        uint32_t hostPageSize() { return kPage; }
#else
        struct sigaction g_oldSegv{}, g_oldBus{};

        void onSignal(int sig, siginfo_t *info, void *context)
        {
            if (anyFault(reinterpret_cast<uintptr_t>(info->si_addr)))
                return;
            const struct sigaction &old = sig == SIGSEGV ? g_oldSegv : g_oldBus;
            if (old.sa_flags & SA_SIGINFO)
                old.sa_sigaction(sig, info, context);
            else if (old.sa_handler != SIG_DFL && old.sa_handler != SIG_IGN)
                old.sa_handler(sig);
            else
                ::sigaction(sig, &old, nullptr); // the access faults again: the crash as without us
        }
        void catchFaults()
        {
            struct sigaction sa{};
            sa.sa_sigaction = &onSignal;
            sa.sa_flags = SA_SIGINFO;
            sigemptyset(&sa.sa_mask);
            ::sigaction(SIGSEGV, &sa, &g_oldSegv);
            ::sigaction(SIGBUS, &sa, &g_oldBus);
        }
        bool protect(uint8_t *at, size_t bytes, bool writable) { return mprotect(at, bytes, writable ? PROT_READ | PROT_WRITE : PROT_READ) == 0; }
        uint32_t hostPageSize() { return static_cast<uint32_t>(sysconf(_SC_PAGESIZE)); }
#endif
    }

#if defined(_WIN32)
    bool allocateView(size_t bytes, uint8_t *&view, uint8_t *&plain)
    {
        const HANDLE section = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, static_cast<DWORD>(bytes >> 32), static_cast<DWORD>(bytes), nullptr);
        if (!section)
            return false;
        view = static_cast<uint8_t *>(MapViewOfFile(section, FILE_MAP_WRITE, 0, 0, bytes));
        plain = static_cast<uint8_t *>(MapViewOfFile(section, FILE_MAP_WRITE, 0, 0, bytes));
        CloseHandle(section); // the two mappings keep it
        return view && plain;
    }
    uint8_t *allocatePlain(size_t bytes) { return static_cast<uint8_t *>(VirtualAlloc(nullptr, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)); }
#elif defined(__ANDROID__)
    bool allocateView(size_t, uint8_t *&, uint8_t *&) { return false; } // no shm_open there, and no build with a scratchpad per thread: never on
    uint8_t *allocatePlain(size_t) { return nullptr; }
#else
    bool allocateView(size_t bytes, uint8_t *&view, uint8_t *&plain)
    {
        char name[64];
        std::snprintf(name, sizeof name, "/sa-pardraw-%d", static_cast<int>(getpid()));
        const int fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
        if (fd < 0)
            return false;
        shm_unlink(name);
        if (ftruncate(fd, static_cast<off_t>(bytes)) != 0)
        {
            close(fd);
            return false;
        }
        void *a = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        void *b = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        close(fd);
        if (a == MAP_FAILED || b == MAP_FAILED)
            return false;
        view = static_cast<uint8_t *>(a);
        plain = static_cast<uint8_t *>(b);
        return true;
    }
    uint8_t *allocatePlain(size_t bytes)
    {
        void *p = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
        return p == MAP_FAILED ? nullptr : static_cast<uint8_t *>(p);
    }
#endif

    FileReads g_fileReads;

    bool PageTracker::start(uint8_t *base, size_t bytes)
    {
        m_base = base;
        m_bytes = bytes;
        m_hostPage = hostPageSize();
        const size_t n = bytes / m_hostPage;
        m_state = std::vector<std::atomic<uint8_t>>(n);
        m_idle = std::vector<std::atomic<uint8_t>>(n);
        m_limit = std::vector<std::atomic<uint8_t>>(n);
        m_closedAt.assign(n, 0u);
        for (std::atomic<uint8_t> &s : m_state)
            s.store(Open); // until the first collect
        const int at = g_trackerCount.load();
        if (at >= kMaxTrackers)
            return false;
        g_trackers[at] = this;
        g_trackerCount.store(at + 1, std::memory_order_release);
        if (at == 0)
        {
            catchFaults();
            ps2_guest_read::g_guarded.store(&readIsGuarded, std::memory_order_release);
        }
        return true;
    }

    bool PageTracker::holds(const void *at, size_t bytes) const
    {
        const uintptr_t base = reinterpret_cast<uintptr_t>(m_base), a = reinterpret_cast<uintptr_t>(at);
        return a >= base && bytes <= m_bytes && a - base <= m_bytes - bytes;
    }

    uint32_t PageTracker::closedIn(const void *at, size_t bytes) const
    {
        const size_t from = static_cast<size_t>(static_cast<const uint8_t *>(at) - m_base);
        uint32_t n = 0;
        for (size_t page = from / m_hostPage; page * m_hostPage < from + bytes; ++page)
            n += m_state[page].load(std::memory_order_relaxed) == Closed;
        return n;
    }

    bool PageTracker::onFault(uintptr_t address)
    {
        const uintptr_t base = reinterpret_cast<uintptr_t>(m_base);
        if (address < base || address >= base + m_bytes)
            return false;
        const size_t page = (address - base) / m_hostPage;
        uint8_t closed = Closed;
        m_state[page].compare_exchange_strong(closed, Fresh, std::memory_order_acq_rel);
        m_faults.fetch_add(1u, std::memory_order_relaxed);
        return protect(m_base + page * m_hostPage, m_hostPage, true);
    }

    void PageTracker::collect(std::vector<uint32_t> &pages)
    {
        constexpr uint8_t kMostIdle = 240u; // collects
        constexpr int kCloseAtOnce = 64; // a closing is a system call
        const uint32_t per = m_hostPage >> kPageShift;
        pages.clear();
        ++m_collects;
        auto report = [&](uint32_t page) {
            for (uint32_t k = 0; k < per; ++k)
                pages.push_back(page * per + k);
        };
        if (m_first) // everything may have been written; from here on it is watched
        {
            m_first = false;
            for (std::atomic<uint8_t> &s : m_state)
                s.store(Closed, std::memory_order_release);
            protect(m_base, m_bytes, false);
            for (uint32_t p = 0; p < m_state.size(); ++p)
                report(p);
            return;
        }
        static_assert(sizeof(std::atomic<uint8_t>) == 1u);
        const size_t had = m_open.size();
        for (size_t p = 0; p < m_state.size(); p += 8u)
        {
            uint64_t eight;
            std::memcpy(&eight, reinterpret_cast<const uint8_t *>(m_state.data()) + p, 8);
            if (!(eight & (~uint64_t{0} / 0xFFu)))
                continue;
            for (size_t i = p; i < p + 8u; ++i)
                if (m_state[i].load(std::memory_order_acquire) == Fresh)
                {
                    m_state[i].store(Open, std::memory_order_relaxed);
                    m_idle[i].store(0u, std::memory_order_relaxed);
                    const int limit = m_limit[i].load(std::memory_order_relaxed);
                    const bool soon = m_collects - m_closedAt[i] < 2u * static_cast<uint32_t>(limit);
                    m_limit[i].store(static_cast<uint8_t>(std::clamp(soon ? 2 * limit : 0, m_hostPage > kPage ? 8 : 20, int{kMostIdle})), std::memory_order_relaxed);
                    m_open.push_back(static_cast<uint32_t>(i));
                }
        }
        std::inplace_merge(m_open.begin(), m_open.begin() + static_cast<std::ptrdiff_t>(had), m_open.end());
        size_t keep = 0;
        int closed = 0;
        for (const uint32_t page : m_open)
        {
            report(page);
            const uint8_t idle = m_idle[page].load(std::memory_order_relaxed);
            const uint8_t limit = m_limit[page].load(std::memory_order_relaxed);
            if (idle >= limit && closed < kCloseAtOnce) // looked at once more by the caller, after this
            {
                ++closed;
                m_closedAt[page] = m_collects;
                m_state[page].store(Closed, std::memory_order_release);
                protect(m_base + static_cast<size_t>(page) * m_hostPage, m_hostPage, false);
                continue;
            }
            if (idle < limit)
                m_idle[page].store(static_cast<uint8_t>(idle + 1u), std::memory_order_relaxed);
            m_open[keep++] = page;
        }
        m_open.resize(keep);
    }
}
