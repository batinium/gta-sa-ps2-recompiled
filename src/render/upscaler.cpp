// See upscaler.h.
#include "render/upscaler.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>

namespace render::upscale
{
    namespace
    {
        struct Params // shaders/upscale.hlsl cbuffer Params
        {
            float rect[4];
            float scale[4];
            int32_t srcMax[4];
            float sharp[4];
        };
        static_assert(sizeof(Params) == 64, "upscale.hlsl Params");

        std::atomic<int> g_kind{static_cast<int>(rhi::UpscalerKind::None)};
        std::atomic<float> g_sharpness{0.8f};
        std::atomic<bool> g_timing{false};
        std::atomic<upscale::MotionSource> g_motionSource{nullptr}; // [sa] temporal kinds (setMotionSource)
        std::atomic<int> g_frameGen{0}; // [sa] setFrameGen
        // [sa] the frame generator (window only) and the previous temporal result it interpolates from
        std::unique_ptr<rhi::FrameGenerator> g_fg;
        std::unique_ptr<rhi::Texture> g_fgPrev;
        bool g_fgHavePrev = false, g_fgFailed = false;
        std::string g_fgWhy;
        uint64_t g_fgRuns = 0;
        int64_t g_fgLastNs = 0;

        // per slot (0 the window, 1 captures): what the last prepare made
        struct Slot
        {
            std::unique_ptr<rhi::Texture> easuOut;      // FSR 1's first stage
            std::unique_ptr<rhi::Upscaler> backend;     // the device's own (MetalFX)
            std::unique_ptr<rhi::Buffer> easuParams, rcasParams, hudParams;
            rhi::UpscalerKind running = rhi::UpscalerKind::None;
            int inW = 0, inH = 0, outW = 0, outH = 0;
            uint64_t runs = 0;
            // [sa] temporal kinds: the picture last accumulated (its serial) and the result, shown again for the same picture
            uint64_t serial = 0;
            rhi::Texture *last = nullptr;
            bool needReset = true;
            uint64_t temporalRuns = 0, temporalFallbacks = 0, resets = 0;
            // [sa] P3: the last temporal run was of the HUD-less picture: the picture with its HUD (hudFull) goes over the result
            rhi::Texture *hudFull = nullptr, *hudLess = nullptr;
            uint64_t hudRuns = 0;
        };
        constexpr int kSlots = 2;
        Slot g_slots[kSlots];
        std::unique_ptr<rhi::Pipeline> g_easu, g_rcas;
        std::unique_ptr<rhi::Pipeline> g_hud;       // [sa] P3: shaders/upscale.hlsl ps_hud (SA_STREAMLINE builds)
        std::unique_ptr<rhi::Sampler> g_point;
        std::unique_ptr<rhi::Sampler> g_bilinear;   // [sa] P3
        // [sa] P3: the window's last temporal inputs (frame generation's depth / motion / camera)
        rhi::UpscaleInputs g_lastIn;
        bool g_lastInValid = false; // [sa] set for this frame only (prepare / frameGenPlain clear it first)
        uint64_t g_lastInSerial = 0;
        std::atomic<bool> g_fgInputs{false}; // [sa] setFrameGenInputs: DLSS frame generation wants inputs with any upscaler
        rhi::Device *g_device = nullptr;
        bool g_pipelinesFailed = false;
        // a backend kind that could not be made: why (reported once, and by the `upscale` command)
        std::string g_backendWhy;
        rhi::UpscalerKind g_backendWhyKind = rhi::UpscalerKind::None;

