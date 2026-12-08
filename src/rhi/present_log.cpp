// [sa] Present timeline ring (present_log.h).
#include "rhi/present_log.h"
#include "util/strfmt.h" // sa_str::fmt
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace presentlog
{
    namespace
    {
        constexpr uint32_t kRing = 1024; // power of two; the last ~600 are reported
        constexpr uint32_t kKeep = 600;

        struct Row
        {
            std::atomic<uint64_t> seq{0};       // 1-based sequence of the present stored here (0 = empty)
            std::atomic<uint64_t> serial{0};    // the game frame shown
            std::atomic<int64_t> stampNs{0};    // its game-time stamp
            std::atomic<int64_t> hostStartNs{0};
            std::atomic<int64_t> acquireNs{0};  // drawable acquired at (0 = none this frame)
            std::atomic<int64_t> acquireWaitNs{0};
            std::atomic<int64_t> semaWaitNs{0};
            std::atomic<int64_t> commitNs{0};
            std::atomic<int64_t> callNs{0};     // Device::present() CPU time
            std::atomic<int64_t> gpuStartNs{0};
            std::atomic<int64_t> gpuEndNs{0};
            std::atomic<int64_t> presentedNs{0};
            std::atomic<uint8_t> presentedReported{0}; // 1 = handler ran (presentedNs 0: dropped / hidden window)
        };

        Row g_rows[kRing];
        std::atomic<uint64_t> g_seq{0};
        std::atomic<bool> g_reporting{false};
        // main thread only (the frame under construction)
        int64_t g_hostStart = 0, g_acqNs = 0, g_acqWait = 0, g_semaWait = 0;
        uint64_t g_serial = 0;
        int64_t g_stamp = 0;
        uint64_t g_cur = 0;
        int64_t g_callStart = 0;

        Row &row(uint64_t seq) { return g_rows[seq & (kRing - 1)]; }
    }

    bool enabled()
    {
        static const bool on = sa_env::defaultOn("PS2X_PRESENT_LOG");
        return on;
    }

    void hostFrameBegin()
    {
        if (!enabled())
            return;
        g_hostStart = nowNs();
        g_acqNs = g_acqWait = g_semaWait = 0;
    }

    void noteShown(uint64_t serial, int64_t stampNs)
    {
        g_serial = serial;
        g_stamp = stampNs;
    }

    void noteAcquire(int64_t startNs, int64_t waitNs)
    {
        if (!enabled() || g_acqNs)
            return;
        g_acqNs = startNs + waitNs;
        g_acqWait = waitNs;
    }

    void noteSemaphoreWait(int64_t waitNs)
    {
        if (enabled())
            g_semaWait += waitNs;
    }

    uint64_t beginPresent()
    {
        g_cur = 0;
        if (!enabled())
            return 0;
        const uint64_t seq = g_seq.load(std::memory_order_relaxed) + 1;
        Row &r = row(seq);
        r.seq.store(0, std::memory_order_release); // invalid while it is rewritten (late handlers of the row's old frame check seq)
        r.serial.store(g_serial, std::memory_order_relaxed);
        r.stampNs.store(g_stamp, std::memory_order_relaxed);
        r.hostStartNs.store(g_hostStart, std::memory_order_relaxed);
        r.acquireNs.store(g_acqNs, std::memory_order_relaxed);
        r.acquireWaitNs.store(g_acqWait, std::memory_order_relaxed);
        r.semaWaitNs.store(g_semaWait, std::memory_order_relaxed);
        r.commitNs.store(0, std::memory_order_relaxed);
        r.callNs.store(0, std::memory_order_relaxed);
        r.gpuStartNs.store(0, std::memory_order_relaxed);
        r.gpuEndNs.store(0, std::memory_order_relaxed);
        r.presentedNs.store(0, std::memory_order_relaxed);
        r.presentedReported.store(0, std::memory_order_relaxed);
        r.seq.store(seq, std::memory_order_release);
        g_seq.store(seq, std::memory_order_release);
        g_cur = seq;
        g_callStart = nowNs();
        g_acqNs = g_acqWait = g_semaWait = 0;
        return seq;
    }

    void endPresent()
    {
        if (!g_cur)
            return;
        Row &r = row(g_cur);
        if (r.seq.load(std::memory_order_acquire) == g_cur)
        {
            const int64_t now = nowNs();
            r.callNs.store(now - g_callStart, std::memory_order_relaxed);
            if (!r.commitNs.load(std::memory_order_relaxed)) // a backend that does not stamp the commit: the call's end
                r.commitNs.store(now, std::memory_order_relaxed);
        }
        g_cur = 0;
    }

    uint64_t currentSeq() { return g_cur; }

    void markReporting() { g_reporting.store(true, std::memory_order_relaxed); }

    void noteCommit(uint64_t seq, int64_t commitNs)
    {
        if (!seq)
            return;
        Row &r = row(seq);
        if (r.seq.load(std::memory_order_acquire) == seq)
            r.commitNs.store(commitNs, std::memory_order_relaxed);
    }

    void noteGpu(uint64_t seq, int64_t gpuStartNs, int64_t gpuEndNs)
    {
        if (!seq)
            return;
        Row &r = row(seq);
        if (r.seq.load(std::memory_order_acquire) != seq)
            return;
        r.gpuStartNs.store(gpuStartNs, std::memory_order_relaxed);
        r.gpuEndNs.store(gpuEndNs, std::memory_order_relaxed);
    }

    void notePresented(uint64_t seq, int64_t presentedNs)
    {
        if (!seq)
            return;
        Row &r = row(seq);
        if (r.seq.load(std::memory_order_acquire) != seq)
            return;
        r.presentedNs.store(presentedNs, std::memory_order_relaxed);
        r.presentedReported.store(1, std::memory_order_release);
    }

    namespace
    {
        struct Snap
        {
            uint64_t seq, serial;
            int64_t stamp, hostStart, acquire, acquireWait, semaWait, commit, call, gpuStart, gpuEnd, presented;
            bool presentedReported;
            double unitsFromPrev = -1.0; // presented interval to the previous presented row in refreshes (-1 = unknown)
            double dtMs = -1.0;
            bool repeat = false;
        };

        std::vector<Snap> snapshot(double periodMs)
        {
            std::vector<Snap> out;
            const uint64_t last = g_seq.load(std::memory_order_acquire);
            const uint64_t first = last > kKeep ? last - kKeep + 1 : 1;
            out.reserve(static_cast<size_t>(last >= first ? last - first + 1 : 0));
            for (uint64_t s = first; s <= last; ++s)
            {
                Row &r = row(s);
                if (r.seq.load(std::memory_order_acquire) != s)
                    continue;
                Snap n{};
                n.seq = s;
                n.serial = r.serial.load(std::memory_order_relaxed);
                n.stamp = r.stampNs.load(std::memory_order_relaxed);
                n.hostStart = r.hostStartNs.load(std::memory_order_relaxed);
                n.acquire = r.acquireNs.load(std::memory_order_relaxed);
                n.acquireWait = r.acquireWaitNs.load(std::memory_order_relaxed);
                n.semaWait = r.semaWaitNs.load(std::memory_order_relaxed);
                n.commit = r.commitNs.load(std::memory_order_relaxed);
                n.call = r.callNs.load(std::memory_order_relaxed);
                n.gpuStart = r.gpuStartNs.load(std::memory_order_relaxed);
                n.gpuEnd = r.gpuEndNs.load(std::memory_order_relaxed);
                n.presentedReported = r.presentedReported.load(std::memory_order_acquire) != 0;
                n.presented = n.presentedReported ? r.presentedNs.load(std::memory_order_relaxed) : 0;
                if (r.seq.load(std::memory_order_acquire) != s)
                    continue; // overwritten while read
                if (!out.empty())
                {
                    const Snap &p = out.back();
                    n.repeat = n.serial == p.serial && n.stamp == p.stamp;
                    if (n.presented > 0 && p.presented > 0 && p.seq + 1 == n.seq)
                    {
                        n.dtMs = (n.presented - p.presented) / 1e6;
                        n.unitsFromPrev = std::floor(n.dtMs / periodMs + 0.5);
                    }
                }
                out.push_back(n);
            }
            return out;
        }

        using sa_str::fmt; // printf into a std::string (util/strfmt.h); fmt<512>: this file's old buffer, longer text is cut as before

        std::string ms(int64_t a, int64_t b) // b - a in ms, "-" when either is missing
        {
            return a > 0 && b > 0 ? fmt<512>("%7.2f", (b - a) / 1e6) : std::string("      -");
        }
    }

    std::string report(double periodMs, int rows)
    {
        if (!enabled())
            return "present log off (PS2X_PRESENT_LOG=0)\n";
        if (periodMs < 1.0)
            periodMs = 1000.0 / 60.0;
        const std::vector<Snap> v = snapshot(periodMs);
        std::string o;
        if (v.empty())
            return "present timeline: no presents recorded yet\n";
        size_t n1 = 0, n2 = 0, n3 = 0, n4 = 0, n0 = 0, repeats = 0, late = 0, withGpu = 0, withPresented = 0, dropped = 0,
               withInterval = 0, advance2 = 0;
        double gpuSum = 0.0, gpuMax = 0.0, dtMax = 0.0, acqWaitSum = 0.0, acqWaitMax = 0.0, semaMax = 0.0, lateMax = 0.0;
        for (size_t i = 0; i < v.size(); ++i)
        {
            const Snap &s = v[i];
            repeats += s.repeat ? 1 : 0;
            if (i > 0 && s.serial > v[i - 1].serial + 1 && v[i - 1].serial)
                ++advance2;
            if (s.gpuStart > 0 && s.gpuEnd > s.gpuStart)
            {
                ++withGpu;
                const double g = (s.gpuEnd - s.gpuStart) / 1e6;
                gpuSum += g;
                gpuMax = std::max(gpuMax, g);
                if (s.commit > 0 && s.gpuEnd > s.commit && (s.gpuEnd - s.commit) / 1e6 > periodMs)
                {
                    ++late;
                    lateMax = std::max(lateMax, (s.gpuEnd - s.commit) / 1e6);
                }
            }
            if (s.presentedReported)
            {
                if (s.presented > 0)
                    ++withPresented;
                else
                    ++dropped;
            }
            acqWaitSum += s.acquireWait / 1e6;
            acqWaitMax = std::max(acqWaitMax, s.acquireWait / 1e6);
            semaMax = std::max(semaMax, s.semaWait / 1e6);
            if (s.unitsFromPrev >= 0.0)
            {
                ++withInterval;
                const int u = static_cast<int>(s.unitsFromPrev);
                (u <= 0 ? n0 : u == 1 ? n1 : u == 2 ? n2 : u == 3 ? n3 : n4) += 1;
                dtMax = std::max(dtMax, s.dtMs);
            }
        }
        o += fmt<512>("present timeline: %zu presents (seq %llu..%llu), refresh period %.3f ms (%.1f Hz)\n", v.size(),
                 static_cast<unsigned long long>(v.front().seq), static_cast<unsigned long long>(v.back().seq), periodMs, 1000.0 / periodMs);
        if (withPresented == 0 && dropped == 0)
            o += g_reporting.load(std::memory_order_relaxed) ? "presented times: not reported yet (no presented handler has run)\n"
                                                              : "presented times: not reported (this backend gives no presentedTime / GPU times; CPU columns only)\n";
        else
            o += fmt<512>("presented times: %zu reported, %zu without a time (dropped / not shown / hidden window)\n", withPresented, dropped);
        if (withInterval)
            o += fmt<512>("presented intervals (%zu): 0x(same refresh) %zu  1x %zu (%.1f%%)  2x %zu (%.1f%%)  3x %zu (%.1f%%)  4x+ %zu, max %.2f ms\n",
                     withInterval, n0, n1, 100.0 * n1 / withInterval, n2, 100.0 * n2 / withInterval, n3, 100.0 * n3 / withInterval, n4, dtMax);
        else
            o += "presented intervals: none (needs presentedTime on two consecutive presents)\n";
        o += fmt<512>("game frame shown again as the previous present (repeats): %zu of %zu (%.1f%%); game frames skipped (serial +2 or more): %zu\n",
                 repeats, v.size(), 100.0 * repeats / v.size(), advance2);
        if (withGpu)
            o += fmt<512>("GPU time per present: mean %.2f ms, max %.2f ms (%zu with GPU times); late GPU finishes (GPU end > 1 refresh after commit): %zu (worst %.2f ms)\n",
                     gpuSum / withGpu, gpuMax, withGpu, late, lateMax);
        else
            o += "GPU time: not reported\n";
        o += fmt<512>("drawable acquire wait: mean %.3f ms, max %.3f ms; frame-in-flight semaphore wait: max %.3f ms\n", acqWaitSum / v.size(),
                 acqWaitMax, semaMax);
        o += "columns (ms unless noted): seq serial R(repeat) | host_to_acq acq_wait sema_wait host_to_commit call | gpu commit_to_gpu_end | presented_dt_ms units(refreshes) commit_to_presented\n";
        const size_t from = rows > 0 && static_cast<size_t>(rows) < v.size() ? v.size() - static_cast<size_t>(rows) : 0;
        for (size_t i = from; i < v.size(); ++i)
        {
            const Snap &s = v[i];
            std::string units = s.unitsFromPrev >= 0.0 ? fmt<512>("%2dx", static_cast<int>(s.unitsFromPrev)) : " - ";
            std::string dt = s.dtMs >= 0.0 ? fmt<512>("%7.2f", s.dtMs) : "      -";
            o += fmt<512>("%6llu %6llu %c | %s %s %s %s %s | %s %s | %s %s %s\n", static_cast<unsigned long long>(s.seq),
                     static_cast<unsigned long long>(s.serial), s.repeat ? 'R' : '.', ms(s.hostStart, s.acquire).c_str(),
                     fmt<512>("%7.2f", s.acquireWait / 1e6).c_str(), fmt<512>("%7.2f", s.semaWait / 1e6).c_str(),
                     ms(s.hostStart, s.commit).c_str(), fmt<512>("%7.2f", s.call / 1e6).c_str(), ms(s.gpuStart, s.gpuEnd).c_str(),
                     ms(s.commit, s.gpuEnd).c_str(), dt.c_str(), units.c_str(), ms(s.commit, s.presented).c_str());
        }
        return o;
    }

    std::vector<Info> recent(double periodMs, size_t maxRows)
    {
        if (periodMs < 1.0)
            periodMs = 1000.0 / 60.0;
        std::vector<Info> out;
        if (!enabled())
            return out;
        const std::vector<Snap> v = snapshot(periodMs);
        const size_t from = v.size() > maxRows ? v.size() - maxRows : 0;
        out.reserve(v.size() - from);
        for (size_t i = from; i < v.size(); ++i)
        {
            const Snap &s = v[i];
            Info n;
            n.seq = s.seq;
            n.serial = s.serial;
            n.stampNs = s.stamp;
            n.hostStartNs = s.hostStart;
            n.commitNs = s.commit;
            n.gpuStartNs = s.gpuStart;
            n.gpuEndNs = s.gpuEnd;
            n.presentedNs = s.presented;
            n.repeat = s.repeat;
            n.dtMs = s.dtMs;
            n.units = s.unitsFromPrev >= 0.0 ? static_cast<int>(s.unitsFromPrev) : -1;
            out.push_back(n);
        }
        return out;
    }

    bool dump(const std::string &path, double periodMs)
    {
        if (periodMs < 1.0)
            periodMs = 1000.0 / 60.0;
        const std::vector<Snap> v = snapshot(periodMs);
        FILE *f = std::fopen(path.c_str(), "w");
        if (!f)
            return false;
        std::fprintf(f, "seq,serial,stamp_ms,repeat,host_start_ns,acquire_ns,acquire_wait_ms,sema_wait_ms,commit_ns,call_ms,gpu_start_ns,"
                        "gpu_end_ns,presented_ns,presented_dt_ms,presented_units\n");
        for (const Snap &s : v)
            std::fprintf(f, "%llu,%llu,%.3f,%d,%lld,%lld,%.3f,%.3f,%lld,%.3f,%lld,%lld,%lld,%.3f,%d\n", static_cast<unsigned long long>(s.seq),
                         static_cast<unsigned long long>(s.serial), s.stamp / 1e6, s.repeat ? 1 : 0, static_cast<long long>(s.hostStart),
                         static_cast<long long>(s.acquire), s.acquireWait / 1e6, s.semaWait / 1e6, static_cast<long long>(s.commit),
                         s.call / 1e6, static_cast<long long>(s.gpuStart), static_cast<long long>(s.gpuEnd),
                         static_cast<long long>(s.presented), s.dtMs, static_cast<int>(s.unitsFromPrev));
        std::fclose(f);
        return true;
    }

    namespace
    {
        constexpr size_t kShown = 1024;
        std::atomic<int64_t> g_shownNs[kShown];
        std::atomic<int> g_shownKind[kShown];
        std::atomic<uint64_t> g_shownCount{0};
    }

    void noteDisplayed(bool generated, int64_t presentedNs)
    {
        const uint64_t i = g_shownCount.fetch_add(1, std::memory_order_relaxed) % kShown;
        g_shownNs[i].store(presentedNs, std::memory_order_relaxed);
        g_shownKind[i].store(generated ? 1 : 0, std::memory_order_relaxed);
    }

    std::string displayedReport(double periodMs, const std::string &csvPath)
    {
        struct P
        {
            int64_t ns;
            int kind;
        };
        std::vector<P> v;
        const uint64_t n = std::min<uint64_t>(g_shownCount.load(std::memory_order_relaxed), kShown);
        int missing = 0;
        for (uint64_t i = 0; i < n; ++i)
        {
            const int64_t t = g_shownNs[i].load(std::memory_order_relaxed);
            if (t > 0)
                v.push_back({t, g_shownKind[i].load(std::memory_order_relaxed)});
            else
                ++missing;
        }
        std::sort(v.begin(), v.end(), [](const P &a, const P &b) { return a.ns < b.ns; });
        char b[256];
        std::string out;
        std::snprintf(b, sizeof b, "frame generation display timeline: %zu pictures shown, %d not shown, refresh %.3f ms\n", v.size(), missing, periodMs);
        out += b;
        if (v.size() < 3)
            return out;
        int hist[6] = {0, 0, 0, 0, 0, 0}; // 0x, 1x, 2x, 3x, 4x, 5x+
        double gr = 0, rg = 0;
        int ngr = 0, nrg = 0;
        double worstSpread = 0;
        std::vector<double> gaps;
        for (size_t i = 1; i < v.size(); ++i)
        {
            const double ms = (v[i].ns - v[i - 1].ns) / 1e6;
            gaps.push_back(ms);
            const int u = static_cast<int>(ms / periodMs + 0.5);
            ++hist[std::min(u, 5)];
            if (v[i - 1].kind == 1 && v[i].kind == 0)
                gr += ms, ++ngr;
            else if (v[i - 1].kind == 0 && v[i].kind == 1)
                rg += ms, ++nrg;
        }
        std::snprintf(b, sizeof b, "gaps in refreshes: 0x %d  1x %d  2x %d  3x %d  4x %d  5x+ %d\n", hist[0], hist[1], hist[2], hist[3], hist[4], hist[5]);
        out += b;
        std::snprintf(b, sizeof b, "generated -> real: %.2f ms mean (%d)   real -> next generated: %.2f ms mean (%d)\n", ngr ? gr / ngr : 0.0, ngr,
                      nrg ? rg / nrg : 0.0, nrg);
        out += b;
        // evenness: the standard deviation of the gaps and the shown rate over the whole span
        double mean = 0, var = 0;
        for (double g : gaps)
            mean += g;
        mean /= gaps.size();
        for (double g : gaps)
            var += (g - mean) * (g - mean), worstSpread = std::max(worstSpread, std::fabs(g - mean));
        var /= gaps.size();
        const double span = (v.back().ns - v.front().ns) / 1e9;
        std::snprintf(b, sizeof b, "gap mean %.2f ms, std dev %.2f ms, worst deviation %.2f ms; %.1f pictures a second shown\n", mean, std::sqrt(var), worstSpread,
                      span > 0 ? (v.size() - 1) / span : 0.0);
        out += b;
        if (!csvPath.empty())
            if (FILE *f = std::fopen(csvPath.c_str(), "w"))
            {
                std::fprintf(f, "presented_ns,kind\n");
                for (const P &p : v)
                    std::fprintf(f, "%lld,%s\n", static_cast<long long>(p.ns), p.kind ? "generated" : "real");
                std::fclose(f);
            }
        return out;
    }
}
