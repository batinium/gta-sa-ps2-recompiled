// [sa] Run reports (sa_diag.h, docs/REPORTING.md): run log, crash / freeze bundles, plugin health, safe mode.
//
// Log path: the C streams stdout / stderr are replaced by write-through streams (funopen / fopencookie) and std::cout /
// std::cerr get a stream buffer doing the same; every write goes to the original descriptor at once (as before) and
// is cut into lines per thread. Windows' C library has no such streams: there the two descriptors become pipes, and a
// thread for each passes what comes out on to the original one and into the ring (openPipes). A whole line costs one short lock and a copy into a 4 MB ring (a time stamp in
// front). The writer thread copies what is new out of the ring every 100 ms and writes it with write(2); it alone
// collapses repeats, rate-limits a tag and keeps the 8 MB cap. When the ring would overflow, the oldest unwritten
// lines are dropped (counted, said in the log): the logging thread never waits for the writer.
//
// Fatal signals run in src/debug/crash.cpp's handler, which calls onFatalSignal first: everything there uses memory
// set aside at start and write(2). The heavier part (state.txt, the bug capture's frames) is asked of a helper thread
// through a pipe, waited for at most a few seconds. Freezes and guest faults are found by the watchdog thread, which
// writes the whole bundle itself.
#include "core/guest/hook.h" // core::hook::setFailureReporter (end of this file)
#include "core/guest/whole_call.h"
#include "game/sa_diag.h"
#include "game/sa_screen2.h"
#include "platform/second_screen.h"
#include "runtime/ps2_deferred_leave.h"
#include "util/file_io.h" // treeBytes
#include "util/str.h" // sa_util string helpers (trimChars, splitVerb)
#include "game/sa_addr.h"
#include "game/sa_guest.h" // [sa] FREEZE: inSpan (the freeze report's stack scan)
#include "util/strfmt.h"
#include "util/u8path.h"
#include "util/clock.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "debug/crash_folder.h" // awayFromScreen
#include "debug/device_info.h"

#include "core/capture/problem_capture.h"
#include "game/sa_bugshot.h"
#include "game/sa_debugcap.h"
#include "platform/share.h"
#include "core/input/prompt_device.h"
#include "game/sa_loading.h"
#include "game/sa_mods.h"
#include "core/input/tool_keys.h"
#include "game/sa_trainer.h"
#include "game/sa_unfocused.h"
#include "platform/platform.h"
#include "ps2_runtime.h"
#include "runtime/ee_scheduler.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "util/settings_rows.h"
#include "ui/menu_touch.h"
#include "ui/overlay_exit.h"
#include "ui/pad_nav.h"
#include "ui/text_form.h"
#include "ui/pad_typer.h"
#include "ui/prompts.h"
#include "ui/prompts_menus.h"
#include "ui/theme.h"
#include "ui/settings_menu.h"

#include "imgui.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <cwchar>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#else
#include <dlfcn.h>
#include "debug/backtrace_compat.h" // backtrace(): <execinfo.h>, or the unwinder below Android API 33
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <unistd.h>
#if defined(__APPLE__) || defined(__FreeBSD__)
#include <sys/types.h>
#include <sys/sysctl.h>
#endif
extern char **environ;
#define SA_DIAG_POSIX 1
#endif

// the stream sink: every desktop (Android's stdio already goes to logcat and files/logs/game.log through a pipe,
// src/android/android_log.cpp)
#if defined(_WIN32) || defined(__APPLE__) || defined(__FreeBSD__) || (defined(__linux__) && !defined(__ANDROID__))
#define SA_DIAG_SINK 1
#endif

#ifndef SA_BUILD_VERSION
#define SA_BUILD_VERSION ""
#endif
#ifndef SA_BUILD_COMMIT
#define SA_BUILD_COMMIT ""
#endif
#ifndef SA_BUILD_TYPE
#define SA_BUILD_TYPE ""
#endif

namespace fs = std::filesystem;

namespace gtasa::diag
{
    namespace
    {
        using Clock = std::chrono::steady_clock;
        const Clock::time_point g_t0 = Clock::now();

        // [sa] where the report page is for the device in use: F10 on a keyboard, the menu's Tools tab on a pad or a touch screen
        // [sa] Tool keys: the report key's label in the current mode ("Ctrl+Shift+F10"), or the menu path when it has no key (the default)
        std::string reportWhere()
        {
            const std::string k = core::toolkeys::toolKeyLabel(core::toolkeys::Tool::Report);
            return ui::prompts::reportPageWhere(core::prompts::active(), k.empty() ? (ui::prompts::trainerMenuOn() ? "F5 > Tools" : "") : k);
        }

        constexpr size_t kRingBytes = 4u << 20;      // lines not yet written + the tail for the bundles
        constexpr size_t kMaxLine = 2048;            // longer lines are cut
        constexpr uint64_t kFileCap = 8ull << 20;    // one log file
        constexpr uint64_t kTailBytes = 1ull << 20;  // of which the rolling tail once the cap is reached
        constexpr uint64_t kFolderCap = 64ull << 20; // all logs
        constexpr int kKeepLogs = 5;
        constexpr int kKeepCrashes = 5, kKeepCaptures = 10;
        constexpr uint64_t kBundleCap = 100ull << 20; // crashes + captures
        constexpr int kTailLinesCrash = 500;

        using sa_str::fmt; // printf into a std::string (util/strfmt.h)

        using sa_util::u8; // path as UTF-8 text (util/u8path.h)

        double secondsNow() { return std::chrono::duration<double>(Clock::now() - g_t0).count(); }

        // ---- async-signal-safe text ---------------------------------------------------------------------------
        struct SBuf
        {
            char *p;
            size_t cap, n = 0;
            void put(const char *s, size_t len)
            {
                for (size_t i = 0; i < len && n < cap; ++i)
                    p[n++] = s[i];
            }
            void put(const char *s)
            {
                while (s && *s && n < cap)
                    p[n++] = *s++;
            }
            void ch(char c)
            {
                if (n < cap)
                    p[n++] = c;
            }
            void u(uint64_t v, int width = 0, char pad = ' ')
            {
                char t[24];
                int k = 0;
                do
                {
                    t[k++] = static_cast<char>('0' + v % 10);
                    v /= 10;
                } while (v && k < 24);
                for (int i = k; i < width; ++i)
                    ch(pad);
                while (k)
                    ch(t[--k]);
            }
            void hex(uint64_t v, int digits = 8)
            {
                put("0x");
                for (int i = digits - 1; i >= 0; --i)
                    ch("0123456789abcdef"[(v >> (i * 4)) & 15]);
            }
        };

        // ---- descriptors ---------------------------------------------------------------------------------------
#if defined(_WIN32)
        long long fdWrite(int fd, const char *p, size_t n) { return _write(fd, p, static_cast<unsigned>(std::min<size_t>(n, 1u << 20))); }
        void fdClose(int fd) { _close(fd); }
        void fdToEnd(int fd) { _lseeki64(fd, 0, SEEK_END); }
        void napMs(int ms) { Sleep(static_cast<DWORD>(ms)); }
        // the file opened for writing, made when missing; others may read it meanwhile (a report made while the game runs)
        int fdOpen(const wchar_t *path, bool keep)
        {
            return _wopen(path, _O_WRONLY | _O_CREAT | (keep ? _O_APPEND : _O_TRUNC) | _O_BINARY | _O_NOINHERIT, _S_IREAD | _S_IWRITE);
        }
#else
        long long fdWrite(int fd, const char *p, size_t n) { return ::write(fd, p, n); }
        void fdClose(int fd) { ::close(fd); }
        void fdToEnd(int fd) { ::lseek(fd, 0, SEEK_END); }
        void napMs(int ms) { usleep(static_cast<useconds_t>(ms) * 1000u); }
        int fdOpen(const char *path, bool keep) { return ::open(path, O_WRONLY | O_CREAT | (keep ? O_APPEND : O_TRUNC) | O_CLOEXEC, 0644); }
#endif
        void writeAll(int fd, const char *p, size_t n)
        {
            while (fd >= 0 && n > 0)
            {
                const long long w = fdWrite(fd, p, n);
                if (w <= 0)
                    return;
                p += w;
                n -= static_cast<size_t>(w);
            }
        }
        // the file's content from `at` on becomes `t`
        void replaceFrom(int fd, uint64_t at, const std::string &t)
        {
#if defined(_WIN32)
            if (_lseeki64(fd, static_cast<long long>(at), SEEK_SET) < 0)
                return;
            writeAll(fd, t.data(), t.size());
            (void)_chsize_s(fd, static_cast<long long>(at + t.size()));
#else
            for (size_t done = 0; done < t.size();)
            {
                const ssize_t w = ::pwrite(fd, t.data() + done, t.size() - done, static_cast<off_t>(at + done));
                if (w <= 0)
                    break;
                done += static_cast<size_t>(w);
            }
            if (::ftruncate(fd, static_cast<off_t>(at + t.size())) != 0)
            {
            }
#endif
        }

        // ---- the line ring -------------------------------------------------------------------------------------
        char g_ring[kRingBytes];
        std::mutex g_ringMutex;
        uint64_t g_head = 0;  // bytes ever put in (g_ringMutex)
        uint64_t g_read = 0;  // the writer's cursor (g_ringMutex)
        uint64_t g_lines = 0, g_droppedLines = 0, g_droppedBytes = 0; // (g_ringMutex)
        std::atomic<bool> g_sinkOn{false};
        std::atomic<bool> g_crashing{false}; // a fatal signal is being handled: no locks any more
        std::atomic<uint64_t> g_costNs{0}, g_costSamples{0}, g_costMaxNs{0};
        std::condition_variable g_writerWake;

        void ringCopyIn(const char *p, size_t n) // g_ringMutex held
        {
            const size_t at = static_cast<size_t>(g_head % kRingBytes);
            const size_t first = std::min(n, kRingBytes - at);
            std::memcpy(g_ring + at, p, first);
            if (n > first)
                std::memcpy(g_ring, p + first, n - first);
            g_head += n;
        }

        // the guest faults the runtime reports in its log, picked up by the watchdog thread
        std::atomic<int> g_faultPending{0};
        char g_faultLine[1024];       // the first unhandled one
        char g_lastFaultLine[1024];   // the last one seen (crash.txt of a signal)
        std::atomic<int> g_faultLock{0};

        void noteGuestFault(const char *line, size_t n)
        {
            // [ee] thread N -> dormant pc=.. ra=..: the game's main thread (1) ending, or any thread at address 0
            if (n > 12 && std::memcmp(line, "[ee] thread ", 12) == 0)
            {
                const std::string l(line, n);
                int id = 0;
                unsigned pc = 0, ra = 0;
                if (std::sscanf(l.c_str(), "[ee] thread %d -> dormant pc=0x%x ra=0x%x", &id, &pc, &ra) != 3)
                    return;
                if (!(id == 1 || (pc == 0 && ra != 0)))
                    return;
            }
            if (g_faultLock.exchange(1))
                return; // another one is being noted: the first wins
            const size_t k = std::min(n, sizeof(g_lastFaultLine) - 1);
            std::memcpy(g_lastFaultLine, line, k);
            g_lastFaultLine[k] = 0;
            if (g_faultPending.load() == 0)
            {
                std::memcpy(g_faultLine, line, k);
                g_faultLine[k] = 0;
                g_faultPending.store(1);
            }
            g_faultLock.store(0);
        }

        void commitLine(const char *line, size_t n)
        {
            if (g_crashing.load(std::memory_order_relaxed))
                return;
            const bool sample = (g_lines & 63u) == 0;
            const Clock::time_point t0 = sample ? Clock::now() : Clock::time_point{};
            if (n > kMaxLine)
                n = kMaxLine;
            if (n && line[n - 1] == '\r')
                --n;
            // "  12.345 " seconds since the start
            char pre[16];
            {
                const uint64_t ms = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - g_t0).count());
                SBuf b{pre, sizeof(pre)};
                b.u(ms / 1000, 6);
                b.ch('.');
                b.u(ms % 1000, 3, '0');
                b.ch(' ');
                const size_t total = b.n + n + 1;
                bool wake = false;
                {
                    std::lock_guard<std::mutex> lock(g_ringMutex);
                    if (g_head + total - g_read > kRingBytes) // the writer is behind: the oldest unwritten lines go
                    {
                        uint64_t to = g_head + total - kRingBytes;
                        while (to < g_head && g_ring[to % kRingBytes] != '\n')
                            ++to;
                        ++to;
                        for (uint64_t i = g_read; i < to && i < g_head; ++i)
                            if (g_ring[i % kRingBytes] == '\n')
                                ++g_droppedLines;
                        g_droppedBytes += to - g_read;
                        g_read = std::min(to, g_head);
                    }
                    ringCopyIn(pre, b.n);
                    ringCopyIn(line, n);
                    ringCopyIn("\n", 1);
                    ++g_lines;
                    wake = g_head - g_read > kRingBytes / 2;
                }
                if (wake)
                    g_writerWake.notify_one();
            }
            if (n > 12 && line[0] == '[' &&
                ((n > 29 && std::memcmp(line, "[guest-branch:missing-target]", 29) == 0) || std::memcmp(line, "[ee] thread ", 12) == 0))
                noteGuestFault(line, n);
            if (sample)
            {
                const uint64_t ns = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t0).count());
                g_costNs.fetch_add(ns, std::memory_order_relaxed);
                g_costSamples.fetch_add(1, std::memory_order_relaxed);
                uint64_t m = g_costMaxNs.load(std::memory_order_relaxed);
                while (ns > m && !g_costMaxNs.compare_exchange_weak(m, ns))
                {
                }
            }
        }

        // lines are put together per thread and stream (partial writes of two threads do not mix)
        struct Partial
        {
            char buf[kMaxLine];
            size_t n;
        };
        thread_local Partial t_partial[2];

        void ingest(int stream, const char *data, size_t n)
        {
            Partial &pp = t_partial[stream & 1];
            while (n > 0)
            {
                const char *nl = static_cast<const char *>(std::memchr(data, '\n', n));
                const size_t take = nl ? static_cast<size_t>(nl - data) : n;
                if (pp.n == 0 && nl)
                    commitLine(data, take);
                else
                {
                    const size_t room = sizeof(pp.buf) - pp.n;
                    const size_t k = std::min(room, take);
                    std::memcpy(pp.buf + pp.n, data, k);
                    pp.n += k;
                    if (nl || pp.n == sizeof(pp.buf))
                    {
                        commitLine(pp.buf, pp.n);
                        pp.n = 0;
                    }
                }
                if (!nl)
                    break;
                n -= take + 1;
                data = nl + 1;
            }
        }

        // ---- the run log file ------------------------------------------------------------------------------------
        fs::path g_root;              // reports folder
        std::string g_logName;        // game-<stamp>.log
        std::atomic<int> g_logFd{-1}; // descriptor of the run log
        char g_logPathC[1024];        // for the signal handler
        char g_crashesC[1024];
        char g_markerC[1024];
        char g_sigDir[1100];          // the crash folder made by the signal handler
        long g_tzOffset = 0;          // seconds east of UTC (signal handler's local time)
        std::string g_headerTop;      // build / platform / environment (startRunLog)
        std::string g_lastRun;        // "" = ended normally (or the first run)
        std::string g_gpu;            // from the renderer's line
