// See second_screen.h.
#include "platform/second_screen.h"

#include "imgui.h"

#include <algorithm>
#include <cfloat>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <vector>

#if defined(__ANDROID__)
namespace sa_android
{
    void installSecondScreen(); // src/android/second_screen.cpp
}
#endif

namespace platform::second
{
    namespace
    {
        std::mutex g_mutex;
        std::condition_variable g_letGo;
        Display g_display;
        Host g_host;
        Surface g_pending;       // the newest surface (valid) or none
        bool g_held = false;     // the renderer uses a surface it took
        void *g_heldWindow = nullptr; // with its reference
        struct Touch
        {
            int phase;
            uint64_t finger;
            float x, y;
        };
        std::vector<Touch> g_touches;

        std::atomic<bool> g_present{false}; // g_display.present
        std::atomic<bool> g_changed{false}; // g_pending is news
        std::atomic<bool> g_touched{false}; // g_touches is not empty
        // main thread
        bool g_wanted = false;
        bool g_output = false;
        int g_w = 0, g_h = 0;
        float g_dpi = 160.0f;
        uint64_t g_finger = 0; // the pointer's finger + 1 (0: none)
        uint32_t g_taps = 0;
        int g_scopes = 0;
        float g_menuL = 0.0f, g_menuR = 0.0f; // setMenuArea

        // The system took the finger away: no let-go where it was, which would press what lies there (as platform_sdl3.cpp loseMouseFinger)
        void loseFinger()
        {
            ImGuiIO &io = ImGui::GetIO();
            io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
            io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
            io.AddMouseButtonEvent(0, false);
        }

        void giveBack(void *window)
        {
            if (window && g_host.release)
                g_host.release(window);
        }
    }

