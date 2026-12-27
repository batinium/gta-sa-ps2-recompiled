// See report_plan.h.
#include "report_plan.h"

#include "core/files.h"
#include "core/text.h"
#include "json.h"
#include "library.h"
#include "os.h"
#include "system.h"
#include "tasklog.h"
#include "tasks.h"

#include "debug/scrub.h"
#include "util/env.h"
#include "util/update_check.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <iterator>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

namespace launcher::report
{
    namespace
    {
        using Clock = std::filesystem::file_time_type;

        double unixTime(const fs::path &p)
        {
            std::error_code ec;
            const auto t = fs::last_write_time(p, ec);
            if (ec)
                return 0;
            // file_time_type's epoch is not the unix one before C++20 libraries agree: shift by the clocks' difference
            const auto now = Clock::clock::now();
            const auto sys = std::chrono::system_clock::now();
            return std::chrono::duration<double>(sys.time_since_epoch()).count() - std::chrono::duration<double>(now - t).count();
        }

        // regular files of a folder (one level), newest first, whose lower-case name passes `keep`
        template <class Pred>
        std::vector<File> newestFiles(const fs::path &dir, Pred keep, size_t limit)
        {
            std::vector<File> out;
            std::error_code ec;
            for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
            {
                std::error_code e2;
                if (!it->is_regular_file(e2))
                    continue;
                const std::string name = core::pathLeaf(it->path());
                if (!name.empty() && name[0] == '.')
                    continue;
                if (!keep(core::lowerAscii(name)))
                    continue;
                File f;
                f.path = it->path();
                f.name = name;
                f.bytes = uint64_t(it->file_size(e2));
                f.when = unixTime(it->path());
                out.push_back(std::move(f));
            }
            std::sort(out.begin(), out.end(), [](const File &a, const File &b) { return a.when != b.when ? a.when > b.when : a.name > b.name; });
            if (out.size() > limit)
                out.resize(limit);
            return out;
        }

        uint64_t fileSize(const fs::path &p)
        {
            std::error_code ec;
            const auto n = fs::file_size(p, ec);
            return ec ? 0 : uint64_t(n);
        }

        uint64_t folderBytes(const fs::path &dir, bool png)
        {
            uint64_t n = 0;
            std::error_code ec;
            for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
            {
                std::error_code e2;
                if (!it->is_regular_file(e2))
                    continue;
                const std::string ext = core::lowerAscii(core::pathLeaf(it->path()));
                if (core::endsWith(ext, ".png") ? png : (core::endsWith(ext, ".txt") || core::endsWith(ext, ".log") || core::endsWith(ext, ".json")))
                    n += uint64_t(it->file_size(e2));
            }
            return n;
        }

        bool isLogName(const std::string &n) { return core::endsWith(n, ".log") && n.find("launcher_game") == std::string::npos; }
        bool isImage(const std::string &n) { return core::endsWith(n, ".png") || core::endsWith(n, ".jpg") || core::endsWith(n, ".jpeg") || core::endsWith(n, ".bmp"); }
        bool isMovie(const std::string &n) { return core::endsWith(n, ".mp4") || core::endsWith(n, ".mov") || core::endsWith(n, ".mkv") || core::endsWith(n, ".webm"); }

