// [android] No unexplained black screen (docs/ANDROID.md "Device support"): what the renderer is doing, which GPU and
// driver it uses, whether a frame has been shown; when the graphics can't start (no usable Vulkan device, no swapchain,
// the device lost) or nothing is shown for too long, a message with the reason, a report the launcher can share
// (files/logs/last_failure.txt) and a clean end of the game's process instead of a black screen.
//
// In the platform library (sa_platform, Android only): the Vulkan RHI and the presenter call it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace sa_android
{
    // The renderer's current step ("creating the Vulkan device", "first frame" ...): a string literal. Any thread.
    void noteRendererStep(const char *step);
    const char *rendererStep();

    // The GPU and driver in use, once the device is chosen; what the renderer does without (an optional feature it
    // works around: "no push descriptors: descriptor sets"). For the reports.
    void noteGpu(const std::string &description);
    void noteDegraded(const std::string &what);

    // Every presented frame (the Vulkan present). The first one marks the start as good for the launcher
    // (files/logs/launch_state: "shown"), which is how a custom GPU driver that crashes the game is noticed.
    void notePresented();
    uint64_t presentedFrames();

    // The graphics could not start, or were lost: the reason in the log and in files/logs/last_failure.txt, a message
    // box saying it (Share report / Close), then the game's process ends. Never returns.
    [[noreturn]] void rendererFailed(const std::string &what, const std::string &why);

    // A start that fails outside the graphics (the game pack, the disc, the game itself giving up) comes back to the
    // launcher with a reason too: the same report, no message box of its own. gameEnded writes one for a non-zero exit
    // that nothing else has reported, with the last log line that reads like an error (noteErrorLine).
    void startFailed(const std::string &what, const std::string &why);
    void gameEnded(int code);
    void noteErrorLine(const char *line, size_t n);

    // The driver refused a pipeline: parts of the picture may be missing or black. The game goes on; the launcher says
    // so when it is back.
    void pipelineRefused(const std::string &name, const char *result);

    // Once, when the game starts: no frame presented within SA_BLACK_SCREEN_WATCHDOG seconds (default 45, 0 off; time
    // spent in the background not counted) -> a message box with what is known (GPU, driver, the renderer's last step):
    // Share report (ends the game, the launcher shares it) or Keep waiting.
    void startBlackScreenWatchdog();
}
