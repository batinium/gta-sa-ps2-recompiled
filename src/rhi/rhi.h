// Render hardware interface (docs/NATIVE_RENDERER.md): the small set of GPU operations the renderer needs, so the
// renderer never sees a graphics API. One backend per API: D3D11 (rhi/d3d11, Windows), Vulkan (rhi/vulkan, Linux, and
// Windows to compare), Metal (rhi/metal, macOS) and null (rhi/null, no GPU work). Immutable pipelines, explicit passes, copies and readbacks as
// plain operations.
//
// Threading: one device, used from one thread (the main thread). No API types appear in this header.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "rhi/upscale.h" // [sa] Upscaler / FrameGen kinds and inputs (docs/UPSCALING.md)

namespace rhi
{
    enum class Format : uint8_t
    {
        Unknown,
        RGBA8,  // 8-bit unorm, R in the lowest byte
        R32F,
        D32F,   // depth
        RG16F,  // [sa] two 16-bit floats (motion vectors, docs/UPSCALING.md); 4 bytes a pixel like the others
    };

    enum TextureUsage : uint32_t
    {
        UsageSampled = 1u << 0,
        UsageRenderTarget = 1u << 1,
        UsageDepth = 1u << 2,
        UsageDynamic = 1u << 3, // rewritten by the CPU often (whole texture)
        // [sa] written by a compute pass of the backend's own (Vulkan: VK_IMAGE_USAGE_STORAGE_BIT; DLSS's output, docs/UPSCALING.md
        // "DLSS"); the other backends ignore it
        UsageStorage = 1u << 4,
    };

    struct TextureDesc
    {
        uint32_t width = 0;
        uint32_t height = 0;
        Format format = Format::RGBA8;
        uint32_t usage = UsageSampled;
        const char *name = nullptr; // debug name
        uint32_t samples = 1;       // > 1: multisampled render target / depth (not sampled: resolveTexture first)
        uint32_t mipLevels = 1;     // 0: the full chain, made from level 0 by generateMips (sampled + render target)
    };

    class Texture
    {
    public:
        virtual ~Texture() = default;
        const TextureDesc &desc() const { return m_desc; }
        uint8_t minAlpha = 0; // [sa] no texel's alpha is below it, as far as its maker knows (0: not looked at)

    protected:
        TextureDesc m_desc;
    };

    // [sa] Device::readTextureAsync's result: RGBA8 rows top-down, rowPitch() bytes apart, valid once done().
    class Readback
    {
    public:
        virtual ~Readback() = default;
        virtual bool done() const = 0;
        virtual bool failed() const { return false; }
        virtual const uint8_t *data() const = 0;
        virtual uint32_t rowPitch() const = 0;
        uint32_t width = 0, height = 0;
    };

    enum class BufferUsage : uint8_t
    {
        Vertex,
        Index,
        Constant,
    };

    struct BufferDesc
    {
        size_t size = 0;
        BufferUsage usage = BufferUsage::Vertex;
        bool dynamic = true; // rewritten by the CPU (whole buffer per update)
        const char *name = nullptr;
        bool everyFrame = false; // [sa] vertices / indices written in every frame that draws them: no copy is kept for later frames
    };

    class Buffer
    {
    public:
        virtual ~Buffer() = default;
        const BufferDesc &desc() const { return m_desc; }
        uint8_t minAlpha = 0; // [sa] a mesh: no vertex colour's alpha is below it (0: not looked at)

    protected:
        BufferDesc m_desc;
    };

    enum class Filter : uint8_t
    {
        Nearest,
        Linear,
    };

    enum class Wrap : uint8_t
    {
        Clamp,
        Repeat,
    };

    struct SamplerDesc
    {
        Filter filter = Filter::Nearest;
        Wrap wrapU = Wrap::Clamp;
        Wrap wrapV = Wrap::Clamp;
        uint32_t anisotropy = 0; // > 1: anisotropic filtering with up to that many samples (Linear)
    };

    class Sampler
    {
    public:
        virtual ~Sampler() = default;
    };

    enum class Topology : uint8_t
    {
        Triangles,
        TriangleStrip,
        Lines,
        Points,
    };