#if defined(_WIN32)
        wchar_t g_crashesW[1024];     // for the exception filter, like the two above
        wchar_t g_markerW[1024];
        wchar_t g_logPathW[1024];
        HANDLE g_crashFile = INVALID_HANDLE_VALUE;
#endif
        std::atomic<bool> g_fileWanted{false}, g_headerDone{false}, g_stopWriter{false};
        std::atomic<bool> g_writerBusy{false};
        std::thread g_writer;
        Clock::time_point g_writerStart;
        // writer statistics
        std::atomic<uint64_t> g_fileBytes{0}, g_collapsed{0}, g_suppressed{0}, g_tailSkipped{0}, g_written{0};
        std::atomic<bool> g_tailMode{false};
        bool g_rateLimit = true;
        int g_tagPerSecond = 300;

        std::string normalized(const std::string &s) // digits do not count (pointers, counters, times)
        {
            std::string k;
            k.reserve(s.size());
            for (char c : s)
                if (!(c >= '0' && c <= '9'))
                    k += c;
            return k;
        }

        std::string tagOf(const std::string &body)
        {
            if (body.empty() || body[0] != '[')
                return {};
            const size_t e = body.find(']');
            return e == std::string::npos || e > 40 ? std::string() : body.substr(0, e + 1);
        }

        struct Writer
        {
            uint64_t bytes = 0; // the head part
            bool tail = false;
            uint64_t tailAt = 0;
            std::deque<std::string> tailLines;
            uint64_t tailBytes = 0, skipped = 0;
            bool tailDirty = false;
            Clock::time_point tailWritten;
            std::string out; // this round's head bytes
            // repeats
            std::string lastKey, lastLine;
            uint64_t repeats = 0;
            // rate limit
            Clock::time_point second = Clock::now();
            std::map<std::string, std::pair<int, uint64_t>> tags; // tag -> lines this second, suppressed
            uint64_t droppedSeen = 0, droppedBytesSeen = 0;

            void emit(const std::string &line)
            {
                if (!tail)
                {
                    if (bytes + out.size() + line.size() + 1 > kFileCap - kTailBytes)
                    {
                        flushOut();
                        tail = true;
                        g_tailMode = true;
                        tailAt = bytes;
                    }
                    else
                    {
                        out += line;
                        out += '\n';
                        return;
                    }
                }
                tailLines.push_back(line);
                tailBytes += line.size() + 1;
                while (tailBytes > kTailBytes - 512 && !tailLines.empty())
                {
                    tailBytes -= tailLines.front().size() + 1;
                    tailLines.pop_front();
                    ++skipped;
                    g_tailSkipped.store(skipped);
                }
                tailDirty = true;
            }

            void flushOut()
            {
                if (!out.empty())
                {
                    writeAll(g_logFd.load(), out.data(), out.size());
                    bytes += out.size();
                    g_fileBytes.store(bytes + (tail ? tailBytes : 0));
                    out.clear();
                }
            }

            void writeTail(bool force)
            {
                if (!tail || !tailDirty || (!force && Clock::now() - tailWritten < std::chrono::seconds(1)))
                    return;
                std::string t = fmt<2048>("%10.3f [log] this log reached %llu MB: %llu lines after this point were left out; the "
                                    "newest lines follow (a rolling tail of %llu KB)\n",
                                    secondsNow(), static_cast<unsigned long long>(kFileCap >> 20),
                                    static_cast<unsigned long long>(skipped), static_cast<unsigned long long>(kTailBytes >> 10));
                for (const std::string &l : tailLines)
                    (t += l) += '\n';
                if (const int fd = g_logFd.load(); fd >= 0)
                    replaceFrom(fd, tailAt, t);
                g_fileBytes.store(tailAt + t.size());
                tailDirty = false;
                tailWritten = Clock::now();
            }

            void flushRepeats()
            {
                if (repeats == 1)
                    emit(lastLine);
                else if (repeats > 1)
                {
                    const size_t sp = lastLine.find_first_not_of(' ');
                    const size_t body = lastLine.find(' ', sp == std::string::npos ? 0 : sp);
                    // stamped as the last of them
                    emit(lastLine.substr(0, body == std::string::npos ? 0 : body + 1) +
                         fmt<2048>("[log] the line above came %llu more times (numbers may differ), the last: %s",
                             static_cast<unsigned long long>(repeats),
                             body == std::string::npos ? lastLine.c_str() : lastLine.c_str() + body + 1));
                    g_collapsed.fetch_add(repeats - 1);
                }
                repeats = 0;
            }

            void flushTags()
            {
                for (auto &[tag, st] : tags)
                    if (st.second)
                    {
                        emit(fmt<2048>("%10.3f [log] %s: %llu more lines in one second were not written (more than %d a second)",
                                 secondsNow(), tag.c_str(), static_cast<unsigned long long>(st.second), g_tagPerSecond));
                        g_suppressed.fetch_add(st.second);
                    }
                tags.clear();
                second = Clock::now();
            }

            void line(const std::string &l)
            {
                // the body after the time stamp
                size_t b = l.find_first_not_of(' ');
                b = b == std::string::npos ? 0 : l.find(' ', b);
                const std::string body = b == std::string::npos ? l : l.substr(b + 1);
                std::string key = normalized(body);
                if (!lastKey.empty() && key == lastKey)
                {
                    ++repeats;
                    lastLine = l;
                    return;
                }
                flushRepeats();
                if (g_rateLimit)
                {
                    if (Clock::now() - second >= std::chrono::seconds(1))
                        flushTags();
                    const std::string tag = tagOf(body);
                    auto &st = tags[tag.empty() ? std::string("(untagged)") : tag];
                    if (++st.first > g_tagPerSecond && tag != "[crash]" && tag != "[diag]" && tag != "[log]")
                    {
                        ++st.second;
                        lastKey.clear();
                        return;
                    }
                }
                emit(l);
                g_written.fetch_add(1, std::memory_order_relaxed);
                lastKey = std::move(key);
            }
        } g_w;

        std::vector<char> g_chunk;

        void drainOnce()
        {
            g_chunk.clear();
            uint64_t dropped = 0, droppedBytes = 0;
            {
                std::lock_guard<std::mutex> lock(g_ringMutex);
                const uint64_t n = std::min<uint64_t>(g_head - g_read, 1u << 20);
                g_chunk.resize(static_cast<size_t>(n));
                for (uint64_t i = 0; i < n;)
                {
                    const size_t at = static_cast<size_t>((g_read + i) % kRingBytes);
                    const size_t k = static_cast<size_t>(std::min<uint64_t>(n - i, kRingBytes - at));
                    std::memcpy(g_chunk.data() + i, g_ring + at, k);
                    i += k;
                }
                // whole lines only
                size_t end = g_chunk.size();
                while (end > 0 && g_chunk[end - 1] != '\n')
                    --end;
                g_chunk.resize(end);
                g_read += end;
                dropped = g_droppedLines;
                droppedBytes = g_droppedBytes;
            }
            if (dropped != g_w.droppedSeen)
            {
                g_w.flushRepeats();
                g_w.emit(fmt<2048>("%10.3f [log] %llu lines (%.1f MB) were dropped before they were written: the game logged faster "
                             "than the disk took them",
                             secondsNow(), static_cast<unsigned long long>(dropped - g_w.droppedSeen),
                             (droppedBytes - g_w.droppedBytesSeen) / 1048576.0));
                g_w.droppedSeen = dropped;
                g_w.droppedBytesSeen = droppedBytes;
            }
            size_t s = 0;
            for (size_t i = 0; i < g_chunk.size(); ++i)
                if (g_chunk[i] == '\n')
                {
                    g_w.line(std::string(g_chunk.data() + s, i - s));
                    s = i + 1;
                }
            if (Clock::now() - g_w.second >= std::chrono::seconds(1))
            {
                g_w.flushRepeats();
                g_w.flushTags();
            }
            g_w.flushOut();
            g_w.writeTail(false);
        }

        void openLogFile();

        void writerLoop()
        {
            for (;;)
            {
                {
                    std::unique_lock<std::mutex> lock(g_ringMutex);
                    g_writerWake.wait_for(lock, std::chrono::milliseconds(100));
                }
                if (g_crashing.load())
                    return;
                // the header needs the plugin list (ready()); a game that never gets there still gets its log after 60 s
                if (!g_headerDone.load())
                {
                    if (Clock::now() - g_writerStart < std::chrono::seconds(60) && !g_stopWriter.load())
                        continue;
                    openLogFile();
                }
                g_writerBusy = true;
                if (!g_crashing.load())
                    drainOnce();
                g_writerBusy = false;
                if (g_stopWriter.load())
                {
                    g_writerBusy = true;
                    drainOnce();
                    g_w.flushRepeats();
                    g_w.flushTags();
                    g_w.flushOut();
                    g_w.writeTail(true);
                    g_writerBusy = false;
                    return;
                }
            }
        }

        // ---- folders -----------------------------------------------------------------------------------------
        struct Entry
        {
            fs::path path;
            fs::file_time_type when;
            uint64_t bytes = 0;
        };

        // oldest first: by the time stamp in the name (crash-<stamp>, <stamp>, game-<stamp>.log), then by time
        std::string stampKey(const fs::path &p)
        {
            std::string n = u8(p.filename());
            for (const char *prefix : {"crash-", "game-"})
                if (n.rfind(prefix, 0) == 0)
                    n = n.substr(std::strlen(prefix));
            return n;
        }

        bool olderFirst(const Entry &a, const Entry &b)
        {
            const std::string ka = stampKey(a.path), kb = stampKey(b.path);
            return ka != kb ? ka < kb : a.when < b.when;
        }

        std::vector<Entry> entries(const fs::path &dir, const std::string &prefix, bool dirs, const std::string &suffix = {})
        {
            std::vector<Entry> out;
            std::error_code ec;
            for (auto it = fs::directory_iterator(dir, ec); !ec && it != fs::directory_iterator(); it.increment(ec))
            {
                const std::string name = u8(it->path().filename());
                if (name.rfind(prefix, 0) != 0 || (dirs ? !it->is_directory(ec) : !it->is_regular_file(ec)))
                    continue;
                if (!suffix.empty() && (name.size() < suffix.size() || name.compare(name.size() - suffix.size(), suffix.size(), suffix) != 0))
                    continue;
                Entry e;
                e.path = it->path();
                e.when = fs::last_write_time(it->path(), ec);
                e.bytes = sa_util::treeBytes(it->path());
                out.push_back(std::move(e));
            }
            std::sort(out.begin(), out.end(), olderFirst);
            return out;
        }

        void removeEntry(const Entry &e, const char *why)
        {
            std::error_code ec;
            fs::remove_all(e.path, ec);
            std::fprintf(stderr, "[diag] removed %s (%.1f MB, %s)\n", u8(e.path).c_str(), e.bytes / 1048576.0, why);
        }

        // the newest kKeepLogs - 1 (the new one comes on top) and at most the folder cap less one file
        void pruneLogs()
        {
            auto logs = entries(g_root / "logs", "game-", false, ".log");
            while (static_cast<int>(logs.size()) > kKeepLogs - 1)
            {
                removeEntry(logs.front(), "older than the newest logs");
                logs.erase(logs.begin());
            }
            uint64_t total = 0;
            for (const Entry &e : logs)
                total += e.bytes;
            while (!logs.empty() && total + kFileCap > kFolderCap)
            {
                total -= logs.front().bytes;
                removeEntry(logs.front(), "logs over 64 MB");
                logs.erase(logs.begin());
            }
        }

        std::string capturesDir() { return core::capture::capturesFolder(); }

        // crashes: newest 5; captures: newest 10; both together at most 100 MB, the oldest first (`keep` is never removed)
        void pruneBundles(const fs::path &keep = {})
        {
            auto crashes = entries(g_root / "crashes", "crash-", true);
            auto caps = entries(fs::u8path(capturesDir()), "", true);
            auto trim = [&](std::vector<Entry> &v, int n, const char *why) {
                for (size_t i = 0; static_cast<int>(v.size()) > n && i < v.size();)
                {
                    if (v[i].path == keep)
                    {
                        ++i;
                        continue;
                    }
                    removeEntry(v[i], why);
                    v.erase(v.begin() + static_cast<long>(i));
                }
            };
            trim(crashes, kKeepCrashes, "older than the newest 5 crash reports");
            trim(caps, kKeepCaptures, "older than the newest 10 captures");
            std::vector<Entry> all = crashes;
            all.insert(all.end(), caps.begin(), caps.end());
            std::sort(all.begin(), all.end(), olderFirst);
            uint64_t total = 0;
            for (const Entry &e : all)
                total += e.bytes;
            for (size_t i = 0; total > kBundleCap && i < all.size();)
            {
                if (all[i].path == keep)
                {
                    ++i;
                    continue;
                }
                total -= all[i].bytes;
                removeEntry(all[i], "crash reports + captures over 100 MB");
                all.erase(all.begin() + static_cast<long>(i));
            }
        }

        // ---- header ----------------------------------------------------------------------------------------------
        std::string platformText()
        {
            std::string s;
#if defined(_WIN32)
            s = "Windows";
#elif defined(__ANDROID__)
            s = "Android";
#elif defined(__APPLE__)
            s = "macOS";
            char v[64] = {};
            size_t n = sizeof(v);
            if (sysctlbyname("kern.osproductversion", v, &n, nullptr, 0) == 0)
                s += std::string(" ") + v;
#elif defined(__FreeBSD__)
            s = "FreeBSD";
#else
            s = "Linux";
#endif
#if SA_DIAG_POSIX
            utsname u{};
            if (uname(&u) == 0)
                s += fmt<2048>(" (%s %s, %s)", u.sysname, u.release, u.machine);
#endif
#if defined(__APPLE__)
            char cpu[128] = {};
            size_t cn = sizeof(cpu);
            if (sysctlbyname("machdep.cpu.brand_string", cpu, &cn, nullptr, 0) == 0)
                s += fmt<2048>(", CPU %s", cpu);
            uint64_t mem = 0;
            size_t mn = sizeof(mem);
            if (sysctlbyname("hw.memsize", &mem, &mn, nullptr, 0) == 0)
                s += fmt<2048>(", %.0f GB RAM", mem / 1073741824.0);
#elif defined(__FreeBSD__)
            char cpu[128] = {};
            size_t cn = sizeof(cpu);
            if (sysctlbyname("hw.model", cpu, &cn, nullptr, 0) == 0)
                s += fmt<2048>(", CPU %s", cpu);
            uint64_t mem = 0;
            size_t mn = sizeof(mem);
            if (sysctlbyname("hw.physmem", &mem, &mn, nullptr, 0) == 0)
                s += fmt<2048>(", %.0f GB RAM", mem / 1073741824.0);
#endif
            s += fmt<2048>(", %u threads", std::thread::hardware_concurrency());
            return s;
        }

        std::string envText()
        {
            std::vector<std::string> vars;
#if defined(_WIN32)
            char **env = _environ;
#else
            char **env = environ;
#endif
            for (char **e = env; e && *e; ++e)
                if (std::strncmp(*e, "SA_", 3) == 0 || std::strncmp(*e, "PS2X_", 5) == 0)
                    vars.push_back(sa_env::forReport(*e));
            std::sort(vars.begin(), vars.end());
            std::string s;
            for (const std::string &v : vars)
                s += "  " + v + "\n";
            return s.empty() ? "  (none)\n" : s;
        }

        std::string settingsText()
        {
            std::string s;
            for (const settings::Spec &spec : settings::all())
            {
                if (spec.type == settings::Type::Action)
                    continue;
                const int v = settings::value(spec.key);
                const bool env = settings::overridden(spec.key);
                if (v == spec.defaultValue && !env)
                    continue;
                s += fmt<2048>("  %s=%d (default %d)%s\n", spec.key.c_str(), v, spec.defaultValue, env ? (" [env " + spec.env + "]").c_str() : "");
            }
            return s.empty() ? "  (none)\n" : s;
        }

        std::string modsText()
        {
            const mods::ModDisc *m = mods::current();
            if (!m)
                return "  (no mods folder, or SA_MODS=0)\n";
            std::string s;
            int on = 0, off = 0;
            for (const auto &r : m->reports())
            {
                (r.enabled ? on : off)++;
                s += fmt<2048>("  [%s] %s%s%s, %zu files in use%s%s\n", r.enabled ? "on " : "off", r.name.c_str(),
                         r.version.empty() ? "" : (" " + r.version).c_str(), r.layout.empty() ? "" : (" (" + r.layout + ")").c_str(), r.files,
                         r.reason.empty() ? "" : ", off: ", r.reason.c_str());
            }
            return fmt<2048>("  %d on, %d off; folder %s\n", on, off, u8(m->root()).c_str()) + s;
        }

        // [sa] crash attribution (SA_DIAG_MODS=0: off): the enabled mods, newest first (the folder's last change = the install), so a
        // report after "it started crashing when I added a mod" names the likely suspects; plus the ones with files in use
        std::string modsSuspectText()
        {
            static const bool off = sa_env::off("SA_DIAG_MODS");
            const mods::ModDisc *m = off ? nullptr : mods::current();
            if (!m)
                return "";
            struct Row { fs::file_time_type t; std::string line; };
            std::vector<Row> rows;
            for (const auto &r : m->reports())
            {
                if (!r.enabled)
                    continue;
                std::error_code ec;
                const auto t = fs::last_write_time(r.dir, ec);
                rows.push_back({ec ? fs::file_time_type::min() : t,
                                fmt<2048>("  %s%s%s: %zu files in use, priority %d%s", r.name.c_str(), r.version.empty() ? "" : (" " + r.version).c_str(),
                                    r.id.empty() ? "" : (" [" + r.id + "]").c_str(), r.files, r.priority,
                                    r.missing.empty() ? "" : ", MISSING a mod it needs")});
            }
            if (rows.empty())
                return "";
            std::stable_sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) { return a.t > b.t; });
            std::string s = "\nmods in use, most recently installed or changed first (suspects when the crash began after adding one):\n";
            for (size_t i = 0; i < rows.size() && i < 12; ++i)
                s += rows[i].line + (i < 3 ? "   <- recent" : "") + "\n";
            return s;
        }

        void writeMarker(const std::string &text, bool append)
        {
            std::ofstream f(fs::u8path(g_markerC), append ? std::ios::app : std::ios::trunc);
            f << text;
        }

        void openLogFile()
        {
            if (g_headerDone.exchange(true))
                return;
#if defined(_WIN32)
            const int fd = fdOpen(g_logPathW, false);
#else
            const int fd = fdOpen(g_logPathC, false);
#endif
            if (fd < 0)
            {
                std::fprintf(stderr, "[diag] cannot write the run log %s\n", g_logPathC);
                return;
            }
            std::string h = g_headerTop;
            h += "gpu: " + (g_gpu.empty() ? std::string("(not known yet)") : g_gpu) + "\n";
            h += "\n" + sa_debug::device::text(); // [sa] the device report: phone, CPU, GPU / driver and its Vulkan table (docs/DEBUGGING.md)
            sa_debug::device::writeJson(u8(g_root / "logs" / "device.json"));
            h += "\nplugins (report page):\n" + health::table();
            h += "\nmods:\n" + modsText();
            h += "\n-- log (seconds since the start) ----------------------------------------------\n";
            writeAll(fd, h.data(), h.size());
            g_w.bytes = h.size();
            g_logFd.store(fd);
        }

        // ---- the log at a crash: the ring as it is, no lock (the crashing thread may hold it), no allocation -------------
        void ringTo(int fd, uint64_t from, uint64_t to)
        {
            while (from < to)
            {
                const size_t at = static_cast<size_t>(from % kRingBytes);
                const size_t k = static_cast<size_t>(std::min<uint64_t>(to - from, kRingBytes - at));
                writeAll(fd, g_ring + at, k);
                from += k;
            }
        }
        void crashLastLines(int fd) // the report's log.txt
        {
            const uint64_t head = g_head;
            const uint64_t lowest = head > kRingBytes ? head - kRingBytes : 0;
            uint64_t from = head;
            int lines = 0;
            while (from > lowest)
            {
                if (g_ring[(from - 1) % kRingBytes] == '\n' && from != head && ++lines >= kTailLinesCrash)
                    break;
                --from;
            }
            ringTo(fd, from, head);
        }
        void crashFinishLog() // what the writer had not written yet goes to the run log (at most 1 MB)
        {
            const uint64_t head = g_head;
            for (int i = 0; i < 30 && g_writerBusy.load(); ++i)
                napMs(10);
            int fd = g_logFd.load();
            if (fd < 0 && g_logPathC[0])
            {
#if defined(_WIN32)
                fd = fdOpen(g_logPathW, true);
#else
                fd = fdOpen(g_logPathC, true);
#endif
                g_logFd.store(fd);
            }
            if (fd < 0)
                return;
            fdToEnd(fd);
            uint64_t from = g_read;
            if (head - from > (1u << 20))
                from = head - (1u << 20);
            ringTo(fd, from, head);
        }

        // ---- health ------------------------------------------------------------------------------------------
        struct Row
        {
            char name[24] = {};
            char desc[96] = {};
            std::atomic<int> enabled{1};
            std::atomic<int> errors{0}, refusals{0}, notes{0};
            char last[200] = {};
            char lastKind = ' ';
            std::function<void()> off;
            std::atomic<int> autoOff{0}; // 1 pending (main thread), 2 done
        };
        constexpr int kMaxRows = 32;
        std::array<Row, kMaxRows> g_rows;
        std::atomic<int> g_rowCount{0};
        std::mutex g_rowMutex;
        std::atomic<int> g_errorLimit{25};

        Row *row(const char *name, bool create)
        {
            const int n = g_rowCount.load();
            for (int i = 0; i < n; ++i)
                if (std::strncmp(g_rows[static_cast<size_t>(i)].name, name, sizeof(Row::name) - 1) == 0)
                    return &g_rows[static_cast<size_t>(i)];
            if (!create || n >= kMaxRows)
                return nullptr;
            Row &r = g_rows[static_cast<size_t>(n)];
            std::snprintf(r.name, sizeof(r.name), "%s", name);
            g_rowCount.store(n + 1);
            return &r;
        }

        void count(const char *name, int kind, const std::string &message)
        {
            Row *r = nullptr;
            {
                std::lock_guard<std::mutex> lock(g_rowMutex);
                r = row(name, true);
                if (!r)
                    return;
                std::snprintf(r->last, sizeof(r->last), "%s", message.c_str());
                r->lastKind = kind == 0 ? 'E' : kind == 1 ? 'R' : 'N';
            }
            if (kind == 0)
            {
                const int e = r->errors.fetch_add(1) + 1;
                const int limit = g_errorLimit.load();
                if (limit > 0 && e >= limit && r->off && r->enabled.load())
                {
                    int expect = 0;
                    if (r->autoOff.compare_exchange_strong(expect, 1))
                        std::fprintf(stderr, "[diag] %s: %d errors (limit %d): switched off for this session\n", r->name, e, limit);
                }
            }
            else
                (kind == 1 ? r->refusals : r->notes).fetch_add(1);
        }

        // ---- bundles -------------------------------------------------------------------------------------------
        PS2Runtime *g_runtime = nullptr;
        std::mutex g_toastMutex;
        std::vector<std::string> g_toasts; // to the main thread
        std::atomic<int> g_bundles{0};
        std::atomic<int64_t> g_lastBundleMs{-100000};
        std::string g_lastBundleDir;
        std::mutex g_lastBundleMutex;

        void toast(const std::string &t)
        {
            std::lock_guard<std::mutex> lock(g_toastMutex);
            g_toasts.push_back(t);
        }

        int64_t nowMs() { return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - g_t0).count(); }

        std::string tailText(size_t n)
        {
            std::string s;
            for (const std::string &l : tailLines(n))
                (s += l) += '\n';
            return s;
        }

        // the EE threads (the scheduler's lock may be held by a stuck thread: asked on a thread of its own, 1 s at most)
        // [sa] FREEZE: addFreezeInfo's texts (registered at install, read by the report writers)
        std::mutex g_freezeInfoMu;
        std::vector<std::function<std::string()>> g_freezeInfo;
        std::string freezeInfoText()
        {
            std::lock_guard<std::mutex> lock(g_freezeInfoMu);
            std::string t;
            for (const auto &fn : g_freezeInfo)
                t += "  " + fn();
            return t.empty() ? t : "\nstate the plugins keep:\n" + t;
        }

        std::string threadsText()
        {
            if (!g_runtime)
                return "  (runtime not started)\n";
            auto result = std::make_shared<std::string>();
            auto done = std::make_shared<std::atomic<bool>>(false);
            PS2Runtime *rt = g_runtime;
            std::thread([rt, result, done] {
                static const char *const status[] = {"running", "ready", "waiting", "waiting-suspended", "suspended", "dormant"};
                const EeKernelSnapshot snap = rt->eeScheduler().snapshot();
                std::string s = fmt<2048>("  EE cycle %llu, running thread %d\n", static_cast<unsigned long long>(snap.eeCycle), snap.runningThreadId);
                for (const EeThreadSnapshot &t : snap.threads)
                {
                    const int st = static_cast<int>(t.status);
                    static const char *const reason[] = {"nothing", "sleep", "semaphore", "event flag", "vsync", "outside", "film"};
                    const size_t why = static_cast<size_t>(t.waitReason);
                    s += fmt<2048>("  thread %2d prio %3d %-17s wait %s/%d wakeups %u interrupts %u pc=0x%08x ra=0x%08x sp=0x%08x entry=0x%08x\n", t.id, t.currentPriority, st >= 0 && st < 6 ? status[st] : "?",
                                   why < std::size(reason) ? reason[why] : "?", t.waitId, t.wakeupCount, t.invocationDepth, t.pc, t.ra, t.sp, t.entry);
                }
                // [sa] FREEZE: the semaphores (a thread waiting on one whose count stays 0 names what it waits for) and, per thread, the
                // words on its guest stack that look like return addresses (code range, aligned): its callers, newest first
                // (tools/guestfn.py names the functions they lie in)
                s += "  semaphores (id count/max waiters):";
                for (const EeSemaphoreSnapshot &m : snap.semaphores)
                    s += fmt<64>(" %d:%d/%d%s", m.id, m.count, m.maxCount, m.waiters ? fmt<32>(" w%u", m.waiters).c_str() : "");
                s += fmt<160>("\n  held calls left by a wait %u, cut %u, longest %u ms\n", g_ps2DeferredLeaves.load(), g_ps2HoldsCut.load(), g_ps2LongestHoldMs.load());
                if (const uint8_t *ram = rt->memory().getRDRAM())
                    for (const EeThreadSnapshot &t : snap.threads)
                    {
                        const uint32_t sp = t.sp & 0x1FFFFFFFu;
                        if (sp < gtasa::addr::kGuestRamLow || !sa_guest::inSpan(sp, 4u))
                            continue;
                        const uint32_t end = sa_guest::inSpan(sp, 0x1000u) ? sp + 0x1000u : static_cast<uint32_t>(PS2_RAM_SIZE); // the main stack tops out at the RAM end
                        s += fmt<64>("  thread %2d stack callers:", t.id);
                        int n = 0;
                        for (uint32_t a = sp; a + 4u <= end && n < 48; a += 4u)
                        {
                            uint32_t w;
                            std::memcpy(&w, ram + a, 4);
                            if (w >= gtasa::addr::kGuestRamLow && w < gtasa::addr::kRaScanEndAll && !(w & 3u))
                                s += fmt<48>(" %x:%x", a, w), ++n;
                        }
                        s += "\n";
                    }
                *result = std::move(s);
                done->store(true);
            }).detach();
            for (int i = 0; i < 100 && !done->load(); ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            return done->load() ? *result : "  (the scheduler did not answer in 1 s: a thread holds it)\n";
        }

        // [sa] The newest crash or freeze of the last days, as a few lines of this run's log: a player who starts the game again before
        // making a report (RecompLauncher sends one session's output) still sends what happened. SA_LAST_CRASH=0: off.
        void printEarlierCrash()
        {
            if (sa_env::off("SA_LAST_CRASH"))
                return;
            std::error_code ec;
            fs::path newest;
            fs::file_time_type when{};
            for (const auto &e : fs::directory_iterator(g_root / "crashes", ec))
            {
                const fs::path file = e.path() / "crash.txt";
                std::error_code fileEc;
                const auto t = fs::last_write_time(file, fileEc);
                if (fileEc || (!newest.empty() && t <= when))
                    continue;
                std::ifstream in(file, std::ios::binary);
                std::string first;
                std::getline(in, first);
                if (first.find(" - report") == std::string::npos) // a report the player asked for is no crash
                    newest = file, when = t;
            }
            if (newest.empty() || fs::file_time_type::clock::now() - when > std::chrono::hours(24 * 3))
                return;
            std::fprintf(stderr, "[diag] earlier crash, not this run: %s\n", u8(newest.parent_path().filename()).c_str());
            static const char *const keep[] = {"GTA SA PS2 recompilation - ", "signal:", "exception:", "host pc:", "thread:", "time", "build:",
                                               "guest", "  #", "[crash]", "  game thread stopped", "  ["};
            std::ifstream in(newest, std::ios::binary);
            std::string l;
            for (int lines = 0; lines < 30 && std::getline(in, l);)
            {
                while (!l.empty() && (l.back() == '\r' || l.back() == ' '))
                    l.pop_back();
                if (std::none_of(std::begin(keep), std::end(keep), [&](const char *k) { return l.rfind(k, 0) == 0; }))
                    continue;
                if (l.rfind("[crash]", 0) == 0) // the launcher and the tools read that tag as a crash of this run
                    l.erase(0, 7);
                std::fprintf(stderr, "[diag] earlier: %.220s\n", l.c_str());
                ++lines;
            }
        }

        fs::path newCrashDir()
        {
            const fs::path base = g_root / "crashes";
            std::error_code ec;
            fs::create_directories(base, ec);
            fs::path dir = base / ("crash-" + sa_clock::localStamp("%Y%m%d-%H%M%S"));
            for (int n = 2; fs::exists(dir, ec); ++n)
                dir = base / ("crash-" + sa_clock::localStamp("%Y%m%d-%H%M%S") + "_" + std::to_string(n));
            fs::create_directories(dir, ec);
            return dir;
        }

        // state.txt (and the frames the bug capture's ring holds) from the main thread, else the state known here
        void stateInto(const fs::path &dir, const std::string &reason, bool frames, int waitMs)
        {
            bool written = false;
            if (frames)
            {
                auto done = std::make_shared<std::atomic<int>>(0);
                core::capture::captureInto(u8(dir), reason, [done](const std::string &a) { done->store(a.rfind("ok", 0) == 0 ? 1 : 2); });
                for (int i = 0; i < waitMs / 20 && !done->load(); ++i)
                    std::this_thread::sleep_for(std::chrono::milliseconds(20));
                written = done->load() == 1;
            }
            if (!written)
                std::ofstream(dir / "state.txt", std::ios::binary)
                    << bugshot::stateText(reason)
                    << (frames ? "\n(the window did not draw in time: no frames, no control-command answers)\n" : "");
        }

        std::string howToReport(const fs::path &dir)
        {
            return "\nTo report it: python3 tools/bugreport.py (zips this folder, the log and sa.ini with your home folder\n"
                   "replaced by ~; nothing is uploaded) and attach the zip. Start without mods and plugins: hold Shift while the\n"
                   "game starts, or SA_SAFE=1 (docs/REPORTING.md).\nfolder: " +
                   u8(dir) + "\n";
        }

        // a bundle written by a normal thread (watchdog, guest fault, report bundle)
        void writeBundle(const std::string &kind, const std::string &trigger, bool frames)
        {
            const fs::path dir = newCrashDir();
            std::string t = "GTA SA PS2 recompilation - " + kind + "\n";
            t += "time: " + sa_clock::localStamp("%Y-%m-%d %H:%M:%S") + fmt<2048>(" (%.1f s after the start)\n", secondsNow());
            t += fmt<2048>("build: version %s, commit %s, %s\n", *SA_BUILD_VERSION ? SA_BUILD_VERSION : "?", *SA_BUILD_COMMIT ? SA_BUILD_COMMIT : "unknown",
                     *SA_BUILD_TYPE ? SA_BUILD_TYPE : "-");
            t += "run log: " + (g_logName.empty() ? std::string("(off)") : u8(g_root / "logs" / g_logName)) + "\n";
            t += "safe mode: " + std::string(safeMode() ? "on" : "off") + "\n";
            if (!trigger.empty())
                t += "\nwhat happened:\n  " + trigger + "\n";
            if (g_runtime)
                t += fmt<2048>("\nguest: last dispatched pc=0x%08x ra=0x%08x\n", g_runtime->m_debugPc.load(), g_runtime->m_debugRa.load());
            t += "\nEE threads:\n" + threadsText();
            t += freezeInfoText();
            t += "\nplugins:\n" + health::table();
            t += modsSuspectText();
            t += howToReport(dir);
            std::ofstream(dir / "crash.txt", std::ios::binary) << t;
            std::ofstream(dir / "log.txt", std::ios::binary) << tailText(kTailLinesCrash);
            stateInto(dir, kind, frames, 6000);
            writeMarker("crash=" + u8(dir) + "\n", true);
            {
                std::lock_guard<std::mutex> lock(g_lastBundleMutex);
                g_lastBundleDir = u8(dir);
            }
            g_bundles.fetch_add(1);
            g_lastBundleMs.store(nowMs());
            std::fprintf(stderr, "[diag] %s report: %s\n", kind.c_str(), u8(dir).c_str());
            toast((kind == "freeze" ? "The game stopped: report saved to " : "Report saved to ") + u8(dir.filename()) +
                  " (" + reportWhere() + ")");
            pruneBundles(dir);
        }

        // ---- signal-time state -------------------------------------------------------------------------------
        char g_sigBuf[192 << 10];
        int g_helperPipe[2] = {-1, -1}, g_donePipe[2] = {-1, -1};
#if SA_DIAG_POSIX
        pthread_t g_mainThread;
#endif
        std::atomic<bool> g_bundleReady{false};

        // civil date from a day count (Howard Hinnant's days_from_civil inverse): signal-safe local time
        void civil(int64_t z, int &y, unsigned &m, unsigned &d)
        {
            z += 719468;
            const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
            const unsigned doe = static_cast<unsigned>(z - era * 146097);
            const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
            y = static_cast<int>(yoe) + static_cast<int>(era) * 400;
            const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
            const unsigned mp = (5 * doy + 2) / 153;
            d = doy - (153 * mp + 2) / 5 + 1;
            m = mp < 10 ? mp + 3 : mp - 9;
            y += m <= 2;
        }

        void helperLoop()
        {
#if SA_DIAG_POSIX
            for (;;)
            {
                char c = 0;
                if (::read(g_helperPipe[0], &c, 1) != 1)
                    return;
                const fs::path dir = fs::u8path(g_sigDir);
                stateInto(dir, "crash", c == 1, 3500);
                const char d = 1;
                if (::write(g_donePipe[1], &d, 1) != 1)
                    return;
            }
#endif
        }

        // ---- safe mode, toasts, page -------------------------------------------------------------------------
        bool g_safe = false;
        std::string g_safeWhy;
        bool g_pageOpen = false;
        bool g_startToastShown = false;
        std::atomic<int> g_freezeS{8};
        std::atomic<int> g_freezeReq{0}, g_crashReq{0};
        std::atomic<uint32_t> g_gameTicks{0};
        std::atomic<bool> g_watchStop{false};
        std::atomic<bool> g_unrecovered{false}; // a freeze or guest fault this run the game did not come back from
        std::atomic<bool> g_faultFatal{false};

        // [sa] The game thread's own progress: CTimer::m_FrameCounter (0x66BA38) in guest RAM. The presenter repeats the last
        // picture when no new game frame comes (frame pacing), so shown frames keep counting while the game thread is stuck
        // in a guest loop: before, they counted as progress and a hung game thread never got a freeze report.
        // SA_FREEZE_PRESENTED=1: shown frames count as progress again (old behaviour).
        constexpr uint32_t kGuestFrameCounter = gtasa::addr::kFrameCounter; // sa_addr.h
        std::atomic<bool> g_stalled{false};   // the game thread stopped (watchdog); the banner in frame() shows it
        std::string g_stallDir;               // the freeze report of that stop (g_lastBundleMutex)
        uint32_t guestFrameCounter()
        {
            if (!g_runtime)
                return 0;
            const uint8_t *ram = g_runtime->memory().getRDRAM();
            uint32_t v = 0;
            if (ram)
                std::memcpy(&v, ram + kGuestFrameCounter, 4);
            return v;
        }

        void watchdogLoop()
        {
            static const bool presentedCounts = sa_env::is1("SA_FREEZE_PRESENTED");
            uint32_t lastTicks = g_gameTicks.load(), lastGuest = guestFrameCounter();
            unsigned long long lastFrames = core::capture::presentedFrames();
            Clock::time_point lastProgress = Clock::now();
            bool fired = false;
            int faultBundles = 0, freezeBundles = 0;
            Clock::time_point lastLook = Clock::now();
            while (!g_watchStop.load())
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                if (g_faultPending.load() == 1 && !g_crashing.load())
                {
                    while (g_faultLock.exchange(1))
                        std::this_thread::yield();
                    const std::string line = g_faultLine;
                    g_faultPending.store(2); // one bundle for the first; later ones only in the log
                    g_faultLock.store(0);
                    g_unrecovered = true; // the game's main thread is gone: the run did not end well, whatever comes
                    g_faultFatal = true;
                    if (faultBundles++ < 2)
                        writeBundle("guest fault", line, true);
                }
                const uint32_t ticks = g_gameTicks.load(), guest = guestFrameCounter();
                const unsigned long long frames = core::capture::presentedFrames();
                const bool loading = loading::screenUp() || unfocused::holding() || // paused behind another window: no frames either
                                     sa_debug::crashfolder::awayFromScreen();       // a phone's app in the background, a minimised window
                const Clock::time_point look = Clock::now();
                if (look - lastLook > std::chrono::seconds(3) && !fired) // this thread slept too (the computer, a phone's app): left out
                    lastProgress += look - lastLook;
                lastLook = look;
                const bool gameMoved = ticks != lastTicks || guest != lastGuest;
                if (gameMoved || (presentedCounts && frames != lastFrames) || loading || ticks == 0)
                {
                    if (gameMoved && fired) // the game goes on after a freeze report
                    {
                        fired = false;
                        g_stalled = false;
                        if (g_unrecovered.exchange(false))
                            std::fprintf(stderr, "[diag] game frames again after %.1f s\n",
                                         std::chrono::duration<double>(Clock::now() - lastProgress).count());
                    }
                    lastTicks = ticks;
                    lastGuest = guest;
                    lastFrames = frames;
                    lastProgress = Clock::now();
                    continue;
                }
                const int limit = g_freezeS.load();
                if (limit <= 0 || fired || g_crashing.load())
                    continue;
                const double idle = std::chrono::duration<double>(Clock::now() - lastProgress).count();
                if (idle < limit)
                    continue;
                fired = true;
                g_unrecovered = true;
                // [sa] a clear line in the run log, whatever comes next (the guest pc says where the game thread is stuck)
                std::fprintf(stderr,
                             "[diag] game thread stopped: no game frame for %.0f s outside a loading screen (game frame %u, frame "
                             "counter %u; the window still shows %llu frames, repeated); guest pc=0x%08x ra=0x%08x\n",
                             idle, ticks, guest, frames, g_runtime ? g_runtime->m_debugPc.load() : 0u,
                             g_runtime ? g_runtime->m_debugRa.load() : 0u);
                // the banner at once (the report takes a few seconds: frames, state)
                {
                    std::lock_guard<std::mutex> lock(g_lastBundleMutex);
                    g_stallDir.clear();
                }
                g_stalled = true;
                // a guest fault just reported the same stop
                if (nowMs() - g_lastBundleMs.load() < 30000)
                {
                    std::fprintf(stderr, "[diag] no game frame for %.0f s (after the report above)\n", idle);
                    std::lock_guard<std::mutex> lock(g_lastBundleMutex);
                    g_stallDir = g_lastBundleDir;
                    continue;
                }
                if (freezeBundles++ >= 3)
                {
                    std::lock_guard<std::mutex> lock(g_lastBundleMutex);
                    g_stallDir = g_lastBundleDir;
                    continue;
                }
                writeBundle("freeze", fmt<2048>("game thread stopped: no game frame for %.0f s outside a loading screen (game frames %u, "
                                          "frame counter %u, shown frames %llu: the window repeats the last picture)",
                                          idle, ticks, guest, frames),
                            true);
                {
                    std::lock_guard<std::mutex> lock(g_lastBundleMutex);
                    g_stallDir = g_lastBundleDir;
                }
            }
        }

        bool shiftHeld()
        {
            if (ps2control::hiddenMode())
                return false;
#if defined(__APPLE__)
            // CoreGraphics is in the process already (SDL): looked up, not linked
            using FlagsFn = uint64_t (*)(int);
            static const auto fn = reinterpret_cast<FlagsFn>(dlsym(RTLD_DEFAULT, "CGEventSourceFlagsState"));
            return fn && (fn(1 /* kCGEventSourceStateHIDSystemState */) & 0x00020000u /* kCGEventFlagMaskShift */) != 0;
#elif defined(_WIN32)
            return (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
#else
            return false;
#endif
        }

        std::string reportText()
        {
            std::string s = health::table();
            s += fmt<2048>("safe mode: %s%s; switch off after %d errors%s\n", g_safe ? "on" : "off", g_safe ? (" (" + g_safeWhy + ")").c_str() : "",
                     g_errorLimit.load(), g_errorLimit.load() <= 0 ? " (never)" : "");
            s += "run log: " + (g_logName.empty() ? std::string("(none)") : u8(g_root / "logs" / g_logName)) + "\n";
            s += "last run: " + (g_lastRun.empty() ? std::string("ended normally") : "ended abnormally: " + g_lastRun) + "\n";
            {
                std::lock_guard<std::mutex> lock(g_lastBundleMutex);
                if (!g_lastBundleDir.empty())
                    s += "report this run: " + g_lastBundleDir + "\n";
            }
            return s;
        }

        std::string oneLine(std::string s)
        {
            while (!s.empty() && s.back() == '\n')
                s.pop_back();
            for (size_t p = 0; (p = s.find('\n', p)) != std::string::npos;)
                s.replace(p, 1, " ;; ");
            return s;
        }

        fs::path safeNextFile() { return g_root / "logs" / "safe-next"; }

        // [sa] Report a problem (docs/REPORTING.md): one flow in four steps on top of the plugin health table below it. The
        // quick capture (the bug capture key, Capture now) is step 1 and stays a direct action; step 3 makes the zip (src/debug/bundle.h
        // through game/sa_debugcap.h) from that capture when it is under 5 minutes old, else from a new one.
        // a note beside the buttons, on its own line where there is no room for it (a phone held upright)
        void beside()
        {
            ImGui::SameLine();
            if (ImGui::GetContentRegionAvail().x < ImGui::GetFontSize() * 12.0f)
                ImGui::NewLine();
        }
        void drawReportSteps(float s)
        {
            int errors = 0, refused = 0;
            const int n = g_rowCount.load();
            for (int i = 0; i < n; ++i)
            {
                errors += g_rows[static_cast<size_t>(i)].errors.load();
                refused += g_rows[static_cast<size_t>(i)].refusals.load();
            }
            if (errors || refused)
                ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.35f, 1.0f), "Plugins: %d errors, %d refused (the table below has the details)", errors, refused);
            else
                ImGui::TextDisabled("Plugins: no errors");
            const bool touchy = ui::touchmenu::touchMode();
            const ImVec2 btn(0.0f, touchy ? ui::touchmenu::targetSize() : 0.0f);
            const bool busy = debugcap::workInProgress();
            ImGui::Text("1  Capture");
            ImGui::SameLine();
            ImGui::BeginDisabled(busy);
            if (ImGui::Button("Capture now", btn))
                debugcap::captureOnly();
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::PushTextWrapPos(0.0f); // a long hint wraps at the window's edge instead of running out of the panel
            ImGui::TextDisabled("%s", debugcap::captureStatus().c_str());
            ImGui::PopTextWrapPos();
            ImGui::Text("2  What happened?");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(220.0f * s);
            if (ImGui::BeginCombo("##category", debugcap::reportCategoryName(debugcap::category())))
            {
                for (int c = 0; c < debugcap::kCategories; ++c)
                    if (ImGui::Selectable(debugcap::reportCategoryName(c), c == debugcap::category()))
                        debugcap::setCategory(c);
                ImGui::EndCombo();
            }
            static char note[400] = "";
            if (ui::padtype::padActive()) // [sa] a pad has no keyboard: the letter picker (ui/pad_typer.h) through the text form
            {
                if (ImGui::Button(note[0] ? "Edit the note" : "Write a note (optional)", btn))
                {
                    ui::textform::Form f;
                    f.title = "NOTE FOR THE REPORT";
                    f.note = "One line about what happened. It goes into the report; nothing is uploaded.";
                    f.fields.push_back({"Note", note, 300, false});
                    f.onSave = [](const std::vector<std::string> &v) {
                        std::snprintf(note, sizeof note, "%s", v.empty() ? "" : v[0].c_str());
                        debugcap::setNote(note);
                    };
                    ui::textform::openForm(std::move(f));
                }
                if (note[0])
                {
                    ImGui::SameLine();
                    ImGui::PushTextWrapPos(0.0f);
                    ImGui::TextDisabled("%s", note);
                    ImGui::PopTextWrapPos();
                }
            }
            else
            {
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::InputTextWithHint("##note", "A line about it (optional)", note, sizeof note))
                    debugcap::setNote(note);
            }
            ImGui::Text("3  Make the report");
            ImGui::SameLine();
            ImGui::BeginDisabled(busy);
            if (ImGui::Button("Make the report", btn))
                debugcap::makeReport();
            ImGui::EndDisabled();
            beside();
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextDisabled("One zip. Nothing is uploaded.");
            ImGui::PopTextWrapPos();
            const std::string zip = debugcap::lastBundle();
            ImGui::Text("4  Send it");
            ImGui::SameLine();
            ImGui::BeginDisabled(zip.empty());
            if (ImGui::Button(platform::shareIsSheet() ? "Share" : "Show in folder", btn))
                debugcap::shareLast();
            ImGui::SameLine();
            if (ImGui::Button("Copy summary", btn))
                ImGui::SetClipboardText(debugcap::summaryText().c_str());
            ImGui::EndDisabled();
            beside();
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextDisabled("%s", zip.empty() ? "no report made yet" : u8(fs::path(zip).filename()).c_str());
            ImGui::PopTextWrapPos();
        }

        void drawPage()
        {
            if (core::toolkeys::pressed(core::toolkeys::Tool::Report) && !ui::settingsMenuOpen()) // [sa] the tool-key dispatcher (mode, chord)
                g_pageOpen = !g_pageOpen;
            static bool declared = false;
            if (!declared) // [exit] listed for the overlay audit (ui/overlay_exit.h)
            {
                declared = true;
                ui::overlay::declare({"report", [] { return g_pageOpen; }, [] { g_pageOpen = true; }, [] { g_pageOpen = false; }, nullptr});
            }
            static bool wasOpen = false, wasOpenForNav = false;
            if (g_pageOpen && !wasOpen)
                ui::overlay::swallow(); // the press that opened it is not its close
            wasOpen = g_pageOpen;
            if (!g_pageOpen || ui::pagesCovered())
            {
                if (wasOpenForNav)
                    ui::padnav::feedImGuiOff();
                wasOpenForNav = false;
                return;
            }
            wasOpenForNav = true;
            if (!ui::textform::formOpen())
                ui::padnav::feedImGui(); // [sa] the pad moves and enters the page's rows (the shared pad map, ui/pad_nav.h)
            // [exit] Esc, B / Circle and Start close it (the header's X does too, below): a phone has no F10, a pad no Esc
            if (ui::overlay::keys().any() && !ui::textform::formOpen()) // the note's text form takes Circle / Start itself
            {
                g_pageOpen = wasOpen = false;
                ui::overlay::closed();
                ui::padnav::feedImGuiOff();
                wasOpenForNav = false;
                return;
            }
            // [uipolish] the shared look and text size (ui/theme.h), in the safe area
            const ui::theme::Metrics &tm = ui::theme::metrics();
            const float s = ui::theme::bodySize(0.92f) / 13.0f; // Dear ImGui's sizes are for 13 px text
            ImGui::SetNextWindowPos(ImVec2(tm.x0 + 24.0f * s, tm.y0 + 24.0f * s), ImGuiCond_Always);
            ImGui::SetNextWindowSizeConstraints(ImVec2(std::min(560.0f * s, tm.x1 - tm.x0 - 48.0f * s), 0.0f),
                                                ImVec2(tm.x1 - tm.x0 - 48.0f * s, tm.y1 - tm.y0 - 48.0f * s));
            auto v4 = [](ImU32 c) { return ImGui::ColorConvertU32ToFloat4(c); };
            const ui::theme::Palette &P = ui::theme::palette();
            ImGui::PushStyleColor(ImGuiCol_WindowBg, v4(ui::theme::withAlpha(P.panel, 0.95f)));
            ImGui::PushStyleColor(ImGuiCol_Border, v4(P.controlLine));
            ImGui::PushStyleColor(ImGuiCol_Text, v4(P.text));
            ImGui::PushStyleColor(ImGuiCol_FrameBg, v4(P.control));
            ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, v4(P.controlLine));
            ImGui::PushStyleColor(ImGuiCol_CheckMark, v4(P.accent));
            ImGui::PushStyleColor(ImGuiCol_Button, v4(ui::theme::withAlpha(P.accent, 0.25f)));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, v4(ui::theme::withAlpha(P.accent, 0.45f)));
            ImGui::PushStyleColor(ImGuiCol_TableHeaderBg, v4(P.header));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f * s);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f * s);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f * s, 10.0f * s));
            ImGui::PushFont(nullptr, ui::theme::bodySize(0.92f));
            if (ImGui::Begin("##report", nullptr,
                             ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize |
                                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove))
            {
                // [exit] a header with the close button (touch-sized, at the right like every overlay's), the title on its left
                namespace tm = ui::touchmenu;
                const float headH = std::max(ImGui::GetTextLineHeightWithSpacing() * 1.6f, tm::touchMode() ? tm::targetSize() + 6.0f : 0.0f);
                const ImVec2 wp = ImGui::GetWindowPos();
                const float ww = ImGui::GetWindowWidth() - (ImGui::GetScrollMaxY() > 0.0f ? ImGui::GetStyle().ScrollbarSize : 0.0f);
                ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (headH - ImGui::GetTextLineHeight()) * 0.5f);
                ImGui::TextColored(v4(P.accent), "REPORT A PROBLEM");
                ImGui::SameLine();
                { // [sa] the button prompts of the device in use (ui/prompts.h): Start / Circle badges, F10 / Esc caps, none on touch (the X is there)
                    const std::vector<ui::prompts::Item> its = ui::prompts::items(ui::prompts::reportHeader(core::toolkeys::toolKeyLabel(core::toolkeys::Tool::Report)));
                    const float sz = ImGui::GetFontSize();
                    float need = 0.0f;
                    for (const ui::prompts::Item &it : its)
                        need += ui::prompts::itemWidth(it, sz) + sz * 1.1f;
                    if (!its.empty())
                    {
                        const ImVec2 cp = ImGui::GetCursorScreenPos();
                        ui::prompts::draw(ImGui::GetWindowDrawList(), cp.x, cp.y + ImGui::GetTextLineHeight() * 0.5f, cp.x + need + sz, sz, its,
                                          ImGui::GetColorU32(ImGuiCol_TextDisabled), 1);
                        ImGui::Dummy(ImVec2(need, ImGui::GetTextLineHeight()));
                    }
                }
                ImGui::SetCursorPosY(headH + 10.0f * s);
                {
                    static tm::Gesture gesture;
                    tm::Rect backR, closeR;
                    tm::headerButtons(wp.x, wp.y + 10.0f * s, wp.x + ww, headH, false, P.accent, backR, closeR);
                    tm::feed(gesture, tm::pointer());
                    if (gesture.tapped() && closeR.contains(gesture.downX(), gesture.downY()))
                    {
                        g_pageOpen = wasOpen = false;
                        ui::overlay::closed();
                    }
                }
                ImGui::Separator();
                drawReportSteps(s); // [sa] Report a problem: capture, what happened, make the report, show / copy
                ImGui::Separator();
                ImGui::Text("Safe mode: %s", g_safe ? ("on (" + g_safeWhy + ")").c_str() : "off");
                ImGui::Text("Last run: %s", g_lastRun.empty() ? "ended normally" : ("ended abnormally - " + g_lastRun).c_str());
                ImGui::TextDisabled("Run log: %s", g_logName.empty() ? "(none)" : ("logs/" + g_logName).c_str());
                const bool touchy = ui::touchmenu::touchMode(); // [exit] finger-sized controls
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                                    ImVec2(8.0f * s, touchy ? std::max(3.0f, (ui::touchmenu::targetSize() - ImGui::GetTextLineHeight()) * 0.5f) : 3.0f * s));
                std::error_code ec;
                bool next = fs::exists(safeNextFile(), ec);
                if (ImGui::Checkbox("Next start in safe mode (no mods)", &next))
                {
                    if (next)
                        std::ofstream(safeNextFile()) << "safe mode for one start (report page)\n";
                    else
                        fs::remove(safeNextFile(), ec);
                }
                if (ImGui::Button("Save a report now", ImVec2(0.0f, ui::touchmenu::touchMode() ? ui::touchmenu::targetSize() : 0.0f)))
                    std::thread([] { writeBundle("report", "saved from the report page", true); }).detach();
                ImGui::PopStyleVar();
                ImGui::Separator();
                if (ImGui::BeginTable("health", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingFixedFit))
                {
                    ImGui::TableSetupColumn("plugin");
                    ImGui::TableSetupColumn("state");
                    ImGui::TableSetupColumn("errors");
                    ImGui::TableSetupColumn("refused");
                    ImGui::TableSetupColumn("notes");
                    ImGui::TableSetupColumn("last message", ImGuiTableColumnFlags_WidthStretch);
                    ImGui::TableHeadersRow();
                    const int n = g_rowCount.load();
                    for (int i = 0; i < n; ++i)
                    {
                        Row &r = g_rows[static_cast<size_t>(i)];
                        char last[200];
                        {
                            std::lock_guard<std::mutex> lock(g_rowMutex);
                            std::memcpy(last, r.last, sizeof(last));
                        }
                        const bool on = r.enabled.load() != 0;
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        // [sa] a focusable row (keys, pad): Up / Down reach every plugin and scroll the page to it; the whole row is the target
                        ImGui::PushID(i);
                        ImGui::Selectable(r.name, false, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap);
                        ImGui::PopID();
                        if ((ImGui::IsItemHovered() || ImGui::IsItemFocused()) && r.desc[0])
                            {
                            const std::string d = r.desc; // the switch name in brackets is for the log, not this page
                            ImGui::SetTooltip("%s", d.substr(0, d.find(" (SA_")).c_str());
                        }
                        ImGui::TableNextColumn();
                        if (r.autoOff.load() == 2)
                            ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.35f, 1.0f), "auto-off");
                        else if (on)
                            ImGui::TextColored(ImVec4(0.55f, 0.85f, 0.55f, 1.0f), "on");
                        else
                            ImGui::TextDisabled("off");
                        ImGui::TableNextColumn();
                        if (r.errors.load())
                            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.40f, 1.0f), "%d", r.errors.load());
                        else
                            ImGui::TextDisabled("0");
                        ImGui::TableNextColumn();
                        ImGui::Text("%d", r.refusals.load());
                        ImGui::TableNextColumn();
                        ImGui::Text("%d", r.notes.load());
                        ImGui::TableNextColumn();
                        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 520.0f * s);
                        ImGui::TextUnformatted(last[0] ? last : "-");
                        ImGui::PopTextWrapPos();
                    }
                    ImGui::EndTable();
                }
            }
            ImGui::End();
            ImGui::PopFont();
            ImGui::PopStyleVar(4);
            ImGui::PopStyleColor(9);
        }
    } // namespace

