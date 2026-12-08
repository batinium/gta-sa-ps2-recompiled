// The launcher's OS pieces that POSIX answers the same on macOS, Linux and the phones (system.h declares them). ONE copy
// here instead of one per backend: include it once, from the platform's system_*.cpp / .mm (system_macos.mm,
// system_linux.cpp, system_sdl_common.cpp), not from other files: it defines the functions. The two places the backends
// differed are kept: Linux tries close_range first (closeInheritedFdsOnExec), and a phone (system_sdl_common.cpp
// defines SA_SYSTEM_POSIX_PHONE 1 before including this) leaves stdio's buffers alone in redirectOutput.
#pragma once

#include "system.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <sys/resource.h>
#include <sys/statvfs.h>
#include <unistd.h>
#if defined(__linux__) && !defined(__ANDROID__)
#include <sys/syscall.h>
#endif

#ifndef SA_SYSTEM_POSIX_PHONE
#define SA_SYSTEM_POSIX_PHONE 0
#endif

namespace launcher
{
    // dup-ok: system.h's POSIX answer for macOS, Linux and the phones; system_win32.cpp keeps its backend's own
    bool attachParentConsole() { return ::isatty(1) != 0; } // a terminal's output is ours already

    // dup-ok: system.h's POSIX answer for macOS, Linux and the phones; system_win32.cpp keeps its backend's own
    std::string lastErrorText(unsigned long code) { return std::strerror(int(code)); }

    // dup-ok: system.h's POSIX answer for macOS, Linux and the phones; system_win32.cpp keeps its backend's own
    bool redirectOutput(const std::filesystem::path &file)
    {
        const int fd = ::open(pathText(file).c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd < 0)
            return false;
#if !SA_SYSTEM_POSIX_PHONE
        std::fflush(stdout);
        std::fflush(stderr);
#endif
        ::dup2(fd, 1);
        ::dup2(fd, 2);
        ::close(fd);
#if !SA_SYSTEM_POSIX_PHONE
        setvbuf(stdout, nullptr, _IONBF, 0);
        setvbuf(stderr, nullptr, _IONBF, 0);
#endif
        return true;
    }

    // dup-ok: system.h's POSIX answer for macOS, Linux and the phones; system_win32.cpp keeps its backend's own
    uint64_t freeBytes(const std::filesystem::path &dir)
    {
        struct statvfs s{};
        if (::statvfs(pathText(dir).c_str(), &s) != 0)
            return 0;
        return uint64_t(s.f_bavail) * s.f_frsize;
    }

    // dup-ok: system.h's POSIX answer for macOS, Linux and the phones; system_win32.cpp keeps its backend's own
    double processCpuSeconds()
    {
        rusage u{};
        ::getrusage(RUSAGE_SELF, &u);
        auto seconds = [](const timeval &t) { return double(t.tv_sec) + double(t.tv_usec) / 1e6; };
        return seconds(u.ru_utime) + seconds(u.ru_stime);
    }

    // dup-ok: system.h's POSIX answer for macOS, Linux and the phones; system_win32.cpp keeps its backend's own
    unsigned long processId() { return static_cast<unsigned long>(::getpid()); }

    // dup-ok: system.h's POSIX answer for macOS, Linux and the phones; system_win32.cpp keeps its backend's own
    void closeInheritedFdsOnExec()
    {
#if defined(__linux__) && !defined(__ANDROID__)
        // close_range(CLOSE_RANGE_CLOEXEC): Linux 5.11. Marked, not closed: the child's exec-error pipe (O_CLOEXEC
        // already) must still work if exec fails. Older kernels: each fd up to the limit
        constexpr unsigned kCloseRangeCloexec = 1u << 2;
#ifdef SYS_close_range
        if (::syscall(SYS_close_range, 3u, ~0u, kCloseRangeCloexec) == 0)
            return;
#else
        (void)kCloseRangeCloexec;
#endif
#endif
        // each fd up to the limit is marked (not closed: the exec-error pipe must still work)
        rlimit lim{};
        const long top = ::getrlimit(RLIMIT_NOFILE, &lim) == 0 && lim.rlim_cur != RLIM_INFINITY ? long(lim.rlim_cur) : 4096;
        for (int fd = 3; fd < top && fd < 65536; ++fd)
            if (const int flags = ::fcntl(fd, F_GETFD); flags >= 0 && !(flags & FD_CLOEXEC))
                ::fcntl(fd, F_SETFD, flags | FD_CLOEXEC);
    }
}