    enum class BlendFactor : uint8_t
    {
        Zero,
        One,
        SrcAlpha,
        InvSrcAlpha,
        DstAlpha,
        InvDstAlpha,
        Src1Alpha,    // dual-source blending
        InvSrc1Alpha,
        Constant,     // the pass's blend constant
        InvConstant,
        DstColor,     // [sa] the destination colour as the source factor (Cd*(1+C))
    };

    enum class BlendOp : uint8_t
    {
        Add,
        Subtract,        // src - dst
        ReverseSubtract, // dst - src
        Min,
        Max,
    };

    struct BlendState
    {
        bool enable = false;
        BlendFactor srcColor = BlendFactor::One;
        BlendFactor dstColor = BlendFactor::Zero;
        BlendOp colorOp = BlendOp::Add;
        BlendFactor srcAlpha = BlendFactor::One;
        BlendFactor dstAlpha = BlendFactor::Zero;
        BlendOp alphaOp = BlendOp::Add;
        uint8_t writeMask = 0xF; // RGBA bits
    };

    enum class Compare : uint8_t
    {
        Never,
        Less,
        Equal,
        LessEqual,
        Greater,
        NotEqual,
        GreaterEqual,
        Always,
    };

    struct DepthState
    {
        bool test = false;
        bool write = false;
        Compare func = Compare::Always;
    };

    enum class VertexFormat : uint8_t
    {
        Float1,
        Float2,
        Float3,
        Float4,
        UByte4Norm,
        UInt1,
    };

    struct VertexAttribute
    {
        const char *semantic = "TEXCOORD"; // HLSL semantic name; GLSL/MSL backends use the order
        uint32_t semanticIndex = 0;
        VertexFormat format = VertexFormat::Float4;
        uint32_t offset = 0;
    };

    // Compiled shader for this device (D3D11: DXBC from fxc; Vulkan: SPIR-V from tools/hlsl_spirv.py; Metal: MSL text
    // from tools/hlsl_msl.py, compiled by the device).
    struct ShaderCode
    {
        const void *data = nullptr;
        size_t size = 0;
    };

    struct PipelineDesc
    {
        ShaderCode vertex;
        ShaderCode pixel;
        std::vector<VertexAttribute> attributes; // empty: vertices come from the vertex id
        uint32_t stride = 0;
        Topology topology = Topology::Triangles;
        BlendState blend;
        DepthState depth;
        bool scissor = false;
        bool depthClip = true; // false: depth outside 0..1 is not clipped (clip distances still apply)
        const char *name = nullptr;
    };

    class Pipeline
    {
    public:
        virtual ~Pipeline() = default;
    };

    // A pass draws into one colour target (null = the swapchain's back buffer, unless depthOnly) and an optional
    // depth target. Colour and depth targets bound together must be the same size.
    struct PassDesc
    {
        Texture *color = nullptr;
        Texture *depth = nullptr;
        bool depthOnly = false; // no colour target: only `depth`
        bool clearColor = false;
        float clearRgba[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        bool clearDepth = false;
        float clearDepthValue = 0.0f;
        const char *name = nullptr;
        // [gta-recomp] the pass draws only inside [0, areaWidth) x [0, areaHeight) of its targets (0: all of them). A tile-based
        // GPU (Metal) then loads and stores only that part; the viewport stays the whole target. Others ignore it.
        uint32_t areaWidth = 0, areaHeight = 0;
    };

