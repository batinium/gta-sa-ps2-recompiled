// Crash reporting: uncaught C++ exceptions, abort() and SEH exceptions (Windows) / fatal signals (Linux, macOS) print the
// reason and the host stack to stderr before the process dies. Windows symbolizes with dbghelp; Linux prints each
// frame as module + offset (and the symbol dladdr knows: the exe is linked -rdynamic) and an llvm-symbolizer command
// for file and line (docs/LINUX.md).
#include "crash.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include <atomic>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <csignal>
#include <cstdint>
#include <exception>
#include <initializer_list>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <dbghelp.h>
#include "win_symbols.h"
#elif defined(__linux__) || defined(__APPLE__) || defined(__FreeBSD__)
#include <dlfcn.h>
#include <poll.h>
#include <unistd.h>
#include "backtrace_compat.h" // backtrace(): <execinfo.h>, or the unwinder below Android API 33
#if defined(__APPLE__)
#include <pthread.h>
#include <sys/ucontext.h> // <ucontext.h> wants _XOPEN_SOURCE on macOS
#elif defined(__FreeBSD__)
#include <pthread_np.h>
#include <ucontext.h>
#else
#include <ucontext.h>
#include <sys/syscall.h>
#endif
#define SA_CRASH_POSIX 1
#endif

#if defined(__ANDROID__)
// [android] the logcat pipe's last lines written out before the process dies (src/android/android_log.cpp); weak: the
// crash handler works without it
extern "C" __attribute__((weak)) void sa_android_log_drain();
#endif

namespace gtasa
{
    namespace
    {
        CrashHooks g_hooks; // [sa] the game's part of the report (San Andreas: its crash report folder, docs/REPORTING.md)

        [[maybe_unused]] void hookSignal(int sig, const void *pc, const void *fault)
        {
            if (g_hooks.onFatalSignal)
                g_hooks.onFatalSignal(sig, pc, fault);
        }
        [[maybe_unused]] void hookException(const char *what, unsigned long code, const void *pc, const void *fault)
        {
            if (g_hooks.onFatalException)
                g_hooks.onFatalException(what, code, pc, fault);
        }

        [[noreturn]] void crashExit(int code)
        {
            std::_Exit(code);
        }

