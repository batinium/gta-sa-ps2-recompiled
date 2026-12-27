// [gta-recomp] Exercise the production draw snapshot state without a renderer.
#include "runtime/gs/gs_draw_snapshot_state.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <thread>

// Fail one allocation in the production begin() path, then restore normal allocation.
static std::atomic<int> failAfter{-1};
void *operator new(std::size_t size)
{
    if (failAfter.load() >= 0 && failAfter.fetch_sub(1) == 0)
    {
        failAfter.store(-1);
        throw std::bad_alloc();
    }
    if (void *p = std::malloc(size ? size : 1))
        return p;
    throw std::bad_alloc();
}
void operator delete(void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }

static int failures = 0;
static void check(bool ok, const char *name)
{
    if (!ok)
    {
        std::fprintf(stderr, "FAIL: %s\n", name);
        ++failures;
    }
}

int main()
{
    using namespace gsdrawsnapshot;
    constexpr int64_t now = 1000000000ll;
    std::atomic<uint64_t> pending{0};
    State state(pending);
    check(!state.begin(now, now, false, true, 65) && !pending.load(), "disabled has no frame");

    const auto first = state.request(now);
    check(!state.begin(0, now, false, true, 65) && !state.begin(now, 0, false, true, 65), "missing stamps");
    check(!state.begin(now, now, true, true, 65) && !state.begin(now, now, false, false, 65) &&
          !state.begin(now, now, false, true, 64), "replay and non-scene frames");
    check(!state.begin(now - 1, now, false, true, 65) && pending.load() == first, "earlier frame leaves request pending");
    auto old = state.begin(now + 1, now, false, true, 65);
    check(old && old->token == first, "eligible frame");
    const auto second = state.request(now + 2);
    state.publish(std::move(old), now + 3);
    check(!state.wait(first, 0) && pending.load() == second, "superseded token cannot publish or cancel");
    auto frame = state.begin(now + 3, now, false, true, 65);
    if (frame)
    {
        for (unsigned i = 0; i < kMaxDraws + 3; ++i)
            if (auto *d = frame->append())
                d->command = i;
        state.publish(std::move(frame), now + 4);
    }
    // A later writer sees the same immutable published frame.
    auto result = state.wait(second, 0);
    check(result && result->token == second && result->executedNs == now + 4 &&
          result->candidates == kMaxDraws + 3 && result->dropped == 3 &&
          result->draws.size() == kMaxDraws && result->draws.back().command == kMaxDraws - 1, "bounded immutable result");
    check(!state.wait(second, 0), "result consumed once");

    auto token = state.request(now);
    check(!state.begin(now + 250000001ll, now, false, true, 65) && !state.wait(token, 0), "late start expires");
    token = state.request(now);
    frame = state.begin(now + 1, now, false, true, 65);
    state.publish(std::move(frame), now + 500000001ll);
    check(!state.wait(token, 0), "late completion expires");
    token = state.request(now);
    frame = state.begin(now + 1, now, false, true, 65);
    check(!state.wait(token, 0), "timeout cancels");
    state.publish(std::move(frame), now + 2);
    check(!state.wait(token, 0), "late publish cannot revive timeout");

    for (int allocation = 0; allocation < 2; ++allocation)
    {
        token = state.request(now);
        failAfter.store(allocation);
        frame = state.begin(now + 1, now, false, true, 65);
        const bool injected = failAfter.load() == -1;
        failAfter.store(-1);
        check(injected && !frame && !pending.load() && !state.wait(token, 0), "allocation failure cancels request");
    }
    token = state.request(now);
    frame = state.begin(now + 1, now, false, true, 65);
    check(bool(frame), "request recovers after allocation failure");
    state.publish(std::move(frame), now + 2);
    check(bool(state.wait(token, 0)), "publication recovers after allocation failure");

    // Either the timeout or publication wins the lock. A result must always belong to this request.
    for (int i = 0; i < 32; ++i)
    {
        token = state.request(now);
        frame = state.begin(now + 1, now, false, true, 65);
        std::thread publisher([&state, f = std::move(frame)]() mutable { state.publish(std::move(f), now + 2); });
        result = state.wait(token, 0);
        publisher.join();
        check(!result || result->token == token, "concurrent timeout and publication");
        check(!state.wait(token, 0) && !pending.load(), "race leaves no stale result");
    }
    if (!failures)
        std::puts("bugshot draw IDs: OK");
    return failures ? 1 : 0;
}
