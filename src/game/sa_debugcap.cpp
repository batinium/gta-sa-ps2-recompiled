// [sa] See sa_debugcap.h.
#include "game/sa_debugcap.h"

#include "debug/bundle.h"
#include "debug/device_info.h"
#include "core/capture/problem_capture.h"
#include "game/sa_diag.h"
#include "core/capture/record.h"
#include "game/sa_trainer.h"
#include "platform/input_router.h"
#include "platform/platform.h"
#include "platform/share.h"
#include "platform/touch/touch.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "util/settings_rows.h"
#include "util/u8path.h"
#include "util/file_io.h" // sa_util::readTail
#include "util/clock.h"
#include "ui/menu_touch.h"
#include "ui/overlay_exit.h"
#include "ui/settings_menu.h" // pagesCovered
#include "ui/theme.h"

#include "imgui.h"
#include "ui/gametext.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace gtasa::debugcap
{
    namespace
    {
        constexpr int kKeepZips = 5; // debug-*.zip next to the captures: the newest few

        using sa_util::pathOf; // UTF-8 text <-> path (util/u8path.h)
        using sa_util::u8;

        enum class State
        {
            Idle,
            Capturing, // the bug capture is being written (frames, state.txt)
            Bundling,  // the zip is being made
        };

        struct Result
        {
            bool ok = false;
            std::string folder, zip, error, summary;
            size_t files = 0, bytes = 0;
            std::vector<std::string> notes;
        };

        // main thread
        State g_state = State::Idle;
        bool g_popup = false;
        Result g_last;
        std::string g_marker; // taken at the press
        double g_pressedAt = 0.0;
        int g_category = 5; // [sa] Report a problem: "Other" until the player says
        std::string g_note;
        constexpr double kFreshCaptureS = 300.0; // makeReport bundles the last capture when it is younger than this
        // any thread
        std::mutex g_mutex;
        std::vector<Result> g_done;                       // finished, to be taken by the main thread's frame()
        std::vector<ps2control::Reply> g_waiting;         // `debugcap now` commands answered when the zip is done
        std::string g_lastZip;                            // under g_mutex

        double now()
        {
            return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        }

        // what the tester should know about the moment: when, and where in the recording in progress (if any) to look
        std::string markerText()
        {
            std::string m = "GTA San Andreas Recompiled - debug capture marker\n";
            m += "pressed: " + sa_clock::localStamp("%Y-%m-%d %H:%M:%S %z") + "\n";
            m += "recording: " + core::record::statusText() + "\n";
            m += "frames: the ones just before the press are frame_000 on (frames.txt says which are before / after)\n";
            m += "note: a screen recording running at the time (docs/RECORDING.md) shows the same moment; its length so far is above\n";
            return m;
        }

        void push(Result r)
        {
            std::vector<ps2control::Reply> replies;
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                replies.swap(g_waiting);
                if (r.ok)
                    g_lastZip = r.zip;
                g_done.push_back(r);
            }
            for (ps2control::Reply &reply : replies)
                reply(r.ok ? "ok " + r.zip + " files=" + std::to_string(r.files) + " bytes=" + std::to_string(r.bytes)
                           : "error " + r.error);
        }

        void pruneZips(const fs::path &root)
        {
            std::error_code ec;
            std::vector<fs::path> zips;
            for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec))
            {
                const std::string name = u8(it->path().filename());
                if (name.rfind("debug-", 0) == 0 && it->path().extension() == ".zip")
                    zips.push_back(it->path());
            }
            std::sort(zips.begin(), zips.end());
            while (zips.size() > static_cast<size_t>(kKeepZips))
            {
                fs::remove(zips.front(), ec);
                zips.erase(zips.begin());
            }
        }

        // worker thread: the bug capture's folder + the run's log, sa.ini and the phone's failure files -> the zip
        void bundle(std::string folder, std::string marker, std::string reportText)
        {
            Result r;
            r.folder = folder;
            const fs::path dir = pathOf(folder);
            try
            {
                {
                    std::ofstream(dir / "marker.txt", std::ios::binary) << marker;
                    std::ofstream(dir / "category.txt", std::ios::binary) << reportText; // [sa] Report a problem
                    std::string log;
                    for (const std::string &line : diag::tailLines(4000))
                        log += line + "\n";
                    std::ofstream(dir / "log.txt", std::ios::binary) << log;
                }
                std::vector<sa_debug::Item> items = sa_debug::itemsFromFolder(folder);
                sa_debug::Options opt;
                opt.rules = sa_debug::rulesFromEnvironment();
                opt.deflate = &platform::deflateRaw;
                opt.title = "GTA San Andreas Recompiled - debug capture";
                // sa.ini (the iso= line dropped) and the newest run log's end
                const fs::path ini = settings::iniPath();
                if (!ini.empty() && fs::is_regular_file(ini))
                {
                    for (const std::string &iso : sa_debug::isoPathsFromIni(sa_util::readTail(ini, 8u << 20)))
                        opt.rules.isoPaths.push_back(iso);
                    items.push_back({"sa.ini", u8(ini), sa_debug::Item::Ini});
                }
                const fs::path logs = pathOf(diag::reportsRoot()) / "logs";
                std::error_code ec;
                std::vector<fs::path> runLogs;
                for (fs::directory_iterator it(logs, ec), end; !ec && it != end; it.increment(ec))
                {
                    const std::string name = u8(it->path().filename());
                    if (name.rfind("game-", 0) == 0 && it->path().extension() == ".log")
                        runLogs.push_back(it->path());
                }
                std::sort(runLogs.begin(), runLogs.end());
                if (!runLogs.empty())
                    items.push_back({"run-log.txt", u8(runLogs.back()), sa_debug::Item::Text});
                for (const char *name : {"last_failure.txt", "launch_state", "driver_fallback.txt"}) // the phone's launcher side
                    if (fs::is_regular_file(logs / name, ec))
                        items.push_back({std::string("launcher/") + name + (std::string(name).find('.') == std::string::npos ? ".txt" : ""),
                                         u8(logs / name), sa_debug::Item::Text});
                const fs::path root = dir.parent_path();
                r.zip = u8(root / ("debug-" + u8(dir.filename()) + ".zip"));
                const sa_debug::Result made = sa_debug::makeBundle(r.zip, items, opt);
                r.ok = made.ok;
                r.error = made.error;
                r.files = made.files.size();
                r.bytes = made.zipBytes;
                r.notes = made.notes;
                size_t pictures = 0;
                for (const auto &f : made.files)
                    pictures += f.first.size() > 4 && f.first.compare(f.first.size() - 4, 4, ".png") == 0;
                r.summary = std::to_string(pictures) + " screenshots, the log's end, state.txt, device.json, sa.ini";
                if (r.ok)
                    pruneZips(root);
            }
            catch (const std::exception &e)
            {
                r.ok = false;
                r.error = std::string("making the zip failed: ") + e.what();
            }
            if (r.ok)
                std::fprintf(stderr, "[debugcap] %s (%zu files, %.1f MB)\n", r.zip.c_str(), r.files, static_cast<double>(r.bytes) / 1048576.0);
            else
                std::fprintf(stderr, "[debugcap] failed: %s\n", r.error.c_str());
            push(std::move(r));
        }

        using sa_debug::megabytesText; // debug/bundle.h
        // main thread: the window offering Share / Close
        void drawPopup()
        {
            static bool wasOpen = false;
            if (g_popup && !wasOpen)
                ui::overlay::swallow(); // [exit] the press that opened it is not its close
            wasOpen = g_popup;
            if (!g_popup || !ImGui::GetCurrentContext() || ui::pagesCovered()) // the settings or the button editor are over it
                return;
            // [exit] Esc, B / Circle and Start close it, like every overlay (ui/overlay_exit.h)
            if (ui::overlay::keys().any())
            {
                g_popup = wasOpen = false;
                ui::overlay::closed();
                return;
            }
            const ImGuiIO &io = ImGui::GetIO();
            const float em = ImGui::GetFontSize();
            const float unit = touch::touchPrimary() ? touch::uiUnit() : 0.0f;
            const float button = std::max(2.4f * em, 36.0f * unit); // a finger needs about 8 mm
            const float width = std::min(io.DisplaySize.x * 0.9f, 30.0f * em);
            ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
            ImGui::SetNextWindowSize(ImVec2(width, 0.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(em, em));
            if (ImGui::Begin("##debugcap", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                                           ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize))
            {
                // [exit] the header's X like every overlay's (ui/menu_touch.h headerButtons), the title on its left
                namespace tm = ui::touchmenu;
                const float headH = std::max(ImGui::GetTextLineHeightWithSpacing() * 1.6f, tm::touchMode() ? tm::targetSize() + 6.0f : 0.0f);
                const ImVec2 wp = ImGui::GetWindowPos();
                ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (headH - ImGui::GetTextLineHeight()) * 0.5f);
                ImGui::TextUnformatted(g_last.ok ? "Debug capture saved" : "The debug capture could not be saved");
                {
                    static tm::Gesture gesture;
                    tm::Rect backR, closeR;
                    tm::headerButtons(wp.x, wp.y + em, wp.x + width, headH, false, ui::theme::palette().accent, backR, closeR);
                    tm::feed(gesture, tm::pointer());
                    if (gesture.tapped() && closeR.contains(gesture.downX(), gesture.downY()))
                    {
                        g_popup = wasOpen = false;
                        ui::overlay::closed();
                    }
                }
                ImGui::SetCursorPosY(em + headH + 4.0f);
                ImGui::Separator();
                ImGui::PushTextWrapPos(0.0f);
                if (g_last.ok)
                {
                    const std::string name = u8(pathOf(g_last.zip).filename());
                    ImGui::Text("%s (%s)", name.c_str(), megabytesText(g_last.bytes).c_str());
                    ImGui::TextDisabled("%s. Nothing was uploaded. Names and file locations are scrubbed.", g_last.summary.c_str());
                    if (!platform::shareIsSheet())
                        ImGui::TextDisabled("%s", g_last.zip.c_str());
                }
                else
                    ImGui::TextWrapped("%s", g_last.error.c_str());
                ImGui::PopTextWrapPos();
                ImGui::Spacing();
                const float half = (width - 3.0f * em) * 0.5f;
                if (g_last.ok && ImGui::Button(platform::shareIsSheet() ? "Share" : "Show in folder", ImVec2(half, button)))
                    shareLast();
                if (g_last.ok)
                    ImGui::SameLine();
                if (ImGui::Button("Close", ImVec2(g_last.ok ? half : -1.0f, button)))
                    g_popup = false;
            }
            ImGui::End();
            ImGui::PopStyleVar();
        }
    }

    namespace
    {
        // the text of category.txt: what the player says it is (no names; the bundle scrubs it like the rest)
        std::string reportTextNow()
        {
            std::string s = "GTA San Andreas Recompiled - problem report\n";
            s += std::string("category: ") + reportCategoryName(g_category) + "\n";
            s += "note: " + (g_note.empty() ? std::string("(none)") : g_note) + "\n";
            s += "when: " + sa_clock::localStamp("%Y-%m-%d %H:%M:%S %z") + "\n";
            return s;
        }

        // reuse: bundle the last capture when it is fresh (the F9 key's, the first step's); else capture first
        void begin(bool reuse)
        {
            if (g_state != State::Idle)
            {
                trainer::showToast("A debug capture is already being saved");
                return;
            }
            g_popup = false;
            g_marker = markerText();
            g_pressedAt = now();
            const std::string marker = g_marker, text = reportTextNow();
            double age = 0.0;
            const std::string last = reuse ? core::capture::lastCapture(age) : std::string();
            std::error_code ec;
            if (!last.empty() && age < kFreshCaptureS && fs::is_directory(pathOf(last), ec))
            {
                g_state = State::Bundling;
                trainer::showToast("Making the report from the capture taken " + std::to_string(static_cast<int>(age)) + " s ago...");
                std::thread(bundle, last, marker + "capture: taken " + std::to_string(static_cast<int>(age)) + " s before the report was made\n", text).detach();
                return;
            }
            g_state = State::Capturing;
            trainer::showToast("Debug capture: saving...");
            const bool started = core::capture::captureNow([marker, text](const std::string &folder, const std::string &error) {
                if (!folder.empty())
                {
                    std::thread(bundle, folder, marker, text).detach(); // the zip: off the writer's thread
                    return;
                }
                Result r;
                r.error = error.empty() ? "the capture could not be saved" : error;
                push(std::move(r));
            });
            (void)started;
        }
    }

    void capture() { begin(false); }
    void makeReport() { begin(true); }
    bool workInProgress() { return g_state != State::Idle; }

    void captureOnly()
    {
        if (g_state != State::Idle)
        {
            trainer::showToast("A debug capture is already being saved");
            return;
        }
        trainer::showToast("Capture: saving...");
        core::capture::captureNow([](const std::string &folder, const std::string &error) {
            if (!folder.empty())
                return; // bugshot's own toast names it ("Captured to ...")
            Result r;
            r.error = error.empty() ? "the capture could not be saved" : error;
            push(std::move(r));
        });
    }

    const char *reportCategoryName(int c)
    {
        static const char *const names[kCategories] = {"Picture glitch", "Crash or freeze", "Sound", "Mod problem", "Controls", "Other"};
        return names[c < 0 || c >= kCategories ? kCategories - 1 : c];
    }
    void setCategory(int c) { g_category = c < 0 || c >= kCategories ? kCategories - 1 : c; }
    int category() { return g_category; }
    void setNote(const std::string &note)
    {
        g_note = note.substr(0, 400);
        for (char &c : g_note)
            if (c == '\n' || c == '\r')
                c = ' ';
    }

    std::string captureStatus()
    {
        if (g_state == State::Capturing)
            return "Capturing ...";
        if (g_state == State::Bundling)
            return "Making the zip ...";
        double age = 0.0;
        const std::string last = core::capture::lastCapture(age);
        if (last.empty())
            return "No capture yet this run (the bug capture key, or Capture now)";
        return "Last capture: " + std::to_string(static_cast<int>(age)) + " s ago" + (age >= kFreshCaptureS ? " (older than 5 minutes: the report takes a new one)" : "");
    }

    std::string summaryText()
    {
        const std::string zip = lastBundle();
        std::string s = std::string("GTA San Andreas Recompiled problem: ") + reportCategoryName(g_category);
        if (!g_note.empty())
            s += " - " + g_note;
        if (!zip.empty())
            s += "\nreport: " + u8(pathOf(zip).filename());
        return s;
    }

    void shareLast()
    {
        const std::string zip = lastBundle();
        if (zip.empty())
        {
            trainer::showToast("No debug capture yet: press the Debug button first");
            return;
        }
        if (ps2control::hiddenMode()) // a test run opens nothing on the screen
        {
            std::fprintf(stderr, "[debugcap] share (hidden run: not opened): %s\n", zip.c_str());
            return;
        }
        const platform::ShareResult r = platform::shareFiles({zip}, "application/zip", "GTA San Andreas Recompiled: debug capture");
        trainer::showToast(r.message, 6.0f);
    }

    bool popupOpen() { return g_popup; }

    std::string lastBundle()
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        return g_lastZip;
    }

    void frame()
    {
        if (input::takeRequest(input::Request::Debug))
            capture();
        std::vector<Result> done;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            done.swap(g_done);
        }
        for (Result &r : done)
        {
            g_state = State::Idle;
            g_last = r;
            g_popup = true;
            trainer::showToast(r.ok ? "Debug capture saved: " + u8(pathOf(r.zip).filename()) : "Debug capture failed: " + r.error, 6.0f);
        }
        touch::setDebugButton(settings::value("debug.button") != 0);
        drawPopup();
    }

    void registerSettings()
    {
        const settings::Rows rows{"Expert", "Debug capture"};
        rows.toggle("debug.button", "Debug button",
                    "Shows a bug button that saves a report as one zip. Nothing is uploaded.",
                    0, "SA_DEBUG_BUTTON", [](int v) { touch::setDebugButton(v != 0); });

        settings::Spec s = rows.spec(
            "debug.capture", "Save a debug capture",
            "Saves screenshots, the log and device info as one zip.",
            settings::Type::Action);
        s.button = "Capture now";
        s.helpExtra = [] {
            const std::string zip = lastBundle();
            return zip.empty() ? std::string() : ui::gametext::tagged("Last: {0}", {u8(pathOf(zip).filename())});
        };
        s.onChange = [](int) { capture(); };
        settings::add(s);

        const bool sheet = platform::shareIsSheet();
        s = rows.spec("debug.share", sheet ? "Share the last debug capture" : "Show the last debug capture",
                      sheet ? "Opens the system's share sheet with the last debug zip: send it to the person who asked for it."
                            : "Opens the folder with the last debug zip and copies its path.",
                      settings::Type::Action);
        s.button = sheet ? "Share" : "Show in folder";
        s.onChange = [](int) { shareLast(); };
        settings::add(s);
    }

    void install()
    {
        ui::overlay::declare({"debugcap", [] { return g_popup; }, [] { g_popup = true; }, [] { g_popup = false; }, nullptr});
        // debugcap [now|share|close|status]
        //   now     a debug capture; answered when the zip is made: "ok <zip> files=<n> bytes=<n>" or "error <why>"
        //   share   the system's way (a hidden run opens nothing and says so in the log)
        //   close   the window
        //   status  "ok state=<idle|capturing|bundling> popup=<0|1> button=<0|1> last=<zip or ->"
        ps2control::addCommand("debugcap", [](const std::string &args, ps2control::Reply reply) {
            if (args == "now")
            {
                if (g_state != State::Idle)
                    return reply("error busy: a debug capture is already being saved");
                {
                    std::lock_guard<std::mutex> lock(g_mutex);
                    g_waiting.push_back(std::move(reply));
                }
                capture();
                return;
            }
            if (args == "share")
            {
                shareLast();
                return reply(lastBundle().empty() ? "error no debug capture yet" : "ok " + lastBundle());
            }
            if (args == "close")
            {
                g_popup = false;
                return reply("ok");
            }
            if (args.empty() || args == "status")
            {
                const std::string zip = lastBundle();
                return reply(std::string("ok state=") + (g_state == State::Idle ? "idle" : g_state == State::Capturing ? "capturing" : "bundling") +
                             " popup=" + (g_popup ? "1" : "0") + " button=" + (settings::value("debug.button") ? "1" : "0") +
                             " last=" + (zip.empty() ? "-" : zip));
            }
            reply("error usage: debugcap [now|share|close|status]");
        });
    }
}
