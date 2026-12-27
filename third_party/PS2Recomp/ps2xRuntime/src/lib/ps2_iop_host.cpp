#include "ps2_iop_host.h"
#include "runtime/ps2_iop_native.h" // [gta-recomp]
#include "runtime/ps2_audio_out.h"
#include "runtime/ps2_audio_ahead.h"
#include "runtime/ps2_game_held.h" // [sa]
#include "runtime/ps2_perf.h"
#include "runtime/ps2_disc_image.h"

#include "ps2_runtime.h"
#include "ThreadNaming.h"
#include "ps2x/iop/iop_subsystem.h"
#include "ps2_stubs.h"
#include "Kernel/Stubs/SIF.h"
#include "runtime/ps2_memory.h"
#include "Kernel/Stubs/MemoryCard.h"
#include "Kernel/Syscalls/Common.h"
#include "Kernel/Syscalls/RPC.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <limits>
#include <utility>

#if !defined(_WIN32)
#include <sys/types.h>
#endif

// ---- [sa] the IOP thread (ps2_iop_host.h, Access) --------------------------------------------------------------------
namespace
{
    thread_local bool t_onIopThread = false;

    int64_t nowNs()
    {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(ps2x::hostNow().time_since_epoch()).count();
    }

    void raiseTo(std::atomic<int64_t> &max, int64_t v)
    {
        int64_t old = max.load(std::memory_order_relaxed);
        while (v > old && !max.compare_exchange_weak(old, v, std::memory_order_relaxed))
        {
        }
    }
}

bool PS2IopHostAdapter::onIopThread() { return t_onIopThread; }

bool PS2IopHostAdapter::statsOn()
{
    static const bool on = [] { const char *v = std::getenv("PS2X_IOP_STATS"); return v && v[0] == '1'; }();
    return on;
}

PS2IopHostAdapter::Access::Access(PS2IopHostAdapter &owner, bool rpc) : m_owner(owner)
{
    if (!owner.m_iopMutex.try_lock())
    {
        const int64_t t0 = statsOn() ? nowNs() : 0;
        owner.m_iopWaiters.fetch_add(1, std::memory_order_acq_rel);
        owner.m_iopMutex.lock();
        owner.m_iopWaiters.fetch_sub(1, std::memory_order_acq_rel);
        if (t0)
        {
            const int64_t ns = nowNs() - t0;
            owner.m_iopStats.waits.fetch_add(1, std::memory_order_relaxed);
            owner.m_iopStats.waitNs.fetch_add(ns, std::memory_order_relaxed);
            raiseTo(owner.m_iopStats.waitMaxNs, ns);
        }
    }
    // what the IOP sent before this access reaches the EE before it: nothing new can be posted while the lock is held
    if ((owner.m_hasMail.load(std::memory_order_acquire) || owner.m_hasRpc.load(std::memory_order_acquire)) &&
        std::this_thread::get_id() == owner.m_eeThread)
    {
        owner.deliverMail();
        if (owner.runRpcs()) // the IOP thread had not come to them
            owner.m_iopStats.helped.fetch_add(1, std::memory_order_relaxed);
    }
    if (statsOn())
    {
        owner.m_iopStats.accesses.fetch_add(1, std::memory_order_relaxed);
        if (rpc)
            m_startNs = nowNs();
    }
}

PS2IopHostAdapter::Access::~Access()
{
    if (m_startNs)
    {
        m_owner.m_iopStats.rpcs.fetch_add(1, std::memory_order_relaxed);
        m_owner.m_iopStats.rpcNs.fetch_add(nowNs() - m_startNs, std::memory_order_relaxed);
    }
    m_owner.m_iopMutex.unlock();
}

bool PS2IopHostAdapter::tryAccess(int ms)
{
    const auto until = ps2x::hostNow() + std::chrono::milliseconds(ms);
    while (!m_iopMutex.try_lock())
    {
        if (ps2x::hostNow() >= until)
            return false;
        std::this_thread::yield();
    }
    return true;
}

void PS2IopHostAdapter::post(Mail &&mail)
{
    if (statsOn())
    {
        m_iopStats.mails.fetch_add(1, std::memory_order_relaxed);
        m_iopStats.mailBytes.fetch_add(mail.size, std::memory_order_relaxed);
    }
    std::lock_guard<std::mutex> lock(m_mailMutex);
    m_mail.push_back(std::move(mail));
    m_hasMail.store(true, std::memory_order_release);
}

