// What only a phone's app can answer about its device, as hooks the platform sets and Settings reads (Android: the device
// check, the GPU driver and the last problem's report, from LauncherBridge through JNI). The launcher only shows what the hooks
// say and calls them when a button is pressed; the Java side decides (what the phone can run) and draws the dialogs. A
// desktop sets none, and Settings has no Device section then.
#pragma once

#include <chrono>
#include <functional>
#include <string>
#include "util/str.h"

#include "core/display/gpu_pick.h" // the one GPU classification (shared with the game), headless

namespace launcher::apkupdate { struct Offer; }

namespace launcher::phone
{
    struct DeviceHooks
    {
        std::function<std::string()> summary;     // the check's verdict in one line ("Ready", "Should run: ...", "Not supported: ...")
        std::function<int()> level;               // 0 not checked, 1 fine, 2 works with a workaround, 3 can't run
        std::function<std::string()> driverLine;  // the GPU driver in use, one line
        std::function<void()> check;              // show the check's items (checks first when there is none yet)
        std::function<void()> driver;             // the GPU driver chooser (import, choose, delete)
        std::function<void()> problem;            // the last problem's report, to share
        std::function<std::string()> storageLine; // where the mods are kept: "Phone (12 GB free)" / "SD card (...)" ("" = no such choice)
        std::function<void()> storage;            // the chooser: Phone or SD card (the mods are copied, checked, then switched)
        std::function<std::string()> gpuName;     // the Vulkan name of the GPU the game would use ("" before the check has run)
        std::function<std::string()> blocker;     // when the level is 3: "why\nwhat to do", the check's own words for its first failure
        std::function<bool()> background;         // the app is out of sight (a long job waits then); any thread
        std::function<int()> battery;             // percent, +1000 while charging; -1 unknown
        std::function<bool()> unsupportedChip; // independent of the graphics driver the user selected
    };

    // The update check's one plain GET on a phone (Android: LauncherBridge -> UpdateFetch.java, HttpsURLConnection). The
    // rules (when, which URL, what the answer means) are the shared update_check code's; this only moves the bytes. Called from
    // a thread of the launcher's own, never the UI thread. status 0: no answer. The platform sends no cookie and nothing personal.
    struct UpdateHooks
    {
        std::function<bool(const std::string &url, const std::string &userAgent, const std::string &accept, int &status, std::string &body)> get;
        // Download into the app's private share/phone-update.apk.part, and request the system installer after verification.
        std::function<bool(const apkupdate::Offer &offer, bool changesOnly)> downloadApk;
        std::function<int()> installApk; // 1: installer opened, 2: permission settings opened, 0: refused

    };
    inline UpdateHooks &updateHooksStorage()
    {
        static UpdateHooks hooks;
        return hooks;
    }
    inline void setUpdateHooks(UpdateHooks hooks) { updateHooksStorage() = std::move(hooks); }
    // null when the platform has none (a computer's launcher runs curl itself)
    inline const UpdateHooks *updateHooks()
    {
        const UpdateHooks &h = updateHooksStorage();
        return h.get ? &h : nullptr;
    }

    // Another app of the family on this phone, by its app id ("Other games"). Android only: a computer sets none and opens the page.
    struct AppHooks
    {
        std::function<void(bool settings)> returnToLibrary; // the host owns the catalogue and title selection
        std::function<void()> libraryAccount;
        std::function<std::string(const std::string &)> libraryCommand; // only in the combined app's dedicated library process
        std::function<bool(const std::string &id)> installed;
        std::function<bool(const std::string &id, const std::string &title)> open; // two cities can share a package
    };
    inline AppHooks &appHooksStorage()
    {
        static AppHooks hooks;
        return hooks;
    }
    inline void setAppHooks(AppHooks hooks) { appHooksStorage() = std::move(hooks); }
    inline const AppHooks *appHooks()
    {
        const AppHooks &h = appHooksStorage();
        return h.installed && h.open ? &h : nullptr;
    }

    inline bool libraryHost()
    {
        const auto *host = appHooks();
        return host && host->libraryCommand;
    }

