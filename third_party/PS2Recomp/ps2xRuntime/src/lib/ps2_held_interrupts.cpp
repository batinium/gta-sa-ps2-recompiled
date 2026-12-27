// [bully] See runtime/ps2_held_interrupts.h.
#include "runtime/ps2_held_interrupts.h"

#include "ps2_runtime_macros.h"
#include "runtime/ee_scheduler.h"

#include <algorithm>
#include <deque>
#include <utility>

// The scheduler's header is part of the game packs' interface and must not change: its private members are reached as in
// ps2_side_executor.cpp, by explicit template instantiations, which may name them.
namespace
{
    template <typename Tag, typename Tag::Member M>
    struct Open
    {
        friend typename Tag::Member member(Tag) { return M; }
    };
    struct Held
    {
        using Member = uint32_t EeScheduler::*;
        friend Member member(Held);
    };
    struct Queued
    {
        using Member = std::deque<GuestInvocation> EeScheduler::*;
        friend Member member(Queued);
    };
    struct InsideInterrupt
    {
        using Member = bool EeScheduler::*;
        friend Member member(InsideInterrupt);
    };
    template struct Open<Held, &EeScheduler::m_deferCheckpoints>;
    template struct Open<Queued, &EeScheduler::m_pendingInvocations>;
    template struct Open<InsideInterrupt, &EeScheduler::m_insideInterrupt>;
}

bool ps2CheckpointsHeld(EeScheduler &scheduler) { return scheduler.*member(Held{}) != 0u; }

bool ps2RunQueuedInterrupt(uint8_t *rdram, PS2Runtime *runtime)
{
    EeScheduler &scheduler = runtime->eeScheduler();
    GuestThread *owner = scheduler.currentThread();
    if (!ps2CheckpointsHeld(scheduler) || !owner || !owner->invocations.empty())
        return false;
    std::deque<GuestInvocation> &queued = scheduler.*member(Queued{});
    const auto first = std::find_if(queued.begin(), queued.end(), [](const GuestInvocation &i) { return i.kind == GuestInvocationKind::Interrupt; });
    if (first == queued.end())
        return false;
    GuestInvocation invocation = std::move(*first);
    queued.erase(first);
    if (getRegU32(&invocation.context, 29) == 0u)
        SET_GPR_U32(&invocation.context, 29, scheduler.invocationStackTop());
    owner->invocations.push_back(std::move(invocation)); // as EeScheduler::run does: the kernel's calls ask for the active context
    bool &inside = scheduler.*member(InsideInterrupt{});
    const bool was = std::exchange(inside, true);
    R5900Context &context = owner->invocations.back().context;
    while (context.pc != 0u && !runtime->isStopRequested() && runtime->hasFunction(context.pc))
        runtime->lookupFunction(context.pc)(rdram, &context, runtime);
    inside = was;
    if (runtime->isStopRequested())
        return false;
    GuestInvocation done = std::move(owner->invocations.back());
    owner->invocations.pop_back();
    if (done.onComplete)
        done.onComplete(done.context, owner->activeContext());
    return true;
}