void PS2IopHostAdapter::deliverMail()
{
    // one at a time: a delivery that ends up here again (a command's handler) goes on with the next, in order
    for (;;)
    {
        Mail mail;
        {
            std::lock_guard<std::mutex> lock(m_mailMutex);
            if (m_mail.empty())
            {
                m_hasMail.store(false, std::memory_order_relaxed);
                return;
            }
            mail = std::move(m_mail.front());
            m_mail.pop_front();
        }
        switch (mail.kind)
        {
        case Mail::Kind::Write: (void)writeGuest(mail.address, mail.data.data(), mail.size); break;
        case Mail::Kind::Zero: (void)zeroGuest(mail.address, mail.size); break;
        case Mail::Kind::Command: (void)sendSifCommand(mail.address, mail.data.data(), mail.size); break;
        case Mail::Kind::Done: mail.done(); break;
        }
    }
}

bool PS2IopHostAdapter::startRpc(const ps2x::iop::RpcRequest &request, std::function<void(const ps2x::iop::RpcResult &)> done)
{
    if (!m_thread.joinable() || m_threadStop.load(std::memory_order_relaxed) || std::this_thread::get_id() != m_eeThread)
        return false;
    uint8_t *source = nullptr;
    if (request.send.size != 0u && !guestRange(request.send.address, request.send.size, source))
        return false;
    Rpc rpc{request, std::vector<uint8_t>(source, source + (source ? request.send.size : 0u)), std::move(done)};
    m_iopStats.async.fetch_add(1, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(m_mailMutex);
        m_rpcs.push_back(std::move(rpc));
        m_hasRpc.store(true, std::memory_order_release);
    }
    { std::lock_guard<std::mutex> lock(m_sleepMutex); } // it either sees m_hasRpc or sleeps already
    m_sleepCv.notify_one();
    return true;
}

bool PS2IopHostAdapter::runRpcs()
{
    if (!m_hasRpc.load(std::memory_order_acquire) || m_runningRpc) // m_runningRpc: the IOP itself asked for something
        return false;
    bool ran = false;
    for (;;)
    {
        Rpc rpc;
        {
            std::lock_guard<std::mutex> lock(m_mailMutex);
            if (m_rpcs.empty())
            {
                m_hasRpc.store(false, std::memory_order_relaxed);
                return ran;
            }
            rpc = std::move(m_rpcs.front());
            m_rpcs.pop_front();
        }
        m_runningRpc = &rpc;
        ps2x::iop::RpcResult result;
        try
        {
            result = m_iop->handleRpc(rpc.request);
        }
        catch (const std::exception &e) // must not end the IOP thread
        {
            std::fprintf(stderr, "[iop] RPC 0x%x failed: %s\n", rpc.request.sid, e.what());
        }
        m_runningRpc = nullptr;
        if (onIopThread())
            post({Mail::Kind::Done, 0u, 0u, {}, [done = std::move(rpc.done), result] { done(result); }});
        else
            rpc.done(result);
        ran = true;
    }
}

void PS2IopHostAdapter::finishRpcs()
{
    const Access access(*this, true); // none runs while this is held; it delivers the ends and runs what still waits
}

void PS2IopHostAdapter::feedThread(ps2x::iop::IopSubsystem &iop, uint64_t eeCycles)
{
    m_fedCycles.store(m_fedCycles.load(std::memory_order_relaxed) + eeCycles, std::memory_order_relaxed);
    if (!m_thread.joinable())
    {
        m_eeThread = std::this_thread::get_id();
        m_iop = &iop;
        m_threadStop.store(false, std::memory_order_relaxed);
        // the game thread's floating-point mode: the mix's limiter computes as it did there
        m_thread = ps2x::Thread(8u << 20, true, [this, &iop, fp = ps2x::fpControl()] { threadMain(iop, fp); });
    }
    if (m_hasMail.load(std::memory_order_acquire))
    {
        ps2perf::PhaseScope iopTime(ps2perf::Phase::Iop);
        deliverMail();
    }
}

void PS2IopHostAdapter::stopThread()
{
    if (!m_thread.joinable())
        return;
    {
        std::lock_guard<std::mutex> lock(m_sleepMutex);
        m_threadStop.store(true, std::memory_order_relaxed);
    }
    m_sleepCv.notify_all();
    m_thread.join();
    std::lock_guard<std::mutex> lock(m_mailMutex);
    m_mail.clear();
    m_rpcs.clear();
    m_hasRpc.store(false, std::memory_order_relaxed);
    m_hasMail.store(false, std::memory_order_relaxed);
}

