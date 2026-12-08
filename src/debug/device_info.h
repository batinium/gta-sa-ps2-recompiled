// [sa] The device report (docs/DEBUGGING.md "device.json"): one scrubbed JSON object and one text block describing the machine
// the game runs on - the build, the OS and phone (make, model, SoC, Android API, security patch), the CPU (cores, the mix of
// core types, their top clocks, ABI), memory, the display, the battery and the thermal zones (names and temperatures only), and
// what the graphics driver is and supports (the Vulkan table of src/rhi/vulkan/device_report.cpp, the graphics events: device
// lost, a swapchain or pipeline or shader the driver refused). It goes at the top of every game log (the text), into every
// crash / freeze / bug-capture folder and debug bundle (device.json), and into the launcher's device check report.
//
// What is never in it: serial numbers, IMEI, MAC / IP addresses, accounts, the phone's name or a user's name, paths (file
// names are scrubbed by src/debug/scrub.h), the disc. Only an allow-list of system properties is read.
//
// Any thread; cheap enough for a bug capture (the file reads are a few dozen small /proc and /sys files).
#pragma once

#include <string>

namespace sa_debug::device
{
    // Main thread: reads the window size, refresh rate and safe area now. json() and text() use the last reading, so they can
    // be called from the log writer's thread and a bundle's (the platform layer's window calls are the main thread's).
    void captureDisplay();
    // The whole report as JSON (the graphics part is whatever the renderer has published by now; the battery and thermal
    // readings are taken now).
    std::string json();
    // The block for the top of a log: "device report" and a few lines each for the phone, CPU, memory, display, GPU / driver
    // and its Vulkan features and limits, worked-around features, then the graphics events so far.
    std::string text();
    // json() written to `path`; false when it can't be written.
    bool writeJson(const std::string &path);
    // What a test or the launcher can read without parsing: "Samsung SM-S928B, Android 15 (API 35), Exynos 2400"
    std::string oneLine();
}