        bool ensurePipelines(rhi::Device &device)
        {
            if (g_device != &device) // a new device (renderer switch): everything made again
            {
                shutdown();
                g_device = &device;
            }
            if (g_easu && g_rcas)
                return true;
            if (g_pipelinesFailed)
                return false;
            const Shaders &s = shaders(device.backend());
            if (!s.vs.data || !s.easuPS.data || !s.rcasPS.data)
            {
                g_pipelinesFailed = true;
                return false;
            }
            rhi::PipelineDesc pd;
            pd.vertex = s.vs;
            pd.topology = rhi::Topology::TriangleStrip;
            pd.pixel = s.easuPS;
            pd.name = "upscale easu";
            g_easu = device.createPipeline(pd);
            pd.pixel = s.rcasPS;
            pd.name = "upscale rcas";
            g_rcas = device.createPipeline(pd);
            g_point = device.createSampler({rhi::Filter::Nearest, rhi::Wrap::Clamp, rhi::Wrap::Clamp});
            if (s.hudPS.data) // [sa] P3: the HUD drawn over the upscaled HUD-less picture, alpha-blended
            {
                pd.pixel = s.hudPS;
                pd.name = "upscale hud";
                pd.blend.enable = true;
                pd.blend.srcColor = pd.blend.srcAlpha = rhi::BlendFactor::SrcAlpha;
                pd.blend.dstColor = pd.blend.dstAlpha = rhi::BlendFactor::InvSrcAlpha;
                // [sa] M1: MetalFX takes the UI texture with premultiplied alpha (tests/metalfx_framegen): colour a * c, alpha a, not a * a
                if (device.backend() == rhi::Backend::Metal)
                    pd.blend.srcAlpha = rhi::BlendFactor::One;
                g_hud = device.createPipeline(pd);
                g_bilinear = device.createSampler({rhi::Filter::Linear, rhi::Wrap::Clamp, rhi::Wrap::Clamp});
                if (!g_hud || !g_bilinear)
                    g_hud.reset(), std::fprintf(stderr, "[upscale] the HUD pass could not be made: the HUD is upscaled with the picture\n");
            }
            if (!g_easu || !g_rcas || !g_point)
            {
                std::fprintf(stderr, "[upscale] the upscaler's pipelines could not be made: off\n");
                g_easu.reset();
                g_rcas.reset();
                g_pipelinesFailed = true;
                return false;
            }
            return true;
        }

        std::unique_ptr<rhi::Buffer> &params(rhi::Device &device, std::unique_ptr<rhi::Buffer> &b)
        {
            if (!b)
                b = device.createBuffer({sizeof(Params), rhi::BufferUsage::Constant, true, "upscale params"});
            return b;
        }

        // FSR 1's first stage (EASU) of the source's used region into slot.easuOut (outW x outH)
        bool runEasu(rhi::Device &device, Slot &slot, rhi::Texture &source, int srcW, int srcH, int outW, int outH)
        {
            if (!slot.easuOut || slot.easuOut->desc().width != static_cast<uint32_t>(outW) ||
                slot.easuOut->desc().height != static_cast<uint32_t>(outH))
            {
                rhi::TextureDesc td;
                td.width = static_cast<uint32_t>(outW);
                td.height = static_cast<uint32_t>(outH);
                td.usage = rhi::UsageRenderTarget | rhi::UsageSampled;
                td.name = "upscale easu";
                slot.easuOut = device.createTexture(td);
                if (!slot.easuOut)
                    return false;
            }
            auto &cb = params(device, slot.easuParams);
            if (!cb)
                return false;
            Params p{};
            p.rect[0] = -1.0f, p.rect[1] = 1.0f, p.rect[2] = 1.0f, p.rect[3] = -1.0f;
            p.scale[0] = static_cast<float>(srcW) / outW;
            p.scale[1] = static_cast<float>(srcH) / outH;
            p.scale[2] = 0.5f * p.scale[0] - 0.5f;
            p.scale[3] = 0.5f * p.scale[1] - 0.5f;
            p.srcMax[0] = srcW - 1;
            p.srcMax[1] = srcH - 1;
            device.updateBuffer(*cb, &p, sizeof(p));
            rhi::PassDesc pass;
            pass.color = slot.easuOut.get();
            pass.name = "upscale easu";
            device.beginPass(pass);
            device.setPipeline(*g_easu);
            device.setConstants(0, *cb);
            device.setTexture(0, &source, g_point.get());
            device.draw(4);
            device.setTexture(0, nullptr, nullptr);
            device.endPass();
            return true;
        }
    }