// IOP time follows the host clock, as PS2Runtime::advanceIopEeCycles makes it do on the game thread: at least up to now
// (at most 50 ms in one go, a lag over 1 s is dropped), ahead of it only as far as the EE has come and never over 30 ms;
// no more than 30 ms of sound is made ahead (PS2X_IOP_CAP). An EE that gives no cycles for half a second is stopped (the
// app in the background, a debugger), not busy: the IOP then stands still with it, and that time does not count.
void PS2IopHostAdapter::threadMain(ps2x::iop::IopSubsystem &iop, ps2x::FpControl fp)
{
    t_onIopThread = true;
    ThreadNaming::SetCurrentThreadName("IopThread");
    ps2x::setFpControl(fp);

    constexpr uint64_t kEeHz = 294912000u;
    constexpr double kCyclesPerMs = kEeHz / 1000.0;
    constexpr uint64_t kSlice = kEeHz / 4000u; // 0.25 ms: how long an RPC may have to wait, in IOP time
    constexpr uint64_t kMaxStep = kEeHz / 20u;
    constexpr uint64_t kMaxLag = kEeHz;
    constexpr double kMaxAheadMs = 30.0;
    constexpr uint64_t kMaxAhead = kEeHz * 30u / 1000u;
    constexpr int64_t kStoppedNs = 500'000'000;
    constexpr auto kNap = std::chrono::milliseconds(2); // [sa] (was 1 but on phones) fewer wake-ups; an RPC ends it at once
    const int64_t origin = nowNs();
    int64_t lastFeed = origin, lastReport = origin;
    uint64_t given = 0, seen = 0;
    double forgivenMs = 0.0; // host time the IOP was let off, which its sound is therefore short of
    seen = m_fedCycles.load(std::memory_order_relaxed);

    auto forgive = [&](uint64_t cycles) {
        given += cycles;
        const double ahead = ps2AudioProducedAheadMs();
        if (ahead != 0.0) // sound has been made: the clock it is measured against runs
            forgivenMs = std::min(forgivenMs + cycles / kCyclesPerMs, std::max(forgivenMs, kMaxAheadMs - ahead));
    };
    auto nap = [&](std::chrono::milliseconds d) {
        std::unique_lock<std::mutex> lock(m_sleepMutex);
        ps2x::waitFor(m_sleepCv, lock, d, [&] {
            return m_threadStop.load(std::memory_order_relaxed) || m_hasRpc.load(std::memory_order_acquire);
        });
    };
    auto serveRpcs = [&] {
        if (!m_hasRpc.load(std::memory_order_acquire))
            return;
        std::lock_guard<ps2x::RecursiveMutex> lock(m_iopMutex);
        runRpcs();
    };

    while (!m_threadStop.load(std::memory_order_relaxed))
    {
        serveRpcs();
        const int64_t now = nowNs();
        const uint64_t host = static_cast<uint64_t>(static_cast<double>(now - origin) * (kEeHz / 1e9));
        const uint64_t fed = m_fedCycles.load(std::memory_order_relaxed);
        const uint64_t ee = fed - seen;
        seen = fed;
        if (statsOn() && now - lastReport >= 5'000'000'000)
        {
            lastReport = now;
            reportStats(true);
        }
        if (ee != 0u)
            lastFeed = now;
        else if (now - lastFeed > kStoppedNs || g_ps2GameHeld.load(std::memory_order_relaxed))
        {
            if (host > given)
                forgive(host - given);
            m_iopStats.frozen.fetch_add(1, std::memory_order_relaxed);
            nap(std::chrono::milliseconds(5));
            continue;
        }
        if (host > given + kMaxLag)
            forgive(host - kMaxLag - given);
        const uint64_t target = std::max(host, std::min(given + ee, host + kMaxAhead));
        uint64_t cycles = target > given ? target - given : 0u;
        const bool more = cycles > kMaxStep;
        cycles = std::min(cycles, kMaxStep);
        given += cycles;
        while (cycles != 0u && !m_threadStop.load(std::memory_order_relaxed))
        {
            if (ps2AudioAheadOver(forgivenMs, kMaxAheadMs))
            {
                m_iopStats.capped.fetch_add(1, std::memory_order_relaxed);
                break; // waits for the wall clock; these cycles are not given later
            }
            const uint64_t slice = std::min(cycles, kSlice);
            cycles -= slice;
            while (m_iopWaiters.load(std::memory_order_acquire) != 0) // the game thread first
                std::this_thread::yield();
            serveRpcs();
            const int64_t t0 = statsOn() ? nowNs() : 0;
            {
                std::lock_guard<ps2x::RecursiveMutex> lock(m_iopMutex);
                iop.runEeCycles(slice);
            }
            if (t0)
            {
                const int64_t ns = nowNs() - t0;
                m_iopStats.slices.fetch_add(1, std::memory_order_relaxed);
                m_iopStats.busyNs.fetch_add(ns, std::memory_order_relaxed);
                raiseTo(m_iopStats.sliceMaxNs, ns);
            }
        }
        if (!more)
            nap(kNap);
    }
}

void PS2IopHostAdapter::noteInlineRun(int64_t ns)
{
    m_iopStats.slices.fetch_add(1, std::memory_order_relaxed);
    m_iopStats.busyNs.fetch_add(ns, std::memory_order_relaxed);
    raiseTo(m_iopStats.sliceMaxNs, ns);
    static int64_t last = nowNs();
    if (const int64_t now = nowNs(); now - last >= 5'000'000'000)
    {
        last = now;
        reportStats(false);
    }
}

void PS2IopHostAdapter::reportStats(bool threaded) // every 5 s
{
    Stats &s = m_iopStats;
    auto take = [](auto &v) { return v.exchange(0, std::memory_order_relaxed); };
    const double busy = take(s.busyNs) / 1e6, sliceMax = take(s.sliceMaxNs) / 1e6, rpc = take(s.rpcNs) / 1e6;
    const double wait = take(s.waitNs) / 1e6, waitMax = take(s.waitMaxNs) / 1e6;
    std::fprintf(stderr,
                 "[iop] %s, 5 s: busy %.1f ms (%llu runs, longest %.2f ms), ahead %.1f ms, capped %llu, stopped %llu | game thread: %llu RPCs "
                 "%.1f ms, %llu given away, %llu of them run here after all, %llu accesses, %llu waits %.2f ms (longest %.2f ms) | mail %llu (%llu KB)\n",
                 threaded ? "own thread" : "game thread", busy, (unsigned long long)take(s.slices), sliceMax, ps2AudioProducedAheadMs(),
                 (unsigned long long)take(s.capped), (unsigned long long)take(s.frozen), (unsigned long long)take(s.rpcs), rpc,
                 (unsigned long long)take(s.async), (unsigned long long)take(s.helped),
                 (unsigned long long)take(s.accesses), (unsigned long long)take(s.waits), wait, waitMax, (unsigned long long)take(s.mails),
                 (unsigned long long)(take(s.mailBytes) >> 10));
}

PS2IopHostAdapter::CallScope::CallScope(PS2IopHostAdapter &owner, R5900Context *context, uint8_t *rdram)
    : m_lock(owner.m_callMutex),
      m_owner(&owner),
      m_previousContext(owner.m_activeContext),
      m_previousRdram(owner.m_activeRdram),
      m_previousToken(owner.m_activeToken)
{
    m_token = owner.m_nextToken++;
    if (m_token == 0)
    {
        m_token = owner.m_nextToken++;
    }
    owner.m_activeContext = context;
    owner.m_activeRdram = rdram;
    owner.m_activeToken = m_token;
}

PS2IopHostAdapter::CallScope::~CallScope()
{
    release();
}

PS2IopHostAdapter::CallScope::CallScope(CallScope &&other) noexcept
    : m_lock(std::move(other.m_lock)),
      m_owner(std::exchange(other.m_owner, nullptr)),
      m_previousContext(other.m_previousContext),
      m_previousRdram(other.m_previousRdram),
      m_previousToken(other.m_previousToken),
      m_token(other.m_token)
{
}

PS2IopHostAdapter::CallScope &PS2IopHostAdapter::CallScope::operator=(CallScope &&other) noexcept
{
    if (this != &other)
    {
        release();
        m_lock = std::move(other.m_lock);
        m_owner = std::exchange(other.m_owner, nullptr);
        m_previousContext = other.m_previousContext;
        m_previousRdram = other.m_previousRdram;
        m_previousToken = other.m_previousToken;
        m_token = other.m_token;
    }
    return *this;
}

void PS2IopHostAdapter::CallScope::release()
{
    if (m_owner)
    {
        m_owner->m_activeContext = m_previousContext;
        m_owner->m_activeRdram = m_previousRdram;
        m_owner->m_activeToken = m_previousToken;
        m_owner = nullptr;
    }
}

PS2IopHostAdapter::PS2IopHostAdapter(PS2Runtime &runtime)
    : m_runtime(runtime)
{
}

PS2IopHostAdapter::~PS2IopHostAdapter()
{
    stopThread(); // [sa]
    std::lock_guard<std::mutex> lock(m_hostFileMutex);
    for (auto &[handle, file] : m_hostFiles)
    {
        (void)handle;
        if (file.stream)
        {
            std::fclose(file.stream);
        }
    }
    m_hostFiles.clear();
}

PS2IopHostAdapter::CallScope PS2IopHostAdapter::enterCall(R5900Context *context, uint8_t *rdram)
{
    return CallScope(*this, context, rdram);
}

bool PS2IopHostAdapter::guestRange(uint32_t address, size_t size, uint8_t *&begin) const
{
    begin = nullptr;
    uint8_t *const rdram = m_activeRdram
                               ? m_activeRdram
                               : m_runtime.memory().getRDRAM();
    if (!rdram)
    {
        return false;
    }
    if (size == 0)
    {
        begin = getMemPtr(rdram, address);
        return begin != nullptr;
    }
    if (size - 1 > std::numeric_limits<uint32_t>::max() - address)
    {
        return false;
    }
    uint8_t *const first = getMemPtr(rdram, address);
    uint8_t *const last = getMemPtr(rdram, address + static_cast<uint32_t>(size - 1));
    if (!first || !last || last < first || static_cast<size_t>(last - first) != size - 1)
    {
        return false;
    }
    begin = first;
    return true;
}

bool PS2IopHostAdapter::readGuest(uint32_t address, void *destination, size_t size) const
{
    if (!destination && size != 0)
    {
        return false;
    }
    if (m_runningRpc && address == m_runningRpc->request.send.address && size <= m_runningRpc->payload.size()) // [sa]
    {
        std::memcpy(destination, m_runningRpc->payload.data(), size);
        return true;
    }
    uint8_t *source = nullptr;
    if (!guestRange(address, size, source))
    {
        return false;
    }
    if (size != 0)
    {
        std::memcpy(destination, source, size);
    }
    return true;
}

bool PS2IopHostAdapter::writeGuest(uint32_t address, const void *source, size_t size)
{
    if (!source && size != 0)
    {
        return false;
    }
    uint8_t *destination = nullptr;
    if (!guestRange(address, size, destination))
    {
        return false;
    }
    if (size != 0 && onIopThread()) // [sa] the game thread writes it, at its next checkpoint
    {
        const auto *bytes = static_cast<const uint8_t *>(source);
        post({Mail::Kind::Write, address, static_cast<uint32_t>(size), std::vector<uint8_t>(bytes, bytes + size)});
        return true;
    }
    if (size != 0)
    {
        uint8_t *const rdram = m_activeRdram ? m_activeRdram : m_runtime.memory().getRDRAM();
        ps2TraceGuestRangeWrite(rdram, address, static_cast<uint32_t>(size), "IopHost::writeGuest", nullptr);
        std::memcpy(destination, source, size);
    }
    return true;
}

bool PS2IopHostAdapter::zeroGuest(uint32_t address, size_t size)
{
    uint8_t *destination = nullptr;
    if (!guestRange(address, size, destination))
    {
        return false;
    }
    if (size != 0 && onIopThread()) // [sa]
    {
        post({Mail::Kind::Zero, address, static_cast<uint32_t>(size), {}});
        return true;
    }
    if (size != 0)
    {
        uint8_t *const rdram = m_activeRdram ? m_activeRdram : m_runtime.memory().getRDRAM();
        ps2TraceGuestRangeWrite(rdram, address, static_cast<uint32_t>(size), "IopHost::zeroGuest", nullptr);
        std::memset(destination, 0, size);
    }
    return true;
}

bool PS2IopHostAdapter::normalizeGuestAddress(uint32_t address, uint32_t &normalized) const
{
    bool scratchpad = false;
    if (!ps2ResolveGuestPointer(address, normalized, scratchpad) || scratchpad)
    {
        normalized = 0;
        return false;
    }
    return true;
}

bool PS2IopHostAdapter::readIopMemory(uint32_t address, void *destination, size_t size) const
{
    return m_runtime.readIopMemory(address, destination, size);
}

bool PS2IopHostAdapter::writeIopMemory(uint32_t address, const void *source, size_t size)
{
    return m_runtime.writeIopMemory(address, source, size);
}

bool PS2IopHostAdapter::zeroIopMemory(uint32_t address, size_t size)
{
    return m_runtime.zeroIopMemory(address, size);
}

bool PS2IopHostAdapter::normalizeIopAddress(uint32_t address, uint32_t &normalized) const
{
    if (!m_runtime.isIopMemoryRange(address, 0u))
    {
        normalized = 0u;
        return false;
    }
    normalized = address & 0x1FFFFFFFu;
    return true;
}

uint32_t PS2IopHostAdapter::allocateIopHandle(ps2x::iop::IopHandleKind kind)
{
    uint8_t *const rdram = m_activeRdram
                               ? m_activeRdram
                               : m_runtime.memory().getRDRAM();
    if (!rdram)
    {
        return 0;
    }
    return kind == ps2x::iop::IopHandleKind::RpcPacket
               ? rpcAllocPacketAddr(rdram)
               : rpcAllocServerAddr(rdram);
}

uint32_t PS2IopHostAdapter::allocateGuest(uint32_t size, uint32_t alignment)
{
    return m_runtime.guestMalloc(size, alignment);
}

void PS2IopHostAdapter::freeGuest(uint32_t address)
{
    m_runtime.guestFree(address);
}

void PS2IopHostAdapter::audioCommand(uint32_t sid,
                                     uint32_t function,
                                     ps2x::iop::GuestBuffer send,
                                     ps2x::iop::GuestBuffer receive)
{
    uint8_t *sendPointer = nullptr;
    uint8_t *receivePointer = nullptr;
    if (send.address && !guestRange(send.address, send.size, sendPointer))
    {
        sendPointer = nullptr;
    }
    if (receive.address && !guestRange(receive.address, receive.size, receivePointer))
    {
        receivePointer = nullptr;
    }
    m_runtime.audioBackend().onSoundCommand(sid,
                                            function,
                                            sendPointer,
                                            send.size,
                                            receivePointer,
                                            receive.size);
}

std::string PS2IopHostAdapter::hostPath(ps2x::iop::HostPathKind kind) const
{
    const PS2Runtime::IoPaths &paths = PS2Runtime::getIoPaths();
    switch (kind)
    {
    case ps2x::iop::HostPathKind::CdRoot:
        return paths.cdRoot.string();
    case ps2x::iop::HostPathKind::CdImage:
        return paths.cdImage.string();
    case ps2x::iop::HostPathKind::HostRoot:
        return paths.hostRoot.string();
    case ps2x::iop::HostPathKind::MemoryCardRoot:
        return paths.mcRoot.string();
    case ps2x::iop::HostPathKind::ElfDirectory:
    default:
        return paths.elfDirectory.string();
    }
}

namespace
{
    // [gta-recomp] cdrom0: paths resolve to "<prefix><lsn>:<size>" when a disc image is mapped;
    // openHostFile() recognises the prefix. Never a valid host path.
    constexpr std::string_view kDiscPathPrefix = "disc:";
}

std::string PS2IopHostAdapter::translateGuestPath(std::string_view path) const
{
    if (IPS2DiscImage *disc = ps2_disc::image())
    {
        std::string lower(path.substr(0, 7));
        for (char &c : lower)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (lower == "cdrom0:" || lower == "cdrom:\\" || lower.rfind("cdrom:", 0) == 0)
        {
            uint32_t lsn = 0u, size = 0u;
            bool isDirectory = false;
            const size_t colon = path.find(':');
            if (!disc->findFile(path.substr(colon + 1u), lsn, size, isDirectory) || isDirectory)
                return {};
            return std::string(kDiscPathPrefix) + std::to_string(lsn) + ":" + std::to_string(size);
        }
    }
    const PS2Runtime::IoPaths &paths = PS2Runtime::getIoPaths();
    const PS2VfsMounts mounts{paths.hostRoot, paths.cdRoot, paths.mcRoot};
    std::filesystem::path hostPath;
    if (!m_runtime.vfs().resolveHostPath(path, mounts, hostPath))
        return {};
    return hostPath.string();
}

uint64_t PS2IopHostAdapter::openHostFile(std::string_view path)
{
    if (path.empty())
    {
        return 0u;
    }

    if (path.rfind(kDiscPathPrefix, 0) == 0 && ps2_disc::image())
    {
        const std::string spec(path.substr(kDiscPathPrefix.size()));
        const size_t sep = spec.find(':');
        HostFile file;
        file.onDisc = true;
        file.discOffset = std::stoull(spec.substr(0, sep)) * 2048u;
        file.size = std::stoull(spec.substr(sep + 1u));
        std::lock_guard<std::mutex> lock(m_hostFileMutex);
        uint64_t handle = m_nextHostFileHandle++;
        if (handle == 0u)
            handle = m_nextHostFileHandle++;
        m_hostFiles.emplace(handle, file);
        return handle;
    }

    const std::filesystem::path hostPath{std::string(path)};
#if defined(_WIN32)
    std::FILE *stream = ::_wfopen(hostPath.c_str(), L"rb");
#else
    std::FILE *stream = std::fopen(hostPath.string().c_str(), "rb");
#endif
    if (!stream)
    {
        return 0u;
    }

    std::error_code error;
    const uint64_t size = std::filesystem::file_size(hostPath, error);
    if (error)
    {
        std::fclose(stream);
        return 0u;
    }

    std::lock_guard<std::mutex> lock(m_hostFileMutex);
    uint64_t handle = m_nextHostFileHandle++;
    if (handle == 0u)
    {
        handle = m_nextHostFileHandle++;
    }
    m_hostFiles.emplace(handle, HostFile{stream, size});
    return handle;
}

bool PS2IopHostAdapter::hostFileSize(uint64_t handle, uint64_t &size) const
{
    size = 0u;
    std::lock_guard<std::mutex> lock(m_hostFileMutex);
    const auto it = m_hostFiles.find(handle);
    if (it == m_hostFiles.end() || (!it->second.stream && !it->second.onDisc))
    {
        return false;
    }
    size = it->second.size;
    return true;
}

bool PS2IopHostAdapter::readHostFile(uint64_t handle,
                                     uint64_t offset,
                                     void *destination,
                                     size_t size,
                                     size_t &bytesRead)
{
    bytesRead = 0u;
    if (!destination && size != 0u)
    {
        return false;
    }

    std::lock_guard<std::mutex> lock(m_hostFileMutex);
    const auto it = m_hostFiles.find(handle);
    if (it != m_hostFiles.end() && it->second.onDisc)
    {
        IPS2DiscImage *disc = ps2_disc::image();
        if (!disc || offset > it->second.size)
            return false;
        const size_t count = static_cast<size_t>(std::min<uint64_t>(size, it->second.size - offset));
        if (count && !disc->readBytes(it->second.discOffset + offset, count, destination))
            return false;
        bytesRead = count;
        return true;
    }
    if (it == m_hostFiles.end() || !it->second.stream)
    {
        return false;
    }

#if defined(_WIN32)
    if (offset > static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) ||
        _fseeki64(it->second.stream, static_cast<int64_t>(offset), SEEK_SET) != 0)
#else
    if (offset > static_cast<uint64_t>(std::numeric_limits<off_t>::max()) ||
        fseeko(it->second.stream, static_cast<off_t>(offset), SEEK_SET) != 0)
#endif
    {
        return false;
    }

    bytesRead = size == 0u
                    ? 0u
                    : std::fread(destination, 1u, size, it->second.stream);
    if (bytesRead < size && std::ferror(it->second.stream))
    {
        std::clearerr(it->second.stream);
        return false;
    }
    return true;
}

void PS2IopHostAdapter::closeHostFile(uint64_t handle)
{
    std::FILE *stream = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_hostFileMutex);
        const auto it = m_hostFiles.find(handle);
        if (it == m_hostFiles.end())
        {
            return;
        }
        stream = it->second.stream;
        m_hostFiles.erase(it);
    }
    if (stream)
    {
        std::fclose(stream);
    }
}

