// See presenter.h.
#include "render/presenter.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "platform/platform.h"
#include "render/crt.h" // [sa] docs/SETTINGS.md "CRT filter"
#include "render/backend_choice.h" // [sa] a renderer the build or the PC cannot use: the default runs and says so once
#include "render/gs_shaders.h"
#include "render/ui_renderer.h"
#include "render/second_screen.h" // [sa] docs/ANDROID.md "A second screen"
#include "render/upscaler.h" // [sa] docs/UPSCALING.md
#include "rhi/rhi.h"
#include "rhi/present_log.h"

#if defined(__ANDROID__)
#include "android/device_status.h" // [android] the graphics failing to start: a message and a report, not a black screen
#endif

#include "imgui.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <cstdlib>
#include <string>

namespace present
{
    namespace
    {
        struct Params
        {
            float rect[4];  // NDC left, top, right, bottom
            float uvMax[2];
            float pad[2];
        };

        std::unique_ptr<rhi::Device> g_device;
        std::unique_ptr<rhi::Pipeline> g_pipeline;
        std::unique_ptr<rhi::Buffer> g_params;
        std::unique_ptr<rhi::Sampler> g_nearest, g_linear;
        std::unique_ptr<rhi::Texture> g_captureTarget;
        std::unique_ptr<rhi::Texture> g_lumaTarget; // frameLuma
        std::vector<std::unique_ptr<rhi::Texture>> g_kept; // [sa] keep() / readKept(): the bug capture's frames on the GPU
        std::unique_ptr<rhi::Texture> g_grabTarget;  // [sa] grab(): the recording's frames
        const void *g_captureHidden[2] = {nullptr, nullptr}; // [sa] setCaptureHiddenList: slot 0 the recording indicator, slot 1 the sign-in box
        std::vector<uint8_t> g_captureRgba;

        // [sa] mirrorPicture(): what a mod script asked for last, and when (steady clock, ns)
        std::atomic<int> g_mirror{0};
        std::atomic<int64_t> g_mirrorAt{0};
        // the flags asked for (1, 2; 4: the renderer mirrored the picture already) while they are fresh, else 0
        int mirrorAsked()
        {
            const int flags = g_mirror.load(std::memory_order_relaxed);
            if (!flags)
                return 0;
            const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
            return now - g_mirrorAt.load(std::memory_order_relaxed) < 250'000'000 ? flags : 0;
        }
        int mirrored() { return mirrorAsked() & 4 ? 0 : mirrorAsked() & 3; } // [bully] the quad turned here
        bool mirrorOn() { return mirrorAsked() != 0; }                         // [bully] the upscaler and the CRT filter step aside

        // the RGB bytes of the width x height RGBA read back into g_captureRgba
        void captureRgb(int width, int height, std::vector<uint8_t> &rgb)
        {
            rgb.resize(static_cast<size_t>(width) * height * 3);
            for (size_t i = 0, n = static_cast<size_t>(width) * height; i < n; ++i)
            {
                rgb[i * 3 + 0] = g_captureRgba[i * 4 + 0];
                rgb[i * 3 + 1] = g_captureRgba[i * 4 + 1];
                rgb[i * 3 + 2] = g_captureRgba[i * 4 + 2];
            }
        }
        // Dear ImGui: the backend's own renderer (D3D11) or render::UiRenderer through the RHI (Vulkan)
        std::unique_ptr<render::UiRenderer> g_ui;
        uint32_t g_surfaceGeneration = 0; // [android] platform::surfaceGeneration last seen

        void uiRender(ImDrawData *data)
        {
            if (g_ui)
                g_ui->render(data);
            else
                g_device->uiRender(data);
        }

        std::atomic<float> g_displayAspect{4.0f / 3.0f};
        std::atomic<bool> g_menusWide{false}; // [sa] setMenusWide
        int g_backendSetting = -1; // rhi::Backend; -1: the default
        int g_frameGenSetting = 0; // [sa] P3: setDlssFrameGen (0 off, 2..4)
        uint32_t g_reflexLimitUs = 0; // [sa] P3: setReflexFrameLimitUs, given to the device when it is made
        void (*g_uiBetween)(bool) = nullptr; // [sa] setUiBetweenPictures
        std::unique_ptr<rhi::Texture> g_fgHudless, g_fgUi; // [sa] P3: DLSS-G's HUD-less picture and UI, the back buffer's size
        int g_gpuSetting = 0;      // an rhi::Gpu id (0: the fastest card)
        int g_reflexSetting = 0;   // [sa] setReflexMode: 0 Off, 1 On, 2 On + Boost
        bool g_lowLatencySetting = false; // [sa] setLowLatency

        // [sa] The Vulkan renderer on a Windows build with Streamline, and the chosen (else the fastest) card is NVIDIA's: Reflex can run
        bool reflexCard(rhi::Backend backend, int gpuId)
        {
#if defined(SA_HAVE_STREAMLINE)
            if (backend != rhi::Backend::Vulkan)
                return false;
            const std::vector<rhi::Gpu> gpus = rhi::listGpus();
            const rhi::Gpu *pick = gpus.empty() ? nullptr : &gpus.front();
            for (const rhi::Gpu &g : gpus)
                if (gpuId > 0 && g.id == gpuId)
                    pick = &g;
            return pick && pick->vendorId == 0x10DEu; // NVIDIA's PCI vendor id
#else
            (void)backend, (void)gpuId;
            return false;
#endif
        }

        // [sa] the chosen renderer could not be used and the default runs instead: why (empty: nothing refused), and the line said
        // once (log, the F2 graphics events, a toast in the game). The setting in sa.ini is never changed by it
        std::string g_refusedWhy, g_fallbackNote;

        rhi::Backend chooseBackend()
        {
            rhi::Backend b = rhi::defaultBackend();
            if (const char *env = sa_env::nonEmpty("SA_RHI"))
            {
                if (!rhi::backendFromName(env, b))
                    std::fprintf(stderr, "[present] SA_RHI=%s not understood (d3d11, vulkan, metal or null)\n", env);
            }
            else if (g_backendSetting >= 0)
                b = static_cast<rhi::Backend>(g_backendSetting);
            const rhi::Backend fallback = rhi::defaultBackend();
            // (g_refusedWhy stays empty on a run forced with SA_RHI: its failure shows instead of hiding behind another renderer)
            const render::backend_choice::Choice c = render::backend_choice::pickRenderer(b == fallback, rhi::backendBuilt(b), g_refusedWhy,
                                                                                    rhi::backendName(b), rhi::backendName(fallback));
            if (c.useDefault)
            {
                if (g_fallbackNote.empty()) // once, however often this is asked
                {
                    g_fallbackNote = c.note;
                    std::fprintf(stderr, "[present] %s\n", c.note.c_str());
                    rhi::noteGpuEvent("renderer", c.note);
                }
                b = fallback;
            }
            return b;
        }