        void tally(Plan &p, const Folders &f)
        {
            static constexpr uint64_t kTextTail = 2u << 20;
            auto cut = [](uint64_t n) { return std::min(n, kTextTail); };
            const auto logs = newestFiles(f.logs, isLogName, size_t(kGameLogs));
            p.nGameLogs = int(logs.size());
            p.bGameLogs = 0;
            for (const File &l : logs)
                p.bGameLogs += cut(l.bytes);
            const auto tasks = newestFiles(f.taskLogs, [](const std::string &n) { return n.rfind("task-", 0) == 0 && core::endsWith(n, ".log"); },
                                           size_t(kTaskLogs));
            p.nTaskLogs = int(tasks.size());
            p.bTaskLogs = 0;
            for (const File &l : tasks)
                p.bTaskLogs += cut(l.bytes);
            const fs::path folder = newestReportFolder(f);
            p.crashName = folder.empty() ? std::string() : core::pathLeaf(folder);
            p.bCrash = folder.empty() ? 0 : folderBytes(folder, true) + folderBytes(folder, false);
            p.bDevice = fileSize(f.logs / "device.json") + 4096; // (and the launcher's own lines)
            p.bSettings = fileSize(f.settings) + fileSize(f.build / "launcher.ini");
            p.bMods = 0;
            {
                std::error_code ec;
                int n = 0;
                for (fs::directory_iterator it(f.mods, ec), end; !ec && it != end && n < 2000; it.increment(ec), ++n)
                    p.bMods += 80;
            }
            p.bSaves = 0;
            {
                std::error_code ec;
                for (fs::recursive_directory_iterator it(f.memoryCard, ec), end; !ec && it != end; it.increment(ec))
                {
                    std::error_code e2;
                    if (it->is_regular_file(e2))
                        p.bSaves += uint64_t(it->file_size(e2));
                }
            }
        }
    }

    Folders foldersOf(const App &app)
    {
        Folders f;
        f.root = app.root;
        f.build = app.gameBuild();
        f.logs = app.logsFolder();
        f.crashes = app.crashesFolder();
        f.captures = app.capturesFolder();
        f.screenshots = app.screenshotsFolder();
        f.recordings = app.recordingsFolder();
        f.settings = app.playFolder() / core::kGame.settingsFile;
        f.taskLogs = app.taskLogsFolder();
        f.mods = app.modsFolder();
        f.memoryCard = app.savesFolder() / "mc0";
        f.reports = app.gameBuild() / "reports";
        f.version = app.installedVersionText();
        f.titleId = core::openTitle().id;
        // [android] the game's own logs, crash reports, captures and sa.ini are in the app's private folder (SA_HOME, what
        // SAActivity gives the game as SA_APP_DIR), not where the launcher keeps its files
        if (os::kAndroid)
            if (const char *home = sa_env::nonEmpty("SA_HOME"))
            {
                f.build = pathFrom(home);
                if (core::kGame.playsInData) // its settings and captures are with its saves: as above
                    f.settings = app.playFolder() / core::kGame.settingsFile;
                else
                    f.settings = f.build / core::kGame.settingsFile;
                f.logs = f.build / "logs";
                f.crashes = f.build / "crashes";
                if (!core::kGame.playsInData)
                    f.captures = f.build / "captures", f.screenshots = f.build / "screenshots";
            }
        return f;
    }

    int Plan::selectedShots() const
    {
        int n = 0;
        for (const File &s : screenshots)
            n += s.on;
        return n;
    }

    uint64_t Plan::shotBytes() const
    {
        uint64_t n = 0;
        for (const File &s : screenshots)
            if (s.on)
                n += s.bytes;
        return n;
    }

    uint64_t Plan::estimate() const
    {
        uint64_t n = 4096 + uint64_t(notes.size());
        if (gameLogs)
            n += bGameLogs;
        if (taskLogs)
            n += bTaskLogs;
        if (crashes)
            n += bCrash;
        if (device)
            n += bDevice;
        if (settings)
            n += bSettings;
        if (mods)
            n += bMods;
        if (saves)
            n += bSaves;
        n += shotBytes();
        if (const File *r = chosenRecording(); r && !recordingSeparate)
            n += r->bytes;
        return n;
    }

    Plan scan(const Folders &f)
    {
        Plan p;
        for (File &s : newestFiles(f.screenshots, isImage, size_t(kShots)))
            p.screenshots.push_back(std::move(s));
        for (File &r : newestFiles(f.recordings, isMovie, size_t(kRecordings)))
            p.recordings.push_back(std::move(r));
        tally(p, f);
        return p;
    }