    // [sa] In the combined Android app, Java blocks standalone game updates.
    // The Library can still read the pinned text bulletin through shared HTTPS.
    inline const UpdateHooks *announcementHooks()
    {
        return libraryHost() ? nullptr : updateHooks();
    }

    inline DeviceHooks &deviceHooksStorage()
    {
        static DeviceHooks hooks;
        return hooks;
    }
    inline void setDeviceHooks(DeviceHooks hooks) { deviceHooksStorage() = std::move(hooks); }
    // null when the platform has none
    inline const DeviceHooks *deviceHooks()
    {
        const DeviceHooks &h = deviceHooksStorage();
        return h.summary && h.check ? &h : nullptr;
    }

    // What Home (beside Play) and Setup (before the build) say about the device: its level and, at level 3, the check's own
    // reason and fix. The hooks are calls out of the frame, so they are asked every few seconds and not each frame; a driver
    // that gets installed lifts the warning on a later poll, with no restart. `now` is for tests (tools/readiness_check.py).
    struct DeviceState
    {
        int level = 0; // 0 not checked (or still checking), 1 fine, 2 works with a workaround, 3 can't run
        std::string reason, fix;
        bool unknown = false; // no usable result, including a pending device probe
        bool slow = false; // level 1 or 2 on a GPU class known to be low end: the game may be very slow (Setup says so)
        bool untested = false; // level 1 or 2 on a chip family nobody here has tested (Mali, Xclipse, PowerVR): Setup says so
    };

    inline const DeviceState &deviceState(std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now())
    {
        static DeviceState state;
        static std::chrono::steady_clock::time_point next{};
        if (now < next)
            return state;
        next = now + std::chrono::seconds(4);
        state = {};
        if (const DeviceHooks *device = deviceHooks(); device && device->level)
        {
            state.level = device->level();
            state.unknown = state.level != 3;
            if (state.level == 3 && device->blocker)
            {
                const std::string text = device->blocker();
                const size_t cut = text.find('\n');
                state.reason = text.substr(0, cut);
                if (cut != std::string::npos)
                    state.fix = text.substr(cut + 1);
            }
            else if (state.level == 1 || state.level == 2)
            {
                const std::string gpu = device->gpuName ? device->gpuName() : std::string();
                state.slow = core::profile::isKnownLowEndGpu(gpu); // the rule is C++ (core/display/gpu_pick.cpp), not Java
                state.untested = core::profile::isUntestedPhoneGpu(gpu) || (device->unsupportedChip && device->unsupportedChip());
                state.unknown = !state.untested && sa_util::lowerAscii(gpu).find("adreno") == std::string::npos;
            }
        }
        return state;
    }

    // SA_LAUNCHER_DEVICE_DEMO=0|1|2|3|4 (screenshots, tests): a device check that answers with that level, so a computer shows
    // what a phone shows. Level 3 words are what DeviceCheck.java says for an Adreno 6xx on Vulkan 1.1. 4: a level 2 check
    // on a Mali-G52 MC2 (the slow-phone note); 0 to 3 name a GPU that is not low end.
    inline void installDemoDevice(int demo)
    {
        const int level = demo == 4 ? 2 : demo;
        DeviceHooks hooks;
        hooks.gpuName = [demo] { return std::string(demo == 4 ? "Mali-G52 MC2" : "Adreno (TM) 740"); };
        hooks.summary = [level, demo] { return std::string(demo == 4 ? "Not tested on this chip (Mali-G52 MC2)" : level == 3 ? "Not supported: Vulkan 1.3 (GPU driver)" : level == 2 ? "Should run, 1 warning" : level == 1 ? "Ready" : "Checking..."); };
        hooks.level = [level] { return level; };
        hooks.check = [] {};
        hooks.blocker = [] {
            return std::string("Your GPU driver offers Vulkan 1.1.0; the game needs 1.3 (dynamic rendering, synchronization2).\n"
                               "Try a custom GPU driver (Mesa Turnip; Device > GPU driver), or install a system update.");
        };
        setDeviceHooks(std::move(hooks));
    }
}