        // [sa] docs/UPSCALING.md: before the target's pass, the upscaler's first stage for the picture's place in a
        // targetWidth x targetHeight target (render/upscaler.h). Off, or the picture not enlarged: nothing (up.texture null)
        void prepareUpscale(const Picture &picture, int srcWidth, int srcHeight, float aspect, int targetWidth, int targetHeight,
                            float frameAspect, int slot, render::upscale::Prepared &up, int &upX, int &upY)
        {
            up = render::upscale::Prepared{};
            if (render::upscale::kind() == rhi::UpscalerKind::None || mirrorOn() || !picture.texture || srcWidth <= 0 || srcHeight <= 0 ||
                targetWidth <= 0 || targetHeight <= 0 || aspect <= 0.0f)
                return;
            float x0 = 0.0f, y0 = 0.0f, w = 0.0f, h = 0.0f;
            fitRect(aspect, frameAspect, static_cast<float>(targetWidth), static_cast<float>(targetHeight), x0, y0, w, h);
            // whole pixels: the upscaled picture is drawn 1:1
            upX = static_cast<int>(std::lround(x0));
            upY = static_cast<int>(std::lround(y0));
            const int ow = std::min(static_cast<int>(std::lround(w)), targetWidth - upX);
            const int oh = std::min(static_cast<int>(std::lround(h)), targetHeight - upY);
            render::upscale::prepare(*g_device, *picture.texture, srcWidth, srcHeight, ow, oh, slot, up);
        }

        // The bound pass's target is targetWidth x targetHeight; the src region is shown at display aspect `aspect`
        // inside the game's frame (fitRect). [sa] `up` (prepareUpscale) set: the upscaled picture instead, 1:1 at (upX, upY)
        void drawPicture(const Picture &picture, int srcWidth, int srcHeight, float aspect, int targetWidth, int targetHeight,
                         float frameAspect = 0.0f, const render::upscale::Prepared *up = nullptr, int upX = 0, int upY = 0)
        {
            if (!picture.texture || srcWidth <= 0 || srcHeight <= 0 || targetWidth <= 0 || targetHeight <= 0 || aspect <= 0.0f)
                return;
            if (up && up->texture)
            {
                render::upscale::draw(*g_device, *up, upX, upY, targetWidth, targetHeight);
                return;
            }
            float x0 = 0.0f, y0 = 0.0f, w = 0.0f, h = 0.0f;
            fitRect(aspect, frameAspect, static_cast<float>(targetWidth), static_cast<float>(targetHeight), x0, y0, w, h);
            auto ndcX = [&](float px) { return px / targetWidth * 2.0f - 1.0f; };
            auto ndcY = [&](float py) { return 1.0f - py / targetHeight * 2.0f; };
            const rhi::TextureDesc &td = picture.texture->desc();
            const int mirror = mirrored(); // [sa] the quad's corners swapped: the picture's left edge drawn at the right
            const float left = ndcX(mirror & 1 ? x0 + w : x0), right = ndcX(mirror & 1 ? x0 : x0 + w);
            const float top = ndcY(mirror & 2 ? y0 + h : y0), bottom = ndcY(mirror & 2 ? y0 : y0 + h);
            const Params params{{left, top, right, bottom},
                                {static_cast<float>(srcWidth) / td.width, static_cast<float>(srcHeight) / td.height},
                                {0.0f, 0.0f}};
            g_device->updateBuffer(*g_params, &params, sizeof(params));
            g_device->setPipeline(*g_pipeline);
            g_device->setConstants(0, *g_params);
            g_device->setTexture(0, picture.texture.get(), picture.linear ? g_linear.get() : g_nearest.get());
            g_device->draw(4);
            g_device->setTexture(0, nullptr, nullptr);
        }

        // [sa] The CRT filter (render/crt.h), before the target's pass: what it has to read and where it goes. Off: source.texture is
        // null and nothing runs. An upscaled picture (sharpened and its HUD added as it is drawn) is put together in `slot` first
        render::crt::Source prepareCrt(const Picture &picture, int srcWidth, int srcHeight, float aspect, int targetWidth, int targetHeight,
                                       float frameAspect, const render::upscale::Prepared &up, int upX, int upY, render::crt::Slot slot)
        {
            render::crt::Source s;
            if (!render::crt::filterActive() || mirrorOn() || !picture.texture || srcWidth <= 0 || srcHeight <= 0 || targetWidth <= 0 || targetHeight <= 0 ||
                aspect <= 0.0f || !render::crt::pipelineReady(*g_device))
                return s;
            s.window = slot == render::crt::kWindow;
            if (!up.texture)
            {
                s.texture = picture.texture.get();
                s.u1 = static_cast<float>(srcWidth) / s.texture->desc().width;
                s.v1 = static_cast<float>(srcHeight) / s.texture->desc().height;
                fitRect(aspect, frameAspect, static_cast<float>(targetWidth), static_cast<float>(targetHeight), s.x, s.y, s.w, s.h);
                return s;
            }
            rhi::Texture *whole = render::crt::filterTarget(*g_device, slot, up.width, up.height);
            if (!whole)
                return s;
            rhi::PassDesc pass;
            pass.color = whole;
            pass.clearColor = true;
            pass.name = "crt source";
            g_device->beginPass(pass);
            render::upscale::draw(*g_device, up, 0, 0, up.width, up.height);
            g_device->endPass();
            s.texture = whole;
            s.x = static_cast<float>(upX), s.y = static_cast<float>(upY);
            s.w = static_cast<float>(up.width), s.h = static_cast<float>(up.height);
            return s;
        }
    }