int32_t PS2IopHostAdapter::memoryCard(const ps2x::iop::MemoryCardRequest &request)
{
    using Handler = void (*)(uint8_t *, R5900Context *, PS2Runtime *);
    Handler handler = nullptr;
    switch (request.operation)
    {
    case ps2x::iop::MemoryCardOperation::Init:
        handler = ps2_stubs::sceMcInit;
        break;
    case ps2x::iop::MemoryCardOperation::GetInfo:
        handler = ps2_stubs::sceMcGetInfo;
        break;
    case ps2x::iop::MemoryCardOperation::Open:
        handler = ps2_stubs::sceMcOpen;
        break;
    case ps2x::iop::MemoryCardOperation::Close:
        handler = ps2_stubs::sceMcClose;
        break;
    case ps2x::iop::MemoryCardOperation::Seek:
        handler = ps2_stubs::sceMcSeek;
        break;
    case ps2x::iop::MemoryCardOperation::Read:
        handler = ps2_stubs::sceMcRead;
        break;
    case ps2x::iop::MemoryCardOperation::Write:
        handler = ps2_stubs::sceMcWrite;
        break;
    case ps2x::iop::MemoryCardOperation::Flush:
        handler = ps2_stubs::sceMcFlush;
        break;
    case ps2x::iop::MemoryCardOperation::Chdir:
        handler = ps2_stubs::sceMcChdir;
        break;
    case ps2x::iop::MemoryCardOperation::GetDir:
        handler = ps2_stubs::sceMcGetDir;
        break;
    case ps2x::iop::MemoryCardOperation::SetFileInfo:
        handler = ps2_stubs::sceMcSetFileInfo;
        break;
    case ps2x::iop::MemoryCardOperation::Delete:
        handler = ps2_stubs::sceMcDelete;
        break;
    case ps2x::iop::MemoryCardOperation::Format:
        handler = ps2_stubs::sceMcFormat;
        break;
    case ps2x::iop::MemoryCardOperation::Unformat:
        handler = ps2_stubs::sceMcUnformat;
        break;
    case ps2x::iop::MemoryCardOperation::Mkdir:
        handler = ps2_stubs::sceMcMkdir;
        break;
    }
    if (!handler)
    {
        return -1;
    }

    R5900Context context{};
    for (size_t i = 0; i < 4u; ++i)
    {
        setRegU32(&context, static_cast<int>(4 + i), request.arguments[i]);
    }

    // EE n32 ABI: the fifth argument travels in $t0, matching the sceMc* stubs.
    setRegU32(&context, 8, request.arguments[4]);

    handler(m_activeRdram ? m_activeRdram : m_runtime.memory().getRDRAM(),
            &context,
            &m_runtime);
    return ps2_stubs::getMemoryCardDebugSnapshot().lastResult;
}

