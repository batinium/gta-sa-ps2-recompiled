// Convert a completed RHI readback into the top-down, tightly packed RGB used by PNG capture.
#pragma once

#include "rhi/rhi.h"

#include <chrono>
#include <cstdint>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

namespace core::capture
{
    inline bool readbackRgb(const rhi::Readback &r, std::vector<uint8_t> &rgb)
    {
        if (!r.done() || r.failed() || !r.width || !r.height || !r.data())
            return false;
        const size_t width = r.width, height = r.height, pitch = r.rowPitch();
        if (width > SIZE_MAX / 4 || pitch < width * 4 || height > SIZE_MAX / pitch || height > SIZE_MAX / (width * 3))
            return false;
        rgb.resize(width * height * 3);
        const uint8_t *src = r.data();
        for (size_t y = 0; y < height; ++y)
            for (size_t x = 0; x < width; ++x)
            {
                const size_t s = y * pitch + x * 4, d = (y * width + x) * 3;
                rgb[d] = src[s];
                rgb[d + 1] = src[s + 1];
                rgb[d + 2] = src[s + 2];
            }
        return true;
    }
    struct ProblemFrame
    {
        std::vector<uint8_t> rgb;
        std::shared_ptr<rhi::Readback> readback;
        int width = 0, height = 0, slot = -1;
        double ms = 0.0;
    };

    // Keep the original order and press boundary even when a copy fails. Only the writer waits.
    template <typename OnFailure>
    void collectFrames(std::vector<ProblemFrame> &frames, int &before, std::chrono::steady_clock::time_point deadline, OnFailure onFailure)
    {
        std::vector<ProblemFrame> collected;
        int collectedBefore = 0;
        for (size_t i = 0; i < frames.size(); ++i)
        {
            ProblemFrame &f = frames[i];
            while (f.readback && !f.readback->done() && std::chrono::steady_clock::now() < deadline)
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            const bool ready = f.readback && f.readback->done();
            if (ready && readbackRgb(*f.readback, f.rgb))
            {
                f.width = static_cast<int>(f.readback->width);
                f.height = static_cast<int>(f.readback->height);
                if (static_cast<int>(i) < before)
                    ++collectedBefore;
                f.readback.reset();
                collected.push_back(std::move(f));
            }
            else
            {
                onFailure(f, !f.readback ? "could not queue" : !ready ? "timed out" : "copy failed");
                f.readback.reset();
            }
        }
        frames = std::move(collected);
        before = collectedBefore;
    }
}