    namespace
    {
        // [sa] why frame generation got no inputs: calls of frameGenTargets, and how each ended (the `upscale` reply's fg_diag)
        struct FgDiag
        {
            uint64_t calls = 0, notLoaded = 0, noPicture = 0, noInputs = 0, noTextures = 0, noHudless = 0, ok = 0;
            int lastW = 0, lastH = 0;
        } g_fgDiag;
    }

    std::string frameGenDiag()
    {
        char b[160];
        std::snprintf(b, sizeof(b), "calls:%llu,not_loaded:%llu,no_picture:%llu,no_inputs:%llu,no_textures:%llu,no_hudless:%llu,ok:%llu,out:%dx%d",
                      static_cast<unsigned long long>(g_fgDiag.calls), static_cast<unsigned long long>(g_fgDiag.notLoaded),
                      static_cast<unsigned long long>(g_fgDiag.noPicture), static_cast<unsigned long long>(g_fgDiag.noInputs),
                      static_cast<unsigned long long>(g_fgDiag.noTextures), static_cast<unsigned long long>(g_fgDiag.noHudless),
                      static_cast<unsigned long long>(g_fgDiag.ok), g_fgDiag.lastW,
                      g_fgDiag.lastH);
        return b;
    }

    namespace
    {
        // [sa] P3: DLSS Frame Generation's inputs at the back buffer's size: the picture without the HUD (the upscaled HUD-less
        // picture where it is placed in the window) and the UI with alpha (the game's HUD pass and the Dear ImGui menus over
        // transparent black), then handed to the device with the depth / motion of this frame's picture. Without DLSS-G
        // loaded: nothing runs. No 3D picture this frame (a menu, a loading screen): none, generation pauses. [sa] Any upscaler:
        // with none (Off, or a picture shown at its size) the HUD-less picture is drawn as the window draws the picture
        // (drawPicture) and the HUD pass alone makes the UI (render::upscale::frameGenPlain)
        void frameGenTargets(const render::upscale::Prepared &up, int upX, int upY, int w, int h, const Picture &picture, int srcWidth,
                             int srcHeight, float aspect, float frameAspect, const render::crt::Source &crt)
        {
            // [sa] M1: asked again when the multiplier or the device changes (MetalFX is "loaded" while it is on; DLSS-G once)
            static const rhi::Device *checked = nullptr;
            static int checkedFor = -1;
            static bool loaded = false;
            if (checked != g_device.get() || checkedFor != g_frameGenSetting)
            {
                checked = g_device.get();
                checkedFor = g_frameGenSetting;
                loaded = g_device->frameGenStatus().loaded;
            }
            ++g_fgDiag.calls;
            g_fgDiag.lastW = w, g_fgDiag.lastH = h;
            if (!loaded)
            {
                ++g_fgDiag.notLoaded;
                return;
            }
            rhi::FrameGenInputs fi;
            render::upscale::Prepared plain; // [sa] no upscale ran: the HUD pass of the picture as it is shown
            int plainX = 0, plainY = 0;
            if (!up.texture && picture.texture && w > 0 && h > 0 && aspect > 0.0f)
            {
                float x0 = 0.0f, y0 = 0.0f, fw = 0.0f, fh = 0.0f;
                fitRect(aspect, frameAspect, static_cast<float>(w), static_cast<float>(h), x0, y0, fw, fh);
                plainX = static_cast<int>(std::lround(x0)), plainY = static_cast<int>(std::lround(y0));
                if (!render::upscale::frameGenPlain(*g_device, *picture.texture, srcWidth, srcHeight, static_cast<int>(std::lround(fw)),
                                                    static_cast<int>(std::lround(fh)), plain))
                    plain.width = 0;
            }
            const bool havePicture = (up.texture || plain.width) && w > 0 && h > 0;
            if (!havePicture || !render::upscale::frameGenInputs(fi))
            {
                ++(havePicture ? g_fgDiag.noInputs : g_fgDiag.noPicture);
                g_device->frameGenInputs(nullptr);
                return;
            }
            // [sa] M1: the HUD, the text and the menus are only kept out of the interpolated picture when the GS renderer handed over the
            // picture as it was before the HUD (up.hudless / plain.hudless). Without it the whole picture, HUD in it, would be
            // interpolated (radar map and digits warped, outlines smeared): no generated picture for that frame instead
            if (g_device->backend() == rhi::Backend::Metal && !(up.texture ? (up.hud && up.hudless) : (plain.hud && plain.hudless)))
            {
                ++g_fgDiag.noHudless;
                static uint64_t lastLogged = 0;
                if (g_fgDiag.noHudless == 1 || g_fgDiag.noHudless - lastLogged >= 600)
                {
                    lastLogged = g_fgDiag.noHudless;
                    std::fprintf(stderr, "[present] frame generation: no HUD-less picture for %llu frames (the HUD would be interpolated): not generated\n",
                                 static_cast<unsigned long long>(g_fgDiag.noHudless));
                }
                g_device->frameGenInputs(nullptr);
                return;
            }
            for (std::unique_ptr<rhi::Texture> *t : {&g_fgHudless, &g_fgUi})
                if (!*t || (*t)->desc().width != static_cast<uint32_t>(w) || (*t)->desc().height != static_cast<uint32_t>(h))
                {
                    rhi::TextureDesc td;
                    td.width = static_cast<uint32_t>(w), td.height = static_cast<uint32_t>(h);
                    td.usage = rhi::UsageRenderTarget | rhi::UsageSampled;
                    td.name = t == &g_fgHudless ? "framegen hudless" : "framegen ui";
                    *t = g_device->createTexture(td);
                }
            if (!g_fgHudless || !g_fgUi)
            {
                ++g_fgDiag.noTextures;
                g_device->frameGenInputs(nullptr);
                return;
            }
            render::upscale::Prepared noHud = up;
            noHud.skipHud = true;
            rhi::PassDesc pass;
            pass.color = g_fgHudless.get();
            pass.clearColor = true;
            pass.name = "framegen hudless";
            g_device->beginPass(pass);
            if (up.texture)
                render::upscale::draw(*g_device, noHud, upX, upY, w, h);
            else // the picture before its HUD where the window shows the picture (the picture itself without a HUD-less copy)
            {
                Picture hudless = picture;
                if (plain.hudless)
                    hudless.texture = std::shared_ptr<rhi::Texture>(std::shared_ptr<rhi::Texture>(), plain.hudless); // not owned
                drawPicture(hudless, srcWidth, srcHeight, aspect, w, h, frameAspect);
            }
            g_device->endPass();
            rhi::Texture *hudlessShown = g_fgHudless.get();
            if (crt.texture) // [sa] the CRT filter: the generator gets the pictures as the window shows them, the HUD on its own from both
            {
                render::crt::Source less = crt; // the HUD-less picture above, at its place in the window
                less.texture = g_fgHudless.get();
                less.u0 = crt.x / w, less.v0 = crt.y / h, less.u1 = (crt.x + crt.w) / w, less.v1 = (crt.y + crt.h) / h;
                rhi::Texture *lessOut = render::crt::filterTarget(*g_device, render::crt::kHudless, w, h);
                rhi::Texture *fullOut = render::crt::filterTarget(*g_device, render::crt::kFull, w, h);
                if (!lessOut || !fullOut)
                {
                    ++g_fgDiag.noTextures;
                    g_device->frameGenInputs(nullptr);
                    return;
                }
                for (const bool full : {false, true})
                {
                    pass.color = full ? fullOut : lessOut;
                    pass.name = "framegen crt";
                    g_device->beginPass(pass);
                    render::crt::draw(*g_device, full ? crt : less, w, h);
                    g_device->endPass();
                }
                hudlessShown = lessOut;
            }
            pass.color = g_fgUi.get();
            pass.clearRgba[3] = 0.0f; // transparent: 0 where there is no UI
            pass.name = "framegen ui";
            g_device->beginPass(pass);
            if (crt.texture)
            {
                render::upscale::Prepared shown; // 1:1 in the window: where the two filtered pictures differ
                shown.hud = render::crt::filterTarget(*g_device, render::crt::kFull, w, h);
                shown.hudless = hudlessShown;
                shown.width = shown.hudW = w, shown.height = shown.hudH = h;
                if (up.texture ? up.hudless != nullptr : plain.hudless != nullptr)
                    render::upscale::drawHud(*g_device, shown, 0, 0, w, h);
            }
            else if (up.texture)
                render::upscale::drawHud(*g_device, up, upX, upY, w, h);
            else
                render::upscale::drawHud(*g_device, plain, plainX, plainY, w, h);
            if (g_uiBetween)
                g_uiBetween(true);
            uiRender(ImGui::GetDrawData());
            if (g_uiBetween)
                g_uiBetween(false);
            g_device->endPass();
            fi.color = hudlessShown;
            fi.hud = g_fgUi.get();
            ++g_fgDiag.ok;
            g_device->frameGenInputs(&fi);
        }
    }

