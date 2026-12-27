// Desktop check for env.txt (src/platform/env_file.cpp) and what an sa.ini from an older build loads as (src/settings/settings.cpp).
// Driven by tools/env_override_check.py, which starts it once per case (settings keep global state):
//   env_override_check env DIR           env.txt parsing, the real environment winning, bad lines, writing a line
//   env_override_check load INI CAP MM DROPPED   load INI; display.frame_cap must be CAP, graphics.model_memory MM, DROPPED keys dropped
//   env_override_check commit INI        load, commitMigration: sa.ini.bak holds the old file, the dropped lines are gone, the mark is there
//   env_override_check yield INI KEY     a binding with yieldsDefault (controls.k_submission, default '2' = 50) must load as KEY
//   env_override_check choose INI        load, commitMigration, the menu picks +24 (settings::set), reload: 24 stays, file has it
#include "platform/env_file.h"
#include "settings/profiles.h"
#include "settings/settings.h"
#include "util/str.h" // contains

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>

namespace fs = std::filesystem;
static int g_fail = 0;
#define CHECK(c)                                                                                                                       \
    do                                                                                                                                 \
    {                                                                                                                                  \
        if (!(c))                                                                                                                      \
        {                                                                                                                              \
            std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c);                                                                  \
            ++g_fail;                                                                                                                  \
        }                                                                                                                              \
    } while (0)

static std::string slurp(const fs::path &p)
{
    std::ifstream in(p);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}
static void spit(const fs::path &p, const std::string &t)
{
    std::ofstream(p, std::ios::trunc) << t;
}
using sa_util::contains; // part occurs in the text (src/util/str.h)

static void registerRows()
{
    settings::retireKeys({"game.ram_mb", "game.limits"}); // rows up to 0.1.2 (sa_limits.cpp): everybody has the most now
    settings::Spec s;
    s.key = "display.frame_cap"; // a default that changed in version 3: an older file without the line keeps 30
    s.page = "Display";
    s.type = settings::Type::Integer;
    s.min = 0;
    s.max = 240;
    s.legacyDefault = 30;
    s.changedIn = 3;
    settings::add(s);
    s = {};
    s.key = "graphics.model_memory"; // as on a computer with more than 8 GB: 24 was the default up to version 5
    s.page = "Image";
    s.type = settings::Type::Integer;
    s.min = 0;
    s.max = 80;
    s.defaultValue = 80;
    s.staleDefault = 24;
    s.staleIn = 6;
    settings::add(s);
    // a binding newer than the file (Spec::yieldsDefault): the horn takes its key from it, the on-foot crouch does not
    for (const auto &[key, def] : {std::pair<const char *, int>{"controls.k_horn", 72}, {"controls.k_crouch", 67}, {"controls.k_submission", 50}})
    {
        s = {};
        s.key = key;
        s.page = "Keyboard & mouse";
        s.type = settings::Type::Key;
        s.optional = true;
        s.defaultValue = def;
        if (s.key == "controls.k_submission")
        {
            s.yieldsDefault = true;
            s.sharesWith = {"controls.k_crouch"};
        }
        settings::add(s);
    }
}

static int envMode(const fs::path &dir)
{
    const fs::path f = dir / "env.txt";
    spit(f, "# comment\n[env]\nSA_T_ONE=1\n  SA_T_TWO = two words \nSA_T_REAL=from_file\nPS2X_T_THREE=\"quoted\"\n"
            "garbage line\nFOO=1\nSA_=1\nSA_bad=1\nSA_HOME=/nowhere\nSA_T_ONE=9\n");
    setenv("SA_T_REAL", "from_env", 1);
    unsetenv("SA_T_ONE");
    const platform::EnvFileReport r = platform::applyEnvFile(f);
    CHECK(r.found);
    CHECK(std::string(std::getenv("SA_T_ONE")) == "9"); // the last line of a name wins
    CHECK(std::string(std::getenv("SA_T_TWO")) == "two words");
    CHECK(std::string(std::getenv("PS2X_T_THREE")) == "quoted");
    CHECK(std::string(std::getenv("SA_T_REAL")) == "from_env"); // the real environment wins
    CHECK(platform::fromRealEnvironment("SA_T_REAL"));
    CHECK(!platform::fromRealEnvironment("SA_T_ONE"));
    CHECK(r.applied.size() == 3);
    CHECK(r.shadowed.size() == 1);
    CHECK(r.ignored.size() == 5); // garbage line, FOO, SA_, SA_bad, SA_HOME
    CHECK(!std::getenv("FOO"));
    const auto log = r.logLines(f);
    CHECK(log.size() == 6 && contains(log[0], "3 override(s) applied") && contains(log[0], "the environment wins for SA_T_REAL"));
    CHECK(platform::applyEnvFile(dir / "missing.txt").found == false);

    // writing: replace, append, remove; comments and other lines stay
    const std::string v = "256", w = "0";
    CHECK(platform::writeEnvFileValue(f, "SA_T_TWO", &v));
    CHECK(platform::writeEnvFileValue(f, "SA_RAM_MB", &w));
    CHECK(platform::writeEnvFileValue(f, "SA_T_ONE", nullptr));
    const std::string t = slurp(f);
    CHECK(contains(t, "# comment") && contains(t, "garbage line") && contains(t, "SA_T_TWO=256") && contains(t, "SA_RAM_MB=0"));
    CHECK(!contains(t, "SA_T_ONE"));
    CHECK(!platform::writeEnvFileValue(f, "NOT_ALLOWED", &v));
    return g_fail ? 1 : 0;
}

int main(int argc, char **argv)
{
    if (argc < 3)
        return 2;
    const std::string mode = argv[1];
    if (mode == "env")
        return envMode(argv[2]);
    registerRows();
    const fs::path ini = argv[2];
    settings::load(ini);
    if (mode == "load")
    {
        CHECK(settings::value("display.frame_cap") == std::atoi(argv[3]));
        CHECK(settings::value("graphics.model_memory") == std::atoi(argv[4]));
        const std::string want = argc > 5 ? argv[5] : "";
        std::string got;
        for (const std::string &k : settings::droppedKeys())
            got += (got.empty() ? "" : ",") + k;
        CHECK(got == want);
    }
    else if (mode == "yield")
        CHECK(settings::value("controls.k_submission") == std::atoi(argv[3]));
    else if (mode == "commit" || mode == "choose")
    {
        const std::string before = slurp(ini);
        settings::commitMigration();
        const std::string after = slurp(ini), bak = slurp(fs::path(ini.string() + ".bak"));
        CHECK(bak == before); // the old file, untouched
        CHECK(!contains(after, "game.ram_mb") && !contains(after, "game.limits") && !contains(after, "model_memory"));
        CHECK(contains(after, "other=1")); // a line nobody knows stays
        CHECK(contains(after, "defaults.version=" + std::to_string(settings::profiles::kDefaultsVersion)));
        if (mode == "choose")
        {
            CHECK(settings::value("graphics.model_memory") == 80);
            CHECK(settings::set("graphics.model_memory", 24));
            settings::reload();
            CHECK(settings::value("graphics.model_memory") == 24);
            const std::string t = slurp(ini);
            CHECK(contains(t, "graphics.model_memory=24") && contains(t, "defaults.version=" + std::to_string(settings::profiles::kDefaultsVersion)));
        }
    }
    return g_fail ? 1 : 0;
}