    namespace
    {
        // [sa] A temporal kind (MetalFX temporal): the picture with its depth, motion and jitter from the motion source. The window
        // (slot 0) accumulates one picture once (a picture presented again shows the same result); a capture (slot 1) of the same
        // size takes the window's result of that picture - a second history would see every other frame only. No inputs (a 2D
        // frame, a capture of another size): null, FSR 1 runs, and the next temporal run starts a new history.
        // setFrameGenCheck(1): the picture between the previous temporal result and `r` (MetalFX frame interpolation), or `r` when it
        // cannot run; `r` is kept as the next one's previous picture
        rhi::Texture *interpolate(rhi::Texture *r, const rhi::UpscaleInputs &in, int outW, int outH)
        {
            rhi::Device &device = *g_device;
            const uint32_t iw = in.motion ? in.motion->desc().width : 0u, ih = in.motion ? in.motion->desc().height : 0u;
            if (g_fg && (g_fg->outputWidth != uint32_t(outW) || g_fg->outputHeight != uint32_t(outH) || g_fg->inputWidth != iw ||
                         g_fg->inputHeight != ih))
                g_fg.reset(), g_fgPrev.reset(), g_fgHavePrev = false, g_fgFailed = false;
            if (!g_fg && !g_fgFailed)
            {
                rhi::FrameGenDesc d;
                d.kind = rhi::FrameGenKind::MetalFxInterpolator;
                d.inputWidth = iw, d.inputHeight = ih, d.outputWidth = uint32_t(outW), d.outputHeight = uint32_t(outH);
                g_fg = device.createFrameGenerator(d, g_fgWhy);
                g_fgPrev = device.createTexture({uint32_t(outW), uint32_t(outH), rhi::Format::RGBA8,
                                                 rhi::UsageRenderTarget | rhi::UsageSampled, "frame generation previous"});
                g_fgFailed = !g_fg || !g_fgPrev;
                std::fprintf(stderr, "[upscale] frame generation %ux%u -> %dx%d: %s\n", iw, ih, outW, outH,
                             g_fgFailed ? g_fgWhy.c_str() : "MetalFX frame interpolator");
                if (g_fgFailed)
                    g_fg.reset(), g_fgPrev.reset();
            }
            if (!g_fg)
                return r;
            rhi::Texture *mid = nullptr;
            const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
            if (g_fgHavePrev)
            {
                rhi::FrameGenInputs f;
                f.color = r;
                f.prevColor = g_fgPrev.get();
                f.depth = in.depth;
                f.motion = in.motion;
                f.jitterX = in.jitterX, f.jitterY = in.jitterY;
                f.motionScaleX = in.motionScaleX, f.motionScaleY = in.motionScaleY;
                f.frameTimeMs = g_fgLastNs ? std::clamp(float(now - g_fgLastNs) / 1e6f, 1.0f, 250.0f) : 33.3f;
                f.reset = in.reset;
                f.depthReversed = in.depthReversed;
                f.aspect = float(outW) / float(outH);
                mid = g_fg->encode(f);
                g_fgRuns += mid ? 1u : 0u;
            }
            g_fgLastNs = now;
            device.copyTexture(*g_fgPrev, 0, 0, *r, 0, 0, uint32_t(outW), uint32_t(outH));
            g_fgHavePrev = true;
            return mid ? mid : r;
        }

