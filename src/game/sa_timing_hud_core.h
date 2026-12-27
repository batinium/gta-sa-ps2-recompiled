// [sa] The HUD's 30 Hz blink counter must preserve its real-frame camera guard. Tested by engine_tick_check.py.
#pragma once

#include <cstdint>
#include <cstring>

namespace gtasa::timing
{
    class HudFrameClock
    {
    public:
        // CHud::Draw reads this marker; its known writer is CIdleCam::Process in camera simulation,
        // outside the HUD's direct call tree. This scope assumes HUD rendering does not update it.
        // Keep equality with the current frame exactly as it was, even when the blink counter wraps.
        HudFrameClock(uint8_t *counter, uint8_t *cameraMarker, uint32_t at30) : m_counter(counter), m_cameraMarker(cameraMarker)
        {
            std::memcpy(&m_real, counter, sizeof(m_real));
            std::memcpy(&m_camera, cameraMarker, sizeof(m_camera));
            const uint32_t shown = (m_real & ~0x3Fu) | (at30 & 0x3Fu);
            const uint32_t camera = m_camera == m_real ? shown : m_camera == shown ? shown ^ 1u : m_camera;
            std::memcpy(counter, &shown, sizeof(shown));
            std::memcpy(cameraMarker, &camera, sizeof(camera));
        }

        ~HudFrameClock()
        {
            std::memcpy(m_cameraMarker, &m_camera, sizeof(m_camera));
            std::memcpy(m_counter, &m_real, sizeof(m_real));
        }

        HudFrameClock(const HudFrameClock &) = delete;
        HudFrameClock &operator=(const HudFrameClock &) = delete;

    private:
        uint8_t *m_counter, *m_cameraMarker;
        uint32_t m_real = 0, m_camera = 0;
    };
}
