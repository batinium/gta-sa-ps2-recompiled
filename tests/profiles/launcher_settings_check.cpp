// The launcher's Game settings page writes a file the game still takes for a new player's (launcher/model/game_settings.cpp).
// Built and started by tools/profiles_check.py: launcher_settings_check FILE
#include "game_settings.h"
#include "library_preferences.h"
#include "util/file_io.h"
#include "core/i18n.h"
#include "process.h"
#include "settings/profiles.h"

#include <cstdio>
#include <fstream>
#include <sstream>

// the page asks no game here
namespace launcher
{
    Process::~Process() = default;
    bool Process::start(const std::vector<std::string> &, const Options &, std::string &) { return false; }
    bool Process::running() { return false; }
    std::vector<std::string> Process::takeLines() { return {}; }
    int Process::exitCode() { return 0; }
    void Process::kill() {}
}

// no languages: they are made by the build
namespace i18n
{
    const EmbeddedLang kEmbedded[] = {{""}};
    const int kEmbeddedCount = 0;
}

// Two open launchers, both reading and saving against the same private scratch library.
static int sharedPreferences(const std::filesystem::path &root)
{
    namespace lib = launcher::library;
    using Values = lib::Preferences;
    const auto work = root / "launcher-prefs-check";
    if (!std::filesystem::create_directory(work))
        return 1; // never overwrite an existing folder
    const auto sa = work / "sa", stories = work / "stories", file = work / "library" / "launcher.ini";
    const Values defaults{{"language", "system"}, {"library_palette", "ocean"}, {"library_motion", "symbols"},
                          {"check_launcher_updates", "1"}, {"report_card_interest", "0"}};
    const auto read = [&](const auto &build) {
        Values values = defaults;
        for (const auto &[key, value] : settings::profiles::parseIni(lib::launcherSettings(build, file, defaults)))
            values[key] = value;
        return values;
    };
    int failures = 0;
    const auto check = [&](bool ok, const char *name) {
        if (!ok)
        {
            ++failures;
            std::printf("FAIL shared preferences: %s\n", name);
        }
    };
    std::filesystem::create_directories(sa);
    std::filesystem::create_directories(stories);
    std::ofstream(sa / "launcher.ini") << "language=fr\nreport_card_interest=1\ncheck_launcher_updates=0\n";
    std::ofstream(stories / "launcher.ini") << "language=it\ncheck_launcher_updates=1\n";
    Values oldSA = read(sa), currentSA = oldSA;
    lib::saveLibraryValues(file, currentSA, oldSA, defaults);
    Values oldStories = read(stories), currentStories = oldStories;
    check(oldStories["language"] == "fr" && oldStories["check_launcher_updates"] == "0",
          "legacy preferences and opt-out override conflicting local settings");
    check(oldStories["report_card_interest"] == "0", "no automatic consent migration");

    currentSA["library_palette"] = "violet";
    currentSA["report_card_interest"] = "0";
    lib::saveLibraryValues(file, currentSA, oldSA, defaults);
    currentStories["library_motion"] = "still";
    lib::saveLibraryValues(file, currentStories, oldStories, defaults);
    currentStories["language"] = "de";
    lib::saveLibraryValues(file, currentStories, oldStories, defaults);
    for (const auto &build : {sa, stories})
    {
        const auto fresh = read(build);
        check(fresh.at("library_palette") == "violet" && fresh.at("library_motion") == "still" && fresh.at("language") == "de",
              "stale writer merges only changed keys");
        check(fresh.at("check_launcher_updates") == "0" && fresh.at("report_card_interest") == "0", "opt-outs survive");
    }

    std::ofstream(file, std::ios::app) << "game=lcs\nauto_start_sa=1\napk=other.apk\n";
    const auto filtered = read(sa);
    check(!filtered.count("game") && !filtered.count("auto_start_sa") && !filtered.count("apk"),
          "shared data cannot redirect setup or play");
    check(lib::launcherSettings(sa, {}, defaults) == sa_util::readFile(sa / "launcher.ini"), "isolated reads use local settings");
    return failures;
}

int main(int, char **argv)
{
    int failed = sharedPreferences(std::filesystem::path(argv[1]).parent_path());
    const std::string mark = "defaults.version=" + std::to_string(settings::profiles::kDefaultsVersion) + "\n";
    const auto change = [&](const char *name, const std::string &before, const std::string &wanted) {
        std::ofstream(argv[1], std::ios::binary | std::ios::trunc) << before;
        launcher::GameSettings page;
        page.ini = argv[1];
        page.schema = launcher::Json::parse(R"({"settings":[{"key":"audio.volume","type":"integer","min":0,"max":100,"default":100,"value":100}]})");
        std::string why;
        const bool done = page.set("audio.volume", 70, why);
        std::ostringstream got;
        got << std::ifstream(argv[1], std::ios::binary).rdbuf();
        const bool good = done && got.str() == wanted;
        std::printf("%-4s launcher's settings page: %s\n", good ? "ok" : "FAIL", name);
        if (!good)
            std::printf("%s\n--- not ---\n%s\n", got.str().c_str(), wanted.c_str()), ++failed;
    };
    change("before the first start", "iso=/a.iso\n", "iso=/a.iso\n" + mark + "audio.volume=70\n");
    change("no file yet", "", mark + "audio.volume=70\n");
    change("an old file stays one", "iso=/a.iso\nhints.keys=1\n", "iso=/a.iso\nhints.keys=1\naudio.volume=70\n");
    change("a file with the mark", mark + "audio.volume=50\n", mark + "audio.volume=70\n");
    return failed;
}