    // [gta-recomp] Performance switches flipped while running for A/B measurements (control command `perfab`): -1 = the
    // environment variable's choice (PS2X_HW_PASS_AREA, PS2X_HW_MSAA_3D, PS2X_HW_KEEP_DEPTH, PS2X_RHI_PASS_RESOLVE,
    // PS2X_PRESENT_REPEAT_MS, SA_PRESENT_DEDUP), 0 / 1 = off / on
    struct Tuning
    {
        std::atomic<int> passArea{-1}, msaa3d{-1}, keepDepth{-1}, passResolve{-1};
        std::atomic<int> presentRepeat{-1}; // PS2X_PRESENT_REPEAT_MS (the main loop's repeated presents)
        std::atomic<int> presentDedup{-1};  // [sa] CAMSTRAFE SA_PRESENT_DEDUP (a VBlank that brings the same picture is not presented)
        // [sa] Metal: how the layer's pixels are colour managed. 1 (default) = untagged: the values go to the display as they are,
        // exactly like PCSX2's Metal layer (on a wide-gamut Mac screen the PS2's colours look as vivid as there); 0 = tagged sRGB
        // (converted to the display's profile: duller on a P3 screen). SA_DISPLAY_COLOUR, F2 Image > Colour. Other backends: no effect
        std::atomic<int> displayNative{1};
    };
    Tuning &tuning();
    inline bool tuned(const std::atomic<int> &v, bool envChoice)
    {
        const int t = v.load(std::memory_order_relaxed);
        return t < 0 ? envChoice : t != 0;
    }

    enum class Backend : uint8_t
    {
        D3D11,
        Vulkan,
        Null, // no GPU work: textures read back as zeros (bring-up and tests of the CPU side)
        Metal, // macOS (after Null: the values are kept in sa.ini)
    };
    const char *backendName(Backend backend);         // "D3D11", "Vulkan", "null", "Metal"
    bool backendFromName(const char *name, Backend &out); // d3d11 | vulkan | null | metal, any case
    bool backendBuilt(Backend backend);               // compiled into this build
    Backend defaultBackend();                         // D3D11 on Windows, Metal on macOS, Vulkan elsewhere

    // What the Vulkan backend needs from the window (the platform layer's SDL): opaque to the RHI.
    struct VulkanWindow
    {
        const char *const *(*instanceExtensions)(uint32_t *count) = nullptr; // for the surface
        bool (*createSurface)(void *instance, uint64_t *surface) = nullptr;  // VkInstance -> VkSurfaceKHR
        void (*setFrameRate)(float fps) = nullptr; // [android] the rate the display should run at (frame generation)
    };

    // A graphics card the game can draw with (Graphics > Graphics card; GitHub issue 112: a laptop started the game on
    // its integrated chip). `id` names it in sa.ini and DeviceDesc::gpu: made from the PCI vendor / device ids (and
    // which of several identical cards), so the same card has the same id under D3D11 and Vulkan and across starts.
    struct Gpu
    {
        std::string name;        // as the driver names it ("NVIDIA GeForce GTX 1080 Ti"); " #2" on a second identical card
        uint32_t vendorId = 0;   // PCI
        uint32_t deviceId = 0;
        bool integrated = false; // the CPU's chip (D3D11: DXCore's IsIntegrated, Windows 10 2004+; Vulkan: the device type)
        int id = 0;              // > 0
    };
    int gpuId(uint32_t vendorId, uint32_t deviceId, int ordinal); // ordinal: 0, or n for the n+1th identical card
    // The cards, the fastest first (D3D11: DXGI's high-performance ranking; Vulkan: discrete before integrated). D3D11
    // where it is built (Windows), else Vulkan; software renderers left out. Empty when none can be listed.
    std::vector<Gpu> listGpus();

    // [sa] Direct3D 11: a pass's draws handed over together (PS2X_D3D11_BATCH). Live, from the next frame on: -1 as started, 0, 1
    inline std::atomic<int> d3dBatching{-1};