        // [sa] DLSS frame generation without a temporal upscaler: the window picture's depth / motion (no jitter) from the motion
        // source, kept for frameGenInputs this frame. False: none (a 2D frame, or frame generation off)
        bool plainInputs(rhi::Texture &source, int srcH, int outH, rhi::UpscaleInputs &in)
        {
            const upscale::MotionSource motion = g_motionSource.load(std::memory_order_relaxed);
            uint64_t serial = 0;
            if (!g_fgInputs.load(std::memory_order_relaxed) || !motion || srcH <= 0 ||
                !motion(&source, static_cast<float>(outH) / static_cast<float>(srcH), in, serial))
                return false;
            in.color = &source;
            if (in.hudless && (in.hudless->desc().width != source.desc().width || in.hudless->desc().height != source.desc().height))
                in.hudless = nullptr;
            g_lastIn = in;
            g_lastInSerial = serial;
            g_lastInValid = true;
            return true;
        }

        rhi::Texture *runTemporal(Slot &slot, int slotIndex, rhi::Texture &source, int srcW, int srcH, int outW, int outH,
                                  rhi::UpscalerKind &ran)
        {
            const upscale::MotionSource motion = g_motionSource.load(std::memory_order_relaxed);
            rhi::UpscaleInputs in;
            uint64_t serial = 0;
            const float scale = static_cast<float>(outH) / static_cast<float>(srcH);
            if (!motion || !motion(&source, scale, in, serial))
            {
                ++slot.temporalFallbacks;
                slot.needReset = true;
                slot.hudFull = slot.hudLess = nullptr;
                if (slotIndex == 0)
                    g_lastInValid = false; // [sa] P3: no 3D picture: frame generation pauses
                return nullptr;
            }
            if (slotIndex != 0)
            {
                const Slot &w = g_slots[0];
                if (w.last && w.serial == serial && w.outW == outW && w.outH == outH && rhi::upscalerTemporal(w.running))
                {
                    slot.hudFull = w.hudFull, slot.hudLess = w.hudLess; // [sa] P3: the capture gets the window's HUD pass too
                    ran = w.running;
                    return w.last;
                }
                ++slot.temporalFallbacks;
                return nullptr;
            }
            if (slot.last && serial == slot.serial && slot.outW == outW && slot.outH == outH)
            {
                ran = slot.backend->kind();
                g_lastInValid = g_lastInSerial == serial; // [sa] the same picture again: its inputs again
                return slot.last;
            }
            in.color = &source;
            // [sa] P3: the picture before its HUD, when the GS renderer handed one over (gsHwSetHudless, DLSS): that one is upscaled
            // and the HUD drawn over the result at the window's size (draw()), so the HUD is not part of the accumulated history
            slot.hudFull = slot.hudLess = nullptr;
            if (in.hudless && g_hud && slotIndex == 0 && in.hudless->desc().width == source.desc().width &&
                in.hudless->desc().height == source.desc().height)
            {
                slot.hudFull = &source;
                slot.hudLess = in.hudless;
                in.color = in.hudless;
            }
            in.colorWidth = static_cast<uint32_t>(srcW);
            in.colorHeight = static_cast<uint32_t>(srcH);
            in.sharpness = upscale::sharpness();
            in.reset = in.reset || slot.needReset;
            slot.resets += in.reset ? 1u : 0u;
            rhi::Texture *r = slot.backend->encode(in);
            if (!r)
            {
                ++slot.temporalFallbacks;
                slot.needReset = true;
                slot.hudFull = slot.hudLess = nullptr;
                return nullptr;
            }
            slot.needReset = false;
            slot.serial = serial;
            slot.hudRuns += slot.hudLess ? 1u : 0u;
            g_lastIn = in; // [sa] P3: frame generation's inputs (presenter: frameGenInputs)
            g_lastInSerial = serial;
            g_lastInValid = true;
            if (g_frameGen.load(std::memory_order_relaxed))
                r = interpolate(r, in, outW, outH);
            slot.last = r;
            ++slot.temporalRuns;
            ran = slot.backend->kind();
            return r;
        }
    }