#if SA_DIAG_SINK
    namespace
    {
        int g_origFd[2] = {-1, -1}; // stdout, stderr as they were

        long long sinkWrite(int stream, const char *data, size_t n)
        {
#if !defined(_WIN32)
            writeAll(g_origFd[stream], data, n);
#endif
            if (g_crashing.load(std::memory_order_relaxed))
            {
                // the crash handler's own lines: straight into the run log
                const int fd = g_logFd.load(std::memory_order_relaxed);
                if (fd >= 0)
                    writeAll(fd, data, n);
            }
            else
                ingest(stream, data, n);
#if defined(_WIN32)
            writeAll(g_origFd[stream], data, n); // last: a console with text selected in it stands still, the log does not
#endif
            return static_cast<long long>(n);
        }
#if defined(_WIN32)
        struct OutPipe
        {
            HANDLE read = nullptr, event = nullptr;
            std::atomic<bool> busy{false}; // the thread has something it has not passed on yet
            char buf[16384];
        };
        OutPipe g_pipe[2];
        std::atomic<bool> g_pipesOn{false};

        FILE *streamOf(int stream) { return stream ? stderr : stdout; }
        DWORD stdHandleOf(int stream) { return stream ? STD_ERROR_HANDLE : STD_OUTPUT_HANDLE; }

        void pumpPipe(int stream)
        {
            OutPipe &p = g_pipe[stream];
            for (;;)
            {
                OVERLAPPED ov{};
                ov.hEvent = p.event;
                DWORD n = 0;
                p.busy = false;
                if (!ReadFile(p.read, p.buf, sizeof(p.buf), nullptr, &ov) && GetLastError() != ERROR_IO_PENDING)
                    return;
                if (!GetOverlappedResult(p.read, &ov, &n, TRUE))
                    return;
                p.busy = true;
                sinkWrite(stream, p.buf, n);
            }
        }

        // until both threads have passed on everything that was printed, at most `ms`. No C library lock is taken: also
        // called while a crash is handled.
        void drainPipes(int ms)
        {
            if (!g_pipesOn.load())
                return;
            int idle = 0; // three looks in a row: a thread may be just back from its read
            for (int t = 0; t < ms && idle < 3; t += 5)
            {
                bool rest = false;
                for (OutPipe &p : g_pipe)
                {
                    DWORD waiting = 0;
                    rest = rest || p.busy.load() || (PeekNamedPipe(p.read, nullptr, 0, nullptr, &waiting, nullptr) && waiting);
                }
                idle = rest ? 0 : idle + 1;
                napMs(5);
            }
        }

        // the end of the run: stdout and stderr are the original ones again, so what is printed from here on is not lost in
        // a pipe when the process ends
        void closePipes()
        {
            if (!g_pipesOn.load())
                return;
            std::fflush(stdout);
            std::fflush(stderr);
            drainPipes(2000);
            for (int i = 0; i < 2; ++i)
                if (g_origFd[i] >= 0)
                    _dup2(g_origFd[i], _fileno(streamOf(i)));
            drainPipes(500);
            g_pipesOn = false;
        }

        bool openPipe(int stream, int &writeEnd)
        {
            OutPipe &p = g_pipe[stream];
            // a named pipe: an anonymous one cannot be asked what is left in it while a thread waits to read it
            wchar_t name[96];
            std::swprintf(name, std::size(name), L"\\\\.\\pipe\\gtasa-log-%lu-%d", GetCurrentProcessId(), stream);
            p.event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            p.read = CreateNamedPipeW(name, PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                      PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 0, 1u << 18, 0, nullptr);
            if (!p.event || p.read == INVALID_HANDLE_VALUE)
                return false;
            const HANDLE w = CreateFileW(name, GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            if (w == INVALID_HANDLE_VALUE)
                return false;
            writeEnd = _open_osfhandle(reinterpret_cast<intptr_t>(w), _O_BINARY);
            if (writeEnd < 0)
                CloseHandle(w);
            return writeEnd >= 0;
        }

        bool openPipes()
        {
            int writeEnd[2] = {-1, -1};
            if (!openPipe(0, writeEnd[0]) || !openPipe(1, writeEnd[1]))
            {
                for (const int fd : writeEnd)
                    if (fd >= 0)
                        fdClose(fd);
                return false;
            }
            std::fflush(stdout); // what was printed before goes where it always went
            std::fflush(stderr);
            for (int i = 0; i < 2; ++i)
            {
                FILE *f = streamOf(i);
                FILE *ignored = nullptr;
                if (_fileno(f) < 0) // no console and no file: the C library throws the stream away unless it has a descriptor
                    (void)freopen_s(&ignored, "NUL", "w", f);
                else
                    g_origFd[i] = _dup(_fileno(f)); // keeps its text mode: \n is written as \r\n, as before
            }
            for (int i = 0; i < 2; ++i)
            {
                const HANDLE before = GetStdHandle(stdHandleOf(i));
                if (const int fd = _fileno(streamOf(i)); fd >= 0)
                    _dup2(writeEnd[i], fd);
                fdClose(writeEnd[i]);
                // a program the game starts, and libraries that ask Windows, get the original output and not the pipe
                SetStdHandle(stdHandleOf(i), g_origFd[i] >= 0 ? reinterpret_cast<HANDLE>(_get_osfhandle(g_origFd[i])) : before);
            }
            g_pipesOn = true;
            std::thread(pumpPipe, 0).detach();
            std::thread(pumpPipe, 1).detach();
            // into a pipe the C library holds stdout back until 4 KB are together; in a console each print showed at once
            std::thread([] {
                while (g_pipesOn.load())
                {
                    napMs(50);
                    std::fflush(stdout);
                    std::fflush(stderr);
                }
            }).detach();
            return true;
        }
#elif defined(__APPLE__) || defined(__FreeBSD__)
        int cookieWrite(void *c, const char *d, int n)
        {
            return static_cast<int>(sinkWrite(static_cast<int>(reinterpret_cast<intptr_t>(c)), d, static_cast<size_t>(n)));
        }
#else
        ssize_t cookieWrite(void *c, const char *d, size_t n)
        {
            return static_cast<ssize_t>(sinkWrite(static_cast<int>(reinterpret_cast<intptr_t>(c)), d, n));
        }
#endif

#if !defined(_WIN32)
        FILE *sinkFile(int stream)
        {
            void *cookie = reinterpret_cast<void *>(static_cast<intptr_t>(stream));
#if defined(__APPLE__) || defined(__FreeBSD__)
            return funopen(cookie, nullptr, cookieWrite, nullptr, nullptr);
#else
            cookie_io_functions_t io{};
            io.write = cookieWrite;
            return fopencookie(cookie, "w", io);
#endif
        }
#endif

        // std::cout / std::cerr: the same path, through a small buffer emptied at each flush and newline
        class SinkBuf : public std::streambuf
        {
        public:
            explicit SinkBuf(int stream) : m_stream(stream) { setp(m_buf, m_buf + sizeof(m_buf)); }

        protected:
            int_type overflow(int_type c) override
            {
                sync();
                if (c != traits_type::eof())
                {
                    *pptr() = static_cast<char>(c);
                    pbump(1);
                    if (c == '\n')
                        sync();
                }
                return traits_type::not_eof(c);
            }
            int sync() override
            {
                if (pptr() > pbase())
                    sinkWrite(m_stream, pbase(), static_cast<size_t>(pptr() - pbase()));
                setp(m_buf, m_buf + sizeof(m_buf));
                return 0;
            }

        private:
            int m_stream;
            char m_buf[1024];
        };
    }
#endif

    void installSink()
    {
#if SA_DIAG_POSIX
        g_mainThread = pthread_self();
#endif
#if SA_DIAG_SINK
        if (sa_env::off("SA_RUNLOG"))
            return;
#if defined(_WIN32)
        if (!openPipes())
            return;
        platform::setExitHook([] { drainPipes(1000); }); // exitNow: the process ends without closing anything
        std::atexit(closePipes);
#else
        g_origFd[0] = dup(1);
        g_origFd[1] = dup(2);
        if (g_origFd[0] < 0 || g_origFd[1] < 0)
            return;
        FILE *out = sinkFile(0), *err = sinkFile(1);
        if (!out || !err)
            return;
        std::fflush(stdout);
        std::fflush(stderr);
        // line-buffered: one write per line. (An unbuffered stream made this way gets one write per piece of each
        // printf - its descriptor is not a real one, so the C library does not gather them: 5x the cost a line.)
        setvbuf(out, nullptr, _IOLBF, 4096);
        setvbuf(err, nullptr, _IOLBF, 4096);
        stdout = out;
        stderr = err;
#endif
        static SinkBuf outBuf(0), errBuf(1);
        std::cout.flush();
        std::cerr.flush();
        std::cout.rdbuf(&outBuf);
        std::cerr.rdbuf(&errBuf);
        std::clog.rdbuf(&errBuf);
        g_sinkOn = true;
#endif
    }

    bool sinkActive() { return g_sinkOn.load(); }
    // [sa] Android: no sink (stdio goes through android_log's pipe), so its pump passes each line here and a guest fault the
    // runtime logs (a branch to no code, the main thread ending) gets its "guest fault" bundle instead of the later freeze
    // report. SA_FAULT_LINES=0: off (the freeze report as before).
    void noteLogLine(const char *line, size_t n)
    {
        if (!line || n <= 12 || line[0] != '[' || g_sinkOn.load(std::memory_order_relaxed) || g_crashing.load(std::memory_order_relaxed))
            return;
        // the switch is read at the (rare) matching line, not cached at the first line: env.txt is applied after the pump starts
        if (((n > 29 && std::memcmp(line, "[guest-branch:missing-target]", 29) == 0) || std::memcmp(line, "[ee] thread ", 12) == 0) &&
            sa_env::defaultOn("SA_FAULT_LINES"))
            noteGuestFault(line, n);
    }
    bool safeMode() { return g_safe; }
    std::string reportsRoot() { return u8(g_root); }

    std::vector<std::string> tailLines(size_t n)
    {
        std::vector<std::string> out;
        if (!g_sinkOn.load())
            return out;
        std::string text;
        {
            std::lock_guard<std::mutex> lock(g_ringMutex);
            uint64_t from = g_head;
            size_t lines = 0;
            const uint64_t lowest = g_head > kRingBytes ? g_head - kRingBytes : 0;
            while (from > lowest)
            {
                if (g_ring[(from - 1) % kRingBytes] == '\n' && from != g_head && ++lines >= n)
                    break;
                --from;
            }
            text.resize(static_cast<size_t>(g_head - from));
            for (uint64_t i = from; i < g_head; ++i)
                text[static_cast<size_t>(i - from)] = g_ring[i % kRingBytes];
        }
        // repeats collapsed as in the file
        std::string lastKey;
        int rep = 0;
        auto closeRep = [&] {
            if (rep > 0)
                out.push_back(fmt<2048>("           (the line above came %d more times)", rep));
            rep = 0;
        };
        for (size_t s = 0, e; s < text.size(); s = e + 1)
        {
            e = text.find('\n', s);
            if (e == std::string::npos)
                e = text.size();
            std::string l = text.substr(s, e - s);
            size_t b = l.find_first_not_of(' ');
            b = b == std::string::npos ? 0 : l.find(' ', b);
            std::string key = normalized(b == std::string::npos ? l : l.substr(b + 1));
            if (key == lastKey && !out.empty())
            {
                ++rep;
                continue;
            }
            closeRep();
            lastKey = std::move(key);
            out.push_back(std::move(l));
        }
        closeRep();
        return out;
    }

    void applySafeMode()
    {
        std::error_code ec;
        if (sa_env::off("SA_SAFE"))
            return;
        if (sa_env::is1("SA_SAFE"))
            g_safeWhy = "SA_SAFE=1";
        else if (!g_root.empty() && fs::exists(safeNextFile(), ec))
        {
            g_safeWhy = "asked for at the last run (report page)";
            fs::remove(safeNextFile(), ec);
        }
        else if (shiftHeld())
            g_safeWhy = "Shift held at the start";
        else
            return;
        g_safe = true;
        // each plugin's own switch: nothing else needs to know
        for (const char *name : {"SA_MODS", "SA_CLEO", "SA_LUA", "SA_SFXMOD", "SA_TEXMOD", "SA_MODDRAW", "SA_NEWIDS", "SA_LODLIGHTS",
                                 "SA_POPULATION", "SA_VEHFEAT"})
        {
#if defined(_WIN32)
            _putenv_s(name, "0");
#else
            setenv(name, "0", 1);
#endif
        }
        std::fprintf(stderr, "[diag] SAFE MODE (%s): mods, CLEO, Lua, sound / texture mods, the PC model drawer, new ids, distant "
                             "lights, population changes and vehicle features are off for this run\n",
                     g_safeWhy.c_str());
    }

    // [sa] macOS quit: Cmd+Q / the quit guard / a terminate signal left logs/.running behind, so the next start said "ended
    // abnormally". The marker is removed by an unlink (async-signal-safe) when the end was asked for, not a fault.
    void markCleanExit()
    {
        if (g_markerC[0] && !g_unrecovered.load() && !g_faultFatal.load())
            ::unlink(g_markerC);
    }

#if SA_DIAG_POSIX
    void termSignal(int sig)
    {
        markCleanExit();
        ::signal(sig, SIG_DFL);
        ::raise(sig);
    }
#endif

    void installTermSignals()
    {
#if SA_DIAG_POSIX
        if (sa_env::off("SA_QUIT_MARKER"))
            return;
        for (const int sig : {SIGTERM, SIGINT, SIGHUP})
        {
            struct sigaction old{};
            if (::sigaction(sig, nullptr, &old) == 0 && old.sa_handler == SIG_DFL) // never over a handler someone else set
            {
                struct sigaction sa{};
                sa.sa_handler = termSignal;
                sigemptyset(&sa.sa_mask);
                ::sigaction(sig, &sa, nullptr);
            }
        }
        platform::setQuitHook(&markCleanExit);
#endif
    }

    void startRunLog()
    {
        if (const char *e = sa_env::nonEmpty("SA_REPORTS_DIR"))
            g_root = fs::u8path(e);
        else
        {
#if defined(__ANDROID__)
            const char *app = sa_env::nonEmpty("SA_APP_DIR"); // [android] the app's files folder (src/android/android_log.cpp)
            g_root = app ? fs::u8path(app) : fs::current_path();
#else
            const fs::path ini = settings::iniPath();
            g_root = ini.empty() ? fs::current_path() : ini.parent_path();
#endif
        }
        std::error_code ec;
        fs::create_directories(g_root / "logs", ec);
        fs::create_directories(g_root / "crashes", ec);
        if (const auto r = sa_env::optInt("SA_RUNLOG_RATE"))
        {
            g_tagPerSecond = *r;
            g_rateLimit = g_tagPerSecond > 0;
        }
        {
            const std::time_t t = std::time(nullptr);
            std::tm local{};
#if defined(_WIN32)
            localtime_s(&local, &t);
            g_tzOffset = 0;
#else
            localtime_r(&t, &local);
            g_tzOffset = local.tm_gmtoff;
#endif
        }
        std::snprintf(g_crashesC, sizeof(g_crashesC), "%s", u8(g_root / "crashes").c_str());
        std::snprintf(g_markerC, sizeof(g_markerC), "%s", u8(g_root / "logs" / ".running").c_str());
        // the last run: its marker is still there when it did not end normally
        if (fs::exists(fs::u8path(g_markerC), ec))
        {
            std::ifstream in(fs::u8path(g_markerC));
            std::string l, log, crash;
            while (std::getline(in, l))
            {
                if (l.rfind("log=", 0) == 0)
                    log = l.substr(4);
                else if (l.rfind("crash=", 0) == 0)
                    crash = l.substr(6);
            }
            g_lastRun = !crash.empty() ? crash : "no report was written (killed, power cut or a hang); its log: " + (log.empty() ? "?" : log);
            std::fprintf(stderr, "[diag] the last run ended abnormally: %s\n", g_lastRun.c_str());
        }
#if defined(_WIN32)
        std::swprintf(g_crashesW, std::size(g_crashesW), L"%ls", (g_root / "crashes").wstring().c_str());
        std::swprintf(g_markerW, std::size(g_markerW), L"%ls", (g_root / "logs" / ".running").wstring().c_str());
#endif
        printEarlierCrash();
        pruneLogs();
        pruneBundles();
        g_logName = "game-" + sa_clock::localStamp("%Y%m%d-%H%M%S") + ".log";
        for (int n = 2; fs::exists(g_root / "logs" / g_logName, ec); ++n)
            g_logName = "game-" + sa_clock::localStamp("%Y%m%d-%H%M%S") + "_" + std::to_string(n) + ".log";
        std::snprintf(g_logPathC, sizeof(g_logPathC), "%s", u8(g_root / "logs" / g_logName).c_str());
#if defined(_WIN32)
        std::swprintf(g_logPathW, std::size(g_logPathW), L"%ls", (g_root / "logs" / g_logName).wstring().c_str());
#endif
        writeMarker("log=" + u8(g_root / "logs" / g_logName) + "\n", false);
        installTermSignals(); // [sa] SA_QUIT_MARKER=0: off. SIGTERM / SIGINT / SIGHUP and the quit guard end the run "normally"
        // the header's first part (the rest comes at ready())
        std::string h = "GTA SA PS2 recompilation - run log\n";
        h += "started: " + sa_clock::localStamp("%Y-%m-%d %H:%M:%S %z");
#if SA_DIAG_POSIX
        h += fmt<2048>(" (pid %d)", static_cast<int>(getpid()));
#elif defined(_WIN32)
        h += fmt<2048>(" (pid %lu)", GetCurrentProcessId());
#endif
        h += fmt<2048>("\nbuild: version %s, commit %s (at configure), %s, compiled %s %s\n", *SA_BUILD_VERSION ? SA_BUILD_VERSION : "?",
                 *SA_BUILD_COMMIT ? SA_BUILD_COMMIT : "unknown", *SA_BUILD_TYPE ? SA_BUILD_TYPE : "-", __DATE__, __TIME__);
        h += "platform: " + platformText() + "\n";
        h += "sa.ini: " + u8(settings::iniPath()) + (ps2control::hiddenMode() ? " (hidden test run)" : "") + "\n";
        h += "last run: " + (g_lastRun.empty() ? std::string("ended normally") : "ended abnormally: " + g_lastRun) + "\n";
        g_headerTop = h;
        if (!g_sinkOn.load())
        {
            g_logName.clear();
            g_logPathC[0] = 0;
            writeMarker("log=(run log off)\n", false);
            std::fprintf(stderr, "[diag] run log off (%s)\n",
#if SA_DIAG_SINK
                         sa_env::off("SA_RUNLOG") ? "SA_RUNLOG=0" : "the output could not be copied"
#else
                         "not on this platform yet"
#endif
            );
            g_bundleReady = true;
            return;
        }
        g_writerStart = Clock::now();
        g_writer = std::thread(writerLoop);
        std::atexit([] { shutdown(); }); // a return from main (no disc ...): the writer joined, not left running
        g_bundleReady = true;
        std::fprintf(stderr, "[diag] run log %s (5 kept, 8 MB each, 64 MB in all); reports in %s\n", g_logPathC, g_crashesC);
    }

    void ready(PS2Runtime &runtime)
    {
        sa_debug::device::captureDisplay();
        g_runtime = &runtime;
        // the GPU from the renderer's own line
        for (const std::string &l : tailLines(4000))
            if (const size_t p = l.find("[present] "); p != std::string::npos && l.find(" on ", p) != std::string::npos)
                g_gpu = l.substr(p + 10);
        g_headerTop += "safe mode: " + (g_safe ? "on (" + g_safeWhy + ")" : std::string("off")) + "\n";
        g_headerTop += "\nsettings not at their default:\n" + settingsText();
        g_headerTop += "\nenvironment (SA_ / PS2X_):\n" + envText();
        if (g_sinkOn.load())
        {
            openLogFile();
            g_writerWake.notify_one();
        }
#if SA_DIAG_POSIX
        if (::pipe(g_helperPipe) == 0 && ::pipe(g_donePipe) == 0)
            std::thread(helperLoop).detach();
#endif
        trainer::addFrameCallback([] {
            g_gameTicks.fetch_add(1, std::memory_order_relaxed);
            if (const int s = g_freezeReq.exchange(0))
            {
                std::fprintf(stderr, "[diag] freezetest: the game thread sleeps %d s\n", s);
                std::this_thread::sleep_for(std::chrono::seconds(s));
                std::fprintf(stderr, "[diag] freezetest: the game thread goes on\n");
            }
            if (g_crashReq.exchange(0))
            {
                std::fprintf(stderr, "[diag] crashtest: SIGSEGV on the game thread\n");
                volatile int *p = nullptr;
                *p = 1;
            }
        });
        std::thread(watchdogLoop).detach();

        // [sa] hooks that go on after a game function (core/guest/whole_call.h): calls, cut short, left by a wait
        ps2control::addCommand("hookcalls", [](const std::string &, ps2control::Reply reply) { reply(core::hook::wholeCallReport()); });

        // report [log N | safenext 0|1 | page 0|1 | bundle | error NAME MSG | limit N] -> the health table and run state
        ps2control::addCommand("report", [](const std::string &args, ps2control::Reply reply) {
            std::string verb, rest;
            sa_util::splitVerb(args, verb, rest);
            if (verb.empty())
                return reply("ok " + oneLine(reportText()));
            if (verb == "log")
                return reply("ok " + oneLine(tailText(static_cast<size_t>(std::max(1, std::atoi(rest.c_str()))))));
            if (verb == "page")
            {
                g_pageOpen = rest != "0";
                return reply(g_pageOpen ? "ok open" : "ok closed");
            }
            if (verb == "safenext")
            {
                std::error_code ec;
                if (rest == "0")
                    fs::remove(safeNextFile(), ec);
                else
                    std::ofstream(safeNextFile()) << "safe mode for one start (report safenext)\n";
                return reply(fmt<2048>("ok safenext=%d", fs::exists(safeNextFile(), ec) ? 1 : 0));
            }
            if (verb == "limit")
            {
                g_errorLimit.store(std::atoi(rest.c_str()));
                return reply(fmt<2048>("ok limit=%d", g_errorLimit.load()));
            }
            if (verb == "error" || verb == "refusal" || verb == "note") // a counter by hand (tests of the auto-off)
            {
                const size_t sp = rest.find(' ');
                const std::string name = rest.substr(0, sp), msg = sp == std::string::npos ? "(by command)" : rest.substr(sp + 1);
                if (verb == "error")
                    health::error(name.c_str(), msg);
                else if (verb == "refusal")
                    health::refusal(name.c_str(), msg);
                else
                    health::note(name.c_str(), msg);
                return reply("ok");
            }
            if (verb == "bundle")
            {
                std::thread([reply] {
                    writeBundle("report", "asked for by the report command", true);
                    std::lock_guard<std::mutex> lock(g_lastBundleMutex);
                    reply("ok " + g_lastBundleDir);
                }).detach();
                return;
            }
            reply("error usage: report [log N|page 0|1|safenext 0|1|limit N|bundle|error|refusal|note NAME MSG]");
        });
        // crashtest [game|main|abort|guestline]: a real crash for the crash report (game: SIGSEGV on the game thread at its next frame)
        ps2control::addCommand("crashtest", [](const std::string &args, ps2control::Reply reply) {
            reply("ok crashing (" + (args.empty() ? std::string("game") : args) + ")");
            if (args == "main")
            {
                std::fprintf(stderr, "[diag] crashtest: SIGSEGV on the main thread\n");
                volatile int *p = nullptr;
                *p = 1;
            }
            else if (args == "abort")
                std::abort();
            else if (args == "guestend" && g_runtime) // the EE scheduler stops with no stop request: the unexpected-exit report, exit code 1
            {
                std::fprintf(stderr, "[diag] crashtest: the EE scheduler stops by itself\n");
                g_runtime->eeScheduler().requestStop();
            }
            else if (args == "guestline") // the runtime's guest-fault line, as the watchdog reads it (marked as a test)
                std::fprintf(stderr, "[guest-branch:missing-target] kind=test op=crashtest source=0x0 target=0x0 pc=0x0 ra=0x0 "
                                     "(a line written by `crashtest guestline`, not a real fault)\n");
            else if (trainer::guestAvailable())
                g_crashReq = 1;
            else
                raise(SIGSEGV);
        });
        // appaway on|off: as if the app went to the background and came back (tests of the watchdog)
        ps2control::addCommand("appaway", [](const std::string &args, ps2control::Reply reply) {
            platform::injectAway(args == "on");
            reply(std::string("ok away=") + (platform::windowAway() ? "1" : "0"));
        });
        // freezetest [seconds=12]: the game thread sleeps at its next frame (the freeze watchdog's test)
        ps2control::addCommand("freezetest", [](const std::string &args, ps2control::Reply reply) {
            const int s = std::clamp(args.empty() ? 12 : std::atoi(args.c_str()), 1, 120);
            g_freezeReq = s;
            reply(fmt<2048>("ok the game thread sleeps %d s at its next frame (watchdog after %d s)", s, g_freezeS.load()));
        });
        // runlog [bench N | fill MB]: the run log's state; bench: N lines through stderr, ns per line; fill: MB of
        // distinct lines from another thread (the cap and the drop path)
        ps2control::addCommand("runlog", [](const std::string &args, ps2control::Reply reply) {
            if (args.rfind("bench", 0) == 0)
            {
                const int n = std::clamp(args.size() > 6 ? std::atoi(args.c_str() + 6) : 10000, 1, 1000000);
                const auto t0 = Clock::now();
                for (int i = 0; i < n; ++i)
                    std::fprintf(stderr, "[bench] line %d of %d: the same text with a number\n", i, n);
                const double full = std::chrono::duration<double, std::nano>(Clock::now() - t0).count() / n;
                const auto t1 = Clock::now();
                char line[96];
                for (int i = 0; i < n; ++i)
                {
                    const int k = std::snprintf(line, sizeof(line), "[bench] ring only %d of %d", i, n);
                    commitLine(line, static_cast<size_t>(k));
                }
                const double ring = std::chrono::duration<double, std::nano>(Clock::now() - t1).count() / n;
                return reply(fmt<2048>("ok lines=%d fprintf_ns=%.0f (terminal or file write included) ring_ns=%.0f", n, full, ring));
            }
            if (args.rfind("fill", 0) == 0)
            {
                const int mb = std::clamp(args.size() > 5 ? std::atoi(args.c_str() + 5) : 12, 1, 200);
                std::thread([mb] {
                    // words, not numbers: none of them is a repeat
                    const uint64_t lines = static_cast<uint64_t>(mb) * 1048576 / 100;
                    for (uint64_t i = 0; i < lines; ++i)
                    {
                        char w[16];
                        uint64_t v = i;
                        int k = 0;
                        do
                        {
                            w[k++] = static_cast<char>('a' + v % 26);
                            v /= 26;
                        } while (v && k < 15);
                        w[k] = 0;
                        char line[160];
                        const int n = std::snprintf(line, sizeof(line), "[fill-%c] filler line %s for the size cap of the run log, words only",
                                                    'a' + static_cast<int>(i % 20), w);
                        commitLine(line, static_cast<size_t>(n));
                        if ((i & 4095) == 4095)
                            std::this_thread::sleep_for(std::chrono::milliseconds(2));
                    }
                    std::fprintf(stderr, "[diag] runlog fill: %llu lines done\n", static_cast<unsigned long long>(lines));
                }).detach();
                return reply(fmt<2048>("ok filling %d MB", mb));
            }
            uint64_t lines, dropped, droppedBytes, head, read;
            {
                std::lock_guard<std::mutex> lock(g_ringMutex);
                lines = g_lines, dropped = g_droppedLines, droppedBytes = g_droppedBytes, head = g_head, read = g_read;
            }
            const uint64_t samples = g_costSamples.load();
            reply(fmt<2048>("ok file=%s bytes=%llu lines=%llu written=%llu collapsed=%llu suppressed=%llu dropped=%llu dropped_mb=%.1f "
                      "pending=%llu tail=%d tail_skipped=%llu line_ns=%.0f line_ns_max=%llu samples=%llu",
                      g_logName.empty() ? "-" : g_logPathC, static_cast<unsigned long long>(g_fileBytes.load()),
                      static_cast<unsigned long long>(lines), static_cast<unsigned long long>(g_written.load()),
                      static_cast<unsigned long long>(g_collapsed.load()), static_cast<unsigned long long>(g_suppressed.load()),
                      static_cast<unsigned long long>(dropped), droppedBytes / 1048576.0, static_cast<unsigned long long>(head - read),
                      g_tailMode.load() ? 1 : 0, static_cast<unsigned long long>(g_tailSkipped.load()),
                      samples ? static_cast<double>(g_costNs.load()) / samples : 0.0, static_cast<unsigned long long>(g_costMaxNs.load()),
                      static_cast<unsigned long long>(samples)));
        });
        std::fprintf(stderr, "[diag] ready: %d plugins registered, safe mode %s, freeze watchdog %d s, auto-off after %d errors\n",
                     g_rowCount.load(), g_safe ? "on" : "off", g_freezeS.load(), g_errorLimit.load());
    }

    void reportUnexpectedExit(const char *why)
    {
        g_unrecovered = true;
        g_faultFatal = true; // the next start says how this run ended
        writeBundle("crash (unexpected exit)", why ? why : "the game thread ended", false);
    }

    void shutdown()
    {
        static std::atomic<bool> once{false};
        if (once.exchange(true))
            return;
        g_watchStop = true;
        std::fflush(stdout);
        std::fflush(stderr);
        std::cout.flush();
        std::cerr.flush();
#if defined(_WIN32)
        closePipes();
#endif
        if (g_writer.joinable())
        {
            g_stopWriter = true;
            g_writerWake.notify_one();
            g_writer.join();
        }
        std::error_code ec;
        if (g_markerC[0] && !g_unrecovered.load() && !g_faultFatal.load()) // else the next start says how this one ended
            fs::remove(fs::u8path(g_markerC), ec);
        if (const int fd = g_logFd.exchange(-1); fd >= 0)
            fdClose(fd);
    }

    void frame()
    {
        std::vector<std::string> toasts;
        {
            std::lock_guard<std::mutex> lock(g_toastMutex);
            toasts.swap(g_toasts);
        }
        for (const std::string &t : toasts)
            trainer::showToast(t);
        // the start toasts once the game shows something
        if (!g_startToastShown && g_gameTicks.load() > 60)
        {
            g_startToastShown = true;
            if (g_safe)
                trainer::showToast("Safe mode: mods and optional plugins are off for this run (" + g_safeWhy + ")");
            if (!g_lastRun.empty())
                trainer::showToast("The last run ended abnormally: " + g_lastRun.substr(g_lastRun.find_last_of("/\\") + 1) +
                                   ". Report page: " + reportWhere() + ", safe mode for the next start");
        }
        // auto-off switches (main thread)
        const int n = g_rowCount.load();
        for (int i = 0; i < n; ++i)
        {
            Row &r = g_rows[static_cast<size_t>(i)];
            int expect = 1;
            if (r.autoOff.compare_exchange_strong(expect, 2))
            {
                if (r.off)
                    r.off();
                r.enabled = 0;
                trainer::showToast(std::string(r.name) + fmt<2048>(" switched off for this session after %d errors", r.errors.load()) + " (report: " + reportWhere() + ")");
            }
        }
        // [sa] the game thread stopped (watchdog): a banner that stays while it does, so a still picture is not mistaken for a game
        if (g_stalled.load())
        {
            std::string dir;
            {
                std::lock_guard<std::mutex> lock(g_lastBundleMutex);
                dir = g_stallDir;
            }
            const std::string line1 = "The game stopped";
            const std::string line2 = dir.empty() ? std::string("saving a report...")
                                                  : "report saved to " + u8(fs::u8path(dir).filename()) + "  -  open the report page (" + reportWhere() + "), then quit";
            const ImGuiIO &io = ImGui::GetIO();
            const float s = std::max(1.0f, io.DisplaySize.y / 900.0f);
            ImDrawList *dl = ImGui::GetForegroundDrawList();
            ImFont *font = ImGui::GetFont();
            float size = ImGui::GetFontSize() * 1.25f * s;
            ImVec2 t2 = font->CalcTextSizeA(size, 1e9f, 0.0f, line2.c_str());
            const float room = io.DisplaySize.x - 64.0f * s;
            if (t2.x > room && t2.x > 0.0f) // fit the window
            {
                size *= room / t2.x;
                t2 = font->CalcTextSizeA(size, 1e9f, 0.0f, line2.c_str());
            }
            const float big = size * 1.4f;
            const ImVec2 t1 = font->CalcTextSizeA(big, 1e9f, 0.0f, line1.c_str());
            const float w = std::max(t1.x, t2.x), h = t1.y + 6.0f * s + t2.y;
            const ImVec2 p0((io.DisplaySize.x - w) * 0.5f - 16.0f * s, io.DisplaySize.y * 0.40f - 10.0f * s);
            const ImVec2 p1((io.DisplaySize.x + w) * 0.5f + 16.0f * s, io.DisplaySize.y * 0.40f + h + 10.0f * s);
            dl->AddRectFilled(p0, p1, IM_COL32(20, 8, 8, 235));
            dl->AddRect(p0, p1, IM_COL32(230, 90, 70, 255));
            dl->AddText(font, big, ImVec2((io.DisplaySize.x - t1.x) * 0.5f, io.DisplaySize.y * 0.40f), IM_COL32(255, 140, 120, 255), line1.c_str());
            dl->AddText(font, size, ImVec2((io.DisplaySize.x - t2.x) * 0.5f, io.DisplaySize.y * 0.40f + t1.y + 6.0f * s),
                        IM_COL32(255, 225, 215, 255), line2.c_str());
        }
        platform::second::Scope there(gtasa::screen2::menusThere()); // [sa] the page on the second screen, when there is one
        drawPage();
    }

    bool pageOpen() { return g_pageOpen; }
    std::string reportPageName() { return reportWhere(); }
    void openPage(bool open) { g_pageOpen = open; }
    bool gameStalled() { return g_stalled.load(); }
    void addFreezeInfo(std::function<std::string()> fn)
    {
        std::lock_guard<std::mutex> lock(g_freezeInfoMu);
        g_freezeInfo.push_back(std::move(fn));
    }

    void registerSettings()
    {
        // [sa] Tool keys (core/input/tool_keys.h): a new install has no key for the report page (F5 > Tools, or bind one here); an sa.ini
        // from before defaults.version 5 keeps F10
        {
            settings::Spec rk = settings::Rows{"Keyboard & mouse", "Menus"}.spec(
                "controls.report_key", "Report a problem page",
                "Opens the report page. Without a key it is on the trainer menu's Tools tab (when that menu is on).",
                settings::Type::Key, 0);
            rk.group = "keys";
            rk.optional = true;
            rk.legacyDefault = platform::KEY_F10;
            rk.changedIn = 5;
            settings::add(rk);
        }

        const settings::Rows rows{"Expert", "Reports"};
        rows.choice("diag.error_limit", "Switch a plugin off after",
                    "Turn off a failing feature for this session instead of crashing.",
                    {{"Never", 0}, {"10 errors", 10}, {"25 errors", 25}, {"100 errors", 100}}, 25, "SA_HEALTH_LIMIT",
                    [](int v) { g_errorLimit.store(std::max(0, v)); });
        rows.choice("diag.freeze_s", "Freeze report after",
                    "Save a report if the game stops showing frames for this long.",
                    {{"Off", 0}, {"8 s", 8}, {"15 s", 15}, {"30 s", 30}}, 8, "SA_FREEZE_S",
                    [](int v) { g_freezeS.store(std::max(0, v)); });
    }

    // ---- the fatal signal (async-signal-safe) ----------------------------------------------------------------
    void onFatalSignal(int sig, const void *hostPc, const void *faultAddress)
    {
#if SA_DIAG_POSIX
        static volatile sig_atomic_t entered = 0;
        if (entered || !g_bundleReady.load())
            return;
        entered = 1;
        g_crashing = true;
        // the folder: crash-<local time>
        timespec ts{};
        clock_gettime(CLOCK_REALTIME, &ts);
        const int64_t local = static_cast<int64_t>(ts.tv_sec) + g_tzOffset;
        int64_t days = local / 86400, rem = local % 86400;
        if (rem < 0)
            rem += 86400, --days;
        int y = 0;
        unsigned mo = 0, d = 0;
        civil(days, y, mo, d);
        {
            SBuf p{g_sigDir, sizeof(g_sigDir) - 1};
            p.put(g_crashesC);
            p.put("/crash-");
            p.u(static_cast<uint64_t>(y), 4, '0');
            p.u(mo, 2, '0');
            p.u(d, 2, '0');
            p.ch('-');
            p.u(static_cast<uint64_t>(rem / 3600), 2, '0');
            p.u(static_cast<uint64_t>(rem / 60 % 60), 2, '0');
            p.u(static_cast<uint64_t>(rem % 60), 2, '0');
            p.put("_signal");
            g_sigDir[p.n] = 0;
        }
        ::mkdir(g_crashesC, 0755);
        ::mkdir(g_sigDir, 0755);
        char path[1200];
        auto fileIn = [&](const char *name) {
            SBuf p{path, sizeof(path) - 1};
            p.put(g_sigDir);
            p.ch('/');
            p.put(name);
            path[p.n] = 0;
            return ::open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        };
        const char *name = sig == SIGSEGV ? "SIGSEGV" : sig == SIGBUS ? "SIGBUS" : sig == SIGILL ? "SIGILL" : sig == SIGFPE ? "SIGFPE"
                         : sig == SIGABRT ? "SIGABRT (abort)" : sig == 0 ? "std::terminate" : "signal";
        SBuf b{g_sigBuf, sizeof(g_sigBuf)};
        b.put("GTA SA PS2 recompilation - crash\nsignal: ");
        b.put(name);
        b.put(" (");
        b.u(static_cast<uint64_t>(sig));
        b.put(")\nhost pc: ");
        b.hex(reinterpret_cast<uintptr_t>(hostPc), 16);
        b.put(", address: ");
        b.hex(reinterpret_cast<uintptr_t>(faultAddress), 16);
        b.put("\nthread: ");
        b.put(pthread_equal(pthread_self(), g_mainThread) ? "main (window) thread" : "another thread (game, renderer, audio or a worker)");
        b.put("\ntime since the start: ");
        b.u(static_cast<uint64_t>(nowMs() / 1000));
        b.put(" s\nrun log: ");
        b.put(g_logPathC);
        b.ch('\n');
        b.put(g_headerTop.c_str()); // built at start, never changed after ready()
        if (g_runtime)
        {
            b.put("\nguest (the EE's last dispatch): pc=");
            b.hex(g_runtime->m_debugPc.load(std::memory_order_relaxed));
            b.put(" ra=");
            b.hex(g_runtime->m_debugRa.load(std::memory_order_relaxed));
            b.ch('\n');
        }
        if (g_lastFaultLine[0])
        {
            b.put("last guest fault the runtime reported (registers, call chain):\n  ");
            b.put(g_lastFaultLine);
            b.ch('\n');
        }
        b.put("\nhost stack (atos / llvm-symbolizer: see the log's [crash] lines):\n");
        void *frames[48];
        const int nf = backtrace(frames, 48);
        for (int i = 0; i < nf; ++i)
        {
            Dl_info info{};
            b.put("  #");
            b.u(static_cast<uint64_t>(i), 2, '0');
            b.ch(' ');
            b.hex(reinterpret_cast<uintptr_t>(frames[i]), 16);
            if (dladdr(frames[i], &info) && info.dli_fname)
            {
                const char *base = info.dli_fname;
                for (const char *q = info.dli_fname; *q; ++q)
                    if (*q == '/')
                        base = q + 1;
                b.ch(' ');
                b.put(base);
                b.put("+");
                b.hex(reinterpret_cast<uintptr_t>(frames[i]) - reinterpret_cast<uintptr_t>(info.dli_fbase), 8);
                if (info.dli_sname)
                {
                    b.put(" (");
                    b.put(info.dli_sname);
                    b.ch(')');
                }
            }
            b.ch('\n');
        }
        b.put("\nplugins (errors / refusals / notes, last message):\n");
        for (int i = 0; i < g_rowCount.load(); ++i)
        {
            const Row &r = g_rows[static_cast<size_t>(i)];
            b.put("  ");
            b.put(r.name);
            b.put(r.enabled.load() ? " on  " : " off ");
            b.u(static_cast<uint64_t>(r.errors.load()));
            b.put(" / ");
            b.u(static_cast<uint64_t>(r.refusals.load()));
            b.put(" / ");
            b.u(static_cast<uint64_t>(r.notes.load()));
            b.put("  ");
            b.put(r.last);
            b.ch('\n');
        }
        b.put("\nTo report it: python3 tools/bugreport.py (zips this folder, the log and sa.ini, home folder replaced by ~;\n"
              "nothing is uploaded). Start without mods and plugins: hold Shift at the start or SA_SAFE=1 (docs/REPORTING.md).\n");
        int fd = fileIn("crash.txt");
        writeAll(fd, b.p, b.n);
        if (fd >= 0)
            ::close(fd);
        fd = fileIn("log.txt");
        crashLastLines(fd);
        if (fd >= 0)
            ::close(fd);
        crashFinishLog();
        // the marker names the folder for the next start
        if (g_markerC[0])
        {
            fd = ::open(g_markerC, O_WRONLY | O_CREAT | O_APPEND, 0644);
            SBuf m{path, sizeof(path)};
            m.put("crash=");
            m.put(g_sigDir);
            m.ch('\n');
            writeAll(fd, m.p, m.n);
            if (fd >= 0)
                ::close(fd);
        }
        // state.txt (and frames when the window still draws) on the helper thread, a few seconds at most
        if (g_helperPipe[1] >= 0 && !sa_env::off("SA_CRASH_STATE"))
        {
            const char c = pthread_equal(pthread_self(), g_mainThread) ? 2 : 1;
            if (::write(g_helperPipe[1], &c, 1) == 1)
            {
                pollfd p{g_donePipe[0], POLLIN, 0};
                ::poll(&p, 1, 5000);
            }
        }
        SBuf m{path, sizeof(path)};
        m.put("[crash] report: ");
        m.put(g_sigDir);
        m.ch('\n');
#if SA_DIAG_SINK
        writeAll(g_sinkOn.load() ? g_origFd[1] : 2, m.p, m.n);
#else
        writeAll(2, m.p, m.n);
#endif
        if (g_logFd.load() >= 0)
            writeAll(g_logFd.load(), m.p, m.n);
#else
        (void)sig;
        (void)hostPc;
        (void)faultAddress;
#endif
    }

    void crashLine(const char *line)
    {
#if defined(_WIN32)
        DWORD written = 0;
        if (g_crashFile != INVALID_HANDLE_VALUE)
            WriteFile(g_crashFile, line, static_cast<DWORD>(std::strlen(line)), &written, nullptr);
#else
        (void)line;
#endif
    }

    void finishCrashOutput()
    {
#if defined(_WIN32)
        drainPipes(1000);
#endif
    }

    void onFatalException(const char *what, unsigned long code, const void *hostPc, const void *faultAddress)
    {
#if defined(_WIN32)
        static volatile LONG entered = 0;
        if (!g_bundleReady.load() || InterlockedExchange(&entered, 1))
            return;
        SYSTEMTIME t{};
        GetLocalTime(&t);
        // static: a stack overflow leaves little stack
        static wchar_t dir[1100], path[1200];
        static char text[2048], dirU8[2200];
        std::swprintf(dir, std::size(dir), L"%ls\\crash-%04u%02u%02u-%02u%02u%02u_exception", g_crashesW, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
        CreateDirectoryW(g_crashesW, nullptr);
        CreateDirectoryW(dir, nullptr);
        std::swprintf(path, std::size(path), L"%ls\\crash.txt", dir);
        g_crashFile = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (g_crashFile == INVALID_HANDLE_VALUE)
            return;
        std::snprintf(text, sizeof(text),
                      "GTA SA PS2 recompilation - crash\nexception: %s 0x%08lx\nhost pc: %p, address: %p\nthread: %lu\n"
                      "time: %04u-%02u-%02u %02u:%02u:%02u (%lld s after the start)\n",
                      what, code, hostPc, faultAddress, GetCurrentThreadId(), t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond,
                      static_cast<long long>(nowMs() / 1000));
        crashLine(text);
        crashLine("run log: ");
        crashLine(g_logPathC[0] ? g_logPathC : "(off)");
        crashLine("\n");
        if (g_runtime)
        {
            std::snprintf(text, sizeof(text), "guest (the EE's last dispatch): pc=0x%08x ra=0x%08x\n", g_runtime->m_debugPc.load(), g_runtime->m_debugRa.load());
            crashLine(text);
        }
        if (g_lastFaultLine[0])
        {
            crashLine("last guest fault the runtime reported (registers, call chain):\n  ");
            crashLine(g_lastFaultLine);
            crashLine("\n");
        }
        // the marker names the folder for the next start
        WideCharToMultiByte(CP_UTF8, 0, dir, -1, dirU8, sizeof(dirU8), nullptr, nullptr);
        const HANDLE marker = CreateFileW(g_markerW, FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (marker != INVALID_HANDLE_VALUE)
        {
            DWORD written = 0;
            std::snprintf(text, sizeof(text), "crash=%s\n", dirU8);
            WriteFile(marker, text, static_cast<DWORD>(std::strlen(text)), &written, nullptr);
            CloseHandle(marker);
        }
        // the log: what is still in the pipes first, then as after a signal elsewhere
        drainPipes(500);
        g_crashing = true; // from here on every line goes straight into the run log (sinkWrite)
        if (g_sinkOn.load())
        {
            std::swprintf(path, std::size(path), L"%ls\\log.txt", dir);
            const int fd = fdOpen(path, false);
            crashLastLines(fd);
            if (fd >= 0)
                fdClose(fd);
            crashFinishLog();
        }
        crashLine("\n");
        crashLine(g_headerTop.c_str()); // built at start, never changed after ready()
        crashLine("\nhost stack:\n"); // crash.cpp adds it
#else
        (void)what;
        (void)code;
        (void)hostPc;
        (void)faultAddress;
#endif
    }

    namespace health
    {
        void add(const char *name, const char *description, bool enabled, std::function<void()> off)
        {
            std::lock_guard<std::mutex> lock(g_rowMutex);
            Row *r = row(name, true);
            if (!r)
                return;
            std::snprintf(r->desc, sizeof(r->desc), "%s", description ? description : "");
            r->enabled = enabled ? 1 : 0;
            if (off)
                r->off = std::move(off);
        }
        void setEnabled(const char *name, bool enabled)
        {
            std::lock_guard<std::mutex> lock(g_rowMutex);
            if (Row *r = row(name, true))
                r->enabled = enabled ? 1 : 0;
        }
        void error(const char *name, const std::string &message) { count(name, 0, message); }
        void refusal(const char *name, const std::string &message) { count(name, 1, message); }
        void note(const char *name, const std::string &message) { count(name, 2, message); }

        std::string table()
        {
            std::string s = fmt<2048>("  %-12s %-8s %6s %8s %6s  %s\n", "plugin", "state", "errors", "refused", "notes", "last message");
            const int n = g_rowCount.load();
            for (int i = 0; i < n; ++i)
            {
                Row &r = g_rows[static_cast<size_t>(i)];
                char last[200];
                char kind;
                {
                    std::lock_guard<std::mutex> lock(g_rowMutex);
                    std::memcpy(last, r.last, sizeof(last));
                    kind = r.lastKind;
                }
                const char *state = r.autoOff.load() == 2 ? "auto-off" : r.enabled.load() ? "on" : "off";
                s += fmt<2048>("  %-12s %-8s %6d %8d %6d  %s%s\n", r.name, state, r.errors.load(), r.refusals.load(), r.notes.load(),
                         last[0] ? (kind == 'E' ? "error: " : kind == 'R' ? "refused: " : "note: ") : "-", last);
            }
            if (n == 0)
                s += "  (no plugin registered)\n";
            return s;
        }
    }
}

// [sa] core::hook::replace reports "cannot hook a game function" into this game's plugin health table (the callback is optional
// in core; Bully sets none).
namespace
{
    const bool g_hookFailureReporter = [] {
        core::hook::setFailureReporter([](const char *plugin, const char *what) { gtasa::diag::health::error(plugin, what); });
        return true;
    }();
}