    void rescan(Plan &plan, const Folders &f)
    {
        Plan fresh = scan(f);
        for (File &s : fresh.screenshots)
            for (const File &old : plan.screenshots)
                if (old.path == s.path)
                    s.on = old.on;
        const File *oldChoice = plan.chosenRecording();
        const fs::path chosenPath = oldChoice ? oldChoice->path : fs::path();
        fresh.recording = -1;
        for (size_t i = 0; i < fresh.recordings.size(); ++i)
            if (!chosenPath.empty() && fresh.recordings[i].path == chosenPath)
                fresh.recording = int(i);
        fresh.gameLogs = plan.gameLogs;
        fresh.taskLogs = plan.taskLogs;
        fresh.crashes = plan.crashes;
        fresh.device = plan.device;
        fresh.settings = plan.settings;
        fresh.mods = plan.mods;
        fresh.saves = plan.saves;
        fresh.recordingSeparate = plan.recordingSeparate;
        fresh.notes = std::move(plan.notes);
        plan = std::move(fresh);
    }

    std::vector<std::string> pythonArgs(const Plan &plan, const fs::path &notesFile, const fs::path &out)
    {
        std::vector<std::string> a;
        if (!out.empty())
            a.push_back(pathText(out));
        if (!plan.gameLogs)
            a.push_back("--no-logs");
        if (!plan.taskLogs)
            a.push_back("--no-task-logs");
        if (!plan.crashes)
            a.push_back("--no-crash");
        if (!plan.device)
            a.push_back("--no-device");
        if (!plan.settings)
            a.push_back("--no-settings");
        if (!plan.mods)
            a.push_back("--no-mods");
        if (plan.saves)
            a.push_back("--with-saves");
        for (const File &s : plan.screenshots)
            if (s.on)
            {
                a.push_back("--screenshot");
                a.push_back(pathText(s.path));
            }
        if (const File *r = plan.chosenRecording(); r && !plan.recordingSeparate)
        {
            a.push_back("--recording");
            a.push_back(pathText(r->path));
        }
        if (!notesFile.empty())
        {
            a.push_back("--notes");
            a.push_back(pathText(notesFile));
        }
        return a;
    }

    // the newest crash / freeze report or F9 capture folder (what tools/bugreport.py newest_report picks)
    fs::path newestReportFolder(const Folders &f)
    {
        fs::path best;
        double bestTime = -1;
        auto look = [&](const fs::path &dir, const char *prefix) {
            std::error_code ec;
            for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
            {
                std::error_code e2;
                if (!it->is_directory(e2))
                    continue;
                const std::string name = core::pathLeaf(it->path());
                if (prefix[0] && name.rfind(prefix, 0) != 0)
                    continue;
                const double t = unixTime(it->path());
                if (t > bestTime)
                {
                    bestTime = t;
                    best = it->path();
                }
            }
        };
        look(f.crashes, "crash-");
        look(f.crashes, "freeze-");
        look(f.captures, "");
        return best;
    }

    fs::path writeNotes(const Plan &plan, const Folders &f)
    {
        if (plan.notes.find_first_not_of(" \t\r\n") == std::string::npos)
            return {};
        std::error_code ec;
        fs::create_directories(f.reports, ec);
        const fs::path path = f.reports / ".notes.txt";
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (!out)
            return {};
        out << plan.notes << '\n';
        return out ? path : fs::path();
    }

    namespace
    {
        const char *platformName()
        {
#if defined(__ANDROID__)
            return "Android";
#elif defined(__APPLE__)
#if TARGET_OS_IOS
            return "iOS";
#else
            return "macOS";
#endif
#elif defined(_WIN32)
            return "Windows";
#elif defined(__FreeBSD__)
            return "FreeBSD";
#else
            return "Linux";
#endif
        }