    struct DeviceDesc
    {
        Backend backend = defaultBackend();
        int gpu = 0; // a Gpu::id; 0 or an id no card has: the fastest (the first of listGpus)
        void *nativeWindow = nullptr; // D3D11: the HWND
        VulkanWindow vulkan;          // Vulkan
        void *metalLayer = nullptr;   // Metal: the window's CAMetalLayer (platform::metalLayer)
        uint32_t width = 0;
        uint32_t height = 0;
        bool debug = false;     // API validation layer (when installed)
        bool offscreen = false; // Vulkan / Metal: no swapchain, the back buffer is a texture (hidden windows: test runs)
        // [sa] Vulkan on Windows, built with SA_STREAMLINE: load NVIDIA Streamline (DLSS, docs/UPSCALING.md "DLSS") before the
        // instance is made. Only when DLSS is chosen at the start (it cannot be loaded later); false: nothing of it is loaded.
        bool streamline = false;
        // [sa] P3 (with `streamline`): DLSS Frame Generation 2..4x asked for at the start (DLSS-G, Reflex and PCL are loaded then
        // too); 0 (the default): not loaded. Read only by the Vulkan backend built with SA_STREAMLINE
        int dlssFrameGen = 0;
        // [sa] Reflex as its own feature (with `streamline`): 0 Off, 1 On, 2 On + Boost. Non-zero loads Reflex and PCL (sl.reflex.dll,
        // sl.pcl.dll, NvLowLatencyVk.dll) with DLSS Super Resolution alone, so the latency markers exist without frame generation.
        int reflexMode = 0;
        // [sa] (with `streamline`) SA_FG_PRELOAD=1: DLSS-G is loaded at the start although frame generation is off, so 2x / 3x / 4x
        // can be switched on while playing (no restart). Off by default: with DLSS-G loaded the swapchain has Streamline's buffers.
        bool dlssFrameGenPreload = false;
    };

    class Device
    {
    public:
        virtual ~Device() = default;

        virtual Backend backend() const = 0;
        virtual const std::string &adapterName() const = 0;
        // [sa] PS2X_MEM_STATS: bytes the graphics driver has allocated for this device (Metal: MTLDevice.currentAllocatedSize, which
        // is unified memory and counts in the process footprint); 0 where the backend cannot say
        virtual uint64_t allocatedBytes() const { return 0; }
        // [sa] the card's own memory in bytes; 0 where the GPU shares the computer's memory (phones, Apple, integrated graphics)
        // or the backend cannot say. src/game/sa_texmod.cpp limits texture packs by it
        virtual uint64_t ownMemoryBytes() const { return 0; }
        // [sa] the longest side a 2D texture may have
        virtual uint32_t maxTextureSide() const { return 16384u; }
        // [sa] the GPU sits in the processor and shares its power
        virtual bool sharesProcessor() const { return ownMemoryBytes() == 0u; }