    void setKind(rhi::UpscalerKind kind) { g_kind.store(static_cast<int>(kind), std::memory_order_relaxed); }
    rhi::UpscalerKind kind() { return static_cast<rhi::UpscalerKind>(g_kind.load(std::memory_order_relaxed)); }
    void setSharpness(float s) { g_sharpness.store(std::clamp(s, 0.0f, 1.0f), std::memory_order_relaxed); }
    float sharpness() { return g_sharpness.load(std::memory_order_relaxed); }
    void setTiming(bool on) { g_timing.store(on, std::memory_order_relaxed); }
    void setMotionSource(MotionSource source) { g_motionSource.store(source, std::memory_order_relaxed); }
    void setFrameGenCheck(int mode) { g_frameGen.store(mode, std::memory_order_relaxed); }
    void setFrameGenInputs(bool on) { g_fgInputs.store(on, std::memory_order_relaxed); }
    int frameGenCheck() { return g_frameGen.load(std::memory_order_relaxed); }

    bool prepare(rhi::Device &device, rhi::Texture &source, int srcW, int srcH, int outW, int outH, int slotIndex, Prepared &out)
    {
        out = Prepared{};
        const rhi::UpscalerKind want = kind();
        // [sa] frame generation's inputs are this frame's only: after an upscaler change the GS renderer frees its motion / depth
        // targets (gsHwSetMotion(0)), and DLSS-G must never be handed them again (the crash on an upscaler change, 2026-11-30)
        if (slotIndex == 0)
            g_lastInValid = false;
        if (want == rhi::UpscalerKind::None || slotIndex < 0 || slotIndex >= kSlots)
            return false;
        // only an enlargement: a picture shown at its size or smaller keeps the presenter's own filtering. [sa] DLSS also at 1:1
        // (Render resolution 100 %): DLAA, anti-aliasing from the jittered frames
        const bool oneToOne = outW <= srcW + srcW / 100 && outH <= srcH + srcH / 100;
        const bool dlaa = want == rhi::UpscalerKind::Dlss && oneToOne && outW >= srcW - srcW / 100 && outH >= srcH - srcH / 100;
        if (srcW <= 0 || srcH <= 0 || outW < 2 || outH < 2 || outW > 16384 || outH > 16384 || (oneToOne && !dlaa))
            return false;
        if (!ensurePipelines(device))
            return false;
        Slot &slot = g_slots[slotIndex];
        const bool timed = g_timing.load(std::memory_order_relaxed);
        if (timed)
            device.gpuSpanBegin();
        rhi::Texture *result = nullptr;
        rhi::UpscalerKind ran = rhi::UpscalerKind::None;
        bool spatialHud = false; // [sa] M1: a spatial backend kind ran on the HUD-less picture (frame generation)
        if (rhi::upscalerTemporal(want) && slotIndex != 0)
            result = runTemporal(slot, slotIndex, source, srcW, srcH, outW, outH, ran); // [sa] the window's result, or FSR 1
        else if (want != rhi::UpscalerKind::Fsr1)
        {
            // the backend's own: made for this input texture / output size
            const rhi::TextureDesc &sd = source.desc();
            if (!slot.backend || slot.backend->kind() != want || slot.backend->inputWidth != sd.width ||
                slot.backend->inputHeight != sd.height || slot.backend->outputWidth != static_cast<uint32_t>(outW) ||
                slot.backend->outputHeight != static_cast<uint32_t>(outH))
            {
                slot.backend.reset();
                slot.last = nullptr; // [sa] a temporal kind's history goes with it
                slot.needReset = true;
                if (g_backendWhyKind != want || g_backendWhy.empty())
                {
                    rhi::UpscalerDesc d;
                    d.kind = want;
                    d.inputWidth = sd.width;
                    d.inputHeight = sd.height;
                    d.outputWidth = static_cast<uint32_t>(outW);
                    d.outputHeight = static_cast<uint32_t>(outH);
                    std::string why;
                    slot.backend = device.createUpscaler(d, why);
                    if (!slot.backend)
                    {
                        g_backendWhy = why.empty() ? "not available" : why;
                        g_backendWhyKind = want;
                        std::fprintf(stderr, "[upscale] %s: %s; FSR 1 instead\n", rhi::upscalerName(want), g_backendWhy.c_str());
                    }
                    else
                    {
                        g_backendWhy.clear();
                        std::fprintf(stderr, "[upscale] %s %ux%u -> %dx%d\n", rhi::upscalerName(want), sd.width, sd.height, outW, outH);
                    }
                }
            }
            if (slot.backend && !rhi::upscalerTemporal(want))
            {
                rhi::UpscaleInputs in;
                in.color = &source;
                // [sa] M1: with frame generation the HUD-less picture is enlarged (MetalFX spatial) and the HUD drawn after it (draw()),
                // as with FSR 1; this frame's depth / motion are kept for frame generation
                rhi::UpscaleInputs pin;
                slot.hudFull = slot.hudLess = nullptr;
                if (slotIndex == 0 && plainInputs(source, srcH, outH, pin) && pin.hudless && g_hud)
                {
                    slot.hudFull = &source;
                    slot.hudLess = pin.hudless;
                    in.color = pin.hudless;
                    spatialHud = true;
                }
                in.colorWidth = static_cast<uint32_t>(srcW);
                in.colorHeight = static_cast<uint32_t>(srcH);
                in.sharpness = sharpness();
                result = slot.backend->encode(in);
                if (result)
                    ran = want;
            }
            else if (slot.backend)
                result = runTemporal(slot, slotIndex, source, srcW, srcH, outW, outH, ran);
        }
        // [sa] FSR 1 (asked for, or standing in; not at 1:1). With DLSS frame generation: the HUD-less picture enlarged and the HUD
        // drawn after it (draw()), as with DLSS, and the picture's depth / motion kept for frame generation
        bool plainHud = false;
        if (!result && !dlaa)
        {
            rhi::Texture *easuSource = &source;
            rhi::UpscaleInputs pin;
            if (slotIndex == 0 && plainInputs(source, srcH, outH, pin) && pin.hudless && g_hud)
            {
                slot.hudFull = &source;
                slot.hudLess = pin.hudless;
                easuSource = pin.hudless;
                plainHud = true;
            }
            if (runEasu(device, slot, *easuSource, srcW, srcH, outW, outH))
            {
                result = slot.easuOut.get();
                ran = rhi::UpscalerKind::Fsr1;
            }
        }
        if (timed)
            device.gpuSpanEnd(slotIndex);
        if (!result)
        {
            if (slotIndex == 0)
                g_lastInValid = false;
            return false;
        }
        if (slot.running != ran || slot.inW != srcW || slot.inH != srcH || slot.outW != outW || slot.outH != outH)
            if (slotIndex == 0)
                std::fprintf(stderr, "[upscale] window: %s %dx%d -> %dx%d (x%.2f)\n", rhi::upscalerName(ran), srcW, srcH, outW, outH,
                             static_cast<double>(outH) / srcH);
        slot.running = ran;
        slot.inW = srcW, slot.inH = srcH, slot.outW = outW, slot.outH = outH;
        ++slot.runs;
        out.texture = result;
        out.width = outW;
        out.height = outH;
        out.sharpen = true; // the RCAS pass also copies (sharpness 0: a plain copy)
        out.slot = slotIndex;
        if ((rhi::upscalerTemporal(ran) || plainHud || spatialHud) && slot.hudFull && slot.hudLess) // [sa] P3 / M1
        {
            out.hud = slot.hudFull;
            out.hudless = slot.hudLess;
            out.hudW = srcW, out.hudH = srcH;
        }
        return true;
    }

