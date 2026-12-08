// The report made in C++ (docs/REPORTING.md "On a phone"): a phone has no Python, so this builds the same kind of zip from
// the game's own files with src/debug/bundle.h (scrubbed like tools/bugreport.py: src/debug/scrub.h). A computer uses
// tools/report.py; `GTASALauncher --report-test --native-report` runs this one there, for the test. Nothing is uploaded.
#include "report_plan.h"

#include "core/files.h"
#include "core/text.h"
#include "json.h"
#include "system.h"
#include "tasklog.h"

#include "debug/bundle.h"
#include "debug/scrub.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <iterator>
#include <thread>

#ifdef SA_MODS_ZLIB
#include <zlib.h>
#endif

namespace launcher::report
{
    namespace
    {
        double timeOf(const fs::path &p)
        {
            std::error_code ec;
            const auto t = fs::last_write_time(p, ec);
            if (ec)
                return 0;
            return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count() -
                   std::chrono::duration<double>(fs::file_time_type::clock::now() - t).count();
        }

        // the newest files of a folder (one level), newest first
        std::vector<fs::path> newest(const fs::path &dir, bool (*keep)(const std::string &), size_t limit)
        {
            std::vector<std::pair<double, fs::path>> all;
            std::error_code ec;
            for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
            {
                std::error_code e2;
                if (it->is_regular_file(e2) && keep(core::lowerAscii(core::pathLeaf(it->path()))))
                    all.emplace_back(timeOf(it->path()), it->path());
            }
            std::sort(all.begin(), all.end(), [](const auto &a, const auto &b) { return a.first != b.first ? a.first > b.first : a.second > b.second; });
            std::vector<fs::path> out;
            for (size_t i = 0; i < all.size() && i < limit; ++i)
                out.push_back(all[i].second);
            return out;
        }

        bool deflateRaw(const uint8_t *data, size_t size, std::vector<uint8_t> &out)
        {
#ifdef SA_MODS_ZLIB
            z_stream z{};
            if (deflateInit2(&z, 6, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK)
                return false;
            out.resize(deflateBound(&z, uLong(size)));
            z.next_in = const_cast<Bytef *>(data);
            z.avail_in = uInt(size);
            z.next_out = out.data();
            z.avail_out = uInt(out.size());
            const int rc = ::deflate(&z, Z_FINISH);
            const bool ok = rc == Z_STREAM_END;
            if (ok)
                out.resize(z.total_out);
            deflateEnd(&z);
            return ok;
#else
            (void)data;
            (void)size;
            (void)out;
            return false; // the entries are stored
#endif
        }

        // the launcher's own lines about this device, for the device group
        std::string launcherDevice(const Folders &f)
        {
            std::string t = "The launcher's view of this device (device.json, from the game, is next to it when the game has run here).\n";
            t += "version: " + f.version + "\n";
#if defined(__ANDROID__)
            t += "platform: Android\n";
#elif defined(__APPLE__)
            t += "platform: Apple (iOS or macOS)\n";
#elif defined(_WIN32)
            t += "platform: Windows\n";
#else
            t += "platform: Linux\n";
#endif
            t += "game's data folder present: " + std::string(fs::exists(f.build) ? "yes" : "no") + "\n";
            t += "pack folder present: " + std::string(fs::exists(f.build / "pack") ? "yes" : "no") + "\n";
            return t;
        }
    }

