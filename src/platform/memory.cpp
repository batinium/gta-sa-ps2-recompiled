// [sa] See memory.h.
#include "platform/memory.h"

#include <algorithm>
#include <cstdio>

#if defined(__FreeBSD__)
#include <sys/types.h>
#include <sys/sysctl.h>
#include <sys/user.h>
#include <unistd.h>
#endif
#if defined(__APPLE__)
#include <TargetConditionals.h>
#include <mach/mach.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#if TARGET_OS_IOS && __has_include(<os/proc.h>)
#include <os/proc.h>
#define SA_PLATFORM_HAS_OS_PROC 1
#endif
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace platform
{
    MemoryInfo memoryInfo()
    {
        MemoryInfo m;
#if defined(__APPLE__)
        uint64_t mem = 0;
        size_t n = sizeof(mem);
        if (sysctlbyname("hw.memsize", &mem, &n, nullptr, 0) == 0)
            m.totalBytes = mem;
        task_vm_info_data_t info{};
        mach_msg_type_number_t cnt = TASK_VM_INFO_COUNT;
        if (task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&info), &cnt) == KERN_SUCCESS)
            m.processBytes = info.phys_footprint;
#if TARGET_OS_IOS
        m.phone = true;
#endif
#if defined(SA_PLATFORM_HAS_OS_PROC)
        m.availableBytes = os_proc_available_memory();
#else
        vm_statistics64_data_t vs{};
        mach_msg_type_number_t vc = HOST_VM_INFO64_COUNT;
        if (host_statistics64(mach_host_self(), HOST_VM_INFO64, reinterpret_cast<host_info64_t>(&vs), &vc) == KERN_SUCCESS)
            m.availableBytes = (uint64_t(vs.free_count) + uint64_t(vs.inactive_count)) * uint64_t(vm_page_size);
#endif
#elif defined(_WIN32)
        MEMORYSTATUSEX st{};
        st.dwLength = sizeof(st);
        if (GlobalMemoryStatusEx(&st))
        {
            m.totalBytes = static_cast<uint64_t>(st.ullTotalPhys);
            m.availableBytes = static_cast<uint64_t>(st.ullAvailPhys);
        }
        // processBytes: GetProcessMemoryInfo (psapi) when a Windows build needs it
#elif defined(__FreeBSD__)
        const long page = sysconf(_SC_PAGE_SIZE), pages = sysconf(_SC_PHYS_PAGES);
        if (page > 0 && pages > 0)
            m.totalBytes = uint64_t(pages) * uint64_t(page);
        unsigned inactive = 0, unused = 0;
        size_t n = sizeof(inactive);
        if (page > 0 && sysctlbyname("vm.stats.vm.v_inactive_count", &inactive, &n, nullptr, 0) == 0)
        {
            n = sizeof(unused);
            if (sysctlbyname("vm.stats.vm.v_free_count", &unused, &n, nullptr, 0) == 0)
                m.availableBytes = (uint64_t(unused) + uint64_t(inactive)) * uint64_t(page);
        }
        kinfo_proc kp{};
        n = sizeof(kp);
        const int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, getpid()};
        if (page > 0 && sysctl(mib, 4, &kp, &n, nullptr, 0) == 0)
            m.processBytes = uint64_t(kp.ki_rssize) * uint64_t(page);
#else
        const long page = sysconf(_SC_PAGE_SIZE);
        const long pages = sysconf(_SC_PHYS_PAGES), avail = sysconf(_SC_AVPHYS_PAGES);
        if (page > 0 && pages > 0)
            m.totalBytes = uint64_t(pages) * uint64_t(page);
        if (page > 0 && avail > 0)
            m.availableBytes = uint64_t(avail) * uint64_t(page); // untouched RAM only: a few hundred MB on any system that has run for a while
        if (std::FILE *f = std::fopen("/proc/meminfo", "r")) // the kernel's own count, with the caches it gives back when asked (Linux 3.14 and later)
        {
            char line[128];
            unsigned long long kb = 0;
            while (std::fgets(line, sizeof line, f))
                if (std::sscanf(line, "MemAvailable: %llu", &kb) == 1)
                {
                    if (kb)
                        m.availableBytes = uint64_t(kb) << 10;
                    break;
                }
            std::fclose(f);
        }
        if (std::FILE *f = std::fopen("/proc/self/statm", "r")) // Linux and Android: size and resident, in pages
        {
            unsigned long long size = 0, resident = 0;
            if (std::fscanf(f, "%llu %llu", &size, &resident) == 2 && page > 0)
                m.processBytes = resident * uint64_t(page);
            std::fclose(f);
        }
#if defined(__ANDROID__)
        m.phone = true;
#endif
#endif
        return m;
    }

    MemoryCaps defaultMemoryCaps()
    {
        MemoryCaps c;
        const MemoryInfo m = memoryInfo();
        if (!m.phone)
            return c; // desktop: no cap unless the player sets SA_TEX_CAP_MB / SA_MESH_CAP_MB
        // a phone: what the system lets the app hold is far below its RAM. iOS reports the app's own limit (what is left
        // plus what it holds now); Android: the RAM, and not more than the same share of what is free now. At least 256 / 96 MB.
#if defined(__ANDROID__)
        const bool ios = false;
#else
        const bool ios = m.availableBytes && m.processBytes;
#endif
        const uint64_t base = ios ? m.availableBytes + m.processBytes : m.totalBytes;
        if (!base)
            return c;
        c.textureBytes = ios ? base / 100 * 30 : base / 100 * 15;
        c.meshBytes = ios ? base / 100 * 8 : base / 100 * 6;
        if (!ios && m.availableBytes)
        {
            const uint64_t room = m.availableBytes + m.processBytes;
            c.textureBytes = std::min(c.textureBytes, room / 100 * 30);
            c.meshBytes = std::min(c.meshBytes, room / 100 * 8);
        }
        c.textureBytes = std::max<uint64_t>(c.textureBytes, 256ull << 20);
        c.meshBytes = std::max<uint64_t>(c.meshBytes, 96ull << 20);
        return c;
    }
} // namespace platform