    namespace
    {
        // `p` drawn 1:1 with its top-left at (x, y) of a targetW x targetH target: the quad in NDC, the region's corner
        void quadAt(Params &c, const Prepared &p, int x, int y, int targetW, int targetH)
        {
            c.rect[0] = static_cast<float>(x) / targetW * 2.0f - 1.0f;
            c.rect[1] = 1.0f - static_cast<float>(y) / targetH * 2.0f;
            c.rect[2] = static_cast<float>(x + p.width) / targetW * 2.0f - 1.0f;
            c.rect[3] = 1.0f - static_cast<float>(y + p.height) / targetH * 2.0f;
            c.srcMax[2] = x;
            c.srcMax[3] = y;
        }
    }

    void draw(rhi::Device &device, const Prepared &p, int x, int y, int targetW, int targetH)
    {
        if (!p.texture || !g_rcas || targetW <= 0 || targetH <= 0)
            return;
        Slot &slot = g_slots[p.slot >= 0 && p.slot < kSlots ? p.slot : 0];
        auto &cb = params(device, slot.rcasParams);
        if (!cb)
            return;
        Params c{};
        quadAt(c, p, x, y, targetW, targetH);
        c.srcMax[0] = p.width - 1;
        c.srcMax[1] = p.height - 1;
        // sharpness 0..1 -> RCAS's 2..0 stops of attenuation (1 = the most, as FSR 1's 0 stops)
        const float s = p.sharpen ? sharpness() : 0.0f;
        c.sharp[0] = s > 0.0f ? std::exp2(-2.0f * (1.0f - s)) : 0.0f;
        c.sharp[1] = 1.0f;
        device.updateBuffer(*cb, &c, sizeof(c));
        device.setPipeline(*g_rcas);
        device.setConstants(0, *cb);
        device.setTexture(0, p.texture, g_point.get());
        device.draw(4);
        device.setTexture(0, nullptr, nullptr);
        if (p.hud && p.hudless && !p.skipHud)
            drawHud(device, p, x, y, targetW, targetH);
    }

