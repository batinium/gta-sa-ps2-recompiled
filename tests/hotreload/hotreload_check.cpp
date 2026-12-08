// Checks the data-file hot reload table (src/game/sa_hotreload_kinds.h): which files are read again while playing, the setting, a
// failure and the whole-run safety net. Pure logic: no game, no disc.
#include "game/sa_addr.h"
#include "game/sa_hotreload_kinds.h"

#include <cstdio>
#include <cstdlib>
#include <set>

static int g_fail = 0;
#define CHECK(c)                                                     \
    do                                                               \
    {                                                                \
        if (!(c))                                                    \
        {                                                            \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            ++g_fail;                                                \
        }                                                            \
    } while (0)

using namespace gtasa::hotreload;
namespace hr = gtasa::addr::hotreload;

int main()
{
    // the table is sane: unique names and paths, every loader inside the overlay window, word aligned
    std::set<std::string> names, paths;
    for (const Kind &k : kinds())
    {
        CHECK(names.insert(k.name).second);
        CHECK(paths.insert(k.discPath).second);
        CHECK(k.fn >= hr::kOverlayBase && k.fn < hr::kOverlayEnd && (k.fn & 3u) == 0);
        CHECK(std::string(k.discPath).rfind("DATA/", 0) == 0);
        CHECK(std::string(k.label).size() > 2);
    }
    CHECK(byName("handling") && byName("HANDLING") == byName("handling"));
    CHECK(byPath("data\\handling.cfg") == byName("handling") && byPath("Data/Handling.CFG") == byName("handling"));
    CHECK(!byPath("DATA/VEHICLES.IDE") && !byPath("DATA/MAPS/MOD001.IPL") && !byName("nothing"));

    // only a verified kind is live; the others need SA_HOTRELOAD_ALL=1
    unsetenv("SA_HOTRELOAD_ALL");
    bool anyVerified = false;
    for (const Kind &k : kinds())
    {
        CHECK(isLive(k.discPath) == k.verified);
        anyVerified = anyVerified || k.verified;
    }
    setenv("SA_HOTRELOAD_ALL", "1", 1);
    for (const Kind &k : kinds())
        CHECK(isLive(k.discPath));
    CHECK(!isLive("DATA/VEHICLES.IDE") && !isLive("MODELS/GTA3.IMG") && !isLive(""));
    unsetenv("SA_HOTRELOAD_ALL");
    (void)anyVerified;

    // the setting off: nothing is live, whatever the kind
    setenv("SA_HOTRELOAD_ALL", "1", 1);
    setLiveEnabled(false);
    CHECK(!liveEnabled() && !isLive("DATA/HANDLING.CFG"));
    setLiveEnabled(true);
    CHECK(liveEnabled() && isLive("DATA/HANDLING.CFG"));

    // a reloadFailed reload: that file needs a restart again, the others stay live; a new attempt clears it
    markFailed("data/handling.cfg", "the loader did not return");
    CHECK(reloadFailed("DATA/HANDLING.CFG") && !isLive("DATA/HANDLING.CFG") && isLive("DATA/WEAPON.DAT"));
    CHECK(failedWhy("DATA/HANDLING.CFG") == "the loader did not return");
    clearFailed("DATA/HANDLING.CFG");
    CHECK(!reloadFailed("DATA/HANDLING.CFG") && isLive("DATA/HANDLING.CFG"));

    // the safety net: one hung reload turns the feature off for the run, every file asks for a restart
    CHECK(!disabledForRun());
    disableForRun("a data file did not reload in time");
    CHECK(disabledForRun() && !liveEnabled() && !isLive("DATA/WEAPON.DAT") && disabledWhy().find("did not reload") != std::string::npos);

    std::printf(g_fail ? "hotreload_check: %d FAILED\n" : "hotreload_check: ok\n", g_fail);
    return g_fail ? 1 : 0;
}