bool PS2IopHostAdapter::hasGuestFunction(uint32_t address) const
{
    return m_runtime.hasFunction(address);
}

bool PS2IopHostAdapter::invokeGuestFunction(uint64_t callToken,
                                            uint32_t address,
                                            uint32_t a0,
                                            uint32_t a1,
                                            uint32_t a2,
                                            uint32_t a3,
                                            uint32_t *resultAddress)
{
    (void)callToken;
    (void)address;
    (void)a0;
    (void)a1;
    (void)a2;
    (void)a3;
    if (resultAddress)
    {
        *resultAddress = 0u;
    }
    return false;
}

bool PS2IopHostAdapter::sendSifCommand(uint32_t commandId,
                                       const void *packet,
                                       size_t packetSize)
{
    if (onIopThread()) // [sa] an EE interrupt handler: queued on the game thread, behind the data it announces
    {
        const auto *bytes = static_cast<const uint8_t *>(packet);
        post({Mail::Kind::Command, commandId, static_cast<uint32_t>(packetSize), std::vector<uint8_t>(bytes, bytes + packetSize)});
        return true;
    }
    uint8_t *const rdram = m_activeRdram
                               ? m_activeRdram
                               : m_runtime.memory().getRDRAM();
    return ps2_stubs::dispatchSifCommand(rdram,
                                         &m_runtime,
                                         commandId,
                                         packet,
                                         packetSize);
}

