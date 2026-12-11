// [sa] Upscaling and frame generation in the renderer (docs/UPSCALING.md): the picture is drawn at a lower resolution and
// brought to the window's size by an upscaler; a frame generator makes pictures between two the game drew. This header
// names the kinds and the inputs every one of them takes, so a backend that only some platforms have (MetalFX on Apple,
// DLSS / FSR 3 through Streamline or FidelityFX on Windows and Android) fits behind the same calls. No API types here.
//
// What runs where (see docs/UPSCALING.md for the state of each):
//   Fsr1            portable: two RHI pixel-shader passes (render/upscaler.cpp, shaders/upscale.hlsl), every backend
//   MetalFxSpatial  Metal (MTLFXSpatialScaler), macOS 13 / iOS 16 and later
//   MetalFxTemporal Metal (MTLFXTemporalScaler): depth, motion vectors and the jitter from the GS renderer (gsHwMotionFrame)
//   Dlss            Vulkan on Windows with SA_STREAMLINE (rhi/vulkan/streamline_vk.cpp: NVIDIA Streamline); elsewhere, or
//                   when it cannot run, Device::createUpscaler says why
//   Fsr3, XeSS      not built: Device::createUpscaler says why
#pragma once

#include <cstdint>
#include <string>

namespace rhi
{
    class Texture;

    enum class UpscalerKind : uint8_t
    {
        None = 0,           // bilinear, as before (the presenter's own filtering)
        Fsr1 = 1,           // spatial: edge-adaptive upsampling + contrast-adaptive sharpening (after AMD FSR 1)
        MetalFxSpatial = 2, // spatial: Apple's MetalFX spatial scaler
        MetalFxTemporal = 3,// temporal: Apple's MetalFX temporal scaler
        Fsr2Temporal = 4,   // temporal, portable (own implementation or FidelityFX FSR 2/3 upscaler): planned
        Dlss = 10,          // NVIDIA DLSS Super Resolution (Streamline; Vulkan on Windows, SA_STREAMLINE)
        Fsr3 = 11,          // AMD FSR 3 upscaler (FidelityFX SDK; Vulkan / D3D12): planned
        XeSS = 12,          // Intel XeSS: planned
    };
    const char *upscalerName(UpscalerKind kind); // "off", "fsr1", "metalfx", "metalfx-temporal", ...
    bool upscalerFromName(const char *name, UpscalerKind &out);
    bool upscalerTemporal(UpscalerKind kind); // needs depth, motion vectors, jitter and history

    // One upscale. The picture's used region is [0, colorWidth) x [0, colorHeight) of `color` (top-left, rows top-down).
    struct UpscaleInputs
    {
        Texture *color = nullptr;
        uint32_t colorWidth = 0, colorHeight = 0;
        // temporal kinds only (spatial ones ignore them)
        Texture *depth = nullptr;         // the picture's depth (D32F; 1 = near in the GS renderer's convention: reversed)
        Texture *motion = nullptr;        // per-pixel motion in input pixels, current -> previous (RG16F / RG32F)
        float jitterX = 0.0f, jitterY = 0.0f; // the sub-pixel offset the picture was drawn at, input pixels (-0.5..0.5)
        float motionScaleX = 1.0f, motionScaleY = 1.0f;
        float exposure = 1.0f;            // pre-exposure (LDR picture: 1)
        float frameTimeMs = 16.7f;
        bool reset = false;               // a camera cut / teleport / new size: drop the history
        bool depthReversed = true;
        // the sharpening the kind applies after (0 none .. 1 most); a kind without its own ignores it
        float sharpness = 0.8f;
        // [sa] the camera that drew the picture, from its projection (gs_hw.cpp motionCamera; DLSS's constants): near / far plane
        // in the camera's depth units, vertical field of view in degrees, the picture's width / height. haveCamera false: unknown
        bool haveCamera = false;
        float nearPlane = 0.1f, farPlane = 1000.0f, fovY = 60.0f, aspect = 16.0f / 9.0f;
        // [sa] P3: the same picture before the game's HUD was drawn into it (gs_hw.cpp gsHwSetHudless; same size and region as
        // `color`), or null. Set: render/upscaler.cpp upscales this one and draws the HUD over the result at the window's size
        Texture *hudless = nullptr;
    };
    // [sa] TEST ONLY (docs/UPSCALING.md "DLSS: the jitter's sign"): the factors DLSS's jitter offset is given as (x, y) * these;
    // SA_DLSS_JITTER_SIGN=<s> or <sx>,<sy> sets them at the start, `upscale jsign <sx> [<sy>]` while running. Any thread.
    void setDlssJitterSign(float sx, float sy);
    void dlssJitterSign(float &sx, float &sy);

    // A backend's upscaler for one input / output size (made by Device::createUpscaler). Main thread, between passes.
    class Upscaler
    {
    public:
        virtual ~Upscaler() = default;
        virtual UpscalerKind kind() const = 0;
        // Encodes the upscale of `in` into the upscaler's own output (outputWidth x outputHeight, RGBA8, sampled). Null when it
        // could not run (the caller draws the picture as before).
        virtual Texture *encode(const UpscaleInputs &in) = 0;
        uint32_t inputWidth = 0, inputHeight = 0, outputWidth = 0, outputHeight = 0;
    };

    struct UpscalerDesc
    {
        UpscalerKind kind = UpscalerKind::None;
        uint32_t inputWidth = 0, inputHeight = 0;   // the colour texture's size (the used region may be smaller)
        uint32_t outputWidth = 0, outputHeight = 0;
    };

