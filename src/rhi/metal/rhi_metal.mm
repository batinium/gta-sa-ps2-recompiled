// Metal backend of rhi.h (macOS on Apple Silicon, docs/MACOS.md). The only file that sees Metal. Objective-C++ with
// ARC. It keeps D3D11's behaviour, which the renderer was written against (rhi_d3d11.cpp), as the Vulkan backend does:
//
// - Metal's clip space is D3D's (y up, depth 0..1, pixel centres at +0.5): no flip.
// - Shaders are MSL text (tools/hlsl_msl.py: HLSL -> SPIR-V -> SPIRV-Cross), compiled here at run time with fast math
//   off - the Command Line Tools have no Metal compiler, the OS does. Bindings follow the D3D registers: cbuffer bN ->
//   [[buffer(N)]] in both stages, tN -> [[texture(N)]], sN -> [[sampler(N)]]; vertex buffers at buffer 30.
// - Unbound texture slots read zeros (a 1x1 black texture and a default sampler), as D3D's null views do; so does a
//   texture that is also the pass's target.
// - State (pipeline, buffers, textures, viewport, scissor) stays set across draws and passes, as in D3D11; beginPass
//   unbinds the textures and resets the viewport and scissor to the target. Each new render encoder gets it all again.
// - Dynamic buffers rewritten whole (WRITE_DISCARD): each update takes a new slice of the frame's upload ring, so
//   draws encoded earlier keep their data; a buffer drawn in a later frame without an update is copied again from its
//   CPU copy.
// - A pass's render encoder starts at its first draw; copies, uploads and readbacks inside a pass end it and the next
//   draw starts another that loads the contents (counted as suspends in PS2X_RHI_STATS: on a tile-based GPU each one
//   stores and reloads the target).
// - New render targets and depth textures start cleared to zero (D3D drivers hand them out that way).
// - Objects freed while the GPU may still use them stay alive: command buffers retain what they use. Freed objects
//   unbind themselves.
#include "rhi/rhi.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "rhi/present_log.h" // [sa] PS2X_PRESENT_LOG: the present timeline
#include "rhi/framegen_pace.h" // [sa] M1: MetalFX frame generation's pacing

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#if __has_include(<MetalFX/MetalFX.h>) // [sa] docs/UPSCALING.md: weak-linked (src/rhi/CMakeLists.txt), checked at run time
#import <MetalFX/MetalFX.h>
#define SA_HAVE_METALFX 1
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#if !__has_feature(objc_arc)
#error "rhi_metal.mm is built with ARC (-fobjc-arc)"
#endif

// [fork] what @autoreleasepool compiles to (libobjc), for AutoreleaseScope below
extern "C" void *objc_autoreleasePoolPush(void);
extern "C" void objc_autoreleasePoolPop(void *pool);

namespace rhi
{
    namespace
    {
        constexpr uint32_t kFrames = 2;             // frames in flight
        constexpr uint32_t kUniformSlots = 4;       // cbuffer b0..b3
        constexpr uint32_t kTextureSlots = 8;       // t0..t7 / s0..s7
        constexpr uint32_t kVertexBufferIndex = 30; // tools/hlsl_msl.py
        constexpr size_t kRingChunk = 8u << 20;
        constexpr size_t kRingAlign = 256u;

        MTLPixelFormat pixelFormat(Format f) // dup-ok: each backend maps Format to its own API's formats (rhi_vulkan / rhi_d3d11)
        {
            switch (f)
            {
            case Format::RGBA8: return MTLPixelFormatRGBA8Unorm;
            case Format::R32F: return MTLPixelFormatR32Float;
            case Format::D32F: return MTLPixelFormatDepth32Float;
            case Format::RG16F: return MTLPixelFormatRG16Float; // [sa] motion vectors
            default: return MTLPixelFormatInvalid;
            }
        }

        uint32_t bytesPerPixel(Format f) { return f == Format::Unknown ? 0u : 4u; }

        MTLBlendFactor blendFactor(BlendFactor f)
        {
            switch (f)
            {
            case BlendFactor::Zero: return MTLBlendFactorZero;
            case BlendFactor::One: return MTLBlendFactorOne;
            case BlendFactor::SrcAlpha: return MTLBlendFactorSourceAlpha;
            case BlendFactor::InvSrcAlpha: return MTLBlendFactorOneMinusSourceAlpha;
            case BlendFactor::DstAlpha: return MTLBlendFactorDestinationAlpha;
            case BlendFactor::InvDstAlpha: return MTLBlendFactorOneMinusDestinationAlpha;
            case BlendFactor::Src1Alpha: return MTLBlendFactorSource1Alpha;
            case BlendFactor::InvSrc1Alpha: return MTLBlendFactorOneMinusSource1Alpha;
            case BlendFactor::Constant: return MTLBlendFactorBlendColor;
            case BlendFactor::InvConstant: return MTLBlendFactorOneMinusBlendColor;
            case BlendFactor::DstColor: return MTLBlendFactorDestinationColor;
            }
            return MTLBlendFactorOne;
        }

        MTLBlendOperation blendOp(BlendOp op)
        {
            switch (op)
            {
            case BlendOp::Add: return MTLBlendOperationAdd;
            case BlendOp::Subtract: return MTLBlendOperationSubtract;
            case BlendOp::ReverseSubtract: return MTLBlendOperationReverseSubtract;
            case BlendOp::Min: return MTLBlendOperationMin;
            case BlendOp::Max: return MTLBlendOperationMax;
            }
            return MTLBlendOperationAdd;
        }

        MTLCompareFunction compare(Compare c)
        {
            switch (c)
            {
            case Compare::Never: return MTLCompareFunctionNever;
            case Compare::Less: return MTLCompareFunctionLess;
            case Compare::Equal: return MTLCompareFunctionEqual;
            case Compare::LessEqual: return MTLCompareFunctionLessEqual;
            case Compare::Greater: return MTLCompareFunctionGreater;
            case Compare::NotEqual: return MTLCompareFunctionNotEqual;
            case Compare::GreaterEqual: return MTLCompareFunctionGreaterEqual;
            case Compare::Always: return MTLCompareFunctionAlways;
            }
            return MTLCompareFunctionAlways;
        }

        MTLVertexFormat vertexFormat(VertexFormat f)
        {
            switch (f)
            {
            case VertexFormat::Float1: return MTLVertexFormatFloat;
            case VertexFormat::Float2: return MTLVertexFormatFloat2;
            case VertexFormat::Float3: return MTLVertexFormatFloat3;
            case VertexFormat::Float4: return MTLVertexFormatFloat4;
            case VertexFormat::UByte4Norm: return MTLVertexFormatUChar4Normalized;
            case VertexFormat::UInt1: return MTLVertexFormatUInt;
            }
            return MTLVertexFormatFloat4;
        }

        MTLPrimitiveType primitive(Topology t)
        {
            switch (t)
            {
            case Topology::Triangles: return MTLPrimitiveTypeTriangle;
            case Topology::TriangleStrip: return MTLPrimitiveTypeTriangleStrip;
            case Topology::Lines: return MTLPrimitiveTypeLine;
            case Topology::Points: return MTLPrimitiveTypePoint;
            }
            return MTLPrimitiveTypeTriangle;
        }

        // the RHI's write mask is R = bit 0 ... A = bit 3 (D3D's); Metal's is A = bit 0 ... R = bit 3
        MTLColorWriteMask writeMask(uint8_t m)
        {
            MTLColorWriteMask out = MTLColorWriteMaskNone;
            if (m & 1u)
                out |= MTLColorWriteMaskRed;
            if (m & 2u)
                out |= MTLColorWriteMaskGreen;
            if (m & 4u)
                out |= MTLColorWriteMaskBlue;
            if (m & 8u)
                out |= MTLColorWriteMaskAlpha;
            return out;
        }

        NSString *nsString(const char *s) { return s ? [NSString stringWithUTF8String:s] : nil; }

        // [fork] An autorelease pool for one call. The game's threads (the main loop, the GS stage's texture helpers)
        // never drain one, so every autoreleased object stayed alive for good: each blit encoder ([cmd
        // blitCommandEncoder] - one per upload / copy / readback run), the buffers it had used (readback staging), and
        // each texture's label string. Seen in a 20-minute run (heap): 183,000 blit encoders, 103,000 Metal buffers
        // (our live ones: 9,000), 150,000 strings; GPU memory ("IOAccelerator (graphics)") 346 MB -> 1.1 GB. The calls
        // that make such objects open one of these (a scope, so it is popped on every return). [stories] So does every call
        // that ends an encoder or commits: the driver ends an encoder late, often in the commit, and reads its label there
        // ([label UTF8String]). present() had none, which kept one 48-byte string a frame on the main thread for good.
        struct AutoreleaseScope
        {
            void *pool = objc_autoreleasePoolPush();
            AutoreleaseScope() = default;
            AutoreleaseScope(const AutoreleaseScope &) = delete;
            AutoreleaseScope &operator=(const AutoreleaseScope &) = delete;
            ~AutoreleaseScope() { objc_autoreleasePoolPop(pool); }
        };

        class MetalDevice;

        // [sa] macOS quit crash: buffers and pipelines unbind themselves from the device (forget), but one that outlives the
        // device (a static / late-destroyed owner) wrote into the freed device object. They now go through this link, which
        // the device clears first thing in its destructor.
        struct DeviceLink
        {
            MetalDevice *dev = nullptr;
        };

        class MtlTexture final : public Texture
        {
        public:
            MtlTexture(MetalDevice *owner, const TextureDesc &desc) : owner(owner) { m_desc = desc; }
            ~MtlTexture() override;
            MetalDevice *owner;
            id<MTLTexture> texture = nil;
            id<MTLTexture> resolvePartner = nil; // [gta-recomp] multisampled: where it was last resolved to (passResolve)
        };

        // [sa] readTextureAsync: a shared-memory staging buffer the blit fills; done once its command buffer completed.
        // Staging buffers go back to a small pool when the result is freed (on any thread).
        struct ReadbackPool
        {
            std::mutex mutex;
            std::vector<id<MTLBuffer>> free;
        };

        class MtlReadback final : public Readback
        {
        public:
            ~MtlReadback() override
            {
                // An abandoned readback may still be in flight. Never recycle its buffer until the GPU has finished.
                if (!buffer || !pool || !finished.load(std::memory_order_acquire))
                    return;
                std::lock_guard<std::mutex> lock(pool->mutex);
                if (pool->free.size() < 6)
                    pool->free.push_back(buffer);
            }
            bool done() const override { return finished.load(std::memory_order_acquire); }
            bool failed() const override { return error.load(std::memory_order_acquire); }
            const uint8_t *data() const override { return static_cast<const uint8_t *>([buffer contents]); }
            uint32_t rowPitch() const override { return pitch; }
            id<MTLBuffer> buffer = nil;
            uint32_t pitch = 0;
            std::shared_ptr<ReadbackPool> pool;
            std::atomic<bool> finished{false}, error{false};
        };

        class MtlBuffer final : public Buffer
        {
        public:
            MtlBuffer(const std::shared_ptr<DeviceLink> &link, const BufferDesc &desc) : link(link) { m_desc = desc; }
            ~MtlBuffer() override;
            std::shared_ptr<DeviceLink> link;
            id<MTLBuffer> buffer = nil;      // static buffers (dynamic = false): their own storage
            std::vector<uint8_t> shadow;     // dynamic buffers: the CPU copy, placed in the frame's ring when used
            id<MTLBuffer> placed = nil;      // ... where the current contents are this frame
            size_t placedOffset = 0;
            uint64_t placedFrame = ~0ull;
        };

        class MtlSampler final : public Sampler
        {
        public:
            id<MTLSamplerState> state = nil;
        };

        class MtlPipeline final : public Pipeline
        {
        public:
            MtlPipeline(const std::shared_ptr<DeviceLink> &link) : link(link) {}
            ~MtlPipeline() override;
            std::shared_ptr<DeviceLink> link;
            PipelineDesc desc;
            id<MTLFunction> vs = nil, ps = nil;
            MTLVertexDescriptor *vertexDescriptor = nil;
            MTLPrimitiveType primitive = MTLPrimitiveTypeTriangle;
            std::unordered_map<uint32_t, id<MTLRenderPipelineState>> variants; // by (colour, depth, samples)
            bool failed = false;
        };

        struct Ring
        {
            struct Chunk
            {
                id<MTLBuffer> buffer;
                size_t used = 0;
            };
            std::vector<Chunk> chunks;
            size_t current = 0;

            void reset()
            {
                for (Chunk &c : chunks)
                    c.used = 0;
                current = 0;
                // keep at most four chunks (32 MB) a frame between bursts
                if (chunks.size() > 4u)
                    chunks.resize(4u);
            }
        };

        // [sa] docs/UPSCALING.md: MetalFX's spatial scaler for one input texture size / output size. Its output is a texture
        // of its own (the usage the scaler asks for); encode() runs it into the frame's command buffer between passes.
        class MtlFxSpatial final : public Upscaler
        {
        public:
            explicit MtlFxSpatial(MetalDevice *owner) : owner(owner) {}
            UpscalerKind kind() const override { return UpscalerKind::MetalFxSpatial; }
            Texture *encode(const UpscaleInputs &in) override;
            MetalDevice *owner;
#if SA_HAVE_METALFX
            id<MTLFXSpatialScaler> scaler = nil;
#endif
            std::unique_ptr<MtlTexture> output;
        };

        // [sa] docs/UPSCALING.md: MetalFX's temporal scaler (MTLFXTemporalScaler) for one input / output size: the jittered picture,
        // its depth (reversed: larger = nearer) and motion (RG16F, input pixels, current -> previous) accumulated over frames.
        class MtlFxTemporal final : public Upscaler
        {
        public:
            explicit MtlFxTemporal(MetalDevice *owner) : owner(owner) {}
            UpscalerKind kind() const override { return UpscalerKind::MetalFxTemporal; }
            Texture *encode(const UpscaleInputs &in) override;
            MetalDevice *owner;
#if SA_HAVE_METALFX
            id<MTLFXTemporalScaler> scaler = nil;
#endif
            std::unique_ptr<MtlTexture> output;
            bool first = true;
        };

        // [sa] The factors the jitter handed to MetalFX (the temporal scaler and the interpolator) is multiplied by: SA_MFX_JITTER_SIGN=-1
        // flips both axes; TEST ONLY: `upscale jsign <sx> [<sy>]` / SA_DLSS_JITTER_SIGN[_Y] (rhi/upscale.h) also move them, per axis
        void mfxJitterSign(float &sx, float &sy)
        {
            static const float flip = sa_env::intOr("SA_MFX_JITTER_SIGN", 1) < 0 ? -1.0f : 1.0f;
            dlssJitterSign(sx, sy);
            sx *= flip, sy *= flip;
        }

        // [sa] docs/UPSCALING.md "Frame generation": MetalFX's frame interpolator (MTLFXFrameInterpolator, macOS 26+), the picture
        // between two finished ones from the newer one's depth and motion
        class MtlFxInterp final : public FrameGenerator
        {
        public:
            explicit MtlFxInterp(MetalDevice *owner) : owner(owner) {}
            FrameGenKind kind() const override { return FrameGenKind::MetalFxInterpolator; }
            Texture *encode(const FrameGenInputs &in) override;
            MetalDevice *owner;
#if SA_HAVE_METALFX
            id scaler = nil; // id<MTLFXFrameInterpolator> (the protocol is macOS 26+)
#endif
            std::unique_ptr<MtlTexture> output;
            bool ui = false; // [sa] M1: made with a UI texture
        };

        class MetalDevice final : public Device
        {
        public:
            MetalDevice() = default;