    void setUiBetweenPictures(void (*move)(bool between)) { g_uiBetween = move; }

    void setBackend(int backend) { g_backendSetting = backend; }

    void setDlssFrameGen(int multiplier) // [sa] P3
    {
        g_frameGenSetting = multiplier >= 2 ? std::min(multiplier, 4) : 0;
        if (g_device)
            g_device->setFrameGenMultiplier(g_frameGenSetting);
    }

    rhi::FrameGenStatus dlssFrameGenStatus() { return g_device ? g_device->frameGenStatus() : rhi::FrameGenStatus{}; }

    bool frameGenAvailable() // [sa] M1
    {
        return g_device && g_device->backend() == rhi::Backend::Metal && g_device->frameGenStatus().maxMultiplier >= 2;
    }

    void setReflexFrameLimitUs(uint32_t us)
    {
        g_reflexLimitUs = us;
        if (g_device)
            g_device->setFrameLimitUs(us);
    }

    void setFrameGenHold(bool hold)
    {
        if (!g_device)
            return;
        if (g_device->backend() == rhi::Backend::Vulkan)
            g_device->setFrameGenHold(hold); // DLSS-G: mode off, the swapchain stays as the setting made it
        else
            g_device->setFrameGenMultiplier(hold ? 0 : g_frameGenSetting); // MetalFX: the multiplier in use
    }

    // [sa] NVIDIA Reflex / "Low latency" (docs/UPSCALING.md "Frame generation, the way shipping games do it")
    void setReflexMode(int mode)
    {
        g_reflexSetting = std::clamp(mode, 0, 2);
        if (g_device)
            g_device->setReflexMode(g_reflexSetting);
    }
    void latencyMark(rhi::LatencyMark mark)
    {
        if (g_device) // any thread: the game thread's markers; the device ignores them without Reflex
            g_device->latencyMark(mark);
    }
    bool latencyAvailable() { return g_device && g_device->latencyAvailable(); }
    void setLowLatency(bool on)
    {
        g_lowLatencySetting = on;
        if (g_device)
            g_device->setLowLatency(on);
    }

    void setGpu(int id) { g_gpuSetting = id; }

    int backend() { return static_cast<int>(g_device ? g_device->backend() : chooseBackend()); } // dup-ok: the real one; the other is a headless check's stand-in (tests/bully_settings)

    bool backendNeedsVulkanWindow() { return chooseBackend() == rhi::Backend::Vulkan; } // dup-ok: the real one; the other is a headless check's stand-in (tests/bully_settings)

    // [sa] The Vulkan renderer could not start (the window could not be made for it: no Vulkan loader; or the device was
    // refused): true when another renderer is there to take over, which chooseBackend then answers. SA_RHI=vulkan is not hidden.
    bool vulkanRefused(const std::string &why)
    {
        if (chooseBackend() != rhi::Backend::Vulkan || sa_env::nonEmpty("SA_RHI") || rhi::defaultBackend() == rhi::Backend::Vulkan)
            return false;
        if (g_refusedWhy.empty())
            g_refusedWhy = why.empty() ? "no reason given" : why;
        return chooseBackend() != rhi::Backend::Vulkan;
    }

    std::string fallbackNote() { return g_fallbackNote; }

    // [sa] sa.ini asks for a renderer this build does not have, and the setting is not registered (a one-renderer build): say so too
    void noteRequestedBackend(int backend)
    {
        if (backend >= 0)
            g_backendSetting = backend;
        (void)chooseBackend();
    }