uint32_t PS2IopHostAdapter::eeRpcServer(uint32_t sid) const
{
    return ps2_syscalls::registeredRpcServer(sid);
}

void PS2IopHostAdapter::log(ps2x::iop::LogLevel level, std::string_view message)
{
    const char *prefix = "[ps2xIOP]";
    if (level == ps2x::iop::LogLevel::Warning)
    {
        prefix = "[ps2xIOP:warning]";
    }
    else if (level == ps2x::iop::LogLevel::Error)
    {
        prefix = "[ps2xIOP:error]";
    }
    std::cerr << prefix << ' ' << message << std::endl;
}

// [gta-recomp] mapped disc image hooks for cdvdman
bool PS2IopHostAdapter::findDiscFile(std::string_view path, uint32_t &lsn, uint32_t &size, bool &isDirectory) const
{
    IPS2DiscImage *disc = ps2_disc::image();
    return disc && disc->findFile(path, lsn, size, isDirectory);
}

bool PS2IopHostAdapter::readDiscSectors(uint32_t lsn, uint32_t sectors, void *destination) const
{
    IPS2DiscImage *disc = ps2_disc::image();
    if (!disc || static_cast<uint64_t>(lsn) + sectors > disc->totalSectors())
        return false;
    return disc->readBytes(static_cast<uint64_t>(lsn) * 2048u, static_cast<size_t>(sectors) * 2048u, destination);
}

// [gta-recomp] SPU2 output (runtime/ps2_audio_out.h)
void PS2IopHostAdapter::audioSamples(const int16_t *stereo, uint32_t frames)
{
    if (!ps2_iop_native::emulatedAudioMuted()) // a native sound driver owns the output (runtime/ps2_iop_native.h)
        ps2AudioPush(stereo, frames);
}