        // ---- resources --------------------------------------------------------------------------------------------
        // `data`: initial contents, rows top-down, `rowPitch` bytes apart (0 = tightly packed).
        virtual std::unique_ptr<Texture> createTexture(const TextureDesc &desc, const void *data = nullptr, uint32_t rowPitch = 0) = 0;
        virtual void updateTexture(Texture &texture, uint32_t x, uint32_t y, uint32_t width, uint32_t height, const void *data,
                                   uint32_t rowPitch = 0) = 0;
        // Waits for the GPU and copies a region out (RGBA8 / R32F, and D32F with one sample). Slow: screenshots, dumps, tests.
        virtual bool readTexture(Texture &texture, uint32_t x, uint32_t y, uint32_t width, uint32_t height, void *out,
                                 uint32_t rowPitch = 0) = 0;
        // [sa] Gameplay recording (core/capture/record.h): an RGBA8 region copied out without waiting - the copy is queued
        // with this frame's work and done() turns true when the GPU has run it (a frame or two later). Data and done()
        // may be read from any thread; the result may outlive nothing but the device. Backends without their own
        // (D3D11, Vulkan, null for now) read synchronously here (one GPU wait) and hand back a finished result.
        virtual std::shared_ptr<Readback> readTextureAsync(Texture &texture, uint32_t x, uint32_t y, uint32_t width, uint32_t height);
        virtual void copyTexture(Texture &dst, uint32_t dstX, uint32_t dstY, Texture &src, uint32_t srcX, uint32_t srcY,
                                 uint32_t width, uint32_t height) = 0;
        // a multisampled texture averaged into a single-sampled one of the same size and format
        // [gta-recomp] width / height > 0: only [0, width) x [0, height) (the rest of dst keeps its contents; D3D11: all of it)
        virtual void resolveTexture(Texture &dst, Texture &src, uint32_t width = 0, uint32_t height = 0) = 0;
        // [sa] ... and a multisampled depth buffer too (D32F)
        virtual bool resolvesDepth() const { return false; }
        // the mip chain of a texture made with mipLevels 0, from level 0
        virtual void generateMips(Texture &texture) = 0;
        // A sampled RGBA8 texture with its mip chain given: `levels[i]` is level i (max(1, width >> i) x max(1, height >>
        // i), tightly packed), `levelCount` of them. Not a render target and no generateMips: a burst of new textures
        // costs one plain creation each (PERFORMANCE.md 21).
        virtual std::unique_ptr<Texture> createTextureLevels(const TextureDesc &desc, const void *const *levels, uint32_t levelCount) = 0;
        // True when createTexture (one level, with data, not a target) and createTextureLevels may be called from any
        // thread while the owner draws (D3D11: device creation calls are free-threaded; Vulkan: the image is made there
        // and its first contents staged, then recorded into the set-up commands at the owner's next submit).
        virtual bool freeThreadedCreation() const { return false; }
        // [android] BlendFactor::Src1Alpha / InvSrc1Alpha may be used (dual-source blending). D3D11 and Metal always have
        // it; Vulkan when the GPU has dualSrcBlend (Arm Mali does not): without it the GS renderer blends with ordinary
        // factors and the blend constant (gs_hw.cpp toSingleSource)
        virtual bool dualSourceBlend() const { return true; }
        // [sa] Vertex shaders may write clip distances. D3D11 and Metal always; Vulkan when the GPU has shaderClipDistance
        // (Arm Mali does not): without it the GS renderer takes the NO_CLIP_DISTANCE shaders
        virtual bool clipDistance() const { return true; }
        // [stories] A texture another device of this process can open (the one-process host: the background game's
        // picture handed to the front game's renderer on the GPU). RGBA8, sampled + render target, with a lock (D3D11: a
        // keyed mutex) taken around each use by either device. `handle` identifies it within the process. Null (and
        // handle 0): not supported by this backend - the caller keeps the CPU path.
        virtual std::unique_ptr<Texture> createSharedTexture(const TextureDesc &desc, uint64_t &handle)
        {
            (void)desc;
            handle = 0;
            return nullptr;
        }
        virtual std::unique_ptr<Texture> openSharedTexture(uint64_t handle, const TextureDesc &desc)
        {
            (void)handle;
            (void)desc;
            return nullptr;
        }
        // false: not taken in timeoutMs (the other device holds it); then the texture must not be used
        virtual bool lockShared(Texture &texture, uint32_t timeoutMs)
        {
            (void)texture;
            (void)timeoutMs;
            return true;
        }
        virtual void unlockShared(Texture &texture) { (void)texture; }

        virtual std::unique_ptr<Buffer> createBuffer(const BufferDesc &desc, const void *data = nullptr) = 0;
        virtual void updateBuffer(Buffer &buffer, const void *data, size_t size) = 0; // from offset 0, the rest discarded

        virtual std::unique_ptr<Sampler> createSampler(const SamplerDesc &desc) = 0;
        virtual std::unique_ptr<Pipeline> createPipeline(const PipelineDesc &desc) = 0;

        // ---- drawing ----------------------------------------------------------------------------------------------
        // beginPass sets the viewport to the whole target and clears the scissor to it.
        virtual void beginPass(const PassDesc &pass) = 0;
        virtual void endPass() = 0;
        virtual void setViewport(float x, float y, float width, float height) = 0;
        virtual void setScissor(int x, int y, int width, int height) = 0;
        virtual void setBlendConstant(const float rgba[4]) = 0;
        virtual void setPipeline(Pipeline &pipeline) = 0;
        virtual void setVertexBuffer(Buffer &buffer, uint32_t offset = 0) = 0;
        virtual void setIndexBuffer(Buffer &buffer, bool uint32Indices) = 0;
        virtual void setTexture(uint32_t slot, Texture *texture, Sampler *sampler) = 0; // pixel shader
        virtual void setConstants(uint32_t slot, Buffer &buffer) = 0;                    // vertex + pixel shader
        virtual void draw(uint32_t vertexCount, uint32_t firstVertex = 0) = 0;
        virtual void drawIndexed(uint32_t indexCount, uint32_t firstIndex = 0, int32_t baseVertex = 0) = 0;

        virtual void pushMarker(const char *name) = 0; // debugger / profiler annotations
        virtual void popMarker() = 0;