    bool init(int width, int height)
    {
        rhi::DeviceDesc desc;
        desc.backend = chooseBackend();
        desc.gpu = g_gpuSetting;
        desc.nativeWindow = platform::nativeWindow();
        desc.vulkan.instanceExtensions = platform::vulkanInstanceExtensions;
        desc.vulkan.createSurface = platform::vulkanCreateSurface;
        desc.vulkan.setFrameRate = platform::setWindowFrameRate; // [android] frame generation (LSFG)
        desc.offscreen = platform::windowHidden() && !platform::windowHeld();
        // [sa] DLSS (docs/UPSCALING.md "DLSS"): Streamline must be loaded before the Vulkan instance, so only when DLSS is the
        // upscaler at the start (sa.ini / SA_UPSCALE=10), or SA_DLSS_PRELOAD=1 (tests: `upscale dlss` later in the run); the
        // backend ignores it where it has no Streamline
        // [sa] Reflex is its own setting (display.reflex, default On): the Reflex plugin loads with DLSS Super Resolution alone, or with
        // no DLSS at all, when the Vulkan renderer runs on an NVIDIA card (the markers are what Reflex needs). Nothing is loaded on any
        // other card. SA_REFLEX=0 (the setting Off) loads nothing unless DLSS / frame generation asks for it.
        const bool reflexNeeded = g_reflexSetting > 0 && reflexCard(desc.backend, g_gpuSetting);
        desc.streamline = render::upscale::kind() == rhi::UpscalerKind::Dlss || g_frameGenSetting >= 2 || sa_env::is1("SA_DLSS_PRELOAD") || reflexNeeded;
        desc.dlssFrameGen = desc.streamline ? g_frameGenSetting : 0; // [sa] P3: DLSS Frame Generation (setDlssFrameGen before init)
        desc.reflexMode = desc.streamline ? g_reflexSetting : 0;
        // [sa] SA_FG_PRELOAD=1: DLSS-G loaded with frame generation off, so it can be switched on while playing (no restart). Off by
        // default: with DLSS-G loaded the swapchain is Streamline's (6 buffers) even while it generates nothing.
        desc.dlssFrameGenPreload = desc.streamline && reflexCard(desc.backend, g_gpuSetting) && sa_env::is1("SA_FG_PRELOAD");
        if (desc.backend == rhi::Backend::Metal && !desc.offscreen)
            desc.metalLayer = platform::metalLayer();
        desc.width = static_cast<uint32_t>(std::max(width, 1));
        desc.height = static_cast<uint32_t>(std::max(height, 1));
        // the API's validation layer: D3D11 debug layer (Graphics Tools), Vulkan's Khronos layer
        desc.debug = sa_env::isNonEmpty("PS2X_RHI_DEBUG") ? sa_env::nonZero("PS2X_RHI_DEBUG") : sa_env::nonZero("PS2X_D3D_DEBUG");
        std::string error;
        g_device = rhi::createDevice(desc, error);
        if (!g_device && desc.backend == rhi::Backend::Vulkan && vulkanRefused(error)) // [sa] the default renderer takes over
        {
            std::fprintf(stderr, "[present] Vulkan: %s\n", error.c_str());
            desc.backend = chooseBackend();
            desc.streamline = false, desc.dlssFrameGen = 0, desc.reflexMode = 0, desc.dlssFrameGenPreload = false;
            error.clear();
            g_device = rhi::createDevice(desc, error);
        }
        if (!g_device)
        {
            std::fprintf(stderr, "[present] %s: %s\n", rhi::backendName(desc.backend), error.c_str());
#if defined(__ANDROID__)
            sa_android::rendererFailed("The graphics could not start", std::string(rhi::backendName(desc.backend)) + ": " + error);
#endif
            return false;
        }
        std::fprintf(stderr, "[present] %s on %s\n", rhi::backendName(g_device->backend()), g_device->adapterName().c_str());
        if (g_reflexLimitUs) // [sa] P3: the frame cap set before the device existed
            g_device->setFrameLimitUs(g_reflexLimitUs);
        if (g_frameGenSetting >= 2 && g_device->backend() == rhi::Backend::Metal) // [sa] M1: MetalFX frame generation chosen before the device
            g_device->setFrameGenMultiplier(g_frameGenSetting);
        if (g_lowLatencySetting) // [sa] "Low latency" chosen before the device existed
            g_device->setLowLatency(true);
        rhi::setDeviceReport({rhi::backendName(g_device->backend()), g_device->adapterName(), "", ""}); // [sa] docs/DEBUGGING.md

        const render::GsShaders &shaders = render::gsShaders(g_device->backend());
        rhi::PipelineDesc pd;
        pd.vertex = shaders.presentVS;
        pd.pixel = shaders.presentPS;
        pd.topology = rhi::Topology::TriangleStrip;
        // alpha-blended over black, as raylib's DrawTexturePro did
        pd.blend.enable = true;
        pd.blend.srcColor = pd.blend.srcAlpha = rhi::BlendFactor::SrcAlpha;
        pd.blend.dstColor = pd.blend.dstAlpha = rhi::BlendFactor::InvSrcAlpha;
        pd.name = "present";
        g_pipeline = g_device->createPipeline(pd);
        g_params = g_device->createBuffer({sizeof(Params), rhi::BufferUsage::Constant, true, "present params"});
        g_nearest = g_device->createSampler({rhi::Filter::Nearest, rhi::Wrap::Clamp, rhi::Wrap::Clamp});
        g_linear = g_device->createSampler({rhi::Filter::Linear, rhi::Wrap::Clamp, rhi::Wrap::Clamp});
        if (!g_pipeline || !g_params || !g_nearest || !g_linear)
        {
            std::fprintf(stderr, "[present] could not create the present pipeline\n");
#if defined(__ANDROID__)
            sa_android::rendererFailed("The graphics could not start", "the GPU driver refused the present pipeline (" +
                                                                         g_device->adapterName() + ")");
#endif
            return false;
        }
        if (!g_device->uiInit())
        {
            g_ui = std::make_unique<render::UiRenderer>();
            if (!g_ui->init(*g_device))
            {
                std::fprintf(stderr, "[present] Dear ImGui renderer failed\n");
                g_ui.reset();
            }
        }
        return true;
    }

    void shutdown()
    {
        second::closeOutput(); // [sa]
        render::upscale::shutdown(); // [sa]
        render::crt::shutdown(); // [sa]
        g_fgHudless.reset(), g_fgUi.reset(); // [sa] P3
        if (g_ui)
            g_ui->shutdown();
        g_ui.reset();
        g_captureTarget.reset();
        g_kept.clear();
        g_lumaTarget.reset();
        g_pipeline.reset();
        g_params.reset();
        g_nearest.reset();
        g_linear.reset();
        g_device.reset();
    }