    // Frame generation: a picture between the previous presented one and this one. The kinds below; none is wired into the
    // present yet (docs/UPSCALING.md "Frame generation": the game's own frame interpolation re-draws the world at an
    // in-between time and needs no motion vectors).
    enum class FrameGenKind : uint8_t
    {
        None = 0,
        MetalFxInterpolator = 1, // MTLFXFrameInterpolator (macOS 26 / iOS 26): colour, depth, motion, jitter of both frames
        Lsfg = 2,                // Lossless Scaling frame generation (Android Vulkan, rhi/vulkan/framegen.h; optical flow)
        DlssFrameGen = 10,       // DLSS Frame Generation / MFG (Streamline, Reflex): [sa] P3 built, not as a FrameGenerator but in the
                                 // Vulkan present (Device::frameGenInputs; it presents its frames itself), SA_STREAMLINE builds only
        Fsr3FrameGen = 11,       // FSR 3 frame interpolation (FidelityFX): planned
    };
    const char *frameGenName(FrameGenKind kind);

    struct FrameGenInputs
    {
        Texture *color = nullptr; // the newest picture (the HUD left out where the backend can take it separately)
        Texture *prevColor = nullptr; // [sa] the picture before it (MetalFX: the caller keeps it)
        Texture *hud = nullptr;   // the HUD / UI on its own (premultiplied alpha: MetalFX measured, tests/metalfx_framegen), drawn over the generated frames unmoved
        Texture *depth = nullptr;
        Texture *motion = nullptr;
        float jitterX = 0.0f, jitterY = 0.0f;
        float motionScaleX = 1.0f, motionScaleY = 1.0f;
        float frameTimeMs = 16.7f;
        bool reset = false;
        bool depthReversed = true;
        // [sa] the camera that drew `color` (MetalFX: near / far plane, vertical field of view in degrees, width / height)
        float nearPlane = 0.1f, farPlane = 1000.0f, fovY = 70.0f, aspect = 16.0f / 9.0f;
        int generated = 1; // pictures to make between the two (1 = 2x; DLSS MFG: up to 3)
        bool haveCamera = false; // [sa] P3 (DLSS-G): near / far / fovY are the camera's (else nominal values)
    };

    // [sa] A latency marker of the game's own threads (Device::latencyMark): the NVIDIA Reflex / PCL integration. The game thread calls
    // FrameStart (Reflex sleep, simulation start; before the input is sampled), InputSample (where the pad / keyboard / mouse is read)
    // and FrameEnd (simulation end); the device's own thread emits render submit and present markers.
    enum class LatencyMark : uint8_t
    {
        FrameStart,
        InputSample,
        InputSampleController,
        FrameEnd,
    };

    // [sa] P3: DLSS Frame Generation's state for the FPS counter and the `upscale` reply (rhi::Device::frameGenStatus)
    struct FrameGenStatus
    {
        bool loaded = false;      // DLSS-G loaded at the start (the setting was on then)
        bool running = false;     // generating frames now
        int multiplier = 0;       // asked for (2..4), 0 off
        int maxMultiplier = 0;    // what this GPU can (numFramesToGenerateMax + 1)
        double realFps = 0.0;     // frames the game presented per second (the last second)
        double shownFps = 0.0;    // frames the display got per second (real + generated: numFramesActuallyPresented)
        uint64_t frames = 0, presented = 0; // since the start: real frames handed to DLSS-G, frames it presented
        uint32_t status = 0;      // the last sl::DLSSGStatus bits (0 ok)
        uint32_t limitUs = 0;     // Reflex's frame limit for the real frames (0 none)
        std::string why;          // why it is not running (empty: running or off)
        bool unaffordable = false; // [sa] M1: the GPU could not keep the real frames up with it (the device stopped generating; the caller turns the setting off)
        bool outputBgra = false;  // [sa] the generated picture of a window is BGRA (frameGenOutput: `upscale fgshot` swaps red and blue)
        const char *name = "DLSS"; // [sa] M1: the generator's name for the FPS counter ("DLSS", "MetalFX")
        bool vsyncForcedOff = false; // [sa] the swapchain presents immediate because frame generation runs (Vulkan has no V-sync with it)
        bool reflexLoaded = false;   // [sa] Reflex (and PCL) loaded and supported on this GPU, with or without frame generation
        int reflexMode = 0;          // [sa] the Reflex mode in use (0 Off, 1 On, 2 On + Boost; frame generation forces at least 1)
        uint64_t markerFrames = 0;   // [sa] frames whose latency markers came from the game's own threads (not the present thread)
    };

    // [sa] A backend's frame generator for one input (depth / motion) and output (colour) size (Device::createFrameGenerator).
    // Main thread, between passes. encode() makes the picture between in.prevColor and in.color into its own output (RGBA8,
    // sampled); null when it could not run.
    class FrameGenerator
    {
    public:
        virtual ~FrameGenerator() = default;
        virtual FrameGenKind kind() const = 0;
        virtual Texture *encode(const FrameGenInputs &in) = 0;
        uint32_t inputWidth = 0, inputHeight = 0, outputWidth = 0, outputHeight = 0;
    };

    struct FrameGenDesc
    {
        FrameGenKind kind = FrameGenKind::None;
        uint32_t inputWidth = 0, inputHeight = 0;   // depth and motion
        uint32_t outputWidth = 0, outputHeight = 0; // colour (the previous and the new picture, and the generated one)
        // [sa] MetalFX (M1): the UI texture (FrameGenInputs::hud, RGBA8) is composited over the generated picture; `bgra`: the
        // generated picture is made as BGRA8 (the layer's format: it is blitted into a drawable)
        bool ui = false;
        bool bgra = false;
    };
}
