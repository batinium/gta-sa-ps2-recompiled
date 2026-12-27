// [sa] One passive Barrel Roll failure retained for an F9 capture on the results screen.
#pragma once

#include <cstdint>
#include <optional>

namespace gtasa::timing::schoolflight
{
    struct FlightSample
    {
        uint64_t ns;
        uint32_t ms;
        float pos[3], vel[3], frontZ, rightZ, upZ, gas, health;
        int16_t lx, ly, cross, square, l2, r2;
    };

    struct SchoolSample
    {
        uint64_t ns;
        uint32_t pc;
        int32_t phase, done, failed;
        float forward, reverse;
        const char *event = "sample";
    };

    struct Failure
    {
        SchoolSample school;
        FlightSample flight;
        int32_t firstRing;
        uint32_t model;
        bool aircraft;
    };

    inline bool matchesAssignment(const uint8_t *code, uint16_t local, uint8_t value)
    {
        return code[0] == 6u && code[1] == 0u && code[2] == 3u &&
               (code[3] | code[4] << 8) == local && code[5] == 4u && code[6] == value;
    }

    // Access is serialized by the flight history mutex. Age comes from the capture's clock.
    class LastFailure
    {
    public:
        struct View
        {
            const Failure &failure;
            uint64_t ageNs;
        };

        explicit LastFailure(bool enabled) : m_enabled(enabled) {}

        bool enabled() const { return m_enabled; }

        void retain(const Failure &failure)
        {
            if (m_enabled)
                m_failure = failure;
        }

        void reset() { m_failure.reset(); }

        std::optional<View> view(uint64_t nowNs) const
        {
            if (!m_failure || nowNs < m_failure->school.ns)
                return {};
            return View{*m_failure, nowNs - m_failure->school.ns};
        }

    private:
        const bool m_enabled;
        std::optional<Failure> m_failure;
    };
}