    void drawHud(rhi::Device &device, const Prepared &p, int x, int y, int targetW, int targetH)
    {
        if (!p.hud || !p.hudless || !g_hud || !g_bilinear || targetW <= 0 || targetH <= 0 || p.width <= 0 || p.height <= 0)
            return;
        Slot &slot = g_slots[p.slot >= 0 && p.slot < kSlots ? p.slot : 0];
        auto &cb = params(device, slot.hudParams);
        if (!cb)
            return;
        Params c{};
        quadAt(c, p, x, y, targetW, targetH);
        c.scale[0] = static_cast<float>(p.hudW) / p.width;
        c.scale[1] = static_cast<float>(p.hudH) / p.height;
        device.updateBuffer(*cb, &c, sizeof(c));
        device.setPipeline(*g_hud);
        device.setConstants(0, *cb);
        device.setTexture(0, p.hud, g_bilinear.get());
        device.setTexture(1, p.hudless, g_bilinear.get());
        device.draw(4);
        device.setTexture(0, nullptr, nullptr);
        device.setTexture(1, nullptr, nullptr);
    }

    bool frameGenInputs(rhi::FrameGenInputs &f)
    {
        // [sa] only this frame's (prepare / frameGenPlain set them; the GS renderer's live targets): after a change of the upscaler
        // or of frame generation the old targets are gone (gs_hw.cpp beginMotionFrame), so they are never handed over again
        if (!g_lastInValid || !g_lastIn.depth || !g_lastIn.motion ||
            (!g_fgInputs.load(std::memory_order_relaxed) && !rhi::upscalerTemporal(kind())))
        {
            g_lastInValid = false;
            return false;
        }
        const rhi::UpscaleInputs &in = g_lastIn;
        f.depth = in.depth;
        f.motion = in.motion;
        f.jitterX = in.jitterX, f.jitterY = in.jitterY;
        f.motionScaleX = in.motionScaleX, f.motionScaleY = in.motionScaleY;
        f.reset = in.reset;
        f.depthReversed = in.depthReversed;
        f.haveCamera = in.haveCamera;
        f.nearPlane = in.nearPlane, f.farPlane = in.farPlane, f.fovY = in.fovY, f.aspect = in.aspect;
        return true;
    }