            bool init(const DeviceDesc &desc, std::string &error)
            {
                id<MTLDevice> device = nil;
#if defined(SA_IOS) // [ios] MTLCopyAllDevices is iOS 18+ (MetalFX spatial / temporal start at iOS 16): the one GPU
                NSArray<id<MTLDevice>> *all = MTLCreateSystemDefaultDevice() ? @[ MTLCreateSystemDefaultDevice() ] : @[];
#else
                NSArray<id<MTLDevice>> *all = MTLCopyAllDevices();
#endif
                for (id<MTLDevice> d in all)
                    if (desc.gpu && gpuIdOf(d) == desc.gpu)
                        device = d;
                if (!device)
                    device = MTLCreateSystemDefaultDevice();
                if (!device)
                {
                    error = "no Metal device";
                    return false;
                }
                m_device = device;
                m_adapterName = [[device name] UTF8String];
                m_queue = [device newCommandQueueWithMaxCommandBufferCount:64];
                m_frameSemaphore = dispatch_semaphore_create(kFrames);
                m_debug = desc.debug;
                m_stats = sa_env::isSet("PS2X_RHI_STATS");
                initGpuTiming(device); // [gta-recomp] PS2X_RHI_GPU_TIMING
                m_width = std::max(1u, desc.width);
                m_height = std::max(1u, desc.height);
                logGpus(all, device);
                logMetalFx(device); // [sa] docs/UPSCALING.md
                m_fgSupported = interpolationSupported(device); // [sa] M1

                if (desc.metalLayer && !desc.offscreen)
                {
                    m_layer = (__bridge CAMetalLayer *)desc.metalLayer;
                    m_layer.device = device;
                    m_layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
                    m_layer.framebufferOnly = YES;
                    m_layer.maximumDrawableCount = 3;
#if !defined(SA_IOS) // [ios] iOS always presents in step with the display (no displaySyncEnabled there)
                    m_layer.displaySyncEnabled = YES;
#endif
                    m_layer.drawableSize = CGSizeMake(m_width, m_height);
                    applyColourSpace(); // [sa] tagged sRGB (as D3D11's and Vulkan's UNORM swapchains) or untagged (as PCSX2)
                }
                else
                    makeOffscreenBack();

                // what an unbound slot reads (D3D's null views read zeros)
                MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                                              width:1
                                                                                             height:1
                                                                                          mipmapped:NO];
                td.storageMode = MTLStorageModeShared;
                td.usage = MTLTextureUsageShaderRead;
                m_dummyTexture = [device newTextureWithDescriptor:td];
                const uint32_t black = 0;
                [m_dummyTexture replaceRegion:MTLRegionMake2D(0, 0, 1, 1) mipmapLevel:0 withBytes:&black bytesPerRow:4];
                MTLSamplerDescriptor *sd = [MTLSamplerDescriptor new];
                m_defaultSampler = [device newSamplerStateWithDescriptor:sd];
                m_zeroBuffer = [device newBufferWithLength:4096 options:MTLResourceStorageModeShared];
                std::memset([m_zeroBuffer contents], 0, 4096);
                return true;
            }

            ~MetalDevice() override
            {
                m_link->dev = nullptr; // [sa] resources destroyed after this point no longer call back into the device
                endEncoders();
                if (m_cmd)
                {
                    if (m_frameOpen) // [sa] the open frame's semaphore slot is given back (no completion handler was added yet)
                    {
                        dispatch_semaphore_t sem = m_frameSemaphore;
                        [m_cmd addCompletedHandler:^(id<MTLCommandBuffer>) {
                          dispatch_semaphore_signal(sem);
                        }];
                        m_frameOpen = false;
                    }
                    [m_cmd commit];
                    [m_cmd waitUntilCompleted];
                    m_cmd = nil;
                }
                else if (m_frameOpen) // flushed mid-frame: the slot is still held
                {
                    dispatch_semaphore_signal(m_frameSemaphore);
                    m_frameOpen = false;
                }
                // let the frames in flight finish
                for (uint32_t i = 0; i < kFrames; ++i)
                    dispatch_semaphore_wait(m_frameSemaphore, DISPATCH_TIME_FOREVER);
                for (uint32_t i = 0; i < kFrames; ++i)
                    dispatch_semaphore_signal(m_frameSemaphore);
            }

            Backend backend() const override { return Backend::Metal; }
            const std::string &adapterName() const override { return m_adapterName; }
            uint64_t allocatedBytes() const override { return m_device ? static_cast<uint64_t>([m_device currentAllocatedSize]) : 0u; } // [sa] PS2X_MEM_STATS

            static int gpuIdOf(id<MTLDevice> d)
            {
                const uint64_t r = [d registryID];
                return gpuId(0x106Bu, static_cast<uint32_t>(r ^ (r >> 32)), 0);
            }

            // [sa] M1: MetalFX frame interpolation on this system and GPU (macOS 26 / iOS 26)
            static bool interpolationSupported(id<MTLDevice> d)
            {
#if SA_HAVE_METALFX && defined(__MAC_26_0)
                if (@available(macOS 26.0, iOS 26.0, *))
                    return NSClassFromString(@"MTLFXFrameInterpolatorDescriptor") && [MTLFXFrameInterpolatorDescriptor supportsDevice:d];
#endif
                (void)d;
                return false;
            }

            // [sa] what MetalFX offers on this system and GPU (docs/UPSCALING.md): one line at start-up
            static void logMetalFx(id<MTLDevice> d)
            {
                bool spatial = false, temporal = false, interp = false;
#if SA_HAVE_METALFX
                if (@available(macOS 13.0, iOS 16.0, *))
                {
                    if (NSClassFromString(@"MTLFXSpatialScalerDescriptor"))
                        spatial = [MTLFXSpatialScalerDescriptor supportsDevice:d];
                    if (NSClassFromString(@"MTLFXTemporalScalerDescriptor"))
                        temporal = [MTLFXTemporalScalerDescriptor supportsDevice:d];
                }
                interp = interpolationSupported(d); // [sa] the class is only in the macOS 26 SDK: one guarded place asks for it
                std::fprintf(stderr, "[rhi] metal: MetalFX spatial %s, temporal %s, frame interpolation %s\n", spatial ? "yes" : "no",
                             temporal ? "yes" : "no", interp ? "yes" : "no");
#else
                (void)d;
                (void)spatial, (void)temporal, (void)interp;
                std::fprintf(stderr, "[rhi] metal: MetalFX not in this build's SDK\n");
#endif
            }

            void logGpus(NSArray<id<MTLDevice>> *all, id<MTLDevice> used)
            {
                std::string line = "[rhi] graphics cards, fastest first:";
                for (id<MTLDevice> d in all)
                    line += std::string(" ") + [[d name] UTF8String] + ([d hasUnifiedMemory] ? " (integrated)" : "") + " [" +
                            std::to_string(gpuIdOf(d)) + "]";
                line += std::string("; using ") + [[used name] UTF8String];
                std::fprintf(stderr, "%s\n", line.c_str());
            }

            // ---- resources ----------------------------------------------------------------------------------------
            std::unique_ptr<Texture> createTexture(const TextureDesc &desc, const void *data, uint32_t rowPitch) override
            {
                const AutoreleaseScope pool; // [fork]
                auto t = std::make_unique<MtlTexture>(this, desc);
                const uint32_t w = std::max(1u, desc.width), h = std::max(1u, desc.height);
                const bool msaa = desc.samples > 1u;
                const bool target = (desc.usage & (UsageRenderTarget | UsageDepth)) != 0u;
                const bool mips = desc.mipLevels != 1u && !msaa;
                uint32_t levels = 1u;
                if (mips)
                    levels = desc.mipLevels ? desc.mipLevels : 1u + static_cast<uint32_t>(std::floor(std::log2(std::max(w, h))));
                MTLTextureDescriptor *td = [MTLTextureDescriptor new];
                td.textureType = msaa ? MTLTextureType2DMultisample : MTLTextureType2D;
                td.pixelFormat = pixelFormat(desc.format);
                td.width = w;
                td.height = h;
                td.mipmapLevelCount = levels;
                td.sampleCount = msaa ? sampleCount(desc.samples) : 1u;
                td.usage = MTLTextureUsageShaderRead;
                if (target || mips)
                    td.usage |= MTLTextureUsageRenderTarget;
                td.storageMode = (target || msaa) ? MTLStorageModePrivate : MTLStorageModeShared;
                t->texture = [m_device newTextureWithDescriptor:td];
                if (!t->texture)
                {
                    std::fprintf(stderr, "[rhi] metal: texture %ux%u failed\n", w, h);
                    return nullptr;
                }
                if (desc.name)
                    t->texture.label = nsString(desc.name);
                const uint32_t bpp = bytesPerPixel(desc.format);
                if (data && !target)
                    [t->texture replaceRegion:MTLRegionMake2D(0, 0, w, h)
                                  mipmapLevel:0
                                    withBytes:data
                                  bytesPerRow:rowPitch ? rowPitch : w * bpp];
                if (target)
                    clearNew(*t); // new targets read zero, as D3D drivers give them
                if (target && data)
                    updateTexture(*t, 0, 0, w, h, data, rowPitch);
                if (mips && data)
                    generateMips(*t);
                return t;
            }

            uint32_t sampleCount(uint32_t wanted)
            {
                uint32_t n = wanted;
                while (n > 1u && ![m_device supportsTextureSampleCount:n])
                    n >>= 1u;
                if (n != wanted && !m_msaaClampReported)
                {
                    m_msaaClampReported = true;
                    std::fprintf(stderr, "[rhi] metal: %ux MSAA is not supported here: %ux\n", wanted, n);
                }
                return std::max(1u, n);
            }

            void updateTexture(Texture &texture, uint32_t x, uint32_t y, uint32_t width, uint32_t height, const void *data,
                               uint32_t rowPitch) override
            {
                auto &t = static_cast<MtlTexture &>(texture);
                if (!width || !height)
                    return;
                const uint32_t bpp = bytesPerPixel(t.desc().format);
                const uint32_t pitch = rowPitch ? rowPitch : width * bpp;
                const size_t row = static_cast<size_t>(width) * bpp;
                id<MTLBuffer> buf;
                size_t offset;
                uint8_t *dst = ringAlloc(row * height, buf, offset);
                for (uint32_t r = 0; r < height; ++r)
                    std::memcpy(dst + r * row, static_cast<const uint8_t *>(data) + static_cast<size_t>(r) * pitch, row);
                id<MTLBlitCommandEncoder> blit = blitEncoder();
                [blit copyFromBuffer:buf
                           sourceOffset:offset
                      sourceBytesPerRow:row
                    sourceBytesPerImage:row * height
                             sourceSize:MTLSizeMake(width, height, 1)
                              toTexture:t.texture
                       destinationSlice:0
                       destinationLevel:0
                      destinationOrigin:MTLOriginMake(x, y, 0)];
                m_uploadBytes += row * height;
            }

            bool readTexture(Texture &texture, uint32_t x, uint32_t y, uint32_t width, uint32_t height, void *out,
                             uint32_t rowPitch) override
            {
                const AutoreleaseScope pool; // [fork]
                auto &t = static_cast<MtlTexture &>(texture);
                if (!width || !height || t.desc().samples > 1u)
                    return false;
                const uint32_t bpp = bytesPerPixel(t.desc().format);
                const size_t row = static_cast<size_t>(width) * bpp;
                id<MTLBuffer> staging = [m_device newBufferWithLength:row * height options:MTLResourceStorageModeShared];
                id<MTLBlitCommandEncoder> blit = blitEncoder();
                [blit copyFromTexture:t.texture
                                 sourceSlice:0
                                 sourceLevel:0
                                sourceOrigin:MTLOriginMake(x, y, 0)
                                  sourceSize:MTLSizeMake(width, height, 1)
                                    toBuffer:staging
                           destinationOffset:0
                      destinationBytesPerRow:row
                    destinationBytesPerImage:row * height];
                flushAndWait();
                const uint32_t pitch = rowPitch ? rowPitch : static_cast<uint32_t>(row);
                const uint8_t *src = static_cast<const uint8_t *>([staging contents]);
                for (uint32_t r = 0; r < height; ++r)
                    std::memcpy(static_cast<uint8_t *>(out) + static_cast<size_t>(r) * pitch, src + r * row, row);
                return true;
            }

            // [sa] see rhi.h: the copy goes into this frame's command buffer; its completion marks the result done
            std::shared_ptr<Readback> readTextureAsync(Texture &texture, uint32_t x, uint32_t y, uint32_t width, uint32_t height) override
            {
                const AutoreleaseScope pool; // [fork]
                auto &t = static_cast<MtlTexture &>(texture);
                if (!width || !height || t.desc().samples > 1u || bytesPerPixel(t.desc().format) != 4u)
                    return Device::readTextureAsync(texture, x, y, width, height);
                auto r = std::make_shared<MtlReadback>();
                r->width = width;
                r->height = height;
                r->pitch = (width * 4u + 255u) & ~255u;
                r->pool = m_readbackPool;
                const size_t bytes = static_cast<size_t>(r->pitch) * height;
                {
                    std::lock_guard<std::mutex> lock(m_readbackPool->mutex);
                    auto &list = m_readbackPool->free;
                    for (size_t i = 0; i < list.size(); ++i)
                        if ([list[i] length] == bytes)
                        {
                            r->buffer = list[i];
                            list.erase(list.begin() + static_cast<std::ptrdiff_t>(i));
                            break;
                        }
                }
                if (!r->buffer)
                    r->buffer = [m_device newBufferWithLength:bytes options:MTLResourceStorageModeShared];
                if (!r->buffer)
                    return Device::readTextureAsync(texture, x, y, width, height);
                id<MTLBlitCommandEncoder> blit = blitEncoder();
                [blit copyFromTexture:t.texture
                                 sourceSlice:0
                                 sourceLevel:0
                                sourceOrigin:MTLOriginMake(x, y, 0)
                                  sourceSize:MTLSizeMake(width, height, 1)
                                    toBuffer:r->buffer
                           destinationOffset:0
                      destinationBytesPerRow:r->pitch
                    destinationBytesPerImage:bytes];
                std::weak_ptr<MtlReadback> weak = r;
                [m_cmd addCompletedHandler:^(id<MTLCommandBuffer> cb) {
                  if (auto live = weak.lock())
                  {
                      live->error.store([cb status] == MTLCommandBufferStatusError, std::memory_order_release);
                      live->finished.store(true, std::memory_order_release);
                  }
                }];
                return r;
            }

            void copyTexture(Texture &dst, uint32_t dstX, uint32_t dstY, Texture &src, uint32_t srcX, uint32_t srcY, uint32_t width,
                             uint32_t height) override
            {
                if (!width || !height)
                    return;
                ++m_copiesThisFrame;
                m_copyBytes += static_cast<double>(width) * height * 4.0;
                id<MTLBlitCommandEncoder> blit = blitEncoder();
                [blit copyFromTexture:static_cast<MtlTexture &>(src).texture
                          sourceSlice:0
                          sourceLevel:0
                         sourceOrigin:MTLOriginMake(srcX, srcY, 0)
                           sourceSize:MTLSizeMake(width, height, 1)
                            toTexture:static_cast<MtlTexture &>(dst).texture
                     destinationSlice:0
                     destinationLevel:0
                    destinationOrigin:MTLOriginMake(dstX, dstY, 0)];
            }

            bool resolvesDepth() const override { return true; } // [sa]

