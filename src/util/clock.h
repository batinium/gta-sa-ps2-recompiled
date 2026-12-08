// [sa] Clock and time stamps: THE monotonic nanosecond clock and the strftime stamps of file names / reports (cleanup
// stage 3; were file-local `nowNs` / `stamp` copies in sa_bugshot, sa_debugcap, sa_diag, sa_photo, sa_jitterrec,
// src/debug/profiler and device_info). Header only, standard library only.
#pragma once

#include <chrono>
#include <cstdint>
#include <ctime>
#include <string>

namespace sa_clock
{
    // steady_clock nanoseconds since its epoch (only differences mean something)
    inline int64_t nowNs()
    {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    // ---- cleanup F6: the other units of the same clock (were file-local nowMs / nowSeconds / steadyNs copies) ----

    // steady_clock whole milliseconds since its epoch (sa_sfxmod, sa_texmod)
    inline int64_t nowMs()
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    // steady_clock milliseconds since its epoch with the fraction (sa_hle_water)
    inline double nowMsF() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

    // steady_clock seconds since its epoch with the fraction (sa_mapcol, the touch controls)
    inline double nowSeconds() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

    // `t` in local time, formatted with strftime (at most 63 characters)
    inline std::string localStamp(const char *format, std::time_t t = std::time(nullptr))
    {
        std::tm local{};
#if defined(_WIN32)
        localtime_s(&local, &t);
#else
        localtime_r(&t, &local);
#endif
        char buf[64];
        std::strftime(buf, sizeof(buf), format, &local);
        return buf;
    }

    // `t` in UTC, formatted with strftime (at most 63 characters)
    inline std::string utcStamp(const char *format, std::time_t t = std::time(nullptr))
    {
        std::tm utc{};
#if defined(_WIN32)
        gmtime_s(&utc, &t);
#else
        gmtime_r(&t, &utc);
#endif
        char buf[64];
        std::strftime(buf, sizeof(buf), format, &utc);
        return buf;
    }

    // `t` in local time as ISO 8601 to the second with the zone offset, the way Python's isoformat(timespec="seconds")
    // writes it: "2026-11-28T20:15:00+03:00"
    inline std::string isoLocal(std::time_t t = std::time(nullptr))
    {
        std::string s = localStamp("%Y-%m-%dT%H:%M:%S%z", t);
        if (s.size() > 5 && (s[s.size() - 5] == '+' || s[s.size() - 5] == '-'))
            s.insert(s.size() - 2, ":");
        return s;
    }
}