    Result make(const Plan &plan, const Folders &f, const fs::path &outPath)
    {
        Result r;
        std::error_code ec;
        fs::create_directories(f.reports, ec);
        const fs::path out = outPath.empty() ? f.reports / ("report-" + core::localTime(std::time(nullptr), "%Y%m%d-%H%M%S") + ".zip") : outPath;
        const fs::path stage = f.reports / ".stage";
        fs::remove_all(stage, ec);
        fs::create_directories(stage, ec);

        sa_debug::ScrubRules rules = sa_debug::rulesFromEnvironment();
        const std::string ini = core::readTail(f.build / "sa.ini", 1u << 20);
        for (const std::string &iso : sa_debug::isoPathsFromIni(ini))
            rules.isoPaths.push_back(iso);

        std::vector<sa_debug::Item> items;
        auto add = [&](const std::string &name, const fs::path &path, sa_debug::Item::Kind kind) {
            items.push_back({name, pathText(path), kind});
        };
        auto stageText = [&](const std::string &name, const std::string &body) {
            const fs::path p = stage / name;
            std::ofstream(p, std::ios::binary | std::ios::trunc) << body;
            return p;
        };

        if (plan.gameLogs)
        {
            for (const fs::path &p : newest(f.logs, [](const std::string &n) { return core::endsWith(n, ".log"); }, size_t(kGameLogs)))
                add("logs/" + core::pathLeaf(p), p, sa_debug::Item::Text);
            r.inIt.push_back("the game's newest run logs (what it printed, the settings that differ from the defaults)");
        }
        if (plan.taskLogs)
        {
            const std::vector<tasklog::Entry> entries = tasklog::list(f.taskLogs);
            for (size_t i = 0; i < entries.size() && i < size_t(kTaskLogs); ++i)
            {
                const fs::path p = stageText(entries[i].name, tasklog::scrub(core::readTail(entries[i].path, 2u << 20))); // device ids and tokens too
                add("logs/launcher/" + entries[i].name, p, sa_debug::Item::Text);
            }
            r.inIt.push_back("the launcher's newest task logs (what each setup, install or pack printed; device ids and tokens removed)");
        }
        if (plan.crashes)
        {
            const fs::path folder = newestReportFolder(f);
            if (!folder.empty())
            {
                for (sa_debug::Item &it : sa_debug::itemsFromFolder(pathText(folder), "crash/" + core::pathLeaf(folder) + "/"))
                    items.push_back(std::move(it));
                r.inIt.push_back("the newest crash, freeze or F9 capture report (" + core::pathLeaf(folder) + "): the state and its frames");
            }
        }
        if (plan.device)
        {
            if (fs::exists(f.logs / "device.json"))
                add("device.json", f.logs / "device.json", sa_debug::Item::Text);
            for (const char *n : {"last_failure.txt", "launch_state.txt", "driver_fallback.txt"})
                if (fs::exists(f.logs / n))
                    add(std::string("device/") + n, f.logs / n, sa_debug::Item::Text);
            add("device-launcher.txt", stageText("device-launcher.txt", launcherDevice(f)), sa_debug::Item::Text);
            r.inIt.push_back("the device and system: make, model, OS, GPU and driver (no serial numbers, accounts or addresses)");
        }
        if (plan.settings)
        {
            if (fs::exists(f.build / "sa.ini"))
                add("sa.ini", f.build / "sa.ini", sa_debug::Item::Ini);
            if (fs::exists(f.build / "launcher.ini"))
                add("launcher.ini", f.build / "launcher.ini", sa_debug::Item::Ini);
            r.inIt.push_back("the settings (sa.ini, launcher.ini) without the disc's path");
        }
        if (plan.mods)
        {
            std::string list = "Mods folder: names and sizes only (the files themselves are never in a report)\n";
            std::vector<std::string> names;
            for (fs::directory_iterator it(f.mods, ec), end; !ec && it != end; it.increment(ec))
            {
                std::error_code e2;
                const std::string name = core::pathLeaf(it->path());
                if (name.empty() || name[0] == '.')
                    continue;
                uint64_t bytes = 0;
                if (it->is_directory(e2))
                    for (fs::recursive_directory_iterator d(it->path(), e2), dend; !e2 && d != dend && names.size() < 4000; d.increment(e2))
                    {
                        std::error_code e3;
                        if (d->is_regular_file(e3))
                            bytes += uint64_t(d->file_size(e3));
                    }
                else
                    bytes = uint64_t(it->file_size(e2));
                names.push_back(name + (it->is_directory(e2) ? "/" : "") + "  " + std::to_string(bytes) + " bytes");
            }
            std::sort(names.begin(), names.end());
            for (const std::string &n : names)
                list += n + "\n";
            if (names.empty())
                list += "(no mods)\n";
            add("mods.txt", stageText("mods.txt", list), sa_debug::Item::Text);
            r.inIt.push_back("the names of your mods (no mod files)");
        }
        if (plan.notes.find_first_not_of(" \t\r\n") != std::string::npos)
        {
            add("notes.txt", stageText("notes.txt", plan.notes + "\n"), sa_debug::Item::Text);
            r.inIt.push_back("your notes (\"What happened?\")");
        }
        bool pictures = false;
        for (const File &s : plan.screenshots)
            if (s.on)
            {
                add("screenshots/" + s.name, s.path, sa_debug::Item::Binary);
                pictures = true;
            }
        if (pictures)
            r.inIt.push_back("the screenshots you ticked (they show whatever was on the screen)");
        size_t extra = 0;
        if (const File *rec = plan.chosenRecording())
        {
            if (plan.recordingSeparate || rec->bytes > kInZipRecording)
            {
                r.separate.push_back(rec->path);
                r.notes.push_back(rec->name + " is not in the zip (" + sizeText(rec->bytes) + "): it is shared as a file of its own");
            }
            else
            {
                add("recordings/" + rec->name, rec->path, sa_debug::Item::Binary);
                extra = size_t(rec->bytes);
                r.inIt.push_back("the recording you chose (" + rec->name + ")");
            }
        }
        if (plan.saves)
        {
            std::error_code e2;
            for (fs::recursive_directory_iterator it(f.memoryCard, e2), end; !e2 && it != end; it.increment(e2))
            {
                std::error_code e3;
                if (!it->is_regular_file(e3))
                    continue;
                const std::string rel = pathText(fs::relative(it->path(), f.memoryCard, e3));
                add("your-memory-card/" + rel, it->path(), sa_debug::Item::Binary);
            }
            r.withSaves = true;
            r.inIt.push_back("your memory card (saves), because you chose to include it");
        }

        r.summary = summary(f);
        sa_debug::Options opt;
        opt.rules = rules;
        opt.deflate = deflateRaw;
        opt.maxBytes = (100u << 20) + extra;
        opt.title = "GTA San Andreas Recompiled - problem report, made " + core::localTime(std::time(nullptr), "%Y%m%d-%H%M%S");
        opt.intro = r.summary;
        // the bundle names the memory card as "never in it": the saves case is said in the notes below
        // (items named your-memory-card/ pass the same never-list check as anything else: they hold no .mcd files by name)
        const sa_debug::Result made = sa_debug::makeBundle(pathText(out), items, opt);
        fs::remove_all(stage, ec);
        r.ok = made.ok;
        r.error = made.error;
        r.path = out;
        r.size = made.zipBytes;
        for (const auto &e : made.files)
            r.files.emplace_back(e.first, uint64_t(e.second));
        r.notes.insert(r.notes.end(), made.notes.begin(), made.notes.end());
        if (r.withSaves)
            r.notes.push_back("Your memory card IS in it (your-memory-card/), as you chose.");
        r.notInIt = {"your disc image, its executable or any file from it", "the recompiled code and the game binary", "mod files themselves",
                     "your memory card (saves), unless you chose to include it",
                     "your user name and home folder (replaced by <user> and ~ in every text)"};
        // the newest five reports stay (a phone's storage is not for hoarding)
        if (r.ok)
        {
            std::vector<fs::path> zips = newest(f.reports, [](const std::string &n) { return n.rfind("report-", 0) == 0 && core::endsWith(n, ".zip"); }, 100);
            for (size_t i = 5; i < zips.size(); ++i)
                if (zips[i] != out)
                    fs::remove(zips[i], ec);
        }
        return r;
    }