            void resolveTexture(Texture &dst, Texture &src, uint32_t width, uint32_t height) override
            {
                const AutoreleaseScope pool; // [fork]
                auto &s = static_cast<MtlTexture &>(src);
                auto &d = static_cast<MtlTexture &>(dst);
                if (s.desc().samples <= 1u || [s.texture sampleCount] <= 1u)
                {
                    copyTexture(dst, 0, 0, src, 0, 0, s.desc().width, s.desc().height);
                    return;
                }
                // [gta-recomp] passResolve: the pass that drew it is still open and covers what is asked
                const bool whole = !width || !height || (width >= s.desc().width && height >= s.desc().height);
                if (m_enc && !m_inPass && m_encResolvable && m_encColor == &s && s.resolvePartner == d.texture &&
                    (!m_encAreaW || (!whole && m_encAreaW >= width && m_encAreaH >= height)))
                {
                    endRenderEncoder(true);
                    ++m_resolvesThisFrame;
                    ++m_passResolvesThisFrame;
                    return;
                }
                s.resolvePartner = d.texture;
                MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
                if (s.desc().format == Format::D32F)
                {
                    rp.depthAttachment.texture = s.texture;
                    rp.depthAttachment.resolveTexture = d.texture;
                    rp.depthAttachment.loadAction = MTLLoadActionLoad;
                    rp.depthAttachment.storeAction = MTLStoreActionStoreAndMultisampleResolve;
                }
                else
                {
                    rp.colorAttachments[0].texture = s.texture;
                    rp.colorAttachments[0].resolveTexture = d.texture;
                    rp.colorAttachments[0].loadAction = MTLLoadActionLoad;
                    rp.colorAttachments[0].storeAction = MTLStoreActionStoreAndMultisampleResolve;
                }
                // [gta-recomp] a part: the tiles outside are neither loaded, stored nor resolved
                if (width && height && (width < s.desc().width || height < s.desc().height))
                {
                    rp.renderTargetWidth = std::min(width, s.desc().width);
                    rp.renderTargetHeight = std::min(height, s.desc().height);
                }
                ensureCommandBuffer();
                endEncoders();
                timeRenderPass(rp, "resolve", s.texture, nil);
                [[m_cmd renderCommandEncoderWithDescriptor:rp] endEncoding];
                ++m_suspendsThisFrame;
                ++m_resolvesThisFrame;
            }

            void generateMips(Texture &texture) override
            {
                auto &t = static_cast<MtlTexture &>(texture);
                if ([t.texture mipmapLevelCount] > 1u)
                    [blitEncoder() generateMipmapsForTexture:t.texture];
            }

            bool freeThreadedCreation() const override { return true; } // MTLDevice is thread-safe; a new texture is no one's yet

            std::unique_ptr<Texture> createTextureLevels(const TextureDesc &desc, const void *const *levels, uint32_t levelCount) override
            {
                const AutoreleaseScope pool; // [fork]
                TextureDesc sized = desc;
                sized.width = std::max(1u, desc.width);
                sized.height = std::max(1u, desc.height);
                sized.mipLevels = std::min(std::max(1u, levelCount), 16u);
                auto t = std::make_unique<MtlTexture>(this, sized);
                MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                                              width:sized.width
                                                                                             height:sized.height
                                                                                          mipmapped:NO];
                td.mipmapLevelCount = sized.mipLevels;
                td.usage = MTLTextureUsageShaderRead;
                td.storageMode = MTLStorageModeShared;
                t->texture = [m_device newTextureWithDescriptor:td];
                if (!t->texture)
                    return nullptr;
                if (desc.name)
                    t->texture.label = nsString(desc.name);
                for (uint32_t i = 0; i < sized.mipLevels; ++i)
                {
                    const uint32_t w = std::max(1u, sized.width >> i), h = std::max(1u, sized.height >> i);
                    [t->texture replaceRegion:MTLRegionMake2D(0, 0, w, h) mipmapLevel:i withBytes:levels[i] bytesPerRow:w * 4u];
                }
                return t;
            }

            std::unique_ptr<Buffer> createBuffer(const BufferDesc &desc, const void *data) override
            {
                const AutoreleaseScope pool; // [fork]
                auto b = std::make_unique<MtlBuffer>(m_link, desc);
                const size_t size = std::max<size_t>(desc.size, 16u);
                if (desc.dynamic)
                {
                    b->shadow.assign(size, 0);
                    if (data)
                        std::memcpy(b->shadow.data(), data, desc.size);
                    return b;
                }
                b->buffer = data ? [m_device newBufferWithBytes:data length:size options:MTLResourceStorageModeShared]
                                 : [m_device newBufferWithLength:size options:MTLResourceStorageModeShared];
                if (!b->buffer)
                    return nullptr;
                if (!data)
                    std::memset([b->buffer contents], 0, size);
                if (desc.name)
                    b->buffer.label = nsString(desc.name);
                return b;
            }

            void updateBuffer(Buffer &buffer, const void *data, size_t size) override
            {
                auto &b = static_cast<MtlBuffer &>(buffer);
                size = std::min(size, b.desc().size);
                if (b.desc().dynamic)
                {
                    if (b.desc().everyFrame) // [sa] straight into the frame's memory
                        placeBytes(b, data, size, std::max<size_t>(size, 4u));
                    else
                    {
                        std::memcpy(b.shadow.data(), data, size);
                        placeBuffer(b, size);
                    }
                    m_uploadBytes += size;
                    markBufferRebind(&b);
                    return;
                }
                // a static buffer: in command order (D3D's UpdateSubresource)
                id<MTLBuffer> src;
                size_t offset;
                std::memcpy(ringAlloc(size, src, offset), data, size);
                [blitEncoder() copyFromBuffer:src sourceOffset:offset toBuffer:b.buffer destinationOffset:0 size:(size + 3u) & ~size_t(3)];
                m_uploadBytes += size;
            }

            std::unique_ptr<Sampler> createSampler(const SamplerDesc &desc) override
            {
                auto s = std::make_unique<MtlSampler>();
                MTLSamplerDescriptor *sd = [MTLSamplerDescriptor new];
                const bool linear = desc.filter == Filter::Linear;
                sd.minFilter = sd.magFilter = linear ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
                sd.mipFilter = linear ? MTLSamplerMipFilterLinear : MTLSamplerMipFilterNearest;
                if (linear && desc.anisotropy > 1u)
                    sd.maxAnisotropy = std::min(desc.anisotropy, 16u);
                sd.sAddressMode = desc.wrapU == Wrap::Repeat ? MTLSamplerAddressModeRepeat : MTLSamplerAddressModeClampToEdge;
                sd.tAddressMode = desc.wrapV == Wrap::Repeat ? MTLSamplerAddressModeRepeat : MTLSamplerAddressModeClampToEdge;
                sd.rAddressMode = MTLSamplerAddressModeClampToEdge;
                s->state = [m_device newSamplerStateWithDescriptor:sd];
                return s->state ? std::move(s) : nullptr;
            }

            id<MTLFunction> function(const ShaderCode &code, const char *pipelineName)
            {
                if (!code.data || !code.size)
                    return nil;
                auto it = m_functions.find(code.data);
                if (it != m_functions.end())
                    return it->second;
                NSString *source = [[NSString alloc] initWithBytes:code.data
                                                            length:strnlen(static_cast<const char *>(code.data), code.size)
                                                          encoding:NSUTF8StringEncoding];
                MTLCompileOptions *options = [MTLCompileOptions new];
                // the PS2's numbers, not fast math's (it reassociates, flushes and ignores NaN / infinity)
                if (@available(macOS 15.0, iOS 18.0, *))
                    options.mathMode = MTLMathModeSafe;
                else
                {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
                    options.fastMathEnabled = NO;
#pragma clang diagnostic pop
                }
                options.languageVersion = MTLLanguageVersion3_0;
                NSError *error = nil;
                const auto start = std::chrono::steady_clock::now();
                id<MTLLibrary> library = [m_device newLibraryWithSource:source options:options error:&error];
                m_compileMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
                id<MTLFunction> fn = library ? [library newFunctionWithName:@"sa_main"] : nil;
                if (!fn)
                    std::fprintf(stderr, "[rhi] metal: shader of pipeline '%s' rejected: %s\n", pipelineName ? pipelineName : "?",
                                 error ? [[error localizedDescription] UTF8String] : "no sa_main");
                m_functions[code.data] = fn;
                return fn;
            }

            std::unique_ptr<Pipeline> createPipeline(const PipelineDesc &desc) override
            {
                const AutoreleaseScope pool; // [fork]
                auto p = std::make_unique<MtlPipeline>(m_link);
                p->desc = desc;
                p->vs = function(desc.vertex, desc.name);
                p->ps = function(desc.pixel, desc.name);
                if (!p->vs || !p->ps)
                    return nullptr;
                if (!desc.attributes.empty())
                {
                    MTLVertexDescriptor *vd = [MTLVertexDescriptor vertexDescriptor];
                    for (size_t i = 0; i < desc.attributes.size(); ++i)
                    {
                        vd.attributes[i].format = vertexFormat(desc.attributes[i].format);
                        vd.attributes[i].offset = desc.attributes[i].offset;
                        vd.attributes[i].bufferIndex = kVertexBufferIndex;
                    }
                    vd.layouts[kVertexBufferIndex].stride = desc.stride;
                    vd.layouts[kVertexBufferIndex].stepFunction = MTLVertexStepFunctionPerVertex;
                    p->vertexDescriptor = vd;
                }
                p->primitive = primitive(desc.topology);
                if (sa_env::isSet("SA_METAL_EAGER_PIPELINES")) // the usual pass formats now, not at the first draw
                {
                    variant(*p, MTLPixelFormatRGBA8Unorm, MTLPixelFormatInvalid, 1);
                    variant(*p, MTLPixelFormatRGBA8Unorm, MTLPixelFormatDepth32Float, 1);
                }
                return p;
            }

            id<MTLRenderPipelineState> variant(MtlPipeline &p, MTLPixelFormat color, MTLPixelFormat depth, uint32_t samples)
            {
                const uint32_t key = (static_cast<uint32_t>(color) << 16) ^ (static_cast<uint32_t>(depth) << 4) ^ samples;
                auto it = p.variants.find(key);
                if (it != p.variants.end())
                    return it->second;
                MTLRenderPipelineDescriptor *rd = [MTLRenderPipelineDescriptor new];
                rd.vertexFunction = p.vs;
                rd.fragmentFunction = p.ps;
                rd.vertexDescriptor = p.vertexDescriptor;
                rd.rasterSampleCount = samples;
                if (p.desc.name)
                    rd.label = nsString(p.desc.name);
                MTLRenderPipelineColorAttachmentDescriptor *ca = rd.colorAttachments[0];
                ca.pixelFormat = color;
                if (color != MTLPixelFormatInvalid)
                {
                    const BlendState &b = p.desc.blend;
                    ca.blendingEnabled = b.enable;
                    ca.sourceRGBBlendFactor = blendFactor(b.srcColor);
                    ca.destinationRGBBlendFactor = blendFactor(b.dstColor);
                    ca.rgbBlendOperation = blendOp(b.colorOp);
                    ca.sourceAlphaBlendFactor = blendFactor(b.srcAlpha);
                    ca.destinationAlphaBlendFactor = blendFactor(b.dstAlpha);
                    ca.alphaBlendOperation = blendOp(b.alphaOp);
                    ca.writeMask = writeMask(b.writeMask);
                }
                rd.depthAttachmentPixelFormat = depth;
                // points read the vertex shader's point size; any other class with one written is refused, so the
                // rest stay unspecified
                if (p.primitive == MTLPrimitiveTypePoint)
                    rd.inputPrimitiveTopology = MTLPrimitiveTopologyClassPoint;
                NSError *error = nil;
                const auto start = std::chrono::steady_clock::now();
                id<MTLRenderPipelineState> state = [m_device newRenderPipelineStateWithDescriptor:rd error:&error];
                m_compileMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
                if (!state)
                    std::fprintf(stderr, "[rhi] metal: pipeline '%s' (colour %d, depth %d, x%u) failed: %s\n",
                                 p.desc.name ? p.desc.name : "?", static_cast<int>(color), static_cast<int>(depth), samples,
                                 error ? [[error localizedDescription] UTF8String] : "?");
                p.variants[key] = state;
                return state;
            }

            id<MTLDepthStencilState> depthState(const DepthState &d, bool haveDepth)
            {
                const bool test = haveDepth && (d.test || d.write);
                const bool write = haveDepth && d.write;
                const MTLCompareFunction func = test && d.test ? compare(d.func) : MTLCompareFunctionAlways;
                const uint32_t key = (test ? 1u : 0u) | (write ? 2u : 0u) | (static_cast<uint32_t>(func) << 2);
                auto it = m_depthStates.find(key);
                if (it != m_depthStates.end())
                    return it->second;
                MTLDepthStencilDescriptor *dd = [MTLDepthStencilDescriptor new];
                dd.depthCompareFunction = func;
                dd.depthWriteEnabled = write;
                id<MTLDepthStencilState> s = [m_device newDepthStencilStateWithDescriptor:dd];
                m_depthStates[key] = s;
                return s;
            }