    rhi::Device *device() { return g_device.get(); }
    void drawUi(void *imDrawData) { uiRender(static_cast<ImDrawData *>(imDrawData)); }

    Picture createPicture(int width, int height, bool linear)
    {
        Picture p;
        rhi::TextureDesc desc;
        desc.width = static_cast<uint32_t>(std::max(width, 1));
        desc.height = static_cast<uint32_t>(std::max(height, 1));
        desc.usage = rhi::UsageSampled | rhi::UsageDynamic;
        desc.name = "picture";
        p.texture = g_device->createTexture(desc);
        p.width = width;
        p.height = height;
        p.linear = linear;
        return p;
    }

    void updatePicture(const Picture &picture, const void *rgba)
    {
        if (picture.texture)
            g_device->updateTexture(*picture.texture, 0, 0, static_cast<uint32_t>(picture.width), static_cast<uint32_t>(picture.height),
                                    rgba);
    }

    void beginFrame()
    {
        presentlog::hostFrameBegin(); // [sa] present timeline
        // [android] back from the background: the window's native surface is a new one
        if (const uint32_t generation = platform::surfaceGeneration(); generation != g_surfaceGeneration)
        {
            g_surfaceGeneration = generation;
            g_device->recreateSurface();
        }
        second::syncOutput(); // [sa] the second display came, went or changed (one relaxed load without)
        if (!g_ui)
            g_device->uiNewFrame();
    }

    void setDisplayAspect(float aspect) { g_displayAspect.store(aspect, std::memory_order_relaxed); } // dup-ok: the real one; the other is a headless check's stand-in (tests/bully_settings)

    // dup-ok: the presenter's menu width switch; the test stand-in only stubs it
    void setMenusWide(bool wide) { g_menusWide.store(wide, std::memory_order_relaxed); }

    float displayAspect(bool showing3d) { return showing3d || g_menusWide.load(std::memory_order_relaxed) ? g_displayAspect.load(std::memory_order_relaxed) : 4.0f / 3.0f; }

    namespace
    {
#if defined(__ANDROID__)
        std::atomic<bool> g_pictureTop{true}; // [android] as before: upright screens always had the controls below
#else
        std::atomic<bool> g_pictureTop{false};
#endif
    }

    void fitRect(float aspect, float frameAspect, float width, float height, float &x0, float &y0, float &w, float &h)
    {
        // the frame: the target letterboxed at the game's aspect
        float fw = width, fh = height;
        if (frameAspect > 0.0f)
        {
            fh = fw / frameAspect;
            if (fh > height)
            {
                fh = height;
                fw = fh * frameAspect;
            }
        }
        // the picture: letterboxed in the frame
        w = fw;
        h = aspect > 0.0f ? w / aspect : fh;
        if (h > fh)
        {
            h = fh;
            w = h * aspect;
        }
        x0 = (width - w) * 0.5f;
        y0 = (height - h) * 0.5f;
        // A touch screen turned upright, taller than the frame (narrower than 3:4 is letterboxed, main.cpp): the frame at
        // the top, the on-screen controls in the space below it (docs/ANDROID.md, docs/TOUCH_ORIENTATION.md). Any
        // platform with touch controls; a desktop window keeps the picture in the middle.
        if (g_pictureTop.load(std::memory_order_relaxed) && height > width && (frameAspect > 0.0f ? fh : h) < height)
            y0 = frameAspect > 0.0f ? (fh - h) * 0.5f : 0.0f;
    }

    void setUprightPictureTop(bool top) { g_pictureTop.store(top, std::memory_order_relaxed); }

    void mirrorPicture(int flags)
    {
        g_mirrorAt.store(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(),
                         std::memory_order_relaxed);
        g_mirror.store(flags & 7, std::memory_order_relaxed);
    }

    void drawWindow(const Picture &picture, int srcWidth, int srcHeight, float aspect, int windowWidth, int windowHeight,
                    float frameAspect)
    {
        setUprightPictureTop(platform::uiScreen().touchDevice); // a touch screen turned upright: picture on top, controls below
        if (windowWidth > 0 && windowHeight > 0)
            g_device->resize(static_cast<uint32_t>(windowWidth), static_cast<uint32_t>(windowHeight));
        uint32_t w = 0, h = 0;
        g_device->backbufferSize(w, h);
        {
            // the picture's place, logged when the window or the shape changes (tools/game_rotate_check.py reads it)
            static int lastW = 0, lastH = 0;
            static float lastAspect = 0.0f, lastFrame = -1.0f;
            const int iw = static_cast<int>(w), ih = static_cast<int>(h);
            if (iw != lastW || ih != lastH || aspect != lastAspect || frameAspect != lastFrame)
            {
                lastW = iw, lastH = ih, lastAspect = aspect, lastFrame = frameAspect;
                float x0, y0, rw, rh;
                fitRect(aspect, frameAspect, static_cast<float>(iw), static_cast<float>(ih), x0, y0, rw, rh);
                std::fprintf(stderr, "[present] window %dx%d picture %.1f,%.1f %.1fx%.1f aspect %.3f\n", iw, ih, x0, y0, rw, rh, aspect);
            }
        }
        render::upscale::Prepared up; // [sa] docs/UPSCALING.md
        int upX = 0, upY = 0;
        prepareUpscale(picture, srcWidth, srcHeight, aspect, static_cast<int>(w), static_cast<int>(h), frameAspect, 0, up, upX, upY);
        const render::crt::Source crt = prepareCrt(picture, srcWidth, srcHeight, aspect, static_cast<int>(w), static_cast<int>(h), frameAspect, up,
                                                   upX, upY, render::crt::kWindow); // [sa] the CRT filter; off: nothing
        if (crt.texture)
            render::crt::measurePass(*g_device, crt, static_cast<int>(w), static_cast<int>(h));
        frameGenTargets(up, upX, upY, static_cast<int>(w), static_cast<int>(h), picture, srcWidth, srcHeight, aspect,
                        frameAspect, crt); // [sa] P3 (only with DLSS-G loaded)
        rhi::PassDesc pass;
        pass.clearColor = true;
        pass.name = "window";
        g_device->beginPass(pass);
        if (!crt.texture || !render::crt::draw(*g_device, crt, static_cast<int>(w), static_cast<int>(h)))
            drawPicture(picture, srcWidth, srcHeight, aspect, static_cast<int>(w), static_cast<int>(h), frameAspect, &up, upX, upY);
        uiRender(ImGui::GetDrawData());
        g_device->endPass();
    }

