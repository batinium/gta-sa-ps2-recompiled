// Synthetic time and memory only. No recompiled game or graphics device needed.
#include "core/rw/view_window.h"
#include "core/timing/even_pace.h"
#include "core/timing/simulation_clock.h"

#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

int main()
{
    using core::rw::ViewWindow;
    using core::timing::SimulationClock;
    int checked = 0, failed = 0;
    const auto expect = [&](bool valid, const char *why) {
        ++checked;
        if (!valid)
        {
            ++failed;
            std::printf("FAIL %s\n", why);
        }
    };

    SimulationClock clock;
    expect(!clock.started() && clock.sampleNs(0, -1) == 16666666 && clock.started(), "nominal uncapped first step");
    expect(clock.sampleNs(100, 120) == 100, "zero epoch and changed cap");
    expect(clock.sampleNs(90, 120) == 0, "clock rollback");
    expect(clock.sampleNs(2000000090, 120, 2) == 25000000, "two second interruption, clamp before slow motion");
    expect(clock.sampleNs(2000000093, 120, 2) == 1, "stall debt dropped, fractional step truncated");
    expect(clock.sampleNs(2100000000, 120, 0) == 0, "frozen simulation");
    clock.rebase(72000000000);
    expect(clock.sampleNs(72010000000, 120) == 10000000, "resume excludes paused time");
    expect(SimulationClock(30, 25000000).sampleNs(1, -1) == 25000000, "configurable maximum");
    for (unsigned hz : {30u, 60u, 90u, 120u, 144u, 165u, 240u, 1000u})
    {
        SimulationClock regular;
        expect(regular.sampleNs(1, hz) == 1000000000u / hz, "initial capped sample");
        uint64_t elapsed = 0;
        for (unsigned i = 1; i <= hz; ++i)
            elapsed += regular.sampleNs(1 + i * 1000000000ull / hz, hz);
        expect(elapsed == 1000000000u, "one second of measured updates");
    }

    core::timing::EvenPace pace;
    constexpr double rates[]{120, 80, 60};
    expect(!pace.frame(nullptr, 0, 1, 1), "no adaptive levels");
    for (int i = 0; i < 24; ++i)
        pace.frame(rates, 3, 14, 14);
    expect(pace.level() == 2, "adaptive pacing drops to affordable level");
    for (int i = 0; i < 600; ++i)
        pace.frame(rates, 3, 5, 4);
    expect(pace.level() == 0, "adaptive pacing recovers");
    pace.reset();
    expect(pace.busyP80() == 0 && pace.wholeP80() == 0, "history reset");

    std::array<uint8_t, 13> ram{};
    constexpr uint32_t at = 5; // unaligned, ends at memory limit
    const auto camera = [&](float x, float y) {
        const float extents[]{x, y};
        std::memcpy(ram.data() + at, extents, sizeof(extents));
    };
    camera(2, 1.5f);
    const auto original = ram;
    for (float aspect : {4.f / 3, 16.f / 9, 21.f / 9, 32.f / 9, 1.f, 3.f / 4})
    {
        {
            ViewWindow view(ram.data(), ram.size(), at);
            expect(view && view.expandTo(aspect) && !view.expandTo(aspect), "only one override per call");
            float v[2];
            std::memcpy(v, ram.data() + at, sizeof(v));
            expect(std::abs(v[0] / v[1] - aspect) < 1e-6f, "target aspect");
            expect(aspect >= 4.f / 3 ? v[1] == 1.5f : v[0] == 2, "framing on unchanged axis");
        }
        expect(ram == original, "caller vector restored");
    }
    expect(!ViewWindow(nullptr, ram.size(), at) && !ViewWindow(ram.data(), ram.size(), 0) &&
               !ViewWindow(ram.data(), ram.size() - 1, at) && !ViewWindow(ram.data(), 1, at) &&
               !ViewWindow(ram.data(), ram.size(), UINT32_MAX), "bad guest span");
    for (float invalid : {0.f, -1.f, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()})
    {
        camera(2, 1.5f);
        expect(!ViewWindow(ram.data(), ram.size(), at).expandTo(invalid) && ram == original, "invalid target");
        camera(invalid, 1.5f);
        expect(!ViewWindow(ram.data(), ram.size(), at), "invalid width");
        camera(2, invalid);
        expect(!ViewWindow(ram.data(), ram.size(), at), "invalid height");
    }
    camera(1, 1);
    expect(!ViewWindow(ram.data(), ram.size(), at), "square light map excluded");
    expect(bool(ViewWindow(ram.data(), ram.size(), at, 1)), "different native aspect");
    std::printf("port motion: %d checks, %d failures\n", checked, failed);
    return failed != 0;
}
