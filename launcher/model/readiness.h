// Ready to play? What a phone's launcher can know before it hands over to the game: the disc, the game pack, free storage
// and the device check's level (Android: DeviceCheck.java has the Vulkan / Android details and refuses a start itself).
// A verdict in one plain line with the fix. Play is blocked only for what is certain to fail. Pure: no files, no device
// (tools/readiness_check.py); App::play and Home gather the inputs.
#pragma once

#include <cstdint>
#include <string>

namespace launcher::readiness
{
    struct Inputs
    {
        bool discOk = true;
        std::string discProblem; // the disc check's message when not ok ("" = the file is not there)
        bool needsPack = true;
        bool packReady = true;
        std::string packProblem; // the pack's line when not ready
        bool freeKnown = false;
        uint64_t freeBytes = 0;  // on the storage the app writes (saves, logs)
        int deviceLevel = 0;     // phone::DeviceHooks::level: 0 not checked, 1 fine, 2 with workarounds, 3 can't run
    };

    enum class Level
    {
        Ready,
        Warn,   // plays, but something is worth saying
        Failed, // will not work
    };

    struct Verdict
    {
        Level level = Level::Ready;
        bool blocksPlay = false; // App::play stops here (the device's own refusal is the platform's, with its details)
        std::string line;        // empty when ready
    };

    constexpr uint64_t kLowStorage = 500ull * 1000 * 1000;

    Verdict check(const Inputs &in);
}
