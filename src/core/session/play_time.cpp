// [sa] [bully] [stories] Each game process writes only its own checkpoint. A crash can lose at most the last interval.
#include "core/session/play_time.h"

#include "util/env.h"
#include "util/playtime.h"

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace core::playtime
{
    namespace
    {
        namespace fs = std::filesystem;
        constexpr auto kEvery = std::chrono::seconds(30);
        fs::path g_record;
        std::chrono::steady_clock::time_point g_start;
        std::mutex g_mutex;
        std::condition_variable g_wake;
        std::thread g_writer;
        bool g_stop = false;
        // Some startup errors return before the normal game shutdown path.
        struct Finalizer { ~Finalizer() { shutdown(); } } g_finalizer;

        void checkpoint()
        {
            const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - g_start).count();
            sa_util::writeFileAtomic(g_record, sa_util::playtime::fileText(static_cast<uint64_t>(seconds)));
        }
    }

    void countIn(const fs::path &dataDir, const char *gameId, bool readOnly)
    {
        if (readOnly || !gameId || !sa_util::playtime::gameId(gameId) || g_writer.joinable() ||
            sa_env::off("SA_PLAYTIME"))
            return;
        const fs::path root = sa_util::playtime::metadata(dataDir);
        if (root.empty())
            return;
        const fs::path dir = root / gameId;
        std::error_code ec;
        fs::create_directories(dir / "sessions", ec);
        if (ec)
            return;
#ifdef _WIN32
        const auto pid = _getpid();
#else
        const auto pid = getpid();
#endif
        const auto stamp = std::chrono::system_clock::now().time_since_epoch().count();
        for (unsigned i = 0; i < 32; ++i)
        {
            const fs::path session = dir / "sessions" / (std::to_string(pid) + "-" + std::to_string(stamp) + "-" + std::to_string(i));
            ec.clear();
            if (fs::create_directory(session, ec))
            {
                g_record = session / "time.json";
                break;
            }
        }
        if (g_record.empty())
            return;
        // If migration cannot acquire the lock, keep recording this session anyway.
        // The reader still uses the old total until a later start can adopt it.
        sa_util::playtime::adoptLegacy(root, gameId, dataDir);
        g_start = std::chrono::steady_clock::now();
        g_stop = false;
        checkpoint();
        g_writer = std::thread([] {
            std::unique_lock<std::mutex> lock(g_mutex);
            while (!g_wake.wait_for(lock, kEvery, [] { return g_stop; }))
                checkpoint();
        });
    }

    void shutdown()
    {
        if (!g_writer.joinable())
            return;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_stop = true;
        }
        g_wake.notify_one();
        g_writer.join();
        checkpoint();
        g_record.clear();
    }
}