            // ---- drawing ------------------------------------------------------------------------------------------
            void beginPass(const PassDesc &pass) override
            {
                const AutoreleaseScope pool; // [fork] (nextDrawable)
                if (m_inPass)
                    endPass();
                ensureCommandBuffer();
                endRenderEncoder(false); // [gta-recomp] passResolve: a previous pass left open
                m_pass = pass;
                m_inPass = true;
                m_passStarted = false;
                m_passSkip = false;
                m_passColor = nil;
                m_passDepth = pass.depth ? static_cast<MtlTexture *>(pass.depth)->texture : nil;
                uint32_t w = m_width, h = m_height;
                if (!pass.depthOnly)
                {
                    if (pass.color)
                    {
                        m_passColor = static_cast<MtlTexture *>(pass.color)->texture;
                        w = pass.color->desc().width;
                        h = pass.color->desc().height;
                    }
                    else if (m_layer)
                    {
                        if (!m_drawable)
                        {
                            const int64_t acqT0 = presentlog::nowNs(); // [sa] present timeline: drawable acquisition and its wait
                            m_drawable = [m_layer nextDrawable];
                            presentlog::noteAcquire(acqT0, presentlog::nowNs() - acqT0);
                        }
                        if (!m_drawable)
                            m_passSkip = true; // occluded or minimised: nothing to draw into this frame
                        else
                        {
                            m_passColor = m_drawable.texture;
                            w = static_cast<uint32_t>([m_passColor width]);
                            h = static_cast<uint32_t>([m_passColor height]);
                        }
                    }
                    else
                        m_passColor = m_offscreenBack;
                }
                else if (pass.depth)
                {
                    w = pass.depth->desc().width;
                    h = pass.depth->desc().height;
                }
                // [gta-recomp] PassDesc::area: the scissor stays inside it (Metal's render area); the viewport is the target's
                m_passAreaW = pass.areaWidth && pass.areaHeight ? std::min(pass.areaWidth, w) : 0u;
                m_passAreaH = m_passAreaW ? std::min(pass.areaHeight, h) : 0u;
                if (m_passAreaW && m_passAreaW >= w && m_passAreaH >= h)
                    m_passAreaW = m_passAreaH = 0u;
                m_passWidth = m_passAreaW ? m_passAreaW : w;
                m_passHeight = m_passAreaW ? m_passAreaH : h;
                m_passColorFormat = m_passColor ? [m_passColor pixelFormat] : MTLPixelFormatInvalid;
                m_passDepthFormat = m_passDepth ? [m_passDepth pixelFormat] : MTLPixelFormatInvalid;
                m_passSamples = m_passColor ? static_cast<uint32_t>([m_passColor sampleCount])
                                            : m_passDepth ? static_cast<uint32_t>([m_passDepth sampleCount]) : 1u;
                for (uint32_t i = 0; i < kTextureSlots; ++i)
                    m_textures[i] = {};
                m_texturesDirty = (1u << kTextureSlots) - 1u;
                setViewport(0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h));
                setScissor(0, 0, static_cast<int>(w), static_cast<int>(h));
                ++m_passesThisFrame;
            }

            void endPass() override
            {
                if (!m_inPass)
                    return;
                const AutoreleaseScope pool; // [stories]
                if (!m_passStarted && !m_passSkip && (m_pass.clearColor || m_pass.clearDepth))
                    startRendering(); // a pass with clears and no draws
                if (!m_encResolvable) // [gta-recomp] passResolve: else left open until the next command (resolveTexture)
                    endEncoders();
                m_inPass = false;
                m_passColor = nil;
                m_passDepth = nil;
            }

            void setViewport(float x, float y, float width, float height) override
            {
                m_viewport = {x, y, width, height, 0.0, 1.0};
                m_viewportDirty = true;
            }

            void setScissor(int x, int y, int width, int height) override
            {
                // Metal wants it inside the target: clamped (an empty one draws nothing)
                const int x0 = std::clamp(x, 0, static_cast<int>(m_passWidth));
                const int y0 = std::clamp(y, 0, static_cast<int>(m_passHeight));
                const int x1 = std::clamp(x + std::max(width, 0), 0, static_cast<int>(m_passWidth));
                const int y1 = std::clamp(y + std::max(height, 0), 0, static_cast<int>(m_passHeight));
                m_scissorEmpty = x1 <= x0 || y1 <= y0;
                m_scissor = {static_cast<NSUInteger>(x0), static_cast<NSUInteger>(y0), static_cast<NSUInteger>(std::max(x1 - x0, 1)),
                             static_cast<NSUInteger>(std::max(y1 - y0, 1))};
                m_scissorDirty = true;
            }

            void setBlendConstant(const float rgba[4]) override
            {
                std::memcpy(m_blendConstant, rgba, sizeof(m_blendConstant));
                m_blendDirty = true;
            }

            void setPipeline(Pipeline &pipeline) override
            {
                m_pipeline = &static_cast<MtlPipeline &>(pipeline);
                m_pipelineDirty = true;
            }

            void setVertexBuffer(Buffer &buffer, uint32_t offset) override
            {
                m_vertexBuffer = &static_cast<MtlBuffer &>(buffer);
                m_vertexOffset = offset;
                m_vertexDirty = true;
            }

            void setIndexBuffer(Buffer &buffer, bool uint32Indices) override
            {
                m_indexBuffer = &static_cast<MtlBuffer &>(buffer);
                m_index32 = uint32Indices;
            }

            void setTexture(uint32_t slot, Texture *texture, Sampler *sampler) override
            {
                if (slot >= kTextureSlots)
                    return;
                m_textures[slot].texture = texture ? static_cast<MtlTexture *>(texture)->texture : nil;
                m_textures[slot].sampler = sampler ? static_cast<MtlSampler *>(sampler)->state : nil;
                m_texturesDirty |= 1u << slot;
            }

            void setConstants(uint32_t slot, Buffer &buffer) override
            {
                if (slot >= kUniformSlots)
                    return;
                m_constants[slot] = &static_cast<MtlBuffer &>(buffer);
                m_constantsDirty |= 1u << slot;
            }

            void draw(uint32_t vertexCount, uint32_t firstVertex) override
            {
                if (!vertexCount || !prepareDraw())
                    return;
                [m_enc drawPrimitives:m_pipeline->primitive vertexStart:firstVertex vertexCount:vertexCount];
                ++m_drawsThisFrame;
            }

            void drawIndexed(uint32_t indexCount, uint32_t firstIndex, int32_t baseVertex) override
            {
                if (!indexCount || !m_indexBuffer || !prepareDraw())
                    return;
                const size_t indexSize = m_index32 ? 4u : 2u;
                id<MTLBuffer> buf;
                size_t offset;
                resolveBuffer(*m_indexBuffer, buf, offset);
                offset += static_cast<size_t>(firstIndex) * indexSize;
                if (offset & 3u) // Metal wants a 4-byte aligned index offset: those indices again, aligned
                {
                    const uint8_t *src = static_cast<const uint8_t *>([buf contents]) + offset;
                    id<MTLBuffer> aligned;
                    size_t at;
                    std::memcpy(ringAlloc(indexCount * indexSize, aligned, at), src, indexCount * indexSize);
                    buf = aligned;
                    offset = at;
                }
                [m_enc drawIndexedPrimitives:m_pipeline->primitive
                                  indexCount:indexCount
                                   indexType:m_index32 ? MTLIndexTypeUInt32 : MTLIndexTypeUInt16
                                 indexBuffer:buf
                           indexBufferOffset:offset
                               instanceCount:1
                                  baseVertex:baseVertex
                                baseInstance:0];
                ++m_drawsThisFrame;
            }

            void pushMarker(const char *) override {}
            void popMarker() override {}

            // ---- swapchain ----------------------------------------------------------------------------------------
            void backbufferSize(uint32_t &width, uint32_t &height) const override
            {
                width = m_width;
                height = m_height;
            }

            void resize(uint32_t width, uint32_t height) override
            {
                if (!width || !height || (width == m_width && height == m_height))
                    return;
                m_width = width;
                m_height = height;
                if (m_layer)
                    m_layer.drawableSize = CGSizeMake(width, height);
                else
                    makeOffscreenBack();
            }

            // [sa] SA_DISPLAY_COLOUR / F2 Image > Colour (rhi::Tuning::displayNative): 1 = no colour space on the layer (the display shows
            // the values as they are, as PCSX2 does: more vivid on a wide-gamut screen), 0 = sRGB (the old behaviour, converted to the display)
            void applyColourSpace()
            {
                static const int env = sa_env::intOr("SA_DISPLAY_COLOUR", -1);
                const int native = env >= 0 ? (env != 0 ? 1 : 0) : tuning().displayNative.load(std::memory_order_relaxed);
                if (native == m_colourNative)
                    return;
                m_colourNative = native;
                if (native)
                    m_layer.colorspace = nil;
                else
                {
                    CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
                    m_layer.colorspace = srgb;
                    CGColorSpaceRelease(srgb);
                }
                std::fprintf(stderr, "[rhi] metal: layer colour space %s\n", native ? "none (display native, as PCSX2)" : "sRGB");
            }

            void present(PresentMode mode) override
            {
                const AutoreleaseScope pool; // [stories] the commit reads the last encoder's label
                if (m_layer)
                    applyColourSpace();
                if (m_inPass)
                    endPass();
                ensureCommandBuffer();
                endEncoders();
                const FgFrame fg = frameGenFinish(); // [sa] M1: the picture between the last real frame and this one, into its drawable
                endEncoders();
                if (m_layer)
                {
                    const BOOL sync = mode == PresentMode::Vsync || fg.paced; // [sa] M1: the timed presents need the display's own timing
#if defined(SA_IOS)
                    if (!m_syncReported) // [ios] always in step with the display
                    {
                        m_syncReported = true;
                        std::fprintf(stderr, "[rhi] metal: vertical sync on (iOS)%s\n", sync ? "" : ", the setting's Off ignored");
                    }
#else
                    if (m_layer.displaySyncEnabled != sync || !m_syncReported)
                    {
                        m_layer.displaySyncEnabled = sync;
                        m_syncReported = true;
                        std::fprintf(stderr, "[rhi] metal: vertical sync %s\n", sync ? "on" : "off");
                    }
#endif
                    if (fg.drawable) // [sa] M1: the generated picture first, the real one half a real frame later
                        [m_cmd presentDrawable:fg.drawable atTime:fg.plan.generatedAt];
#if !defined(SA_IOS)
                    if (fg.drawable && presentlog::enabled()) // [sa] when the display showed the generated / real pair (presents fg)
                    {
                        const int64_t off2 = presentlog::nowNs() - static_cast<int64_t>(CACurrentMediaTime() * 1e9);
                        [fg.drawable addPresentedHandler:^(id<MTLDrawable> d) {
                          const double t = d.presentedTime;
                          presentlog::noteDisplayed(true, t > 0.0 ? static_cast<int64_t>(t * 1e9) + off2 : 0);
                        }];
                        if (m_drawable)
                            [m_drawable addPresentedHandler:^(id<MTLDrawable> d) {
                              const double t = d.presentedTime;
                              presentlog::noteDisplayed(false, t > 0.0 ? static_cast<int64_t>(t * 1e9) + off2 : 0);
                            }];
                    }
#endif
                    if (m_drawable)
                    {
                        if (fg.paced)
                            [m_cmd presentDrawable:m_drawable atTime:fg.plan.realAt];
                        else
                            [m_cmd presentDrawable:m_drawable];
                    }
                }
                // [sa] present timeline (rhi/present_log.h): the GPU's start / end and the time the display showed the frame
                const uint64_t logSeq = presentlog::currentSeq();
                if (logSeq)
                {
                    presentlog::markReporting();
                    const int64_t off = presentlog::nowNs() - static_cast<int64_t>(CACurrentMediaTime() * 1e9); // mach seconds -> steady ns
                    std::shared_ptr<std::atomic<double>> first = m_frameFirstStart;
                    [m_cmd addCompletedHandler:^(id<MTLCommandBuffer> cb) {
                      const double gs = first && first->load(std::memory_order_acquire) > 0.0 ? first->load(std::memory_order_acquire) : [cb GPUStartTime];
                      const double ge = [cb GPUEndTime];
                      if (ge > 0.0)
                          presentlog::noteGpu(logSeq, static_cast<int64_t>(gs * 1e9) + off, static_cast<int64_t>(ge * 1e9) + off);
                    }];
#if !defined(SA_IOS) // [ios] the iOS SDK's MTLDrawable has no presentedTime / addPresentedHandler: the timeline gets 0 (not known)
                    if (m_drawable)
                        [m_drawable addPresentedHandler:^(id<MTLDrawable> d) {
                          const double t = d.presentedTime; // 0: not shown (dropped, occluded, hidden window)
                          presentlog::notePresented(logSeq, t > 0.0 ? static_cast<int64_t>(t * 1e9) + off : 0);
                        }];
                    else
#endif
                        presentlog::notePresented(logSeq, 0);
                    presentlog::noteCommit(logSeq, presentlog::nowNs());
                }
                if (fg.paced) // [sa] how long the GPU needs for a frame with the interpolation: the pace plan's lead (frameGenInputs)
                {
                    const double commitT = CACurrentMediaTime();
                    std::shared_ptr<std::atomic<double>> lead = m_fgGpuLead;
                    [m_cmd addCompletedHandler:^(id<MTLCommandBuffer> cb) {
                      const double l = [cb GPUEndTime] - commitT;
                      if (l > 0.0 && l < 0.2)
                      {
                          const double old = lead->load(std::memory_order_relaxed);
                          lead->store(old > 0.0 ? old * 0.8 + l * 0.2 : l, std::memory_order_relaxed);
                      }
                    }];
                }
                dispatch_semaphore_t sem = m_frameSemaphore;
                finishGpuTiming(); // [gta-recomp] PS2X_RHI_GPU_TIMING: this frame's samples read when it is done
                [m_cmd addCompletedHandler:^(id<MTLCommandBuffer>) {
                  dispatch_semaphore_signal(sem);
                }];
                [m_cmd commit];
                m_cmd = nil;
                m_drawable = nil;
                m_frameOpen = false;
                m_pipelineDirty = true;
                reportStats();
                frameGenLimit(); // [sa] M1: the real frames held to the cap divided by the multiplier
            }

            // ---- Dear ImGui: drawn through the RHI (render/ui_renderer.cpp) ----------------------------------------
            bool uiInit() override { return false; }
            void uiNewFrame() override {}
            void uiRender(void *) override {}
            void uiShutdown() override {}

            // ---- freed objects unbind themselves -------------------------------------------------------------------
            void forget(MtlBuffer *b)
            {
                if (m_vertexBuffer == b)
                    m_vertexBuffer = nullptr;
                if (m_indexBuffer == b)
                    m_indexBuffer = nullptr;
                for (MtlBuffer *&c : m_constants)
                    if (c == b)
                        c = nullptr;
            }

            void forget(MtlPipeline *p)
            {
                if (m_pipeline == p)
                    m_pipeline = nullptr;
            }

            // ---- [sa] M1: MetalFX frame generation (docs/UPSCALING.md "MetalFX Frame Generation") -------------------------------
            // Per real frame: the presenter hands over the HUD-less picture and the UI (frameGenInputs, the back buffer's size) with
            // this frame's depth and motion, between its passes. The interpolation is encoded THERE, while those textures are
            // alive (a control command can change the upscaler and free the GS renderer's depth / motion between that call and
            // present()). MetalFX makes the picture between the previous real frame's HUD-less picture and this one, UI composited
            // over it; present() blits it into a second drawable and presents it first, the real frame half a real interval later
            // (framegen_pace.h). No window (offscreen): the same work runs, nothing is shown.
            void frameGenInputs(const FrameGenInputs *in) override
            {
                if (m_fgMultiplier < 2 || !m_fgSupported || m_fgUnaffordable)
                    return;
                m_fgOut = nullptr;
                if (!in || !in->color || !in->depth || !in->motion)
                    return; // present() counts it: one such frame is a picture shown twice (cap 30), two in a row a menu or a cut
                m_fgSeen = true; // present() counts this frame
                frameGenEncode(*in);
            }
            FrameGenStatus frameGenStatus() const override
            {
                FrameGenStatus st;
                st.name = "MetalFX";
                st.outputBgra = m_layer != nil;
                st.loaded = m_fgSupported && m_fgMultiplier >= 2 && !m_fgUnaffordable; // the presenter makes the inputs only then
                st.unaffordable = m_fgUnaffordable;
                st.running = st.loaded && m_fgRunning;
                st.multiplier = m_fgMultiplier;
                st.maxMultiplier = m_fgSupported ? 2 : 0;
                st.realFps = m_fgRealRate.rate();
                st.shownFps = m_fgShownRate.rate();
                st.frames = m_fgFrames;
                st.presented = m_fgPresented;
                st.limitUs = m_fgLimitUs;
                st.why = m_fgMultiplier >= 2 && !m_fgSupported ? "MetalFX frame generation needs macOS 26 / iOS 26 or later on an Apple GPU" : m_fgWhy;
                return st;
            }
            void setFrameGenMultiplier(int multiplier) override
            {
                const int m = multiplier >= 2 ? 2 : 0;
                if (m == m_fgMultiplier)
                    return;
                m_fgMultiplier = m;
                m_fgUnaffordable = false, m_fgWatchStart = 0.0, m_fgWatchFrames = 0, m_fgSlowWindows = 0;
                frameGenInvalidate();
                m_fgSeen = false;
                m_fgOut = nullptr;
                m_fgWhy = m && !m_fgSupported ? "MetalFX frame generation needs macOS 26 / iOS 26 or later on an Apple GPU" : "";
                if (!m)
                {
                    m_fgRunning = false;
                    m_fgRealRate.reset(), m_fgShownRate.reset(), m_fgPacer.reset(), m_fgLimit.reset();
                    m_fgLastOut = nullptr;
                    m_fgFailedFor = 0;
                    m_fg.reset(), m_fgPrev.reset();
                }
            }
            void setFrameLimitUs(uint32_t us) override { m_fgLimitUs = us; }
            Texture *frameGenOutput() override { return m_fgLastOut; }

            struct FgFrame
            {
                id<CAMetalDrawable> drawable = nil; // the generated picture's drawable (a window)
                fgpace::Plan plan;
                bool paced = false;                 // timed presents (a window and a generated picture)
            };

            // history lost (a cut, a pause, no 3D picture, a new size): the interpolator starts again (two warm-up pictures)
            void frameGenInvalidate()
            {
                m_fgHavePrev = false;
                m_fgWarm = 0;
            }

            // Encodes this frame's interpolation into the frame's command buffer (between passes). Sets m_fgOut (the generated
            // picture, valid for this present) and m_fgPlan.
            void frameGenEncode(const FrameGenInputs &in)
            {
                const double now = CACurrentMediaTime();
                auto *color = static_cast<MtlTexture *>(in.color);
                const uint32_t ow = color->desc().width, oh = color->desc().height;
                const uint32_t iw = in.motion->desc().width, ih = in.motion->desc().height;
                if (m_fg && (m_fg->outputWidth != ow || m_fg->outputHeight != oh || m_fg->inputWidth != iw || m_fg->inputHeight != ih ||
                             m_fgUi != (in.hud != nullptr)))
                    m_fg.reset(), m_fgPrev.reset(), frameGenInvalidate(), m_fgFailedFor = 0;
                if (!m_fg)
                {
                    const uint64_t key = (static_cast<uint64_t>(ow) << 48) ^ (static_cast<uint64_t>(oh) << 32) ^ (static_cast<uint64_t>(iw) << 16) ^ ih;
                    if (m_fgFailedFor == key) // refused for these sizes already
                        return;
                    FrameGenDesc d;
                    d.kind = FrameGenKind::MetalFxInterpolator;
                    d.inputWidth = iw, d.inputHeight = ih, d.outputWidth = ow, d.outputHeight = oh;
                    d.ui = in.hud != nullptr;
                    d.bgra = m_layer != nil;
                    std::string why;
                    m_fg = createFrameGenerator(d, why);
                    TextureDesc td;
                    td.width = ow, td.height = oh;
                    td.usage = UsageRenderTarget | UsageSampled;
                    td.name = "framegen previous";
                    m_fgPrev = m_fg ? createTexture(td, nullptr, 0) : nullptr;
                    if (!m_fg || !m_fgPrev)
                    {
                        m_fg.reset(), m_fgPrev.reset();
                        m_fgFailedFor = key;
                        m_fgWhy = why.empty() ? "the frame generator could not be made" : why;
                        std::fprintf(stderr, "[rhi] metal: frame generation %ux%u -> %ux%u: %s\n", iw, ih, ow, oh, m_fgWhy.c_str());
                        return;
                    }
                    m_fgUi = d.ui;
                    m_fgWhy.clear();
                    std::fprintf(stderr, "[rhi] metal: frame generation %ux%u -> %ux%u (MetalFX frame interpolation%s)\n", iw, ih, ow, oh,
                                 m_layer ? ", paced for the window" : ", off-screen: nothing is shown");
                    frameGenInvalidate();
                }
                m_fgResetRun = in.reset ? m_fgResetRun + 1 : 0;
                const bool reset = in.reset || !m_fgHavePrev;
                if (reset)
                {
                    m_fgWarm = 0;
                    if (!m_fgHavePrev) // the first encode after a reset reads the picture as its own previous one
                        copyTexture(*m_fgPrev, 0, 0, *in.color, 0, 0, ow, oh);
                }
                FrameGenInputs f = in;
                f.prevColor = m_fgPrev.get();
                f.reset = reset;
                f.generated = 1;
                f.frameTimeMs = m_fgLastReal > 0.0 ? std::clamp(static_cast<float>((now - m_fgLastReal) * 1000.0), 1.0f, 250.0f) : 33.3f;
                Texture *out = m_fg->encode(f);
                m_fgLastReal = now;
                ++m_fgFrames;
                m_fgRealRate.note(now);
                if (!out)
                {
                    frameGenInvalidate();
                    m_fgWhy = "MetalFX could not encode the interpolation";
                    return;
                }
                copyTexture(*m_fgPrev, 0, 0, *in.color, 0, 0, ow, oh); // this picture is the next frame's previous one
                m_fgHavePrev = true;
                ++m_fgWarm;
                // the interpolator needs two pictures of history: until then it returns the real frame itself (tests/metalfx_framegen)
                const bool valid = m_fgWarm >= 3;
                // the pictures are ready when the GPU is done with this frame (both drawables are in its command buffer): the
                // times are asked for from then on, else a GPU-bound frame shows its generated and real pictures a refresh apart
                m_fgPlan = m_fgPacer.plan(now + m_fgGpuLead->load(std::memory_order_relaxed), !valid);
                if (!valid || !m_fgPlan.generate)
                {
                    m_fgWhy = valid ? "" : m_fgResetRun > 8 ? "the renderer reports a camera cut on every frame (frame cap 30): no history to interpolate from"
                                                              : "warming up after a cut";
                    return;
                }
                m_fgOut = out;
                m_fgWhy.clear();
            }

            // present(): the generated picture into a drawable of its own (a window), the counters. After the window's pass, no
            // encoder open.
            FgFrame frameGenFinish()
            {
                FgFrame r;
                if (m_fgMultiplier < 2 || !m_fgSupported)
                    return r;
                const double now = CACurrentMediaTime();
                Texture *out = m_fgOut;
                const bool seen = m_fgSeen;
                m_fgOut = nullptr;
                m_fgSeen = false;
                if (!seen) // no inputs this frame: a picture presented again (the game draws every other VBlank at cap 30) keeps the history,
                {          // two in a row (a menu, a loading screen) lose it
                    if (++m_fgMissed >= 2)
                    {
                        frameGenInvalidate();
                        m_fgRunning = false;
                        m_fgWhy = "no 3D picture";
                    }
                    return r;
                }
                m_fgMissed = 0;
                frameGenWatch(now);
                bool generated = false;
                if (out)
                {
                    if (m_layer)
                    {
                        if (m_layer.framebufferOnly) // the generated picture is blitted into its drawable
                            m_layer.framebufferOnly = NO;
                        id<CAMetalDrawable> gen = [m_layer nextDrawable];
                        auto *mo = static_cast<MtlTexture *>(out);
                        if (gen && gen.texture.width == mo->desc().width && gen.texture.height == mo->desc().height &&
                            gen.texture.pixelFormat == mo->texture.pixelFormat)
                        {
                            id<MTLBlitCommandEncoder> blit = blitEncoder();
                            [blit copyFromTexture:mo->texture toTexture:gen.texture];
                            r.drawable = gen;
                            r.plan = m_fgPlan;
                            r.paced = true;
                            generated = true;
                        }
                        else
                            m_fgWhy = "the window's drawable did not fit the generated picture";
                    }
                    else
                        generated = true;
                }
                if (generated)
                {
                    m_fgLastOut = out;
                    ++m_fgGenerated;
                    m_fgWhy.clear();
                }
                m_fgRunning = generated || (m_fgRunning && m_fgWarm < 3);
                m_fgShownRate.note(now, generated ? 2 : 1);
                m_fgPresented += generated ? 2u : 1u;
                return r;
            }

            // [sa] The interpolation works at the window's size: on a big window (an iPad Pro: 2752 x 2064) on a GPU that cannot afford
            // it the real frames collapse (about 9 a second measured as 18 shown, worse than without it). The real frames per second
            // are counted over 3 s windows; two in a row under kFgMinRealFps with the GPU busy for most of each frame (a frame cap or
            // a slow game CPU is not this) stop the generation and say why; the caller (frameGenWatch in sa_upscale.cpp) turns the
            // setting off with a message.
            void frameGenWatch(double now)
            {
                if (m_fgWatchStart <= 0.0 || now - m_fgWatchStart > 10.0)
                {
                    m_fgWatchStart = now, m_fgWatchFrames = 0, m_fgSlowWindows = 0;
                    return;
                }
                ++m_fgWatchFrames;
                const double span = now - m_fgWatchStart;
                if (span < 3.0)
                    return;
                constexpr double kFgMinRealFps = 26.0;
                const double fps = m_fgWatchFrames / span;
                const double busy = m_fgGpuLead->load(std::memory_order_relaxed) * fps; // share of a real frame the GPU is busy
                m_fgWatchStart = now, m_fgWatchFrames = 0;
                if (m_fgWarm >= 3 && fps < kFgMinRealFps && busy > 0.6)
                    ++m_fgSlowWindows;
                else
                    m_fgSlowWindows = 0;
                if (m_fgSlowWindows >= 2 && !m_fgUnaffordable)
                {
                    m_fgUnaffordable = true;
                    m_fgRunning = false;
                    char why[200];
                    std::snprintf(why, sizeof(why), "the GPU cannot keep up with it at this size: %.0f real frames a second (the GPU busy %.0f %% of each)", fps, busy * 100.0);
                    m_fgWhy = why;
                    std::fprintf(stderr, "[rhi] metal: frame generation stopped: %s\n", why);
                }
            }

            // after present(): the real frames are at least m_fgLimitUs apart (Reflex's frame limit on Vulkan)
            void frameGenLimit()
            {
                if (m_fgMultiplier < 2)
                    return;
                const double wait = m_fgLimit.wait(CACurrentMediaTime(), m_fgLimitUs);
                if (wait > 0.0)
                {
                    const auto until = std::chrono::steady_clock::now() + std::chrono::duration<double>(wait);
                    if (wait > 0.002)
                        std::this_thread::sleep_for(std::chrono::duration<double>(wait - 0.0015));
                    while (std::chrono::steady_clock::now() < until)
                        std::this_thread::yield();
                }
            }

            // ---- [sa] upscaling (rhi/upscale.h, docs/UPSCALING.md) -------------------------------------------------
            std::unique_ptr<Upscaler> createUpscaler(const UpscalerDesc &desc, std::string &why) override
            {
                const AutoreleaseScope pool;
                if (desc.kind == UpscalerKind::MetalFxTemporal)
                    return createTemporal(desc, why);
                if (desc.kind != UpscalerKind::MetalFxSpatial)
                {
                    why = std::string(upscalerName(desc.kind)) + " is not available on macOS / Metal";
                    return nullptr;
                }
#if SA_HAVE_METALFX
                if (@available(macOS 13.0, iOS 16.0, *))
                {
                    if (!NSClassFromString(@"MTLFXSpatialScalerDescriptor"))
                    {
                        why = "the MetalFX framework is not on this system";
                        return nullptr;
                    }
                    if (![MTLFXSpatialScalerDescriptor supportsDevice:m_device])
                    {
                        why = "MetalFX spatial scaling is not supported by " + m_adapterName;
                        return nullptr;
                    }
                    MTLFXSpatialScalerDescriptor *d = [MTLFXSpatialScalerDescriptor new];
                    d.colorTextureFormat = MTLPixelFormatRGBA8Unorm;
                    d.outputTextureFormat = MTLPixelFormatRGBA8Unorm;
                    d.inputWidth = desc.inputWidth;
                    d.inputHeight = desc.inputHeight;
                    d.outputWidth = desc.outputWidth;
                    d.outputHeight = desc.outputHeight;
                    d.colorProcessingMode = MTLFXSpatialScalerColorProcessingModePerceptual; // the picture is display-encoded
                    auto up = std::make_unique<MtlFxSpatial>(this);
                    up->scaler = [d newSpatialScalerWithDevice:m_device];
                    if (!up->scaler)
                    {
                        why = "MetalFX refused a spatial scaler of " + std::to_string(desc.inputWidth) + "x" + std::to_string(desc.inputHeight) +
                              " -> " + std::to_string(desc.outputWidth) + "x" + std::to_string(desc.outputHeight);
                        return nullptr;
                    }
                    if (!scalerOutput(*up, desc, up->scaler.outputTextureUsage, "metalfx spatial output", up->output, why))
                        return nullptr;
                    return up;
                }
#endif
                why = "this build's SDK has no MetalFX";
                return nullptr;
            }

            // [sa] a MetalFX effect's output texture (RGBA8, the usage it asks for, sampled) and the sizes it was made for (an
            // Upscaler or a FrameGenerator)
            template <class Kind, class Desc>
            bool scalerOutput(Kind &up, const Desc &desc, MTLTextureUsage usage, const char *name, std::unique_ptr<MtlTexture> &output,
                              std::string &why, MTLPixelFormat format = MTLPixelFormatRGBA8Unorm)
            {
                TextureDesc od;
                od.width = desc.outputWidth;
                od.height = desc.outputHeight;
                od.usage = UsageSampled | UsageRenderTarget;
                od.name = name;
                output = std::make_unique<MtlTexture>(this, od);
                MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format
                                                                                              width:desc.outputWidth
                                                                                             height:desc.outputHeight
                                                                                          mipmapped:NO];
                td.usage = usage | MTLTextureUsageShaderRead;
                td.storageMode = MTLStorageModePrivate;
                output->texture = [m_device newTextureWithDescriptor:td];
                if (!output->texture)
                {
                    why = "the MetalFX output texture could not be made";
                    return false;
                }
                output->texture.label = nsString(name);
                up.inputWidth = desc.inputWidth;
                up.inputHeight = desc.inputHeight;
                up.outputWidth = desc.outputWidth;
                up.outputHeight = desc.outputHeight;
                return true;
            }

            // [sa] MetalFX frame interpolation (MtlFxInterp): colour RGBA8 (both pictures and the output), depth D32F, motion RG16F
            std::unique_ptr<FrameGenerator> createFrameGenerator(const FrameGenDesc &desc, std::string &why) override
            {
                const AutoreleaseScope pool;
                if (desc.kind != FrameGenKind::MetalFxInterpolator)
                {
                    why = std::string(frameGenName(desc.kind)) + " is not available on macOS / Metal";
                    return nullptr;
                }
#if SA_HAVE_METALFX && defined(__MAC_26_0)
                if (@available(macOS 26.0, iOS 26.0, *))
                {
                    if (!NSClassFromString(@"MTLFXFrameInterpolatorDescriptor") || ![MTLFXFrameInterpolatorDescriptor supportsDevice:m_device])
                    {
                        why = "MetalFX frame interpolation is not available on this system / " + m_adapterName;
                        return nullptr;
                    }
                    // MetalFX aborts the process on sizes it dislikes (a texture descriptor assertion): the interpolator takes depth /
                    // motion no larger than the colour, sizes MetalFX handles
                    if (desc.inputWidth < 16 || desc.inputHeight < 16 || desc.outputWidth < 16 || desc.outputHeight < 16 ||
                        desc.outputWidth > 16384 || desc.outputHeight > 16384 || desc.inputWidth > desc.outputWidth ||
                        desc.inputHeight > desc.outputHeight)
                    {
                        why = "MetalFX frame interpolation does not take depth / motion " + std::to_string(desc.inputWidth) + "x" +
                              std::to_string(desc.inputHeight) + " with colour " + std::to_string(desc.outputWidth) + "x" +
                              std::to_string(desc.outputHeight);
                        return nullptr;
                    }
                    MTLFXFrameInterpolatorDescriptor *d = [MTLFXFrameInterpolatorDescriptor new];
                    d.colorTextureFormat = MTLPixelFormatRGBA8Unorm;
                    d.outputTextureFormat = desc.bgra ? MTLPixelFormatBGRA8Unorm : MTLPixelFormatRGBA8Unorm;
                    d.depthTextureFormat = MTLPixelFormatDepth32Float;
                    d.motionTextureFormat = MTLPixelFormatRG16Float;
                    if (desc.ui)
                        d.uiTextureFormat = MTLPixelFormatRGBA8Unorm; // [sa] M1: the HUD / menus composited over the generated picture
                    d.inputWidth = desc.inputWidth;
                    d.inputHeight = desc.inputHeight;
                    d.outputWidth = desc.outputWidth;
                    d.outputHeight = desc.outputHeight;
                    auto fg = std::make_unique<MtlFxInterp>(this);
                    id<MTLFXFrameInterpolator> fi = [d newFrameInterpolatorWithDevice:m_device];
                    if (!fi)
                    {
                        why = "MetalFX refused a frame interpolator of " + std::to_string(desc.inputWidth) + "x" +
                              std::to_string(desc.inputHeight) + " -> " + std::to_string(desc.outputWidth) + "x" + std::to_string(desc.outputHeight);
                        return nullptr;
                    }
                    fg->scaler = fi;
                    if (!scalerOutput(*fg, desc, fi.outputTextureUsage, "metalfx interpolated output", fg->output, why,
                                      desc.bgra ? MTLPixelFormatBGRA8Unorm : MTLPixelFormatRGBA8Unorm))
                        return nullptr;
                    fg->ui = desc.ui;
                    return fg;
                }
#endif
                (void)desc;
                why = "this build's SDK or system has no MetalFX frame interpolation (macOS 26 / iOS 26)";
                return nullptr;
            }

            // [sa] MetalFX temporal (MtlFxTemporal): colour RGBA8 (display-encoded), depth D32F, motion RG16F, output RGBA8
            std::unique_ptr<Upscaler> createTemporal(const UpscalerDesc &desc, std::string &why)
            {
#if SA_HAVE_METALFX
                if (@available(macOS 13.0, iOS 16.0, *))
                {
                    if (!NSClassFromString(@"MTLFXTemporalScalerDescriptor"))
                    {
                        why = "the MetalFX framework is not on this system";
                        return nullptr;
                    }
                    if (![MTLFXTemporalScalerDescriptor supportsDevice:m_device])
                    {
                        why = "MetalFX temporal scaling is not supported by " + m_adapterName;
                        return nullptr;
                    }
                    MTLFXTemporalScalerDescriptor *d = [MTLFXTemporalScalerDescriptor new];
                    d.colorTextureFormat = MTLPixelFormatRGBA8Unorm;
                    d.depthTextureFormat = MTLPixelFormatDepth32Float;
                    d.motionTextureFormat = MTLPixelFormatRG16Float;
                    d.outputTextureFormat = MTLPixelFormatRGBA8Unorm;
                    d.inputWidth = desc.inputWidth;
                    d.inputHeight = desc.inputHeight;
                    d.outputWidth = desc.outputWidth;
                    d.outputHeight = desc.outputHeight;
                    d.autoExposureEnabled = NO; // a display-encoded LDR picture: no exposure
                    // the used region can change while running (the render resolution): within the size it was made for
                    if (@available(macOS 14.0, iOS 17.0, *))
                    {
                        d.inputContentPropertiesEnabled = YES;
                        d.inputContentMinScale = std::max(1.0f, [MTLFXTemporalScalerDescriptor supportedInputContentMinScaleForDevice:m_device]);
                        d.inputContentMaxScale = std::min(static_cast<float>(desc.outputHeight) / std::max(1u, desc.inputHeight) * 2.0f,
                                                          [MTLFXTemporalScalerDescriptor supportedInputContentMaxScaleForDevice:m_device]);
                        if (d.inputContentMaxScale < d.inputContentMinScale)
                            d.inputContentPropertiesEnabled = NO;
                    }
                    auto up = std::make_unique<MtlFxTemporal>(this);
                    up->scaler = [d newTemporalScalerWithDevice:m_device];
                    if (!up->scaler)
                    {
                        why = "MetalFX refused a temporal scaler of " + std::to_string(desc.inputWidth) + "x" + std::to_string(desc.inputHeight) +
                              " -> " + std::to_string(desc.outputWidth) + "x" + std::to_string(desc.outputHeight);
                        return nullptr;
                    }
                    if (!scalerOutput(*up, desc, up->scaler.outputTextureUsage, "metalfx temporal output", up->output, why))
                        return nullptr;
                    return up;
                }
#endif
                (void)desc;
                why = "this build's SDK has no MetalFX";
                return nullptr;
            }

