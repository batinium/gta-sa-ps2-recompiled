// [android] backtrace() for every POSIX target. bionic has it from API 33 (<execinfo.h>); the app installs from API 29
// (tools/android_pins.py MIN_SDK), so below 33 the unwinder the C++ runtime already uses walks the stack instead.
#pragma once
#if defined(__ANDROID__) && __ANDROID_API__ < 33
#include <unwind.h>
namespace sa_backtrace_compat
{
    struct State
    {
        void **frames;
        int max;
        int n;
    };
    inline _Unwind_Reason_Code step(struct _Unwind_Context *ctx, void *arg)
    {
        auto *st = static_cast<State *>(arg);
        if (st->n >= st->max)
            return _URC_END_OF_STACK;
        if (void *pc = reinterpret_cast<void *>(_Unwind_GetIP(ctx)))
            st->frames[st->n++] = pc;
        return _URC_NO_REASON;
    }
} // namespace sa_backtrace_compat
inline int backtrace(void **frames, int max)
{
    sa_backtrace_compat::State st{frames, max, 0};
    _Unwind_Backtrace(sa_backtrace_compat::step, &st);
    return st.n;
}
#else
#include <execinfo.h>
#endif
