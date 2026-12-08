// [sa] Test slots: hidden runs (PS2X_HIDDEN=1) are the agents' and the tools' way to test; many at once make the
// machine unusable (load 90+ with five parallel survey games). A hidden run therefore waits for one of SA_GAME_SLOTS
// (default 2) flock slots in /tmp/sa_slots before it starts, runs at a lower priority, and frees the slot when it exits
// (the OS drops the lock even for a killed process). Same slot files as tools/slots.py. PS2X_NO_SLOT=1 skips it.
#if !defined(_WIN32) && !defined(__ANDROID__)
#include <cstdio>
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <ctime>
#include <string>
#include <sys/file.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

namespace
{
    // [sa] Test budget (soft): counts the hidden runs started from one checkout and day in /tmp/sa_slots/runs.<hash>.<day>
    // and warns loudly past SA_TEST_BUDGET (default 8), so an agent that keeps re-testing sees it and stops to report.
    // It never refuses a run (harnesses start several per test). SA_TEST_BUDGET=0 turns the note off.
    void countRun(const std::string &dir)
    {
        int budget = 8;
        if (const auto e = sa_env::optInt("SA_TEST_BUDGET"))
            budget = *e;
        if (budget <= 0)
            return;
        char cwd[1024] = {};
        if (!getcwd(cwd, sizeof cwd))
            return;
        const std::time_t now = std::time(nullptr);
        std::tm tmv{};
        localtime_r(&now, &tmv);
        const std::string key = std::to_string(std::hash<std::string>{}(std::string(cwd))) + "." + std::to_string(tmv.tm_yday);
        const int fd = open((dir + "/runs." + key).c_str(), O_RDWR | O_CREAT, 0666);
        if (fd < 0)
            return;
        if (flock(fd, LOCK_EX) == 0)
        {
            char buf[32] = {};
            const ssize_t got = pread(fd, buf, sizeof buf - 1, 0);
            const int n = (got > 0 ? std::atoi(buf) : 0) + 1;
            const int len = std::snprintf(buf, sizeof buf, "%d\n", n);
            if (ftruncate(fd, 0) == 0 && len > 0)
                (void)!pwrite(fd, buf, static_cast<size_t>(len), 0);
            if (n > budget)
                std::fprintf(stderr,
                             "[slots] TEST BUDGET: hidden run %d today from %s (budget %d, SA_TEST_BUDGET). Stop, report what you have, "
                             "and say why more runs are needed.\n",
                             n, cwd, budget);
        }
        close(fd);
    }

    __attribute__((constructor)) void takeTestSlot()
    {
        if (!sa_env::flagExact("PS2X_HIDDEN", false) || sa_env::flagExact("PS2X_NO_SLOT", false))
            return;
        int n = 4; // [sa] 4 game slots (15-core machine); SA_GAME_SLOTS overrides
        if (const int e = sa_env::intOr("SA_GAME_SLOTS", 0); e > 0)
            n = e;
        const char *dir = sa_env::nonEmpty("SA_SLOT_DIR");
        const std::string d = dir ? dir : "/tmp/sa_slots";
        mkdir(d.c_str(), 0777);
        countRun(d);
        const std::time_t start = std::time(nullptr);
        std::time_t lastNote = 0;
        for (;;)
        {
            for (int i = 0; i < n; ++i)
            {
                const std::string p = d + "/game." + std::to_string(i);
                const int fd = open(p.c_str(), O_RDWR | O_CREAT, 0666);
                if (fd < 0)
                    continue;
                if (flock(fd, LOCK_EX | LOCK_NB) == 0)
                {
                    char line[64];
                    const int len = std::snprintf(line, sizeof line, "%d hidden game\n", static_cast<int>(getpid()));
                    if (ftruncate(fd, 0) == 0 && len > 0)
                        (void)!write(fd, line, static_cast<size_t>(len));
                    setpriority(PRIO_PROCESS, 0, 5); // below the user's own game and the build tools
                    if (lastNote != 0)
                        std::fprintf(stderr, "[slots] game slot %d after %d s\n", i, static_cast<int>(std::time(nullptr) - start));
                    return; // fd stays open for the life of the process
                }
                close(fd);
            }
            if (std::time(nullptr) - lastNote >= 30)
            {
                std::fprintf(stderr, "[slots] waiting for a free game slot (%d in use)...\n", n);
                lastNote = std::time(nullptr);
            }
            usleep(500 * 1000);
        }
    }
}
#endif