        // ---- [sa] upscaling (rhi/upscale.h, docs/UPSCALING.md) ----------------------------------------------------
        // The backend's own upscaler of desc.kind for one input / output size (Metal: MetalFX). Null with `why` set when
        // the kind is not available here (not this backend, OS too old, not built); the portable kinds (Fsr1) are not made
        // here but by the renderer (render/upscaler.cpp) through the calls above.
        virtual std::unique_ptr<Upscaler> createUpscaler(const UpscalerDesc &desc, std::string &why)
        {
            (void)desc;
            why = "not available with this renderer";
            return nullptr;
        }
        // [sa] The backend's own frame generator (rhi/upscale.h; Metal: MTLFXFrameInterpolator, macOS 26+). Null with `why` set
        // when not available here.
        virtual std::unique_ptr<FrameGenerator> createFrameGenerator(const FrameGenDesc &desc, std::string &why)
        {
            (void)desc;
            why = "not available with this renderer";
            return nullptr;
        }
        // [sa] GPU time of the work encoded between gpuSpanBegin() and gpuSpanEnd(slot) (slot 0..3), in ms once the GPU ran
        // it (a frame or two later); < 0: not measured / not supported (Metal: the span is a command buffer of its own).
        virtual void gpuSpanBegin() {}
        virtual void gpuSpanEnd(int slot) { (void)slot; }
        virtual double gpuSpanMs(int slot) const
        {
            (void)slot;
            return -1.0;
        }

        // ---- swapchain --------------------------------------------------------------------------------------------
        virtual void backbufferSize(uint32_t &width, uint32_t &height) const = 0;
        virtual void resize(uint32_t width, uint32_t height) = 0;
        // Immediate: as soon as it is drawn, never torn (flip model: a newer frame replaces one not shown yet);
        // Vsync: waits for the display's refresh; Tearing: at once, mid-refresh if need be (lowest latency, VRR - falls
        // back to Immediate where the system can't).
        enum class PresentMode : uint8_t
        {
            Immediate,
            Vsync,
            Tearing,
        };
        virtual void present(PresentMode mode) = 0;
        // [android] The window's native surface was replaced (platform::surfaceGeneration changed): drop the swapchain and
        // the surface and make them again from the window. Between frames, main thread. A no-op where the surface lives
        // as long as the window (D3D11, Metal, the null backend, Vulkan off-screen).
        virtual bool recreateSurface() { return true; }
        // [sa] A second output (a two-screen handheld's other display; docs/ANDROID.md "A second screen"): a texture of ours shown on
        // another native window (Android: ANativeWindow *, width x height its size). Main thread, between frames (after
        // present). Nothing exists until it is opened, and it never waits: showSecondOutput skips the picture when the
        // display has no image free. Lost: the window is gone, close it. Only Vulkan has one.
        enum class SecondShow : uint8_t
        {
            Shown,
            Skipped,
            Lost,
        };
        virtual bool openSecondOutput(void *nativeWindow, uint32_t width, uint32_t height, std::string &why)
        {
            (void)nativeWindow, (void)width, (void)height;
            why = "this renderer has no second output";
            return false;
        }
        virtual SecondShow showSecondOutput(Texture &picture) { return (void)picture, SecondShow::Lost; }
        virtual void closeSecondOutput() {}
        // The input snapshot time (steady_clock ns) of the frame about to be presented: a backend that can tell when the
        // GPU finished it reports the input-to-screen delay (Vulkan: PS2X_RHI_STATS). Before present.
        virtual void setFrameInputTime(int64_t) {}
        // [sa] P3: DLSS Frame Generation (Vulkan + SA_STREAMLINE; elsewhere these do nothing). Before present: this frame's
        // inputs (in.color the HUD-less picture and in.hud the UI with alpha, both the back buffer's size; depth / motion at
        // render size); null: none this frame (generation pauses). The multiplier (0 off, 2..4) and Reflex's limit for the
        // real frames can change while running.
        virtual void frameGenInputs(const FrameGenInputs *in) { (void)in; }
        virtual FrameGenStatus frameGenStatus() const { return {}; }
        virtual void setFrameGenMultiplier(int multiplier) { (void)multiplier; }
        virtual void setFrameLimitUs(uint32_t us) { (void)us; }
        // [sa] NVIDIA Reflex (Vulkan + SA_STREAMLINE; elsewhere nothing): the mode (0 Off, 1 On, 2 On + Boost) can change while running
        // (the user's setting; frame generation forces at least On inside). latencyMark: any thread, the game thread's markers;
        // a no-op when Reflex is not loaded. latencyAvailable: Reflex is loaded and runs on this GPU.
        // [sa] Frame generation paused by the base frame rate guard: the multiplier setting stays (so does the swapchain's present mode),
        // the generator makes nothing while held (DLSS-G mode off)
        virtual void setFrameGenHold(bool hold) { (void)hold; }
        virtual void setReflexMode(int mode) { (void)mode; }
        virtual void latencyMark(LatencyMark mark) { (void)mark; }
        virtual bool latencyAvailable() const { return false; }
        // [sa] "Low latency": one frame in flight and the fewest swapchain images that keep the speed (Vulkan; elsewhere nothing)
        virtual void setLowLatency(bool on) { (void)on; }
        // [sa] M1 (Metal): the last generated picture (an RGBA8 / BGRA8 texture the next generation overwrites), for a check that
        // reads it back (`upscale fgshot`); null when none was made
        virtual Texture *frameGenOutput() { return nullptr; }