    rhi::Device::PresentMode g_presentMode = rhi::Device::PresentMode::Immediate;

    void setPresentMode(int mode) { g_presentMode = static_cast<rhi::Device::PresentMode>(mode); }

    namespace
    {
        FILE *paceFile()
        {
            static FILE *f = [] {
                const char *path = sa_env::nonEmpty("SA_PACE_LOG");
                FILE *out = path ? std::fopen(path, "w") : nullptr;
                if (out)
                    std::fprintf(out, "kind,t_us,value\n");
                return out;
            }();
            return f;
        }
        std::mutex g_paceMutex;
    }

    bool paceLogOn() { return paceFile() != nullptr; }

    void paceNote(char kind, double value)
    {
        FILE *f = paceFile();
        if (!f)
            return;
        const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        std::lock_guard<std::mutex> lock(g_paceMutex);
        std::fprintf(f, "%c,%lld,%.3f\n", kind, static_cast<long long>(us), value);
        static uint32_t n = 0;
        if (++n % 256 == 0)
            std::fflush(f);
    }

    void present()
    {
        second::drawOutput(); // [sa] the second screen's picture, with this frame's commands; shown after the main one
        presentlog::beginPresent(); // [sa] present timeline (rhi/present_log.h)
        g_device->present(g_presentMode);
        presentlog::endPresent();
        second::showOutput();
        paceNote('P', 0.0);
    }

    void noteShownFrame(uint64_t serial, int64_t stampNs) { presentlog::noteShown(serial, stampNs); }

    void setFrameInputTime(int64_t steadyNs) { g_device->setFrameInputTime(steadyNs); }

    bool frameLuma(const Picture &picture, int srcWidth, int srcHeight, float &mean)
    {
        constexpr int kW = 32, kH = 24;
        if (!picture.texture || srcWidth <= 0 || srcHeight <= 0)
            return false;
        if (!g_lumaTarget)
        {
            rhi::TextureDesc desc;
            desc.width = kW;
            desc.height = kH;
            desc.usage = rhi::UsageRenderTarget | rhi::UsageSampled;
            desc.name = "luma probe";
            g_lumaTarget = g_device->createTexture(desc);
            if (!g_lumaTarget)
                return false;
        }
        rhi::PassDesc pass;
        pass.color = g_lumaTarget.get();
        pass.clearColor = true;
        pass.name = "luma probe";
        g_device->beginPass(pass);
        drawPicture(picture, srcWidth, srcHeight, static_cast<float>(kW) / kH, kW, kH);
        g_device->endPass();
        uint8_t rgba[kW * kH * 4];
        if (!g_device->readTexture(*g_lumaTarget, 0, 0, kW, kH, rgba))
            return false;
        // the middle cells only (20%..80% across, 25%..80% down): the HUD stays out
        double sum = 0.0;
        int n = 0;
        for (int y = kH / 4; y < kH * 4 / 5; ++y)
            for (int x = kW / 5; x < kW * 4 / 5; ++x, ++n)
            {
                const uint8_t *px = rgba + (y * kW + x) * 4;
                sum += 0.299 * px[0] + 0.587 * px[1] + 0.114 * px[2];
            }
        mean = static_cast<float>(sum / n);
        return true;
    }

    namespace
    {
        // [sa] capturePicture: the part of the window (pixels) whose Dear ImGui output goes onto the whole capture
        struct UiCrop
        {
            float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
            int windowWidth = 0, windowHeight = 0;
        };

        // The picture as shown (and the window's Dear ImGui output, scaled) drawn into `target` (made / remade at width x height).
        // [sa] `crop`: only the Dear ImGui output inside crop's part of the window, stretched over the target (capturePicture)
        bool renderCapture(std::unique_ptr<rhi::Texture> &target, const char *name, const Picture &picture, int srcWidth, int srcHeight,
                           float aspect, int width, int height, float frameAspect, const UiCrop *crop = nullptr)
        {
            if (width <= 0 || height <= 0)
                return false;
            if (!target || target->desc().width != static_cast<uint32_t>(width) || target->desc().height != static_cast<uint32_t>(height))
            {
                rhi::TextureDesc desc;
                desc.width = static_cast<uint32_t>(width);
                desc.height = static_cast<uint32_t>(height);
                desc.usage = rhi::UsageRenderTarget | rhi::UsageSampled;
                desc.name = name;
                target = g_device->createTexture(desc);
                if (!target)
                    return false;
            }
            render::upscale::Prepared up; // [sa] the capture shows what the window shows (docs/UPSCALING.md)
            int upX = 0, upY = 0;
            prepareUpscale(picture, srcWidth, srcHeight, aspect, width, height, frameAspect, 1, up, upX, upY);
            const render::crt::Source crt = prepareCrt(picture, srcWidth, srcHeight, aspect, width, height, frameAspect, up, upX, upY,
                                                       render::crt::kCapture); // [sa]
            rhi::PassDesc pass;
            pass.color = target.get();
            pass.clearColor = true;
            pass.name = name;
            g_device->beginPass(pass);
            if (!crt.texture || !render::crt::draw(*g_device, crt, width, height))
                drawPicture(picture, srcWidth, srcHeight, aspect, width, height, frameAspect, &up, upX, upY);
            if (ImDrawData *data = ImGui::GetDrawData(); data && data->Valid && data->DisplaySize.x > 0.0f && data->DisplaySize.y > 0.0f)
            {
                ImDrawData scaled = *data; // the window's UI, stretched to the capture size
                scaled.FramebufferScale = ImVec2(width / data->DisplaySize.x, height / data->DisplaySize.y);
                if (crop && crop->windowWidth > 0 && crop->windowHeight > 0 && crop->w > 0.0f && crop->h > 0.0f)
                {
                    // [sa] window pixels to Dear ImGui's units (a Retina window has two pixels per unit)
                    const float kx = data->DisplaySize.x / crop->windowWidth, ky = data->DisplaySize.y / crop->windowHeight;
                    scaled.DisplayPos = ImVec2(data->DisplayPos.x + crop->x * kx, data->DisplayPos.y + crop->y * ky);
                    scaled.DisplaySize = ImVec2(crop->w * kx, crop->h * ky);
                    scaled.FramebufferScale = ImVec2(width / scaled.DisplaySize.x, height / scaled.DisplaySize.y);
                }
                for (const void *hidden : g_captureHidden) // [sa] the recording indicator and the sign-in box stay out of captures
                    for (int i = 0; hidden && i < scaled.CmdLists.Size; ++i)
                        if (scaled.CmdLists[i] == hidden)
                        {
                            scaled.TotalVtxCount -= scaled.CmdLists[i]->VtxBuffer.Size;
                            scaled.TotalIdxCount -= scaled.CmdLists[i]->IdxBuffer.Size;
                            scaled.CmdLists.erase(scaled.CmdLists.Data + i);
                            scaled.CmdListsCount = scaled.CmdLists.Size;
                            break;
                        }
                uiRender(&scaled);
            }
            g_device->endPass();
            return true;
        }
    }

