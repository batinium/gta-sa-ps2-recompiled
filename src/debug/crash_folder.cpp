// See crash_folder.h.
#include "debug/crash_folder.h"

#include "debug/report_parts.h"
#include "debug/still_time.h"
#include "debug/watchdog.h"
#include "platform/platform.h"
#include "util/clock.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "util/u8path.h"

#include "ps2_runtime.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <thread>

#if defined(_WIN32)
#include <io.h>
#include <share.h>
#include <sys/stat.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace sa_debug::crashfolder
{
    namespace
    {
        // The crash handler allocates nothing: every text it needs is ready before.
        fs::path g_folder;
        std::string g_header;
        std::atomic<bool> g_ready{false};
        std::atomic<bool> g_entered{false};
        int g_fd = -1;
        std::chrono::steady_clock::time_point g_start;
        constexpr long kLogBytes = 32 << 10;

#if defined(_WIN32)
        using Text = std::wstring;
#define CF_T(s) L##s
        int createRaw(const Text &p) { int fd = -1; _wsopen_s(&fd, p.c_str(), _O_WRONLY | _O_CREAT | _O_TRUNC | _O_BINARY, _SH_DENYNO, _S_IREAD | _S_IWRITE); return fd; }
        int openRaw(const Text &p) { int fd = -1; _wsopen_s(&fd, p.c_str(), _O_RDONLY | _O_BINARY, _SH_DENYNO, 0); return fd; }
        void makeDir(const Text &p) { _wmkdir(p.c_str()); }
        void writeRaw(int fd, const char *s, size_t n) { _write(fd, s, static_cast<unsigned>(n)); }
        long readRaw(int fd, char *s, size_t n) { return _read(fd, s, static_cast<unsigned>(n)); }
        void seekEnd(int fd, long back) { if (_lseek(fd, -back, SEEK_END) < 0) _lseek(fd, 0, SEEK_SET); }
        void closeRaw(int fd) { _close(fd); }
#else
        using Text = std::string;
#define CF_T(s) s
        int createRaw(const Text &p) { return ::open(p.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644); }
        int openRaw(const Text &p) { return ::open(p.c_str(), O_RDONLY); }
        void makeDir(const Text &p) { ::mkdir(p.c_str(), 0755); }
        void writeRaw(int fd, const char *s, size_t n) { (void)!::write(fd, s, n); }
        long readRaw(int fd, char *s, size_t n) { return static_cast<long>(::read(fd, s, n)); }
        void seekEnd(int fd, long back) { if (::lseek(fd, -back, SEEK_END) < 0) ::lseek(fd, 0, SEEK_SET); }
        void closeRaw(int fd) { ::close(fd); }
#endif
        Text g_crashes, g_sub, g_file, g_log; // g_sub, g_file: written over with the time's digits

        void putText(const char *s)
        {
            if (g_fd >= 0)
                writeRaw(g_fd, s, std::strlen(s));
        }

        // the local time's 15 characters (util/clock.h: short enough for no allocation) over those that begin at `at`
        void stampOver(Text &text, size_t at, const std::string &time)
        {
            for (size_t i = 0; i < time.size() && at + i < text.size(); ++i)
                text[at + i] = static_cast<Text::value_type>(time[i]);
        }

        void copyLogTail()
        {
            if (g_log.empty())
                return;
            const int in = openRaw(g_log);
            if (in < 0)
                return;
            putText("\nthe log's last lines:\n");
            seekEnd(in, kLogBytes);
            static char buffer[4096];
            for (long left = kLogBytes + 4096; left > 0;)
            {
                const long n = readRaw(in, buffer, sizeof(buffer));
                if (n <= 0)
                    break;
                writeRaw(g_fd, buffer, static_cast<size_t>(n));
                left -= n;
            }
            closeRaw(in);
        }

        void begin(const char *what, const void *pc, const void *fault)
        {
            if (!g_ready.load() || g_entered.exchange(true))
                return;
            const size_t at = g_crashes.size() + std::strlen("/crash-");
            const std::string time = sa_clock::localStamp("%Y%m%d-%H%M%S");
            stampOver(g_sub, at, time);
            stampOver(g_file, at, time);
            makeDir(g_crashes);
            makeDir(g_sub);
            g_fd = createRaw(g_file);
            if (g_fd < 0)
                return;
            static char line[256];
            const double up = std::chrono::duration<double>(std::chrono::steady_clock::now() - g_start).count();
            std::snprintf(line, sizeof(line), "%s at %p, address %p, %.0f s after the start\n", what, pc, fault, up);
            putText(line);
            putText(g_header.c_str());
            copyLogTail();
            putText("\nwhere the program was:\n"); // crash.cpp's lines follow (crashLine)
        }

        void crashSignal(int sig, const void *pc, const void *fault)
        {
            static char what[48];
            std::snprintf(what, sizeof(what), sig ? "signal %d" : "std::terminate", sig);
            begin(what, pc, fault);
        }

        void crashException(const char *what, unsigned long code, const void *pc, const void *fault)
        {
            static char text[96];
            std::snprintf(text, sizeof(text), "%s 0x%08lx", what, code);
            begin(text, pc, fault);
        }

        void crashText(const char *text) { putText(text); }

        void writeFreeze(PS2Runtime &runtime, uint64_t frames, int seconds)
        {
            std::error_code ec;
            const fs::path dir = g_folder / sa_clock::localStamp("freeze-%Y%m%d-%H%M%S");
            fs::create_directories(dir, ec);
#if defined(_WIN32)
            std::FILE *f = _wfopen((dir / "freeze.txt").c_str(), L"wb");
#else
            std::FILE *f = std::fopen((dir / "freeze.txt").c_str(), "wb");
#endif
            std::fprintf(stderr, "[freeze] no game frame for %d s (after %llu frames): %s\n", seconds,
                         static_cast<unsigned long long>(frames), f ? sa_util::u8(dir).c_str() : "the report could not be written");
            if (!f)
                return;
            std::fprintf(f, "no game frame for %d s, after %llu frames\n%s\nthe log's last lines:\n", seconds,
                         static_cast<unsigned long long>(frames), g_header.c_str());
            for (const std::string &l : report::logTail(200))
                std::fprintf(f, "%s\n", l.c_str());
            std::fflush(f); // the rest asks the frozen game
            uint64_t cycle = 0;
            for (int i = 0; i < 3; ++i) // three looks: a loop moves its pc, a wait does not
            {
                std::fprintf(f, "\nthe game's threads, look %d:\n", i + 1);
                gtasa::writeGuestState(f, runtime, "", cycle);
                std::fflush(f);
                std::this_thread::sleep_for(std::chrono::milliseconds(300));
            }
            std::fclose(f);
        }
    }

    gtasa::CrashHooks hooks()
    {
        gtasa::CrashHooks h;
        h.onFatalSignal = &crashSignal;
        h.onFatalException = &crashException;
        h.crashLine = &crashText;
        return h;
    }

    void keepIn(const fs::path &crashes, const std::string &header)
    {
        if (g_ready.load())
            return;
        g_start = std::chrono::steady_clock::now();
        g_folder = crashes;
        g_header = header;
        g_crashes = crashes.native();
        g_sub = g_crashes + CF_T("/crash-00000000-000000");
        g_file = g_sub + CF_T("/crash.txt");
        std::error_code ec;
        if (const fs::path log = fs::u8path(report::logSource()); fs::is_regular_file(log, ec))
            g_log = log.native();
        g_ready = true;
    }

    bool awayFromScreen()
    {
        static const bool counted = sa_env::is1("SA_FREEZE_AWAY");
        return !counted && platform::windowAway();
    }

    void watchFreeze(PS2Runtime &runtime, std::function<uint64_t()> frames, std::function<bool()> waiting)
    {
        const int limit = sa_env::intOr("SA_FREEZE_SECONDS", 20);
        if (limit <= 0 || !g_ready.load())
            return;
        std::thread([&runtime, frames = std::move(frames), waiting = std::move(waiting), limit] {
            StillTime still;
            still.step(frames(), true, sa_clock::nowSeconds());
            while (!runtime.isStopRequested())
            {
                std::this_thread::sleep_for(std::chrono::seconds(1));
                const uint64_t now = frames();
                const double seconds = still.step(now, now == 0 || waiting() || awayFromScreen(), sa_clock::nowSeconds());
                if (seconds >= limit && !runtime.isStopRequested())
                    return writeFreeze(runtime, now, static_cast<int>(seconds));
            }
        }).detach();
    }
}