        // the text at a nested path of a JSON object, or ""
        std::string pick(const Json &j, std::initializer_list<const char *> path)
        {
            const Json *at = &j;
            for (const char *k : path)
                at = &(*at)[k];
            return at->str();
        }

        std::string firstLine(const std::string &text)
        {
            const size_t e = text.find_first_of("\r\n");
            return text.substr(0, e);
        }

        // the last thing that went wrong: the newest crash / freeze report, the game's last_failure.txt, the launcher's
        // newest task when it failed
        std::string lastError(const Folders &f)
        {
            const fs::path folder = newestReportFolder(f);
            const std::string failure = firstLine(core::readTail(f.logs / "last_failure.txt", 4096));
            std::string task;
            const std::vector<tasklog::Entry> tasks = tasklog::list(f.taskLogs);
            if (!tasks.empty())
            {
                const std::string r = core::lowerAscii(tasks[0].result);
                if (r.find("fail") != std::string::npos || r.find("error") != std::string::npos)
                    task = tasks[0].kind + ": " + tasks[0].result;
            }
            std::string out;
            if (!folder.empty())
                out = core::pathLeaf(folder);
            if (!failure.empty())
                out += (out.empty() ? "" : "; ") + failure;
            if (!task.empty())
                out += (out.empty() ? "" : "; ") + task;
            return out.empty() ? "none" : out;
        }
    }

    std::string summary(const Folders &f)
    {
        const Json device = Json::parse(core::readTail(f.logs / "device.json", 4u << 20));
        std::string osText = pick(device, {"system", "os"});
        if (osText.empty())
            osText = platformName();
        const std::string osVersion = pick(device, {"system", "os_version"});
        if (!osVersion.empty())
            osText += " " + osVersion;
        std::string machine;
        {
            const std::string maker = pick(device, {"system", "manufacturer"}), model = pick(device, {"system", "model"}),
                              soc = pick(device, {"system", "soc"});
            if (!model.empty())
                machine = (maker.empty() ? "" : maker + " ") + model + (soc.empty() ? "" : ", " + soc);
            else if (!soc.empty())
                machine = soc;
        }
        std::string gpu = pick(device, {"graphics", "vulkan", "device", "name"});
        if (gpu.empty())
            gpu = pick(device, {"graphics", "adapter"});
        std::string driver = pick(device, {"graphics", "vulkan", "device", "driver_name"});
        const std::string driverInfo = pick(device, {"graphics", "vulkan", "device", "driver_info"});
        if (!driverInfo.empty())
            driver += (driver.empty() ? "" : " ") + driverInfo;
        std::string line = core::kGame.shortName;
        const Json info = Json::parse(core::readTail(f.build / "build_info.json", 1u << 16));
        const std::string builtVersion = pick(info, {"source", "version"});
        const std::string context = library::feedbackBuildContext(f.titleId,
            update::installedVersion(builtVersion).ok ? builtVersion : f.version);
        if (!context.empty())
            line += " | " + context;
        line += " | " + osText;
        if (!machine.empty())
            line += " | " + machine;
        line += " | GPU " + (gpu.empty() ? std::string("unknown (no game run on this device yet)") : gpu);
        if (!driver.empty())
            line += " | driver " + driver;
        line += " | last error: " + lastError(f);
        sa_debug::ScrubRules rules = sa_debug::rulesFromEnvironment();
        return sa_debug::scrub(line, rules);
    }

    std::string sizeText(uint64_t bytes) { return core::sizeText(double(bytes)); }

    std::string whenText(double unixTimeValue) { return core::localTime(std::time_t(unixTimeValue), "%Y-%m-%d %H:%M"); }

    std::string issueUrl(const App &app)
    {
        return library::feedbackPage(core::openTitle().id, library::Feedback::Report, app.feedbackRepository());
    }

    bool urlAllowed(const std::string &url)
    {
        return url.rfind(update::kPageHost, 0) == 0 && url.find_first_of(" \t\r\n\"'<>") == std::string::npos;
    }
}