    bool keep(int slot, const Picture &picture, int srcWidth, int srcHeight, float aspect, int width, int height, float frameAspect)
    {
        if (slot < 0 || slot >= 256)
            return false;
        if (g_kept.size() <= static_cast<size_t>(slot))
            g_kept.resize(static_cast<size_t>(slot) + 1);
        return renderCapture(g_kept[static_cast<size_t>(slot)], "kept", picture, srcWidth, srcHeight, aspect, width, height, frameAspect);
    }

    std::shared_ptr<rhi::Readback> grab(const Picture &picture, int srcWidth, int srcHeight, float aspect, int width, int height,
                                        float frameAspect)
    {
        if (!renderCapture(g_grabTarget, "record", picture, srcWidth, srcHeight, aspect, width, height, frameAspect))
            return nullptr;
        return g_device->readTextureAsync(*g_grabTarget, 0, 0, static_cast<uint32_t>(width), static_cast<uint32_t>(height));
    }

    void setCaptureHiddenList(const void *drawList, int slot) { g_captureHidden[slot == 1 ? 1 : 0] = drawList; }

    bool readKept(int slot, std::vector<uint8_t> &rgb, int &width, int &height)
    {
        if (slot < 0 || static_cast<size_t>(slot) >= g_kept.size() || !g_kept[static_cast<size_t>(slot)])
            return false;
        rhi::Texture &t = *g_kept[static_cast<size_t>(slot)];
        width = static_cast<int>(t.desc().width);
        height = static_cast<int>(t.desc().height);
        g_captureRgba.resize(static_cast<size_t>(width) * height * 4);
        if (!g_device->readTexture(t, 0, 0, t.desc().width, t.desc().height, g_captureRgba.data()))
            return false;
        captureRgb(width, height, rgb);
        return true;
    }

    bool keptTextureSize(int slot, uint32_t &width, uint32_t &height)
    {
        if (slot < 0 || static_cast<size_t>(slot) >= g_kept.size() || !g_kept[static_cast<size_t>(slot)])
            return false;
        const rhi::TextureDesc &desc = g_kept[static_cast<size_t>(slot)]->desc();
        width = desc.width;
        height = desc.height;
        return true;
    }

    std::shared_ptr<rhi::Readback> readKeptAsync(int slot)
    {
        if (slot < 0 || static_cast<size_t>(slot) >= g_kept.size() || !g_kept[static_cast<size_t>(slot)])
            return nullptr;
        rhi::Texture &t = *g_kept[static_cast<size_t>(slot)];
        return g_device->readTextureAsync(t, 0, 0, t.desc().width, t.desc().height);
    }

    void dropKept(int from)
    {
        if (from >= 0 && static_cast<size_t>(from) < g_kept.size())
            g_kept.resize(static_cast<size_t>(from));
    }

    void pictureShotSize(int srcWidth, int srcHeight, float aspect, int &width, int &height)
    {
        width = std::max(srcWidth, 1), height = std::max(srcHeight, 1);
        if (aspect <= 0.0f)
            return;
        // the source's pixels are not square (640x448 shown at 4:3): the side that is short for the aspect is stretched, none shrunk
        if (static_cast<float>(width) / height > aspect)
            height = static_cast<int>(std::lround(width / aspect));
        else
            width = static_cast<int>(std::lround(height * aspect));
        width = std::clamp(width, 1, 16384), height = std::clamp(height, 1, 16384);
    }

    bool capturePicture(const Picture &picture, int srcWidth, int srcHeight, float aspect, int windowWidth, int windowHeight,
                        float frameAspect, std::vector<uint8_t> &rgb, int &width, int &height)
    {
        pictureShotSize(srcWidth, srcHeight, aspect, width, height);
        UiCrop crop;
        crop.windowWidth = windowWidth, crop.windowHeight = windowHeight;
        if (windowWidth > 0 && windowHeight > 0 && aspect > 0.0f)
            fitRect(aspect, frameAspect, static_cast<float>(windowWidth), static_cast<float>(windowHeight), crop.x, crop.y, crop.w, crop.h);
        // the shot has the picture's own shape: drawn over all of it, no frame of the game's shape around it
        if (!renderCapture(g_captureTarget, "capture", picture, srcWidth, srcHeight, aspect, width, height, 0.0f, &crop))
            return false;
        g_captureRgba.resize(static_cast<size_t>(width) * height * 4);
        if (!g_device->readTexture(*g_captureTarget, 0, 0, static_cast<uint32_t>(width), static_cast<uint32_t>(height),
                                   g_captureRgba.data()))
            return false;
        captureRgb(width, height, rgb);
        return true;
    }

    bool capture(const Picture &picture, int srcWidth, int srcHeight, float aspect, int width, int height, std::vector<uint8_t> &rgb,
                 float frameAspect)
    {
        if (!renderCapture(g_captureTarget, "capture", picture, srcWidth, srcHeight, aspect, width, height, frameAspect))
            return false;
        g_captureRgba.resize(static_cast<size_t>(width) * height * 4);
        if (!g_device->readTexture(*g_captureTarget, 0, 0, static_cast<uint32_t>(width), static_cast<uint32_t>(height),
                                   g_captureRgba.data()))
            return false;
        captureRgb(width, height, rgb);
        return true;
    }
}