        // [sa] a piece of the report: the crash folder's crash.txt first, then stderr (whose lock another thread may hold)
        void crashReport(const char *format, ...)
        {
            static char line[1024]; // static: a stack overflow leaves little stack
            va_list args;
            va_start(args, format);
            std::vsnprintf(line, sizeof(line), format, args);
            va_end(args);
            if (g_hooks.crashLine)
                g_hooks.crashLine(line);
            std::fputs(line, stderr);
        }

#if defined(_WIN32)
        void printStack(CONTEXT *context)
        {
            HANDLE process = GetCurrentProcess();
            SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
            SymInitialize(process, nullptr, TRUE);
            CONTEXT local{};
            if (!context)
            {
                RtlCaptureContext(&local);
                context = &local;
            }
            STACKFRAME64 frame{};
            frame.AddrPC.Offset = context->Rip;
            frame.AddrFrame.Offset = context->Rbp;
            frame.AddrStack.Offset = context->Rsp;
            frame.AddrPC.Mode = frame.AddrFrame.Mode = frame.AddrStack.Mode = AddrModeFlat;
            for (int i = 0; i < 40; ++i)
            {
                if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, process, GetCurrentThread(), &frame, context, nullptr,
                                 SymFunctionTableAccess64, SymGetModuleBase64, nullptr) ||
                    frame.AddrPC.Offset == 0)
                    break;
                alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 256];
                auto *sym = reinterpret_cast<SYMBOL_INFO *>(buffer);
                sym->SizeOfStruct = sizeof(SYMBOL_INFO);
                sym->MaxNameLen = 255;
                DWORD64 disp = 0;
                IMAGEHLP_LINE64 line{sizeof(line)};
                DWORD lineDisp = 0;
                const bool haveSym = symFromAddr(process, frame.AddrPC.Offset, &disp, sym);
                const bool haveLine = SymGetLineFromAddr64(process, frame.AddrPC.Offset, &lineDisp, &line);
                crashReport("[crash]   #%02d %016llx %s+0x%llx %s:%lu\n", i,
                             static_cast<unsigned long long>(frame.AddrPC.Offset), haveSym ? sym->Name : "?",
                             static_cast<unsigned long long>(disp), haveLine ? line.FileName : "",
                             haveLine ? line.LineNumber : 0ul);
            }
            std::fflush(stderr);
            if (g_hooks.finishOutput) // [sa] stderr is a pipe to the run log
                g_hooks.finishOutput();
        }

        // First-chance faults (seen before any handler or a later __fastfail): log the first few.
        LONG WINAPI onFirstChance(EXCEPTION_POINTERS *info)
        {
            const DWORD code = info->ExceptionRecord->ExceptionCode;
            if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION &&
                code != EXCEPTION_INT_DIVIDE_BY_ZERO && code != EXCEPTION_STACK_OVERFLOW && code != 0xC0000409u)
                return EXCEPTION_CONTINUE_SEARCH;
            static volatile LONG reported = 0;
            if (InterlockedIncrement(&reported) > 3)
                return EXCEPTION_CONTINUE_SEARCH;
            std::fprintf(stderr, "[crash] first-chance exception 0x%08lx at %p (thread %lu)", code,
                         info->ExceptionRecord->ExceptionAddress, GetCurrentThreadId());
            if (code == EXCEPTION_ACCESS_VIOLATION && info->ExceptionRecord->NumberParameters >= 2)
                std::fprintf(stderr, " %s 0x%llx", info->ExceptionRecord->ExceptionInformation[0] ? "writing" : "reading",
                             static_cast<unsigned long long>(info->ExceptionRecord->ExceptionInformation[1]));
            std::fprintf(stderr, "\n");
            printStack(info->ContextRecord);
            return EXCEPTION_CONTINUE_SEARCH;
        }

        // The CRT's invalid-parameter path ends in __fastfail (0xC0000409) without any exception.
        void onInvalidParameter(const wchar_t *expression, const wchar_t *function, const wchar_t *file, unsigned int line,
                                uintptr_t)
        {
            hookException("CRT invalid parameter", 0, nullptr, nullptr); // [sa] crashes/crash-<time>/ first
            crashReport("[crash] CRT invalid parameter (%ls in %ls at %ls:%u)\n", expression ? expression : L"?",
                         function ? function : L"?", file ? file : L"?", line);
            printStack(nullptr);
            crashExit(3);
        }

        LONG WINAPI onUnhandled(EXCEPTION_POINTERS *info)
        {
            const EXCEPTION_RECORD &e = *info->ExceptionRecord;
            const bool access = e.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && e.NumberParameters >= 2;
            hookException("unhandled exception", e.ExceptionCode, e.ExceptionAddress, // [sa] crashes/crash-<time>/ first
                                          access ? reinterpret_cast<const void *>(e.ExceptionInformation[1]) : nullptr);
            crashReport("[crash] unhandled exception 0x%08lx at %p\n", e.ExceptionCode, e.ExceptionAddress);
            printStack(info->ContextRecord);
            return EXCEPTION_CONTINUE_SEARCH;
        }
