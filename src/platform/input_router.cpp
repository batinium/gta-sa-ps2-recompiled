// See input_router.h.
#include "platform/input_router.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>

namespace input
{
    namespace
    {
        constexpr int kSources = static_cast<int>(Source::Count);
        std::mutex g_padMutex;
        VirtualPad g_pads[kSources];
        std::atomic<bool> g_injected{false};

        std::atomic<bool> g_bindSet{false};
        std::atomic<uint32_t> g_bind[16]{};

        std::mutex g_lookMutex;
        float g_lookX = 0.0f, g_lookY = 0.0f;

        std::atomic<bool> g_requests[static_cast<int>(Request::Count)]{};
    }

    void setVirtualPad(Source source, const VirtualPad &pad)
    {
        const int s = static_cast<int>(source);
        if (s < 0 || s >= kSources)
            return;
        VirtualPad p = pad;
        p.buttons &= (1u << platform::GAMEPAD_BUTTON_COUNT) - 1u;
        for (int a = 0; a < platform::AXIS_COUNT; ++a)
            p.axes[a] = std::clamp(p.axes[a], a >= platform::AXIS_LEFT_TRIGGER ? 0.0f : -1.0f, 1.0f);
        if (!p.on)
            p = VirtualPad{};
        std::lock_guard<std::mutex> lock(g_padMutex);
        g_pads[s] = p;
    }

    VirtualPad virtualPad()
    {
        VirtualPad out;
        std::lock_guard<std::mutex> lock(g_padMutex);
        for (const VirtualPad &p : g_pads)
        {
            if (!p.on)
                continue;
            out.on = true;
            out.buttons |= p.buttons;
            for (int a = 0; a < platform::AXIS_COUNT; ++a)
                if (std::fabs(p.axes[a]) > std::fabs(out.axes[a]))
                    out.axes[a] = p.axes[a];
        }
        return out;
    }

    void setVirtualPadBindings(const uint32_t map[16])
    {
        for (int i = 0; i < 16; ++i)
            g_bind[i].store(map[i], std::memory_order_relaxed);
        g_bindSet.store(true, std::memory_order_release);
    }

    VirtualPad virtualPadBound()
    {
        VirtualPad p = virtualPad();
        if (!p.on || !g_bindSet.load(std::memory_order_acquire))
            return p;
        uint32_t in = p.buttons;
        if (p.axes[platform::AXIS_LEFT_TRIGGER] > 0.5f)
            in |= 1u << 14;
        if (p.axes[platform::AXIS_RIGHT_TRIGGER] > 0.5f)
            in |= 1u << 15;
        uint32_t out = 0;
        for (int i = 0; i < 16; ++i)
            if (in >> i & 1u)
                out |= g_bind[i].load(std::memory_order_relaxed);
        p.buttons = out & ((1u << platform::GAMEPAD_BUTTON_COUNT) - 1u);
        p.axes[platform::AXIS_LEFT_TRIGGER] = out >> 14 & 1u ? 1.0f : 0.0f;
        p.axes[platform::AXIS_RIGHT_TRIGGER] = out >> 15 & 1u ? 1.0f : 0.0f;
        return p;
    }

    void setVirtualPadInjected(bool injected) { g_injected.store(injected, std::memory_order_relaxed); }
    bool virtualPadInjected() { return g_injected.load(std::memory_order_relaxed); }

    void addLook(float dx, float dy)
    {
        std::lock_guard<std::mutex> lock(g_lookMutex);
        g_lookX += dx;
        g_lookY += dy;
    }

    bool takeLook(float &dx, float &dy)
    {
        std::lock_guard<std::mutex> lock(g_lookMutex);
        dx = g_lookX;
        dy = g_lookY;
        g_lookX = g_lookY = 0.0f;
        return dx != 0.0f || dy != 0.0f;
    }

    void request(Request r) { g_requests[static_cast<int>(r)].store(true, std::memory_order_relaxed); }
    bool takeRequest(Request r) { return g_requests[static_cast<int>(r)].exchange(false, std::memory_order_relaxed); }
}
