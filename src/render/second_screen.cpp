// See second_screen.h.
#include "render/second_screen.h"

#include "platform/second_screen.h"
#include "render/presenter.h"
#include "rhi/rhi.h"
#include "util/env.h"

#include "imgui.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <memory>

namespace present::second
{
    namespace
    {
        namespace ps = platform::second;
        using Clock = std::chrono::steady_clock;
        double msSince(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

        std::unique_ptr<rhi::Texture> g_texture;
        bool g_hasWindow = false; // the device's second output is open
        bool g_fresh = false;     // the texture holds a picture not handed over yet
        Under g_under = nullptr;
        bool (*g_whole)() = nullptr;
        double g_periodMs = 33.0;
        Clock::time_point g_last;
        Stats g_stats;
        uint32_t g_lost = 0;

        // everything of it gone; every menu is back on the window from the next frame's UI on
        void drop()
        {
            ps::setOutput(false, 0, 0, 160.0f);
            if (g_hasWindow)
                device()->closeSecondOutput();
            g_hasWindow = g_fresh = false;
            g_texture.reset();
            ps::released();
        }
    }

    bool supported()
    {
#if defined(__ANDROID__)
        return device() && device()->backend() == rhi::Backend::Vulkan;
#else
        return device() != nullptr; // only the test display is ever there (SA_SECOND_SCREEN, `screen2 plug`)
#endif
    }

    void setUnder(Under under, bool (*whole)()) { g_under = under, g_whole = whole; }
    void setPeriodMs(double ms) { g_periodMs = ms; }
    uint32_t lostCount() { return g_lost; }
    Stats outputStats() { return g_stats; }

    void syncOutput()
    {
        if (!ps::surfaceChanged() || !device())
            return;
        drop();
        const ps::Surface s = ps::takeSurface();
        if (!s.valid)
            return;
        // a test display has no window; SA_SECOND_HEADLESS=1 gives it a swapchain without one (Vulkan)
        std::string why;
        const bool window = s.window || sa_env::is1("SA_SECOND_HEADLESS");
        if (window && !device()->openSecondOutput(s.window, static_cast<uint32_t>(s.width), static_cast<uint32_t>(s.height), why))
        {
            std::fprintf(stderr, "[screen2] not shown on the second display: %s\n", why.c_str());
            ps::released();
            ++g_lost; // its owner closes the window, and asks for another a few times at most
            return;
        }
        g_hasWindow = window;
        rhi::TextureDesc td;
        td.width = static_cast<uint32_t>(s.width);
        td.height = static_cast<uint32_t>(s.height);
        td.usage = rhi::UsageRenderTarget | rhi::UsageSampled;
        td.name = "second screen";
        g_texture = device()->createTexture(td);
        if (!g_texture)
        {
            std::fprintf(stderr, "[screen2] no memory for its picture\n");
            drop();
            return;
        }
        ++g_stats.opened;
        g_last = {};
        ps::setOutput(true, s.width, s.height, s.dpi);
        std::fprintf(stderr, "[screen2] on: %dx%d, %.0f dpi%s\n", s.width, s.height, s.dpi, window ? "" : " (no window)");
    }

    void drawOutput()
    {
        if (!g_texture || !ps::outputActive() || msSince(g_last) < g_periodMs - 4.0) // 4 ms: host frames do not come at exact times
            return;
        if (g_whole && g_last != Clock::time_point{} && !g_whole()) // (a new display's texture holds nothing to keep)
            return;
        const auto t0 = Clock::now();
        g_last = t0;
        rhi::Device &dev = *device();
        rhi::PassDesc pass;
        pass.color = g_texture.get();
        pass.clearColor = true;
        pass.clearRgba[0] = 0x0F / 255.0f, pass.clearRgba[1] = 0x0C / 255.0f, pass.clearRgba[2] = 0x12 / 255.0f; // the menus' own darkest
        pass.name = "second screen";
        dev.beginPass(pass);
        dev.endPass();
        if (g_under)
            g_under(*g_texture);
        if (const ImDrawData *data = ImGui::GetDrawData(); data && data->Valid)
        {
            // the frame's one draw data, seen from the second screen's region: the window's own UI is clipped away
            ImDrawData there = *data;
            int w = 0, h = 0;
            ps::size(w, h);
            there.DisplayPos = ImVec2(ps::kOriginX, 0.0f);
            there.DisplaySize = ImVec2(static_cast<float>(w), static_cast<float>(h));
            there.FramebufferScale = ImVec2(1.0f, 1.0f);
            pass.clearColor = false;
            dev.beginPass(pass);
            drawUi(&there);
            dev.endPass();
        }
        g_fresh = true;
        ++g_stats.drawn;
        g_stats.drawMs += msSince(t0);
    }

    void showOutput()
    {
        if (!g_fresh || !g_hasWindow || !g_texture)
            return;
        const auto t0 = Clock::now();
        switch (device()->showSecondOutput(*g_texture))
        {
        case rhi::Device::SecondShow::Shown:
            ++g_stats.shown;
            g_fresh = false;
            break;
        case rhi::Device::SecondShow::Skipped: // tried again at the next present with the same or a newer picture
            ++g_stats.skipped;
            break;
        case rhi::Device::SecondShow::Lost:
            ++g_lost;
            drop();
            break;
        }
        g_stats.showMs += msSince(t0);
    }

    void closeOutput()
    {
        if (g_texture || g_hasWindow)
            drop();
    }

    bool readOutput(std::vector<uint8_t> &rgb, int &width, int &height)
    {
        if (!g_texture)
            return false;
        width = static_cast<int>(g_texture->desc().width);
        height = static_cast<int>(g_texture->desc().height);
        std::vector<uint8_t> rgba(static_cast<size_t>(width) * height * 4);
        if (!device()->readTexture(*g_texture, 0, 0, g_texture->desc().width, g_texture->desc().height, rgba.data()))
            return false;
        rgb.resize(static_cast<size_t>(width) * height * 3);
        for (size_t i = 0, n = static_cast<size_t>(width) * height; i < n; ++i)
            for (size_t c = 0; c < 3; ++c)
                rgb[i * 3 + c] = rgba[i * 4 + c];
        return true;
    }
}