#elif SA_CRASH_POSIX
        // Frames as "module+0xoffset (symbol+0xoffset)", then one llvm-symbolizer (macOS: atos) line per module seen. Called from
        // signal handlers: no allocation; dladdr is not async-signal-safe in theory, but the process is ending anyway.
        void printStack(void *faultPc)
        {
            void *frames[64];
            int n = backtrace(frames, 64);
            int first = 0;
            if (faultPc) // skip the handler and the signal trampoline: start at the faulting instruction
                for (int i = 0; i < n; ++i)
                    if (frames[i] == faultPc)
                    {
                        first = i;
                        break;
                    }
            const char *modules[8] = {};
            for (int i = first; i < n; ++i)
            {
                Dl_info info{};
                const bool known = dladdr(frames[i], &info) != 0 && info.dli_fname;
                const unsigned long long off = known ? reinterpret_cast<uintptr_t>(frames[i]) - reinterpret_cast<uintptr_t>(info.dli_fbase) : 0;
                crashReport("[crash]   #%02d %016llx %s+0x%llx", i - first,
                             static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(frames[i])), known ? info.dli_fname : "?", off);
                if (known && info.dli_sname)
                    crashReport(" (%s+0x%llx)", info.dli_sname,
                                 static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(frames[i]) - reinterpret_cast<uintptr_t>(info.dli_saddr)));
                crashReport("\n");
                for (const char *&m : modules)
                    if (known && (!m || m == info.dli_fname))
                    {
                        m = info.dli_fname;
                        break;
                    }
            }
            for (const char *m : modules)
            {
                if (!m)
                    break;
#if defined(__APPLE__)
                // atos takes the run's load address and the addresses as they were (macOS loads at a random slide)
                Dl_info base{};
                for (int i = first; i < n; ++i)
                    if (dladdr(frames[i], &base) && base.dli_fname == m)
                        break;
                crashReport("[crash] file and line: atos -o %s -l 0x%llx", m,
                             static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(base.dli_fbase)));
#elif defined(__FreeBSD__)
                crashReport("[crash] file and line: addr2line -f -C -e %s", m); // in base
#else
                crashReport("[crash] file and line: llvm-symbolizer -e %s", m);
#endif
                for (int i = first; i < n; ++i)
                {
                    Dl_info info{};
                    if (dladdr(frames[i], &info) && info.dli_fname == m)
                    {
                        // the return address minus one: the call, not the instruction after it (not for the fault)
                        const uintptr_t back = i == first && faultPc ? 0 : 1;
#if defined(__APPLE__)
                        crashReport(" 0x%llx", static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(frames[i]) - back));
#else
                        crashReport(" 0x%llx",
                                     static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(frames[i]) - reinterpret_cast<uintptr_t>(info.dli_fbase) - back));
#endif
                    }
                }
                crashReport("\n");
            }
            std::fflush(stderr);
        }

        void onFatalSignal(int sig, siginfo_t *info, void *context)
        {
            static volatile sig_atomic_t inside = 0;
            if (inside) // a fault while reporting one: just go
                _exit(128 + sig);
            inside = 1;
            const ucontext_t *uc = static_cast<const ucontext_t *>(context);
#if defined(__APPLE__) && defined(__aarch64__)
            void *pc = uc && uc->uc_mcontext ? reinterpret_cast<void *>(uc->uc_mcontext->__ss.__pc) : nullptr;
#elif defined(__APPLE__)
            void *pc = uc && uc->uc_mcontext ? reinterpret_cast<void *>(uc->uc_mcontext->__ss.__rip) : nullptr;
#elif defined(__FreeBSD__)
            void *pc = uc ? reinterpret_cast<void *>(uc->uc_mcontext.mc_rip) : nullptr;
#elif defined(__aarch64__) // [android] Linux on arm64 (Android): the program counter is mcontext.pc
            void *pc = uc ? reinterpret_cast<void *>(uc->uc_mcontext.pc) : nullptr;
#else
            void *pc = uc ? reinterpret_cast<void *>(uc->uc_mcontext.gregs[REG_RIP]) : nullptr;
#endif
            hookSignal(sig, pc, info ? info->si_addr : nullptr); // [sa] crashes/crash-<time>/ first
            const char *name = sig == SIGSEGV ? "SIGSEGV" : sig == SIGBUS ? "SIGBUS" : sig == SIGILL ? "SIGILL" : sig == SIGFPE ? "SIGFPE" : "signal";
            crashReport("[crash] %s at %p", name, pc);
            if ((sig == SIGSEGV || sig == SIGBUS) && info)
                crashReport(" %s address %p", info->si_code == SEGV_ACCERR ? "no access to" : "bad", info->si_addr);
#if defined(__APPLE__)
            uint64_t tid = 0;
            pthread_threadid_np(nullptr, &tid);
            crashReport(" (thread %llu)\n", static_cast<unsigned long long>(tid));
#elif defined(__FreeBSD__)
            crashReport(" (thread %d)\n", pthread_getthreadid_np());
#else
            crashReport(" (thread %ld)\n", static_cast<long>(syscall(SYS_gettid)));
#endif
            printStack(pc);
#if defined(__ANDROID__)
            if (sa_android_log_drain) // [android]
                sa_android_log_drain();
#endif
            // the default action: the exit status (and a core dump where enabled) say what happened
            signal(sig, SIG_DFL);
            raise(sig);
        }

        // A write to a connection or pipe whose other end is gone, by us or inside a system library. Its default is the end of the
        // process, with no crash report and no line in the log. The write fails with EPIPE instead, and the first three are named.
        void onClosedPipe(int)
        {
            const int kept = errno;
            static std::atomic<int> seen{0};
            pollfd log{2, POLLOUT, 0};
            const bool logIsOpen = ::poll(&log, 1, 0) >= 0 && !(log.revents & (POLLERR | POLLHUP | POLLNVAL)); // it may be the log itself
            if (logIsOpen && seen.fetch_add(1) < 3)
            {
                crashReport("[signal] SIGPIPE: a write to a closed connection, the game goes on\n");
                printStack(nullptr);
            }
            errno = kept;
        }