    bool frameGenPlain(rhi::Device &device, rhi::Texture &source, int srcW, int srcH, int outW, int outH, Prepared &hud)
    {
        hud = Prepared{};
        g_lastInValid = false;
        if (!g_fgInputs.load(std::memory_order_relaxed) || srcW <= 0 || srcH <= 0 || outW <= 0 || outH <= 0)
            return false;
        ensurePipelines(device); // the HUD pass's pipeline (made once, as for the upscalers)
        rhi::UpscaleInputs in;
        if (!plainInputs(source, srcH, outH, in))
            return false;
        hud.width = outW, hud.height = outH;
        if (in.hudless && g_hud)
        {
            hud.hud = &source;
            hud.hudless = in.hudless;
            hud.hudW = srcW, hud.hudH = srcH;
        }
        return true;
    }

    void shutdown()
    {
        for (Slot &s : g_slots)
            s = Slot{};
        g_fg.reset(), g_fgPrev.reset(), g_fgHavePrev = false, g_fgFailed = false, g_fgWhy.clear();
        g_easu.reset();
        g_rcas.reset();
        g_point.reset();
        g_hud.reset(), g_bilinear.reset(), g_lastInValid = false; // [sa] P3
        g_device = nullptr;
        g_pipelinesFailed = false;
        g_backendWhy.clear();
        g_backendWhyKind = rhi::UpscalerKind::None;
    }

    std::string whyNot(rhi::UpscalerKind kind) { return g_backendWhyKind == kind ? g_backendWhy : std::string(); }

    std::string report(const std::string &extra)
    {
        const Slot &w = g_slots[0];
        char buf[384];
        const double ms0 = g_device ? g_device->gpuSpanMs(0) : -1.0;
        std::snprintf(buf, sizeof(buf), "ok kind=%s running=%s in=%dx%d out=%dx%d scale=%.3f sharpness=%.2f runs=%llu stage_ms=%.3f timing=%d",
                      rhi::upscalerName(kind()), rhi::upscalerName(w.running), w.inW, w.inH, w.outW, w.outH,
                      w.inH > 0 ? static_cast<double>(w.outH) / w.inH : 0.0, static_cast<double>(sharpness()),
                      static_cast<unsigned long long>(w.runs), ms0, g_timing.load() ? 1 : 0);
        std::string s = buf;
        if (rhi::upscalerTemporal(kind())) // [sa] temporal kinds: accumulated pictures, FSR 1 stand-ins, history resets
        {
            std::snprintf(buf, sizeof(buf), " temporal=%d temporal_runs=%llu temporal_fallbacks=%llu temporal_resets=%llu hud_after=%llu",
                          rhi::upscalerTemporal(w.running) ? 1 : 0, static_cast<unsigned long long>(w.temporalRuns),
                          static_cast<unsigned long long>(w.temporalFallbacks), static_cast<unsigned long long>(w.resets),
                          static_cast<unsigned long long>(w.hudRuns));
            s += buf;
        }
        else
            s += " temporal=0";
        if (g_frameGen.load(std::memory_order_relaxed)) // [sa] the frame generation check
        {
            std::snprintf(buf, sizeof(buf), " framegen=%d framegen_runs=%llu framegen_ok=%d", g_frameGen.load(),
                          static_cast<unsigned long long>(g_fgRuns), g_fg ? 1 : 0);
            s += buf;
        }
        s += extra;
        if (!g_backendWhy.empty()) // last: free text, the rest of the line
            s += " why=" + g_backendWhy;
        for (char &ch : s) // one line
            if (ch == '\n')
                ch = ' ';
        return s;
    }
}
