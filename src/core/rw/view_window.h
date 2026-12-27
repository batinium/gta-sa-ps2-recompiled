// [core] RenderWare setters that take a pointer to two floating-point half
// extents. The adapter identifies the gameplay camera and calls its setter
// while this object is alive. A UI, reflection or light-map pass can bypass it.
#pragma once

#include "core/display/aspect.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace core::rw
{
    class ViewWindow
    {
    public:
        ViewWindow(uint8_t *ram, size_t bytes, uint32_t address, float source = display::aspect::kOriginal,
                   float tolerance = 0.001f)
        {
            if (!ram || !address || bytes < sizeof(m_original) || address > bytes - sizeof(m_original))
                return;
            std::memcpy(m_original, ram + address, sizeof(m_original));
            if (!(m_original[0] > 0 && m_original[1] > 0 && source > 0 && std::isfinite(source)))
                return;
            const float ratio = m_original[0] / m_original[1];
            if (std::isfinite(ratio) && std::abs(ratio - source) <= tolerance)
                m_window = ram + address;
        }

        ViewWindow(const ViewWindow &) = delete;
        ViewWindow &operator=(const ViewWindow &) = delete;
        explicit operator bool() const { return m_window != nullptr; }

        // Expand the horizontal field on wider displays and the vertical
        // field on narrower displays. Only the component changed is restored.
        bool expandTo(float target)
        {
            if (!m_window || m_changed >= 0 || !(target > 0 && std::isfinite(target)))
                return false;
            const bool horizontal = target >= m_original[0] / m_original[1];
            const float half = horizontal ? m_original[1] * target : m_original[0] / target;
            if (!(half > 0 && std::isfinite(half)))
                return false;
            m_changed = horizontal ? 0 : 1;
            std::memcpy(m_window + m_changed * sizeof(float), &half, sizeof(half));
            return true;
        }

        ~ViewWindow()
        {
            if (m_changed >= 0)
                std::memcpy(m_window + m_changed * sizeof(float), &m_original[m_changed], sizeof(float));
        }

    private:
        uint8_t *m_window = nullptr;
        float m_original[2]{};
        int m_changed = -1;
    };
}
