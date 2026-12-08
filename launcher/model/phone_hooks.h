// What only a phone's app can answer about its device, as hooks the platform sets and Settings reads (Android: the device
// check, the GPU driver and the last problem's report, from LauncherBridge through JNI). The launcher only shows what the hooks
// say and calls them when a button is pressed; the Java side decides (what the phone can run) and draws the dialogs. A
// desktop sets none, and Settings has no Device section then.
#pragma once

#include <functional>
#include <string>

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
    };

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
}