    void setDisplay(const Display &d)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (d.present != g_display.present || d.width != g_display.width || d.height != g_display.height || d.builtIn != g_display.builtIn)
            std::fprintf(stderr, "[screen2] %s %dx%d, %.0f dpi%s\n", d.present ? "second display" : "no second display", d.width, d.height, d.dpi,
                         d.present ? (d.builtIn ? ", handheld size" : ", large") : "");
        g_display = d;
        g_present.store(d.present, std::memory_order_release);
    }

    void surfaceReady(void *window, int width, int height, float dpi)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_pending.valid) // replaced before the renderer took it
            giveBack(g_pending.window);
        g_pending = {width > 0 && height > 0, window, width, height, dpi > 10.0f ? dpi : 160.0f};
        if (!g_pending.valid)
            giveBack(window);
        g_changed.store(true, std::memory_order_release);
    }

    void surfaceGone(int waitMs)
    {
        std::unique_lock<std::mutex> lock(g_mutex);
        if (g_pending.valid)
            giveBack(g_pending.window);
        g_pending = Surface{};
        g_changed.store(true, std::memory_order_release);
        g_touches.clear();
        if (!g_letGo.wait_for(lock, std::chrono::milliseconds(waitMs), [] { return !g_held; }))
            std::fprintf(stderr, "[screen2] the renderer still had the surface after %d ms\n", waitMs);
    }

    void touch(int phase, uint64_t finger, float x, float y)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_touches.size() >= 256) // nobody reads them (the game is halted)
            g_touches.clear();
        if (phase == 1 && !g_touches.empty() && g_touches.back().phase == 1 && g_touches.back().finger == finger)
            g_touches.back().x = x, g_touches.back().y = y;
        else
            g_touches.push_back({phase, finger, x, y});
        g_touched.store(true, std::memory_order_release);
    }

    void setHost(const Host &host)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_host = host;
    }

    void installHost()
    {
#if defined(__ANDROID__)
        sa_android::installSecondScreen();
#endif
    }

    Display secondDisplay()
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        return g_display;
    }
    bool displayPresent() { return g_present.load(std::memory_order_relaxed); }

    void want(bool on)
    {
        if (on == g_wanted)
            return;
        g_wanted = on;
        void (*show)(bool) = nullptr;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            show = g_host.show;
        }
        if (show)
            show(on);
    }

    bool surfaceChanged() { return g_changed.load(std::memory_order_relaxed); }

    void released()
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_held)
            giveBack(g_heldWindow);
        g_held = false;
        g_heldWindow = nullptr;
        g_letGo.notify_all();
    }

    Surface takeSurface()
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_changed.store(false, std::memory_order_relaxed);
        const Surface s = g_pending;
        g_pending = Surface{};
        g_held = s.valid;
        g_heldWindow = s.valid ? s.window : nullptr;
        return s;
    }

    void setOutput(bool on, int width, int height, float dpi)
    {
        g_output = on;
        g_w = on ? width : 0;
        g_h = on ? height : 0;
        g_dpi = dpi;
        if (!on && g_finger && ImGui::GetCurrentContext()) // the finger went with its screen
            loseFinger();
        if (!on)
            g_finger = 0;
    }

    bool outputActive() { return g_output; }
    void size(int &width, int &height) { width = g_w, height = g_h; }
    bool secondFingerDown() { return g_finger != 0; }
    uint32_t secondTaps() { return g_taps; }

    void feedTouches()
    {
        if (!g_touched.load(std::memory_order_relaxed))
            return;
        std::vector<Touch> now;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            now.swap(g_touches);
            g_touched.store(false, std::memory_order_relaxed);
        }
        if (!g_output || !ImGui::GetCurrentContext())
            return;
        ImGuiIO &io = ImGui::GetIO();
        for (const Touch &t : now) // the first finger is the pointer, as on the main window (platform_sdl3.cpp fingerEvent)
        {
            if (t.phase == 0 && g_finger == 0)
            {
                g_finger = t.finger + 1;
                ++g_taps;
                io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
                io.AddMousePosEvent(kOriginX + t.x, t.y);
                io.AddMouseButtonEvent(0, true);
            }
            else if (t.finger + 1 == g_finger && t.phase == 3)
            {
                loseFinger();
                g_finger = 0;
            }
            else if (t.finger + 1 == g_finger)
            {
                io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
                io.AddMousePosEvent(kOriginX + t.x, t.y);
                if (t.phase == 2)
                {
                    io.AddMouseButtonEvent(0, false);
                    g_finger = 0;
                }
            }
        }
    }

    Scope::Scope(bool on)
    {
        if (!on || !g_output || !ImGui::GetCurrentContext())
            return;
        m_on = true;
        if (g_scopes++ > 0)
            return; // nested: there already
        // both lists exist with the window's own clip rectangle before the viewport changes
        ImDrawList *lists[2] = {ImGui::GetBackgroundDrawList(), ImGui::GetForegroundDrawList()};
        ImGuiViewport *vp = ImGui::GetMainViewport();
        ImGuiIO &io = ImGui::GetIO();
        const float keep[10] = {vp->Pos.x, vp->Pos.y, vp->Size.x, vp->Size.y, vp->WorkPos.x, vp->WorkPos.y, vp->WorkSize.x, vp->WorkSize.y,
                                io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y};
        std::copy(std::begin(keep), std::end(keep), m_saved);
        const ImVec2 pos(kOriginX, 0.0f), size(static_cast<float>(g_w), static_cast<float>(g_h));
        vp->Pos = vp->WorkPos = pos;
        vp->Size = vp->WorkSize = size;
        io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
        for (ImDrawList *l : lists)
            l->PushClipRect(pos, ImVec2(pos.x + size.x, pos.y + size.y));
    }

    Scope::~Scope()
    {
        if (!m_on || --g_scopes > 0)
            return;
        ImGui::GetBackgroundDrawList()->PopClipRect();
        ImGui::GetForegroundDrawList()->PopClipRect();
        ImGuiViewport *vp = ImGui::GetMainViewport();
        vp->Pos = ImVec2(m_saved[0], m_saved[1]);
        vp->Size = ImVec2(m_saved[2], m_saved[3]);
        vp->WorkPos = ImVec2(m_saved[4], m_saved[5]);
        vp->WorkSize = ImVec2(m_saved[6], m_saved[7]);
        ImGui::GetIO().DisplayFramebufferScale = ImVec2(m_saved[8], m_saved[9]);
    }

    bool inScope() { return g_scopes > 0; }

    UiScreen outputUiScreen()
    {
        UiScreen u;
        u.dpi = g_dpi;
        u.touchDevice = true;
        // a little room at the edges: a bezel or rounded corners
        u.insetL = u.insetR = u.insetT = u.insetB = std::round(std::min(g_w, g_h) * 0.012f);
        if (g_menuR > g_menuL)
            u.insetL = std::max(u.insetL, g_menuL), u.insetR = std::max(u.insetR, static_cast<float>(g_w) - g_menuR);
        return u;
    }

    void setMenuArea(float left, float right) { g_menuL = left, g_menuR = right; }
    int menuScale(int percent) { return percent >= 50 && percent <= 300 ? std::min(percent * 112 / 100, 300) : 112; }

    float outputUiUnit() { return std::max(0.5f, g_dpi / 160.0f); }
}