        // ---- Dear ImGui renderer (the ImGui context belongs to the platform layer) ---------------------------------
        virtual bool uiInit() = 0;
        virtual void uiNewFrame() = 0;               // before ImGui::NewFrame
        virtual void uiRender(void *imDrawData) = 0; // ImDrawData *, into the current pass
        virtual void uiShutdown() = 0;
    };

    // The device of desc.backend. Null with `error` set when that backend isn't built or no device / swapchain could be
    // made.
    std::unique_ptr<Device> createDevice(const DeviceDesc &desc, std::string &error);
    // [sa] Device::ownMemoryBytes of the last device made, readable on any thread (0 before the first one)
    uint64_t cardMemoryBytes();
    // [sa] Device::maxTextureSide of the last device made, the same way (16384 before the first one)
    uint32_t maxTextureSide();

    // The backends (rhi.cpp calls them; each exists only when built).
    std::unique_ptr<Device> createD3D11Device(const DeviceDesc &desc, std::string &error);
    std::unique_ptr<Device> createVulkanDevice(const DeviceDesc &desc, std::string &error);
    std::unique_ptr<Device> createNullDevice(const DeviceDesc &desc, std::string &error);
    std::unique_ptr<Device> createMetalDevice(const DeviceDesc &desc, std::string &error);
    std::vector<Gpu> listD3D11Gpus();  // listGpus() for each backend
    std::vector<Gpu> listVulkanGpus();
    std::vector<Gpu> listMetalGpus();
    // Fills in the ids (and " #2" names) of a list in its final order: shared by the backends so they agree.
    void numberGpus(std::vector<Gpu> &gpus);

    // [sa] The device report (src/debug/device_info.h, docs/DEBUGGING.md): what the graphics device is and what its driver
    // supports, written once the device is made (the Vulkan backend fills in everything; the others the names only), and
    // the graphics events a tester needs for a bug (device lost, a swapchain or pipeline the driver refused). Any thread.
    struct DeviceReport
    {
        std::string backend, adapter; // "Vulkan", "Adreno (TM) 830 (Qualcomm ...)"
        std::string json;             // an object: the physical device, driver, features, limits, memory, formats, surface
        std::string summary;          // the same in a few lines of text for the top of the log
    };
    void setDeviceReport(const DeviceReport &report);
    DeviceReport deviceReport();
    // One event: `kind` ("device_lost", "swapchain", "shader", "pipeline", "submit", "present"), `text` the whole story. The
    // same event repeated is counted, not stored again; the log gets a "[gpu-event]" line for the first.
    void noteGpuEvent(const char *kind, const std::string &text);
    std::string gpuEventsJson(); // [{"seconds":..,"kind":..,"text":..,"count":..}], newest last
    std::string gpuEventsText(); // the same, a line each
}
