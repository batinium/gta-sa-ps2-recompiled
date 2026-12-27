// [android] The GPU's time a frame for the frame rate strip (ui/stats_bar.h) and the log's frame line every 30 s
// (docs/ANDROID.md "The numbers behind the frame rate strip"). A few atomics a frame; the GPU time only while one of the two asks for it.
#pragma once

namespace sa_android
{
    // Main thread, once per host frame (platform::beginFrame): a presented frame.
    void noteHostFrame();
    // The Vulkan RHI, once per finished frame while gpuTimingWanted(): the GPU's time from the frame's first command to
    // its last (timestamps), in ms.
    void noteGpuFrameMs(double ms);
    bool gpuTimingWanted();
    // The strip asks for the GPU's time, and what it was over the last half second (-1: not known)
    void wantGpuFrameMs(bool on);
    double gpuFrameMs();
}