#endif

        void onTerminate()
        {
#if SA_CRASH_POSIX
            hookSignal(0, nullptr, nullptr); // [sa] crash report folder
#elif defined(_WIN32)
            hookException("std::terminate", 0, nullptr, nullptr);
#endif
            crashReport("[crash] std::terminate");
            if (auto ep = std::current_exception())
            {
                try
                {
                    std::rethrow_exception(ep);
                }
                catch (const std::exception &e)
                {
                    crashReport(": %s", e.what());
                }
                catch (...)
                {
                    crashReport(": non-std exception");
                }
            }
            crashReport("\n");
#if defined(_WIN32) || SA_CRASH_POSIX
            printStack(nullptr);
#endif
            crashExit(3);
        }

        void onAbort(int)
        {
#if SA_CRASH_POSIX
            hookSignal(SIGABRT, nullptr, nullptr); // [sa] crash report folder
#elif defined(_WIN32)
            hookException("abort()", 0, nullptr, nullptr);
#endif
            crashReport("[crash] abort()\n");
#if defined(_WIN32) || SA_CRASH_POSIX
            printStack(nullptr);
#endif
            crashExit(3);
        }
    }

    void installCrashHandlers(const CrashHooks &hooks)
    {
        g_hooks = hooks;
        std::set_terminate(&onTerminate);
        std::signal(SIGABRT, &onAbort);
#if defined(_WIN32)
        _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
        SetUnhandledExceptionFilter(&onUnhandled);
        _set_invalid_parameter_handler(&onInvalidParameter);
        if (sa_env::isSet("SA_CRASH_FIRST_CHANCE"))
            AddVectoredExceptionHandler(1, &onFirstChance);
#elif SA_CRASH_POSIX
        // the handler runs on its own stack, so a stack overflow is reported too (the main thread's; other threads
        // report on their own stack)
        static char altStack[64 * 1024];
        stack_t ss{};
        ss.ss_sp = altStack;
        ss.ss_size = sizeof(altStack);
        sigaltstack(&ss, nullptr);
        void *warm[1];
        backtrace(warm, 1); // loads the unwinder now, not inside a signal handler
        struct sigaction sa{};
        sa.sa_sigaction = &onFatalSignal;
        sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
        sigemptyset(&sa.sa_mask);
        for (int sig : {SIGSEGV, SIGBUS, SIGILL, SIGFPE})
            sigaction(sig, &sa, nullptr);
        struct sigaction closed{};
        closed.sa_handler = &onClosedPipe;
        closed.sa_flags = SA_ONSTACK | SA_RESTART;
        sigemptyset(&closed.sa_mask);
        sigaction(SIGPIPE, &closed, nullptr);
#endif
    }
}