    std::string resultJson(const Result &r)
    {
        std::vector<std::string> contents;
        for (const auto &f : r.files)
            contents.push_back(f.first);
        std::string entries = "[";
        for (size_t i = 0; i < r.files.size(); ++i)
            entries += (i ? ", [" : "[") + jsonQuote(r.files[i].first) + ", " + std::to_string(r.files[i].second) + "]";
        entries += "]";
        std::string o = "{\"result\": \"ok\", \"path\": " + jsonQuote(pathText(r.path)) + ", \"size\": " + std::to_string(r.size) +
                        ", \"files\": " + std::to_string(r.files.size()) + ", \"contents\": " + jsonList(contents) + ", \"entries\": " + entries +
                        ", \"in_it\": " + jsonList(r.inIt) + ", \"not_in_it\": " + jsonList(r.notInIt) +
                        ", \"with_saves\": " + (r.withSaves ? "true" : "false") + ", \"summary\": " + jsonQuote(r.summary) +
                        ", \"notes\": " + jsonList(r.notes) + ", \"native\": true, \"separate\": [";
        for (size_t i = 0; i < r.separate.size(); ++i)
            o += (i ? ", " : "") + jsonQuote(pathText(r.separate[i]));
        return o + "]}";
    }

    // ---- the job ----------------------------------------------------------------------------------------------------
    struct Job::Impl
    {
        std::thread thread;
        std::atomic<bool> done{false};
        Result result;
    };

    Job::~Job()
    {
        if (m)
        {
            if (m->thread.joinable())
                m->thread.join();
            delete m;
        }
    }

    bool Job::start(const Plan &plan, const Folders &f)
    {
        if (m && !m->done)
            return false;
        if (m)
        {
            if (m->thread.joinable())
                m->thread.join();
            delete m;
        }
        m = new Impl;
        Impl *impl = m;
        impl->thread = std::thread([impl, plan, f] {
            impl->result = make(plan, f);
            impl->done = true;
        });
        return true;
    }

    bool Job::running() const { return m && !m->done; }
    bool Job::finished() const { return m && m->done && m->thread.joinable(); }

    Result Job::take()
    {
        Result r;
        if (m && m->thread.joinable())
        {
            m->thread.join();
            r = std::move(m->result);
        }
        return r;
    }
}