#if SA_HAVE_METALFX
            // the frame's command buffer with no encoder open (between passes), or nil inside a pass
            id<MTLCommandBuffer> commandBufferBetweenPasses()
            {
                if (m_inPass)
                    return nil;
                ensureCommandBuffer();
                endEncoders();
                return m_cmd;
            }
#endif

            // [sa] gpuSpanBegin / gpuSpanEnd: the span's work in a command buffer of its own, timed by its GPU start / end. The
            // work before it is waited for (a measurement mode: the CPU stalls), so the span's time is its own work, not the
            // wait for the frame drawn before it on the same queue
            void gpuSpanBegin() override
            {
                if (m_inPass)
                    return;
                const AutoreleaseScope pool; // [stories]
                ensureCommandBuffer();
                endEncoders();
                [m_cmd commit];
                [m_cmd waitUntilCompleted];
                m_cmd = nil;
                ensureCommandBuffer();
                m_spanOpen = true;
            }
            void gpuSpanEnd(int slot) override
            {
                if (!m_spanOpen || m_inPass || slot < 0 || slot >= static_cast<int>(m_spanMs.size()))
                    return;
                const AutoreleaseScope pool; // [stories]
                m_spanOpen = false;
                endEncoders();
                std::atomic<double> *dst = &m_spanMs[static_cast<size_t>(slot)];
                [m_cmd addCompletedHandler:^(id<MTLCommandBuffer> cb) {
                  const double sec = [cb GPUEndTime] - [cb GPUStartTime];
                  if (sec > 0.0 && sec < 1.0)
                      dst->store(sec * 1000.0, std::memory_order_relaxed);
                }];
                [m_cmd commit];
                m_cmd = nil;
                ensureCommandBuffer();
            }
            double gpuSpanMs(int slot) const override
            {
                return slot >= 0 && slot < static_cast<int>(m_spanMs.size()) ? m_spanMs[static_cast<size_t>(slot)].load(std::memory_order_relaxed)
                                                                               : -1.0;
            }

        private:
            struct BoundTexture
            {
                id<MTLTexture> texture = nil;
                id<MTLSamplerState> sampler = nil;
            };

            void makeOffscreenBack()
            {
                MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                                              width:m_width
                                                                                             height:m_height
                                                                                          mipmapped:NO];
                td.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
                td.storageMode = MTLStorageModePrivate;
                m_offscreenBack = [m_device newTextureWithDescriptor:td];
                m_offscreenBack.label = @"back buffer (offscreen)";
            }

            void ensureCommandBuffer()
            {
                const AutoreleaseScope pool; // [fork]
                if (m_cmd)
                    return;
                if (!m_frameOpen)
                {
                    // at most kFrames frames in flight: the ring of the frame kFrames ago is free once it has passed
                    const auto waitStart = std::chrono::steady_clock::now();
                    dispatch_semaphore_wait(m_frameSemaphore, DISPATCH_TIME_FOREVER);
                    m_cpuWaitMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - waitStart).count();
                    presentlog::noteSemaphoreWait(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - waitStart).count()); // [sa]
                    m_frameFirstStart = std::make_shared<std::atomic<double>>(0.0);
                    m_frameFirstHooked = false;
                    m_frameOpen = true;
                    m_frameIndex = (m_frameIndex + 1u) % kFrames;
                    ++m_frameSerial;
                    m_rings[m_frameIndex].reset();
                    m_vertexDirty = true;
                    m_constantsDirty = (1u << kUniformSlots) - 1u;
                    beginGpuTiming();
                }
                m_cmd = [m_queue commandBuffer];
                if (!m_frameFirstHooked && m_frameFirstStart) // [sa] present timeline: the frame's first command buffer gives the GPU start
                {
                    m_frameFirstHooked = true;
                    std::shared_ptr<std::atomic<double>> first = m_frameFirstStart;
                    [m_cmd addCompletedHandler:^(id<MTLCommandBuffer> cb) {
                      first->store([cb GPUStartTime], std::memory_order_release);
                    }];
                }
                if (m_stats) // [gta-recomp] PS2X_RHI_STATS: the GPU's time on each command buffer
                {
                    std::atomic<uint64_t> *gpuNs = &m_gpuNs;
                    [m_cmd addCompletedHandler:^(id<MTLCommandBuffer> cb) {
                      const double s = [cb GPUEndTime] - [cb GPUStartTime];
                      if (s > 0.0 && s < 10.0)
                          gpuNs->fetch_add(static_cast<uint64_t>(s * 1e9), std::memory_order_relaxed);
                    }];
                }
            }

            // [gta-recomp] PS2X_RHI_PASS_RESOLVE=0: off. A multisampled colour target already resolved once (resolvePartner)
            // is drawn with its store action left open; a resolve right after the pass (gs_hw's readable) then becomes the
            // pass's own StoreAndMultisampleResolve instead of a pass of its own that loads and stores every sample again
            static bool passResolve()
            {
                static const bool on = sa_env::defaultOn("PS2X_RHI_PASS_RESOLVE");
                return tuned(tuning().passResolve, on);
            }
            bool m_encResolvable = false;      // the render encoder's colour store action is still open
            MtlTexture *m_encColor = nullptr;  // ... its colour target
            uint32_t m_encAreaW = 0, m_encAreaH = 0;

            void endRenderEncoder(bool resolve)
            {
                if (!m_enc)
                    return;
                if (m_encResolvable)
                    [m_enc setColorStoreAction:resolve ? MTLStoreActionStoreAndMultisampleResolve : MTLStoreActionStore atIndex:0];
                [m_enc endEncoding];
                m_enc = nil;
                m_encResolvable = false;
                m_encColor = nullptr;
            }

            void endEncoders()
            {
                endRenderEncoder(false);
                if (m_blit)
                {
                    [m_blit endEncoding];
                    m_blit = nil;
                }
            }

            id<MTLBlitCommandEncoder> blitEncoder()
            {
                const AutoreleaseScope pool; // [fork]
                ensureCommandBuffer();
                if (m_enc)
                {
                    if (m_inPass)
                        ++m_suspendsThisFrame;
                    endRenderEncoder(false);
                }
                if (!m_blit)
                {
                    if (MTLBlitPassDescriptor *bd = timeBlitPass())
                        m_blit = [m_cmd blitCommandEncoderWithDescriptor:bd];
                    else
                        m_blit = [m_cmd blitCommandEncoder];
                    ++m_blitEncodersThisFrame;
                }
                return m_blit;
            }

            // everything encoded so far, run to the end (readbacks); the frame goes on in a new command buffer
            void flushAndWait()
            {
                if (!m_cmd)
                    return;
                const AutoreleaseScope pool; // [stories]
                endEncoders();
                const auto waitStart = std::chrono::steady_clock::now();
                [m_cmd commit];
                [m_cmd waitUntilCompleted];
                m_cpuWaitMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - waitStart).count();
                ++m_flushesThisFrame;
                m_cmd = nil;
                ensureCommandBuffer();
            }

            // ---- [gta-recomp] PS2X_RHI_GPU_TIMING=1: the GPU's time per encoder (timestamp counters at the stage
            // boundaries), summed by kind (pass / resume: a suspended pass going on / resolve / clear / blit) and target
            // (size, samples, depth); printed every 5 s as ms per frame. On a tile-based GPU a resume reloads the
            // target and a pass end stores it: what each costs at a scale shows here. Not for shipping (adds samples).
            static constexpr uint32_t kTimingSlots = kFrames + 1u;
            static constexpr uint32_t kTimingSamples = 4096u; // a sample buffer's limit (32 KB of timestamps)
            struct TimingSlot
            {
                id<MTLCounterSampleBuffer> buffer = nil;
                std::vector<std::string> keys; // per encoder: samples 2i (start), 2i + 1 (end)
            };
            bool m_timing = false;
            std::array<TimingSlot, kTimingSlots> m_timingSlots;
            uint32_t m_timingSlot = 0;
            bool m_timingFrame = false; // the open frame has a slot
            std::mutex m_timingMutex;
            struct TimingSum
            {
                double ticks = 0.0;
                uint64_t count = 0;
            };
            std::unordered_map<std::string, TimingSum> m_timingSums; // m_timingMutex
            uint64_t m_timingFrames = 0;                              // m_timingMutex
            uint64_t m_calCpuNs = 0, m_calGpu = 0;                    // tick calibration (reportStats)

            void initGpuTiming(id<MTLDevice> device)
            {
                if (!sa_env::isSet("PS2X_RHI_GPU_TIMING") || sa_env::off("PS2X_RHI_GPU_TIMING"))
                    return;
                id<MTLCounterSet> timestamps = nil;
                for (id<MTLCounterSet> set in [device counterSets])
                    if ([[set name] isEqualToString:MTLCommonCounterSetTimestamp])
                        timestamps = set;
                if (!timestamps || ![device supportsCounterSampling:MTLCounterSamplingPointAtStageBoundary])
                {
                    std::fprintf(stderr, "[rhi] metal: GPU timing: no timestamp counters at stage boundaries here\n");
                    return;
                }
                for (TimingSlot &slot : m_timingSlots)
                {
                    MTLCounterSampleBufferDescriptor *d = [MTLCounterSampleBufferDescriptor new];
                    d.counterSet = timestamps;
                    d.storageMode = MTLStorageModeShared;
                    d.sampleCount = kTimingSamples;
                    NSError *error = nil;
                    slot.buffer = [device newCounterSampleBufferWithDescriptor:d error:&error];
                    if (!slot.buffer)
                    {
                        std::fprintf(stderr, "[rhi] metal: GPU timing: no sample buffer (%s)\n",
                                     error ? [[error localizedDescription] UTF8String] : "?");
                        return;
                    }
                }
                MTLTimestamp cpu = 0, gpu = 0;
                [device sampleTimestamps:&cpu gpuTimestamp:&gpu];
                m_calGpu = gpu;
                m_calCpuNs = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                                       std::chrono::steady_clock::now().time_since_epoch()).count());
                m_timing = true;
                m_stats = true;
                std::fprintf(stderr, "[rhi] metal: GPU timing per encoder on\n");
            }

            void beginGpuTiming()
            {
                if (!m_timing)
                    return;
                m_timingSlot = static_cast<uint32_t>(m_frameSerial % kTimingSlots);
                m_timingSlots[m_timingSlot].keys.clear();
                m_timingFrame = true;
            }

            // the next pair of samples for an encoder of this kind, or -1
            int timingIndex(std::string key)
            {
                if (!m_timing || !m_timingFrame)
                    return -1;
                TimingSlot &slot = m_timingSlots[m_timingSlot];
                if ((slot.keys.size() + 1u) * 2u > kTimingSamples)
                    return -1;
                slot.keys.push_back(std::move(key));
                return static_cast<int>(slot.keys.size() - 1u) * 2;
            }

            static std::string targetKey(id<MTLTexture> color, id<MTLTexture> depth)
            {
                id<MTLTexture> t = color ? color : depth;
                if (!t)
                    return "none";
                char s[64];
                std::snprintf(s, sizeof(s), "%lux%lu x%lu%s", static_cast<unsigned long>([t width]), static_cast<unsigned long>([t height]),
                              static_cast<unsigned long>([t sampleCount]), color && depth ? " +z" : !color ? " z only" : "");
                return s;
            }

            void timeRenderPass(MTLRenderPassDescriptor *rp, const char *kind, id<MTLTexture> color, id<MTLTexture> depth,
                                const char *name = nullptr)
            {
                if (!m_timing)
                    return;
                std::string area; // the render area when it is a part of the targets (PassDesc::area, a part resolved)
                if ([rp renderTargetWidth] && [rp renderTargetHeight])
                    area = " area " + std::to_string([rp renderTargetWidth]) + "x" + std::to_string([rp renderTargetHeight]);
                const int i = timingIndex(std::string(kind) + " " + targetKey(color, depth) + area + (name ? std::string(" ") + name : ""));
                if (i < 0)
                    return;
                MTLRenderPassSampleBufferAttachmentDescriptor *a = rp.sampleBufferAttachments[0];
                a.sampleBuffer = m_timingSlots[m_timingSlot].buffer;
                a.startOfVertexSampleIndex = static_cast<NSUInteger>(i);
                a.endOfVertexSampleIndex = MTLCounterDontSample;
                a.startOfFragmentSampleIndex = MTLCounterDontSample;
                a.endOfFragmentSampleIndex = static_cast<NSUInteger>(i + 1);
            }

            MTLBlitPassDescriptor *timeBlitPass()
            {
                const int i = timingIndex("blit");
                if (i < 0)
                    return nil;
                MTLBlitPassDescriptor *bd = [MTLBlitPassDescriptor blitPassDescriptor];
                MTLBlitPassSampleBufferAttachmentDescriptor *a = bd.sampleBufferAttachments[0];
                a.sampleBuffer = m_timingSlots[m_timingSlot].buffer;
                a.startOfEncoderSampleIndex = static_cast<NSUInteger>(i);
                a.endOfEncoderSampleIndex = static_cast<NSUInteger>(i + 1);
                return bd;
            }

            // at present: when the frame's last command buffer is done, its samples are summed by kind
            void finishGpuTiming()
            {
                if (!m_timing || !m_timingFrame)
                    return;
                m_timingFrame = false;
                TimingSlot *slot = &m_timingSlots[m_timingSlot];
                auto keys = std::make_shared<std::vector<std::string>>(std::move(slot->keys));
                slot->keys.clear();
                id<MTLCounterSampleBuffer> buffer = slot->buffer;
                [m_cmd addCompletedHandler:^(id<MTLCommandBuffer>) {
                  if (keys->empty())
                      return;
                  NSData *data = [buffer resolveCounterRange:NSMakeRange(0, keys->size() * 2u)];
                  if (!data)
                      return;
                  const auto *ts = static_cast<const MTLCounterResultTimestamp *>([data bytes]);
                  const size_t n = std::min(keys->size(), [data length] / sizeof(MTLCounterResultTimestamp) / 2u);
                  std::lock_guard<std::mutex> lock(m_timingMutex);
                  for (size_t i = 0; i < n; ++i)
                  {
                      const uint64_t a = ts[2 * i].timestamp, b = ts[2 * i + 1].timestamp;
                      if (a == MTLCounterErrorValue || b == MTLCounterErrorValue || !a || !b || b < a)
                          continue;
                      TimingSum &sum = m_timingSums[(*keys)[i]];
                      sum.ticks += static_cast<double>(b - a);
                      ++sum.count;
                  }
                  ++m_timingFrames;
                }];
            }

            void reportGpuTiming(double seconds)
            {
                if (!m_timing)
                    return;
                MTLTimestamp cpu = 0, gpu = 0;
                [m_device sampleTimestamps:&cpu gpuTimestamp:&gpu];
                const uint64_t nowNs = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                                                 std::chrono::steady_clock::now().time_since_epoch()).count());
                const double nsPerTick = gpu > m_calGpu ? static_cast<double>(nowNs - m_calCpuNs) / static_cast<double>(gpu - m_calGpu) : 1.0;
                std::vector<std::pair<std::string, TimingSum>> rows;
                uint64_t frames = 0;
                {
                    std::lock_guard<std::mutex> lock(m_timingMutex);
                    rows.assign(m_timingSums.begin(), m_timingSums.end());
                    frames = m_timingFrames;
                    m_timingSums.clear();
                    m_timingFrames = 0;
                }
                if (!frames)
                    return;
                std::sort(rows.begin(), rows.end(), [](const auto &a, const auto &b) { return a.second.ticks > b.second.ticks; });
                double total = 0.0;
                for (const auto &r : rows)
                    total += r.second.ticks;
                // per second of play: the GPU's busy ms (1000 = saturated) and the encoders run, whatever the frame rate
                const double f = std::max(seconds, 0.001), toMs = nsPerTick / 1e6;
                char head[160];
                std::snprintf(head, sizeof(head), "[rhi] metal GPU ms per second by encoder (%llu frames, %.1f s, sum %.0f ms/s, tick %.3f ns):",
                              static_cast<unsigned long long>(frames), seconds, total * toMs / f, nsPerTick);
                std::string line = head;
                for (size_t i = 0; i < rows.size() && i < 14u; ++i)
                {
                    char s[160];
                    std::snprintf(s, sizeof(s), "\n    %7.1f ms/s %7.1f/s  %s", rows[i].second.ticks * toMs / f,
                                  static_cast<double>(rows[i].second.count) / f, rows[i].first.c_str());
                    line += s;
                }
                std::fprintf(stderr, "%s\n", line.c_str());
            }

            void clearNew(MtlTexture &t)
            {
                const AutoreleaseScope pool; // [fork]
                ensureCommandBuffer();
                endEncoders();
                if (m_inPass && m_passStarted)
                    ++m_suspendsThisFrame;
                MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
                if (t.desc().format == Format::D32F)
                {
                    rp.depthAttachment.texture = t.texture;
                    rp.depthAttachment.loadAction = MTLLoadActionClear;
                    rp.depthAttachment.clearDepth = 0.0;
                    rp.depthAttachment.storeAction = MTLStoreActionStore;
                }
                else
                {
                    rp.colorAttachments[0].texture = t.texture;
                    rp.colorAttachments[0].loadAction = MTLLoadActionClear;
                    rp.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 0);
                    rp.colorAttachments[0].storeAction = MTLStoreActionStore;
                }
                timeRenderPass(rp, "clear new", t.desc().format == Format::D32F ? nil : t.texture,
                               t.desc().format == Format::D32F ? t.texture : nil);
                [[m_cmd renderCommandEncoderWithDescriptor:rp] endEncoding];
            }

            bool startRendering()
            {
                const AutoreleaseScope pool; // [fork]
                if (m_enc)
                    return true;
                if (!m_inPass || m_passSkip || (!m_passColor && !m_passDepth))
                    return false;
                ensureCommandBuffer();
                if (m_blit)
                {
                    [m_blit endEncoding];
                    m_blit = nil;
                }
                MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
                const bool first = !m_passStarted;
                if (m_passAreaW) // [gta-recomp] PassDesc::area
                {
                    rp.renderTargetWidth = m_passAreaW;
                    rp.renderTargetHeight = m_passAreaH;
                }
                if (m_passColor)
                {
                    rp.colorAttachments[0].texture = m_passColor;
                    rp.colorAttachments[0].loadAction = first && m_pass.clearColor ? MTLLoadActionClear : MTLLoadActionLoad;
                    rp.colorAttachments[0].clearColor = MTLClearColorMake(m_pass.clearRgba[0], m_pass.clearRgba[1], m_pass.clearRgba[2],
                                                                          m_pass.clearRgba[3]);
                    rp.colorAttachments[0].storeAction = MTLStoreActionStore;
                }
                m_encResolvable = false;
                m_encColor = nullptr;
                if (m_passColor && m_pass.color && m_passSamples > 1u && passResolve())
                {
                    auto *c = static_cast<MtlTexture *>(m_pass.color);
                    if (c->resolvePartner && [c->resolvePartner width] == [m_passColor width] && [c->resolvePartner height] == [m_passColor height] &&
                        !samplesTexture(c->resolvePartner, true))
                    {
                        rp.colorAttachments[0].resolveTexture = c->resolvePartner;
                        rp.colorAttachments[0].storeAction = MTLStoreActionUnknown;
                        m_encResolvable = true;
                        m_encColor = c;
                        m_encAreaW = m_passAreaW;
                        m_encAreaH = m_passAreaH;
                    }
                }
                if (m_passDepth)
                {
                    rp.depthAttachment.texture = m_passDepth;
                    rp.depthAttachment.loadAction = first && m_pass.clearDepth ? MTLLoadActionClear : MTLLoadActionLoad;
                    rp.depthAttachment.clearDepth = m_pass.clearDepthValue;
                    rp.depthAttachment.storeAction = MTLStoreActionStore;
                }
                timeRenderPass(rp, first ? "pass" : "resume", m_passColor, m_passDepth, m_pass.name);
                m_enc = [m_cmd renderCommandEncoderWithDescriptor:rp];
                if (m_pass.name)
                    m_enc.label = nsString(m_pass.name);
                m_passStarted = true;
                // a new encoder has no state
                m_pipelineDirty = m_viewportDirty = m_scissorDirty = m_blendDirty = m_vertexDirty = true;
                m_constantsDirty = (1u << kUniformSlots) - 1u;
                m_texturesDirty = (1u << kTextureSlots) - 1u;
                return true;
            }

            // [sa] A resolve attachment must not be sampled in its own encoder: Apple GPUs store and resolve tile by tile
            // as the pass runs, so a draw reading the resolved copy (SA's screen effects read the frame they draw into)
            // saw neighbouring tiles already resolved with this pass's pixels and the others not: thin lines along the
            // 32-pixel tile edges wherever the read is offset (lamp glows, explosion smoke, multisampled frame only).
            // Such an encoder is ended with a plain store and the next one has no resolve attachment.
            // PS2X_RHI_RESOLVE_GUARD=0: as before.
            static bool resolveGuard()
            {
                static const bool on = sa_env::defaultOn("PS2X_RHI_RESOLVE_GUARD");
                return on;
            }
            bool samplesTexture(id<MTLTexture> t, bool count = false)
            {
                if (!t || !resolveGuard())
                    return false;
                for (uint32_t slot = 0; slot < kTextureSlots; ++slot)
                    if (m_textures[slot].texture == t)
                    {
                        if (count)
                            ++m_resolveGuardBreaks;
                        return true;
                    }
                return false;
            }

            bool prepareDraw()
            {
                if (m_enc && m_encResolvable && m_encColor && samplesTexture(m_encColor->resolvePartner))
                {
                    endRenderEncoder(false);
                    ++m_resolveGuardBreaks;
                }
                if (!m_pipeline || m_scissorEmpty || !startRendering())
                    return false;
                if (m_pipelineDirty)
                {
                    id<MTLRenderPipelineState> state = variant(*m_pipeline, m_passColorFormat, m_passDepthFormat, m_passSamples);
                    if (!state)
                        return false;
                    [m_enc setRenderPipelineState:state];
                    [m_enc setDepthStencilState:depthState(m_pipeline->desc.depth, m_passDepth != nil)];
                    [m_enc setDepthClipMode:m_pipeline->desc.depthClip ? MTLDepthClipModeClip : MTLDepthClipModeClamp];
                    [m_enc setCullMode:MTLCullModeNone];
                    m_pipelineDirty = false;
                }
                if (m_viewportDirty)
                {
                    [m_enc setViewport:m_viewport];
                    m_viewportDirty = false;
                }
                if (m_scissorDirty)
                {
                    [m_enc setScissorRect:m_scissor];
                    m_scissorDirty = false;
                }
                if (m_blendDirty)
                {
                    [m_enc setBlendColorRed:m_blendConstant[0] green:m_blendConstant[1] blue:m_blendConstant[2] alpha:m_blendConstant[3]];
                    m_blendDirty = false;
                }
                if (m_vertexDirty)
                {
                    if (m_vertexBuffer)
                    {
                        id<MTLBuffer> buf;
                        size_t offset;
                        resolveBuffer(*m_vertexBuffer, buf, offset);
                        [m_enc setVertexBuffer:buf offset:offset + m_vertexOffset atIndex:kVertexBufferIndex];
                    }
                    m_vertexDirty = false;
                }
                for (uint32_t slot = 0; m_constantsDirty && slot < kUniformSlots; ++slot)
                {
                    if (!(m_constantsDirty & (1u << slot)))
                        continue;
                    id<MTLBuffer> buf = m_zeroBuffer;
                    size_t offset = 0;
                    if (m_constants[slot])
                        resolveBuffer(*m_constants[slot], buf, offset);
                    [m_enc setVertexBuffer:buf offset:offset atIndex:slot];
                    [m_enc setFragmentBuffer:buf offset:offset atIndex:slot];
                }
                m_constantsDirty = 0;
                for (uint32_t slot = 0; m_texturesDirty && slot < kTextureSlots; ++slot)
                {
                    if (!(m_texturesDirty & (1u << slot)))
                        continue;
                    id<MTLTexture> t = m_textures[slot].texture;
                    if (!t || t == m_passColor || t == m_passDepth) // D3D unbinds a texture that is the target: zeros
                        t = m_dummyTexture;
                    [m_enc setFragmentTexture:t atIndex:slot];
                    [m_enc setFragmentSamplerState:m_textures[slot].sampler ? m_textures[slot].sampler : m_defaultSampler atIndex:slot];
                }
                m_texturesDirty = 0;
                return true;
            }

            uint8_t *ringAlloc(size_t size, __strong id<MTLBuffer> &buffer, size_t &offset)
            {
                ensureCommandBuffer();
                Ring &ring = m_rings[m_frameIndex];
                size = std::max<size_t>(size, 4u);
                while (ring.current < ring.chunks.size())
                {
                    Ring::Chunk &c = ring.chunks[ring.current];
                    const size_t at = (c.used + kRingAlign - 1u) & ~(kRingAlign - 1u);
                    if (at + size <= [c.buffer length])
                    {
                        c.used = at + size;
                        buffer = c.buffer;
                        offset = at;
                        return static_cast<uint8_t *>([c.buffer contents]) + at;
                    }
                    ++ring.current;
                }
                Ring::Chunk c;
                c.buffer = [m_device newBufferWithLength:std::max(kRingChunk, size) options:MTLResourceStorageModeShared];
                c.buffer.label = @"upload ring";
                c.used = size;
                ring.chunks.push_back(c);
                ring.current = ring.chunks.size() - 1u;
                buffer = c.buffer;
                offset = 0;
                return static_cast<uint8_t *>([c.buffer contents]);
            }

            void placeBytes(MtlBuffer &b, const void *data, size_t size, size_t room)
            {
                id<MTLBuffer> buf;
                size_t offset;
                std::memcpy(ringAlloc(room, buf, offset), data, size);
                b.placed = buf;
                b.placedOffset = offset;
                b.placedFrame = m_frameSerial;
            }

            void placeBuffer(MtlBuffer &b, size_t size)
            {
                // constant buffers whole (the shader may read past what was written), others what was written
                const size_t bytes = b.desc().usage == BufferUsage::Constant ? b.shadow.size() : std::max<size_t>(size, 4u);
                placeBytes(b, b.shadow.data(), std::min(bytes, b.shadow.size()), bytes);
            }

            void resolveBuffer(MtlBuffer &b, __strong id<MTLBuffer> &buf, size_t &offset)
            {
                if (!b.desc().dynamic)
                {
                    buf = b.buffer;
                    offset = 0;
                    return;
                }
                if (b.placedFrame != m_frameSerial) // drawn again in a later frame without an update: copied again
                    placeBuffer(b, b.shadow.size());
                buf = b.placed;
                offset = b.placedOffset;
            }

            void markBufferRebind(MtlBuffer *b)
            {
                if (m_vertexBuffer == b)
                    m_vertexDirty = true;
                for (uint32_t i = 0; i < kUniformSlots; ++i)
                    if (m_constants[i] == b)
                        m_constantsDirty |= 1u << i;
            }

            void reportStats()
            {
                ++m_statFrames;
                m_statDraws += m_drawsThisFrame;
                m_statSuspends += m_suspendsThisFrame;
                m_statPasses += m_passesThisFrame;
                m_statResolves += m_resolvesThisFrame; // [gta-recomp]
                m_statPassResolves += m_passResolvesThisFrame;
                m_passResolvesThisFrame = 0;
                m_statCopies += m_copiesThisFrame;
                m_statBlitEncoders += m_blitEncodersThisFrame;
                m_statFlushes += m_flushesThisFrame;
                m_drawsThisFrame = m_suspendsThisFrame = m_passesThisFrame = 0;
                m_resolvesThisFrame = m_copiesThisFrame = m_blitEncodersThisFrame = m_flushesThisFrame = 0;
                if (!m_stats)
                    return;
                const auto now = std::chrono::steady_clock::now();
                if (m_statStart.time_since_epoch().count() == 0)
                    m_statStart = now;
                const double s = std::chrono::duration<double>(now - m_statStart).count();
                if (s < 5.0)
                    return;
                const double f = std::max<double>(1.0, static_cast<double>(m_statFrames));
                std::fprintf(stderr, "[rhi] metal per frame: %.0f draws, %.1f passes, %.1f suspended, %.1f KB uploaded; %.0f ms "
                                     "compiling shaders so far\n",
                             m_statDraws / f, m_statPasses / f, m_statSuspends / f, m_uploadBytes / f / 1024.0, m_compileMs);
                // [gta-recomp] the GPU's time (command buffers, start to end), the CPU's waits for it (frames in flight,
                // readbacks), resolves and texture copies
                std::fprintf(stderr, "[rhi] metal per frame: %.1f fps, gpu %.2f ms, cpu waiting %.2f ms, %.1f resolves, %.1f copies "
                                     "(%.0f KB), %.1f blit encoders, %.2f flushes, %.1f resolved in their pass, %.2f encoders without their resolve (sampled)\n",
                             f / s, m_gpuNs.exchange(0, std::memory_order_relaxed) / 1e6 / f, m_cpuWaitMs / f, m_statResolves / f,
                             m_statCopies / f, m_copyBytes / f / 1024.0, m_statBlitEncoders / f, m_statFlushes / f, m_statPassResolves / f,
                             m_resolveGuardBreaks / f);
                m_statPassResolves = 0;
                m_resolveGuardBreaks = 0;
                reportGpuTiming(s);
                m_statFrames = m_statDraws = m_statSuspends = m_statPasses = 0;
                m_statResolves = m_statCopies = m_statBlitEncoders = m_statFlushes = 0;
                m_uploadBytes = m_copyBytes = m_cpuWaitMs = 0.0;
                m_statStart = now;
            }

            // [sa] M1: MetalFX frame generation
            int m_fgMultiplier = 0;        // setFrameGenMultiplier: 0 off, 2
            bool m_fgSupported = false;    // MetalFX frame interpolation on this system / GPU
            bool m_fgHavePrev = false, m_fgRunning = false, m_fgUi = false, m_fgSeen = false;
            int m_fgWarm = 0;              // encodes since the history was lost
            int m_fgMissed = 0;            // frames in a row presented with no inputs
            int m_fgResetRun = 0;          // frames in a row the renderer flagged as a cut
            uint64_t m_fgFailedFor = 0;    // the sizes the interpolator was refused for
            bool m_fgUnaffordable = false; // frameGenWatch: stopped, the GPU cannot afford it
            double m_fgWatchStart = 0.0;
            int m_fgWatchFrames = 0, m_fgSlowWindows = 0;
            std::unique_ptr<FrameGenerator> m_fg;
            std::unique_ptr<Texture> m_fgPrev; // the previous HUD-less picture
            Texture *m_fgOut = nullptr;     // this frame's generated picture (null: none), until present()
            Texture *m_fgLastOut = nullptr; // the last one shown (frameGenOutput)
            std::shared_ptr<std::atomic<double>> m_fgGpuLead = std::make_shared<std::atomic<double>>(0.0); // smoothed commit -> GPU end, s
            fgpace::Plan m_fgPlan;
            fgpace::Pacer m_fgPacer;
            fgpace::LimitClock m_fgLimit;
            fgpace::RateWindow m_fgRealRate, m_fgShownRate;
            uint64_t m_fgFrames = 0, m_fgPresented = 0, m_fgGenerated = 0;
            uint32_t m_fgLimitUs = 0;
            double m_fgLastReal = 0.0;
            std::string m_fgWhy;
            id<MTLDevice> m_device = nil;
            id<MTLCommandQueue> m_queue = nil;
            CAMetalLayer *m_layer = nil;
            id<CAMetalDrawable> m_drawable = nil;
            id<MTLTexture> m_offscreenBack = nil;
            id<MTLTexture> m_dummyTexture = nil;
            id<MTLSamplerState> m_defaultSampler = nil;
            id<MTLBuffer> m_zeroBuffer = nil;
            std::shared_ptr<DeviceLink> m_link = [this] { auto l = std::make_shared<DeviceLink>(); l->dev = this; return l; }(); // [sa]
            dispatch_semaphore_t m_frameSemaphore = nullptr;
            std::string m_adapterName;
            bool m_debug = false;
            bool m_stats = false;
            bool m_msaaClampReported = false;
            bool m_syncReported = false; // the first frame's mode is logged, and every change after
            uint32_t m_width = 1, m_height = 1;

            std::unordered_map<const void *, id<MTLFunction>> m_functions;
            std::unordered_map<uint32_t, id<MTLDepthStencilState>> m_depthStates;
            double m_compileMs = 0.0;

            // the frame
            id<MTLCommandBuffer> m_cmd = nil;
            std::shared_ptr<ReadbackPool> m_readbackPool = std::make_shared<ReadbackPool>(); // [sa] readTextureAsync
            id<MTLRenderCommandEncoder> m_enc = nil;
            id<MTLBlitCommandEncoder> m_blit = nil;
            bool m_frameOpen = false;
            uint32_t m_frameIndex = 0;
            uint64_t m_frameSerial = 0;
            std::array<Ring, kFrames> m_rings;
            std::shared_ptr<std::atomic<double>> m_frameFirstStart; // [sa] present timeline: GPU start of the frame's first command buffer
            bool m_frameFirstHooked = false;

            // the pass
            PassDesc m_pass;
            bool m_inPass = false, m_passStarted = false, m_passSkip = false;
            id<MTLTexture> m_passColor = nil, m_passDepth = nil;
            int m_colourNative = -1; // [sa] applyColourSpace
            MTLPixelFormat m_passColorFormat = MTLPixelFormatInvalid, m_passDepthFormat = MTLPixelFormatInvalid;
            uint32_t m_passSamples = 1, m_passWidth = 1, m_passHeight = 1;
            uint32_t m_passAreaW = 0, m_passAreaH = 0; // [gta-recomp] PassDesc::area (0: the whole target)

            // bound state (D3D11's: kept across draws and passes)
            MtlPipeline *m_pipeline = nullptr;
            MtlBuffer *m_vertexBuffer = nullptr;
            uint32_t m_vertexOffset = 0;
            MtlBuffer *m_indexBuffer = nullptr;
            bool m_index32 = false;
            std::array<MtlBuffer *, kUniformSlots> m_constants{};
            std::array<BoundTexture, kTextureSlots> m_textures{};
            MTLViewport m_viewport{};
            MTLScissorRect m_scissor{};
            bool m_scissorEmpty = false;
            float m_blendConstant[4] = {};
            bool m_pipelineDirty = true, m_viewportDirty = true, m_scissorDirty = true, m_blendDirty = true, m_vertexDirty = true;
            uint32_t m_constantsDirty = 0, m_texturesDirty = 0;

            // PS2X_RHI_STATS
            uint64_t m_drawsThisFrame = 0, m_suspendsThisFrame = 0, m_passesThisFrame = 0;
            uint64_t m_statFrames = 0, m_statDraws = 0, m_statSuspends = 0, m_statPasses = 0;
            double m_uploadBytes = 0.0;
            uint64_t m_passResolvesThisFrame = 0, m_statPassResolves = 0; // [gta-recomp] passResolve
            uint64_t m_resolveGuardBreaks = 0; // [sa] encoders ended because they sampled their resolve attachment
            uint64_t m_resolvesThisFrame = 0, m_copiesThisFrame = 0, m_blitEncodersThisFrame = 0, m_flushesThisFrame = 0; // [gta-recomp]
            uint64_t m_statResolves = 0, m_statCopies = 0, m_statBlitEncoders = 0, m_statFlushes = 0;
            double m_copyBytes = 0.0, m_cpuWaitMs = 0.0;
            std::atomic<uint64_t> m_gpuNs{0};
            bool m_spanOpen = false;                                                  // [sa] gpuSpanBegin
            std::array<std::atomic<double>, 4> m_spanMs{{{-1.0}, {-1.0}, {-1.0}, {-1.0}}}; // [sa] gpuSpanMs
            std::chrono::steady_clock::time_point m_statStart{};
        };

        MtlTexture::~MtlTexture() = default; // bound textures are held by id: nothing dangles

        Texture *MtlFxSpatial::encode(const UpscaleInputs &in) // [sa] docs/UPSCALING.md
        {
#if SA_HAVE_METALFX
            if (@available(macOS 13.0, iOS 16.0, *))
            {
                const AutoreleaseScope pool; // [sa] MetalFX leaves its encoder and a label string behind with every picture
                auto *color = static_cast<MtlTexture *>(in.color);
                if (!color || !color->texture || !scaler || !output || in.colorWidth == 0 || in.colorHeight == 0 ||
                    color->desc().samples > 1u)
                    return nullptr;
                id<MTLCommandBuffer> cmd = owner->commandBufferBetweenPasses();
                if (!cmd)
                    return nullptr;
                scaler.colorTexture = color->texture;
                scaler.outputTexture = output->texture;
                scaler.inputContentWidth = std::min<NSUInteger>(in.colorWidth, inputWidth);
                scaler.inputContentHeight = std::min<NSUInteger>(in.colorHeight, inputHeight);
                [scaler encodeToCommandBuffer:cmd];
                return output.get();
            }
#endif
            (void)in;
            return nullptr;
        }
        Texture *MtlFxInterp::encode(const FrameGenInputs &in) // [sa] docs/UPSCALING.md "Frame generation"
        {
#if SA_HAVE_METALFX && defined(__MAC_26_0)
            if (@available(macOS 26.0, iOS 26.0, *))
            {
                const AutoreleaseScope pool; // [sa] MetalFX leaves its encoder and a label string behind with every picture
                auto *color = static_cast<MtlTexture *>(in.color);
                auto *prev = static_cast<MtlTexture *>(in.prevColor);
                auto *depth = static_cast<MtlTexture *>(in.depth);
                auto *motion = static_cast<MtlTexture *>(in.motion);
                id<MTLFXFrameInterpolator> fi = scaler;
                if (!fi || !output || !color || !color->texture || !prev || !prev->texture || !depth || !depth->texture || !motion ||
                    !motion->texture)
                    return nullptr;
                id<MTLCommandBuffer> cmd = owner->commandBufferBetweenPasses();
                if (!cmd)
                    return nullptr;
                fi.colorTexture = color->texture;
                fi.prevColorTexture = prev->texture;
                fi.depthTexture = depth->texture;
                fi.motionTexture = motion->texture;
                fi.outputTexture = output->texture;
                fi.motionVectorScaleX = in.motionScaleX;
                fi.motionVectorScaleY = in.motionScaleY;
                fi.deltaTime = in.frameTimeMs / 1000.0f;
                fi.nearPlane = in.nearPlane;
                fi.farPlane = in.farPlane;
                fi.fieldOfView = in.fovY;
                fi.aspectRatio = in.aspect;
                float jsx = 1.0f, jsy = 1.0f;
                mfxJitterSign(jsx, jsy);
                fi.jitterOffsetX = jsx * in.jitterX;
                fi.jitterOffsetY = jsy * in.jitterY;
                fi.depthReversed = in.depthReversed;
                fi.shouldResetHistory = in.reset;
                auto *ui = static_cast<MtlTexture *>(in.hud); // [sa] M1: the HUD / menus over the generated picture, not part of `color`
                fi.uiTexture = ui && this->ui ? ui->texture : nil;
                fi.uiTextureComposited = NO;
                [fi encodeToCommandBuffer:cmd];
                return output.get();
            }
#endif
            (void)in;
            return nullptr;
        }
        Texture *MtlFxTemporal::encode(const UpscaleInputs &in) // [sa] docs/UPSCALING.md
        {
#if SA_HAVE_METALFX
            if (@available(macOS 13.0, iOS 16.0, *))
            {
                const AutoreleaseScope pool; // [sa] MetalFX leaves its encoder and a label string behind with every picture
                auto *color = static_cast<MtlTexture *>(in.color);
                auto *depth = static_cast<MtlTexture *>(in.depth);
                auto *motion = static_cast<MtlTexture *>(in.motion);
                if (!color || !color->texture || !depth || !depth->texture || !motion || !motion->texture || !scaler || !output ||
                    in.colorWidth == 0 || in.colorHeight == 0 || color->desc().samples > 1u ||
                    [depth->texture width] < in.colorWidth || [depth->texture height] < in.colorHeight ||
                    [motion->texture width] < in.colorWidth || [motion->texture height] < in.colorHeight)
                    return nullptr;
                id<MTLCommandBuffer> cmd = owner->commandBufferBetweenPasses();
                if (!cmd)
                    return nullptr;
                scaler.colorTexture = color->texture;
                scaler.depthTexture = depth->texture;
                scaler.motionTexture = motion->texture;
                scaler.outputTexture = output->texture;
                scaler.inputContentWidth = std::min<NSUInteger>(in.colorWidth, inputWidth);
                scaler.inputContentHeight = std::min<NSUInteger>(in.colorHeight, inputHeight);
                // MetalFX: the jitter is the offset "to return to the frame's reference frame" (SA_MFX_JITTER_SIGN=-1 flips it)
                float jsx = 1.0f, jsy = 1.0f;
                mfxJitterSign(jsx, jsy);
                scaler.jitterOffsetX = jsx * in.jitterX;
                scaler.jitterOffsetY = jsy * in.jitterY;
                scaler.motionVectorScaleX = in.motionScaleX;
                scaler.motionVectorScaleY = in.motionScaleY;
                scaler.preExposure = in.exposure > 0.0f ? in.exposure : 1.0f;
                scaler.depthReversed = in.depthReversed;
                scaler.reset = in.reset || first;
                first = false;
                [scaler encodeToCommandBuffer:cmd];
                return output.get();
            }
#endif
            (void)in;
            return nullptr;
        }
        MtlBuffer::~MtlBuffer()
        {
            if (link && link->dev)
                link->dev->forget(this);
        }
        MtlPipeline::~MtlPipeline()
        {
            if (link && link->dev)
                link->dev->forget(this);
        }
    }

    std::unique_ptr<Device> createMetalDevice(const DeviceDesc &desc, std::string &error)
    {
        @autoreleasepool
        {
            auto device = std::make_unique<MetalDevice>();
            if (!device->init(desc, error))
                return nullptr;
            return device;
        }
    }

    std::vector<Gpu> listMetalGpus()
    {
        std::vector<Gpu> gpus;
        @autoreleasepool
        {
#if defined(SA_IOS) // [ios] MTLCopyAllDevices is iOS 18+: the one GPU
            NSArray<id<MTLDevice>> *devices = MTLCreateSystemDefaultDevice() ? @[ MTLCreateSystemDefaultDevice() ] : @[];
#else
            NSArray<id<MTLDevice>> *devices = MTLCopyAllDevices();
#endif
            for (id<MTLDevice> d in devices)
            {
                Gpu g;
                g.name = [[d name] UTF8String];
                g.vendorId = 0x106Bu; // Apple
                const uint64_t r = [d registryID];
                g.deviceId = static_cast<uint32_t>(r ^ (r >> 32));
                g.integrated = [d hasUnifiedMemory];
                gpus.push_back(g);
            }
        }
        numberGpus(gpus);
        return gpus;
    }
}
