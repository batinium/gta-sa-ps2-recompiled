// F9's readback collector, with padded rows and fake asynchronous GPU results. No renderer or game.
#include "core/capture/problem_frames.h"

#include <atomic>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace
{
    struct Fake final : rhi::Readback
    {
        std::atomic<bool> ready{true};
        bool error = false;
        uint32_t pitch = 12;
        std::vector<uint8_t> pixels{1, 2, 3, 255, 4, 5, 6, 255, 99, 99, 99, 99,
                                    7, 8, 9, 255, 10, 11, 12, 255, 99, 99, 99, 99};
        Fake() { width = 2; height = 2; }
        bool done() const override { return ready.load(); }
        bool failed() const override { return error; }
        const uint8_t *data() const override { return pixels.empty() ? nullptr : pixels.data(); }
        uint32_t rowPitch() const override { return pitch; }
    };

    int failures = 0;
    void check(bool ok, const char *what)
    {
        if (!ok)
        {
            std::printf("FAIL %s\n", what);
            ++failures;
        }
    }

    core::capture::ProblemFrame frame(int slot, double ms, const std::shared_ptr<Fake> &readback)
    {
        core::capture::ProblemFrame f;
        f.slot = slot;
        f.ms = ms;
        f.readback = readback;
        return f;
    }
}

int main()
{
    auto good = std::make_shared<Fake>();
    std::vector<uint8_t> rgb;
    check(core::capture::readbackRgb(*good, rgb) &&
          rgb == std::vector<uint8_t>({1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12}),
          "top-down RGB excludes alpha and row padding");
    auto bad = std::make_shared<Fake>();
    bad->error = true;
    check(!core::capture::readbackRgb(*bad, rgb), "failed copy is rejected");
    auto shortRow = std::make_shared<Fake>();
    shortRow->pitch = 7;
    check(!core::capture::readbackRgb(*shortRow, rgb), "short row is rejected");
    auto noData = std::make_shared<Fake>();
    noData->pixels.clear();
    check(!core::capture::readbackRgb(*noData, rgb), "missing data is rejected");

    auto pending = std::make_shared<Fake>();
    pending->ready.store(false);
    check(!core::capture::readbackRgb(*pending, rgb), "unfinished copy is not read");
    std::vector<core::capture::ProblemFrame> frames{
        frame(8, -30, pending), frame(9, -20, bad), frame(1, -10, good),
        frame(2, 0, nullptr), frame(3, 10, good)
    };
    int before = 3;
    std::vector<std::string> errors;
    std::thread complete([pending] {
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
        pending->ready.store(true);
    });
    core::capture::collectFrames(frames, before, std::chrono::steady_clock::now() + std::chrono::seconds(2),
        [&](const core::capture::ProblemFrame &f, const char *why) { errors.push_back(std::to_string(f.slot) + ": " + why); });
    complete.join();
    check(frames.size() == 3 && frames[0].slot == 8 && frames[1].slot == 1 && frames[2].slot == 3 &&
          frames[0].ms == -30 && frames[2].ms == 10, "completed frames retain original order and times");
    check(before == 2 && errors == std::vector<std::string>({"9: copy failed", "2: could not queue"}),
          "failed slots are reported and press boundary follows retained frames");
    auto never = std::make_shared<Fake>();
    never->ready.store(false);
    std::weak_ptr<Fake> abandoned = never;
    frames = {frame(4, 20, never)};
    never.reset();
    before = 0;
    errors.clear();
    core::capture::collectFrames(frames, before, std::chrono::steady_clock::time_point::min(),
        [&](const core::capture::ProblemFrame &f, const char *why) { errors.push_back(std::to_string(f.slot) + ": " + why); });
    check(frames.empty() && errors == std::vector<std::string>({"4: timed out"}), "unfinished copies have a bounded wait");
    check(abandoned.expired(), "a timed-out result is released without waiting on the GPU");
    std::printf("bugshot readback: %s\n", failures ? "FAIL" : "ok");
    return failures ? 1 : 0;
}
