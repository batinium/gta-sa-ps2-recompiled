// D3D11 backend of rhi.h (feature level 11_0). The only file that includes d3d11 / dxgi headers.
#include "rhi/rhi.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11_1.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include "imgui.h"
#include "imgui_impl_dx11.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace rhi
{
    namespace
    {
        constexpr DXGI_FORMAT kBackbufferFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
        constexpr UINT kBackbufferCount = 2;

        // resource format / view formats
        DXGI_FORMAT resourceFormat(Format f) // dup-ok: each backend maps Format to its own API's formats (rhi_metal / rhi_vulkan)
        {
            switch (f)
            {
            case Format::RGBA8: return DXGI_FORMAT_R8G8B8A8_UNORM;
            case Format::R32F: return DXGI_FORMAT_R32_FLOAT;
            case Format::D32F: return DXGI_FORMAT_R32_TYPELESS; // DSV D32_FLOAT, SRV R32_FLOAT
            case Format::RG16F: return DXGI_FORMAT_R16G16_FLOAT; // [sa] motion vectors
            default: return DXGI_FORMAT_UNKNOWN;
            }
        }

        DXGI_FORMAT shaderViewFormat(Format f) { return f == Format::D32F ? DXGI_FORMAT_R32_FLOAT : resourceFormat(f); }

        uint32_t bytesPerPixel(Format) { return 4; }

        void setName(ID3D11DeviceChild *object, const char *name)
        {
            if (object && name)
                object->SetPrivateData(WKPDID_D3DDebugObjectName, static_cast<UINT>(std::strlen(name)), name);
        }

        std::wstring wide(const char *s)
        {
            std::wstring w;
            for (; s && *s; ++s)
                w.push_back(static_cast<wchar_t>(static_cast<unsigned char>(*s)));
            return w;
        }

        std::string hex(HRESULT hr)
        {
            char buf[16];
            std::snprintf(buf, sizeof(buf), "0x%08X", static_cast<unsigned>(hr));
            return buf;
        }

        std::string narrow(const wchar_t *w)
        {
            const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
            std::string s(n > 0 ? n - 1 : 0, '\0');
            if (n > 1)
                WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
            return s;
        }

        // DXCore (dxcore.dll, Windows 10 2004+) tells whether a card is the CPU's integrated chip; DXGI doesn't. Its
        // header isn't in llvm-mingw, so the methods used are declared here, in the order of the Windows SDK's
        // dxcore_interface.h (the rest of each vtable is never called). Loaded at run time: an older Windows just
        // goes without the "(integrated)".
        struct IDXCoreAdapterMin : IUnknown
        {
            virtual bool STDMETHODCALLTYPE IsValid() = 0;
            virtual bool STDMETHODCALLTYPE IsAttributeSupported(REFGUID attribute) = 0;
            virtual bool STDMETHODCALLTYPE IsPropertySupported(uint32_t property) = 0;
            virtual HRESULT STDMETHODCALLTYPE GetProperty(uint32_t property, size_t size, void *data) = 0;
        };
        struct IDXCoreAdapterFactoryMin : IUnknown
        {
            virtual HRESULT STDMETHODCALLTYPE CreateAdapterList(uint32_t count, const GUID *attributes, REFIID riid, void **list) = 0;
            virtual HRESULT STDMETHODCALLTYPE GetAdapterByLuid(const LUID &luid, REFIID riid, void **adapter) = 0;
        };
        constexpr GUID kIID_IDXCoreAdapterFactory = {0x78ee5945, 0xc36e, 0x4b13, {0xa6, 0x69, 0x00, 0x5d, 0xd1, 0x1c, 0x0f, 0x06}};
        constexpr GUID kIID_IDXCoreAdapter = {0xf0db4c7f, 0xfe5a, 0x42a2, {0xbd, 0x62, 0xf2, 0xa6, 0xcf, 0x6f, 0xc8, 0x3e}};
        constexpr uint32_t kDXCoreIsHardware = 11, kDXCoreIsIntegrated = 12; // DXCoreAdapterProperty

        // A DXCore bool property of the card with this LUID: 1 / 0, or -1 when DXCore can't tell.
        int dxcoreFlag(const LUID &luid, uint32_t property)
        {
            static ComPtr<IDXCoreAdapterFactoryMin> factory = [] {
                ComPtr<IDXCoreAdapterFactoryMin> f;
                if (HMODULE dll = LoadLibraryExW(L"dxcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
                {
                    using Create = HRESULT(WINAPI *)(REFIID, void **);
                    if (auto create = reinterpret_cast<Create>(reinterpret_cast<void (*)()>(GetProcAddress(dll, "DXCoreCreateAdapterFactory"))))
                        create(kIID_IDXCoreAdapterFactory, reinterpret_cast<void **>(f.GetAddressOf()));
                }
                return f;
            }();
            ComPtr<IDXCoreAdapterMin> adapter;
            bool value = false;
            if (!factory || FAILED(factory->GetAdapterByLuid(luid, kIID_IDXCoreAdapter, reinterpret_cast<void **>(adapter.GetAddressOf()))) ||
                !adapter->IsPropertySupported(property) || FAILED(adapter->GetProperty(property, sizeof(value), &value)))
                return -1;
            return value ? 1 : 0;
        }

        // The graphics cards (rhi::listGpus), the fastest first: DXGI's high-performance ranking (IDXGIFactory6,
        // Windows 10 1803+; DXGI's plain order before that), software adapters (Microsoft Basic Render Driver) left out.
        struct Card
        {
            ComPtr<IDXGIAdapter1> adapter;
            Gpu gpu;
        };
        std::vector<Card> enumerateCards()
        {
            std::vector<Card> cards;
            ComPtr<IDXGIFactory1> factory;
            if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
                return cards;
            ComPtr<IDXGIFactory6> ranked;
            factory.As(&ranked);
            for (UINT i = 0;; ++i)
            {
                ComPtr<IDXGIAdapter1> adapter;
                const HRESULT hr = ranked ? ranked->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter))
                                          : factory->EnumAdapters1(i, &adapter);
                if (FAILED(hr))
                    break;
                DXGI_ADAPTER_DESC1 d{};
                adapter->GetDesc1(&d);
                if (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
                    continue;
                Card card;
                card.adapter = adapter;
                card.gpu.name = narrow(d.Description);
                card.gpu.vendorId = d.VendorId;
                card.gpu.deviceId = d.DeviceId;
                card.gpu.integrated = dxcoreFlag(d.AdapterLuid, kDXCoreIsIntegrated) == 1;
                cards.push_back(std::move(card));
            }
            std::vector<Gpu> gpus;
            for (const Card &c : cards)
                gpus.push_back(c.gpu);
            numberGpus(gpus);
            for (size_t i = 0; i < cards.size(); ++i)
                cards[i].gpu = gpus[i];
            return cards;
        }

        // The graphics card the player chose (Graphics > Graphics card, GitHub issue 112): the card with that id, else
        // the fastest - on a laptop the dedicated card rather than the integrated chip Windows hands out by default.
        // Null when DXGI lists none: D3D11CreateDevice then takes Windows' default adapter. The log names every card.
        ComPtr<IDXGIAdapter1> pickAdapter(int id)
        {
            const std::vector<Card> cards = enumerateCards();
            const Card *chosen = cards.empty() ? nullptr : &cards[0];
            for (const Card &c : cards)
                if (c.gpu.id == id)
                    chosen = &c;
            std::string names;
            for (const Card &c : cards)
                names += (names.empty() ? "" : ", ") + c.gpu.name + (c.gpu.integrated ? " (integrated)" : "") + " [" +
                         std::to_string(c.gpu.id) + "]";
            std::fprintf(stderr, "[rhi] graphics cards, fastest first: %s; using %s\n", names.empty() ? "none" : names.c_str(),
                         chosen ? chosen->gpu.name.c_str() : "Windows' default");
            return chosen ? chosen->adapter : nullptr;
        }

        D3D11_BLEND blendFactor(BlendFactor f)
        {
            switch (f)
            {
            case BlendFactor::Zero: return D3D11_BLEND_ZERO;
            case BlendFactor::One: return D3D11_BLEND_ONE;
            case BlendFactor::SrcAlpha: return D3D11_BLEND_SRC_ALPHA;
            case BlendFactor::InvSrcAlpha: return D3D11_BLEND_INV_SRC_ALPHA;
            case BlendFactor::DstAlpha: return D3D11_BLEND_DEST_ALPHA;
            case BlendFactor::InvDstAlpha: return D3D11_BLEND_INV_DEST_ALPHA;
            case BlendFactor::Src1Alpha: return D3D11_BLEND_SRC1_ALPHA;
            case BlendFactor::InvSrc1Alpha: return D3D11_BLEND_INV_SRC1_ALPHA;
            case BlendFactor::Constant: return D3D11_BLEND_BLEND_FACTOR;
            case BlendFactor::InvConstant: return D3D11_BLEND_INV_BLEND_FACTOR;
            case BlendFactor::DstColor: return D3D11_BLEND_DEST_COLOR;
            }
            return D3D11_BLEND_ONE;
        }

        D3D11_BLEND_OP blendOp(BlendOp op)
        {
            switch (op)
            {
            case BlendOp::Add: return D3D11_BLEND_OP_ADD;
            case BlendOp::Subtract: return D3D11_BLEND_OP_SUBTRACT;
            case BlendOp::ReverseSubtract: return D3D11_BLEND_OP_REV_SUBTRACT;
            case BlendOp::Min: return D3D11_BLEND_OP_MIN;
            case BlendOp::Max: return D3D11_BLEND_OP_MAX;
            }
            return D3D11_BLEND_OP_ADD;
        }

        D3D11_COMPARISON_FUNC compare(Compare c)
        {
            switch (c)
            {
            case Compare::Never: return D3D11_COMPARISON_NEVER;
            case Compare::Less: return D3D11_COMPARISON_LESS;
            case Compare::Equal: return D3D11_COMPARISON_EQUAL;
            case Compare::LessEqual: return D3D11_COMPARISON_LESS_EQUAL;
            case Compare::Greater: return D3D11_COMPARISON_GREATER;
            case Compare::NotEqual: return D3D11_COMPARISON_NOT_EQUAL;
            case Compare::GreaterEqual: return D3D11_COMPARISON_GREATER_EQUAL;
            case Compare::Always: return D3D11_COMPARISON_ALWAYS;
            }
            return D3D11_COMPARISON_ALWAYS;
        }

        DXGI_FORMAT vertexFormat(VertexFormat f)
        {
            switch (f)
            {
            case VertexFormat::Float1: return DXGI_FORMAT_R32_FLOAT;
            case VertexFormat::Float2: return DXGI_FORMAT_R32G32_FLOAT;
            case VertexFormat::Float3: return DXGI_FORMAT_R32G32B32_FLOAT;
            case VertexFormat::Float4: return DXGI_FORMAT_R32G32B32A32_FLOAT;
            case VertexFormat::UByte4Norm: return DXGI_FORMAT_R8G8B8A8_UNORM;
            case VertexFormat::UInt1: return DXGI_FORMAT_R32_UINT;
            }
            return DXGI_FORMAT_UNKNOWN;
        }

        D3D11_PRIMITIVE_TOPOLOGY topology(Topology t)
        {
            switch (t)
            {
            case Topology::Triangles: return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
            case Topology::TriangleStrip: return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
            case Topology::Lines: return D3D11_PRIMITIVE_TOPOLOGY_LINELIST;
            case Topology::Points: return D3D11_PRIMITIVE_TOPOLOGY_POINTLIST;
            }
            return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
        }

        // [sa] Draws wait in the device until something else needs the context (D3D11Device::runDraws). What they name is kept
        // until they ran when its owner lets go of it before that.
        std::atomic<bool> s_drawsWaiting{false};
        std::mutex s_retiredMutex;
        std::vector<ComPtr<IUnknown>> &retired()
        {
            static auto *v = new std::vector<ComPtr<IUnknown>>(); // never destroyed: the owners may go last
            return *v;
        }
        template <class T> void keepForDraws(ComPtr<T> &object)
        {
            if (!object || !s_drawsWaiting.load(std::memory_order_relaxed))
                return;
            std::lock_guard<std::mutex> lock(s_retiredMutex);
            retired().emplace_back(std::move(object));
        }

        class D3DTexture final : public Texture
        {
        public:
            explicit D3DTexture(const TextureDesc &d) { m_desc = d; }
            ~D3DTexture() override { keepForDraws(srv); }
            ComPtr<ID3D11Texture2D> texture;
            ComPtr<ID3D11ShaderResourceView> srv;
            ComPtr<ID3D11RenderTargetView> rtv;
            ComPtr<ID3D11DepthStencilView> dsv;
            ComPtr<IDXGIKeyedMutex> keyedMutex; // [stories] a texture shared with the other game's device (createSharedTexture)
            bool dynamic = false;
        };

        class D3DBuffer final : public Buffer
        {
        public:
            explicit D3DBuffer(const BufferDesc &d) { m_desc = d; }
            ~D3DBuffer() override { keepForDraws(buffer); }
            ComPtr<ID3D11Buffer> buffer;
            // [sa] a constant buffer whose writes go with the waiting draws (D3D11Device::constantsOf): its contents, and where they
            // are in the batch `batch`
            std::vector<uint8_t> contents;
            bool uploaded = true; // `buffer` has them too (not waiting: d3dBatching off)
            uint64_t batch = 0;
            uint32_t at = 0;
        };

        class D3DSampler final : public Sampler
        {
        public:
            ~D3DSampler() override { keepForDraws(state); }
            ComPtr<ID3D11SamplerState> state;
        };

        class D3DPipeline final : public Pipeline
        {
        public:
            ~D3DPipeline() override
            {
                keepForDraws(vs), keepForDraws(ps), keepForDraws(layout);
                keepForDraws(blend), keepForDraws(depth), keepForDraws(raster);
            }
            ComPtr<ID3D11VertexShader> vs;
            ComPtr<ID3D11PixelShader> ps;
            ComPtr<ID3D11InputLayout> layout;
            ComPtr<ID3D11BlendState> blend;
            ComPtr<ID3D11DepthStencilState> depth;
            ComPtr<ID3D11RasterizerState> raster;
            D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
            UINT stride = 0;
        };

        class D3D11Device final : public Device
        {
        public:
            bool create(const DeviceDesc &desc, std::string &error)
            {
                m_hwnd = static_cast<HWND>(desc.nativeWindow);
                UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
                if (desc.debug)
                    flags |= D3D11_CREATE_DEVICE_DEBUG;
                const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
                // PS2X_RHI_WARP=1: Windows' software rasteriser instead of the GPU - a third implementation to compare a
                // picture against when it differs between GPU vendors (slow: a few frames a second)
                const D3D_DRIVER_TYPE driver = sa_env::nonZero("PS2X_RHI_WARP") ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE;
                // the graphics card for desc.gpu (pickAdapter); a card that can't make the device (no feature level
                // 11_0) leaves it to Windows' default one, as it was before the choice
                ComPtr<IDXGIAdapter1> chosen = driver == D3D_DRIVER_TYPE_HARDWARE ? pickAdapter(desc.gpu) : nullptr;
                HRESULT hr = E_FAIL;
                for (int pass = chosen ? 0 : 1; pass < 2 && FAILED(hr); ++pass)
                {
                    IDXGIAdapter *adapter = pass == 0 ? chosen.Get() : nullptr;
                    for (int attempt = 0; attempt < 3 && FAILED(hr); ++attempt)
                    {
                        // retry without the debug layer (not installed) and without 11_1 (old runtimes reject it)
                        const D3D_FEATURE_LEVEL *first = attempt == 2 ? levels + 1 : levels;
                        const UINT count = attempt == 2 ? 1u : 2u;
                        // a given adapter takes D3D_DRIVER_TYPE_UNKNOWN only
                        hr = D3D11CreateDevice(adapter, adapter ? D3D_DRIVER_TYPE_UNKNOWN : driver, nullptr, flags, first, count,
                                               D3D11_SDK_VERSION, &m_device, nullptr, &m_context);
                        if (FAILED(hr) && (flags & D3D11_CREATE_DEVICE_DEBUG))
                        {
                            std::fprintf(stderr, "[rhi] D3D11 debug layer not available\n");
                            flags &= ~D3D11_CREATE_DEVICE_DEBUG;
                        }
                    }
                    if (FAILED(hr) && pass == 0)
                        std::fprintf(stderr, "[rhi] D3D11: no device on the chosen graphics card (%s): Windows' default one\n",
                                     hex(hr).c_str());
                }
                if (FAILED(hr))
                {
                    error = "D3D11CreateDevice failed (" + hex(hr) + ")";
                    return false;
                }
                m_context.As(&m_annotation);
                startBatching();
                if ((flags & D3D11_CREATE_DEVICE_DEBUG) && SUCCEEDED(m_device.As(&m_infoQueue))) // its messages: drainDebugMessages
                    std::fprintf(stderr, "[rhi] D3D11 debug layer on\n");
                if (driver == D3D_DRIVER_TYPE_WARP)
                    std::fprintf(stderr, "[rhi] D3D11 on WARP (software)\n");

                ComPtr<IDXGIDevice> dxgiDevice;
                ComPtr<IDXGIAdapter> adapter;
                ComPtr<IDXGIFactory2> factory;
                m_device.As(&dxgiDevice);
                // [sa] DXGI queues up to 3 finished frames by default, which the player feels as late input (public issue 48).
                // SA_D3D11_LOW_LATENCY=0 = that default.
                if (ComPtr<IDXGIDevice1> latency; sa_env::defaultOn("SA_D3D11_LOW_LATENCY") && SUCCEEDED(m_device.As(&latency)))
                    latency->SetMaximumFrameLatency(1);
                dxgiDevice->GetAdapter(&adapter);
                DXGI_ADAPTER_DESC adapterDesc{};
                adapter->GetDesc(&adapterDesc);
                m_adapterName = narrow(adapterDesc.Description);
                // [sa] integrated graphics report the small part the firmware sets aside (usually 128 to 512 MB) and use the
                // computer's memory for the rest: not a card with a memory of its own
                if (adapterDesc.DedicatedVideoMemory >= (1ull << 30))
                    m_ownMemory = adapterDesc.DedicatedVideoMemory;
                const int inProcessor = dxcoreFlag(adapterDesc.AdapterLuid, kDXCoreIsIntegrated);
                m_sharesProcessor = inProcessor < 0 ? m_ownMemory == 0u : inProcessor == 1; // the firmware may set aside gigabytes for it
                if (FAILED(adapter->GetParent(IID_PPV_ARGS(&factory))))
                {
                    error = "no IDXGIFactory2";
                    return false;
                }
                ComPtr<IDXGIFactory5> factory5;
                BOOL tearing = FALSE;
                if (SUCCEEDED(factory.As(&factory5)))
                    factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing, sizeof(tearing));
                m_swapFlags = tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0u;

                DXGI_SWAP_CHAIN_DESC1 sc{};
                sc.Width = std::max(1u, desc.width);
                sc.Height = std::max(1u, desc.height);
                sc.Format = kBackbufferFormat;
                sc.SampleDesc.Count = 1;
                sc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
                sc.BufferCount = kBackbufferCount;
                sc.Scaling = DXGI_SCALING_STRETCH;
                sc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
                sc.AlphaMode = DXGI_ALPHA_MODE_UNSPECIFIED;
                sc.Flags = m_swapFlags;
                hr = factory->CreateSwapChainForHwnd(m_device.Get(), m_hwnd, &sc, nullptr, nullptr, &m_swapchain);
                if (FAILED(hr) && sa_env::flagExact("PS2X_HIDDEN", false))
                    std::fprintf(stderr, "[rhi] no window surface (%s): this hidden run draws into a texture\n", hex(hr).c_str()); // a remote session
                else if (FAILED(hr))
                {
                    error = "CreateSwapChainForHwnd failed (" + hex(hr) + ")";
                    return false;
                }
                else
                    factory->MakeWindowAssociation(m_hwnd, DXGI_MWA_NO_ALT_ENTER);
                m_width = sc.Width;
                m_height = sc.Height;
                return makeBackbufferView();
            }

            ~D3D11Device() override
            {
                uiShutdown();
                if (m_context)
                {
                    context()->ClearState();
                    context()->Flush();
                }
                s_drawsWaiting.store(false, std::memory_order_relaxed);
            }

            Backend backend() const override { return Backend::D3D11; }
            const std::string &adapterName() const override { return m_adapterName; }
            uint64_t ownMemoryBytes() const override { return m_ownMemory; } // [sa]
            bool sharesProcessor() const override { return m_sharesProcessor; }

            // ---- resources ----------------------------------------------------------------------------------------
            std::unique_ptr<Texture> createTexture(const TextureDesc &desc, const void *data, uint32_t rowPitch) override
            {
                auto t = std::make_unique<D3DTexture>(desc);
                D3D11_TEXTURE2D_DESC td{};
                td.Width = std::max(1u, desc.width);
                td.Height = std::max(1u, desc.height);
                const bool msaa = desc.samples > 1u;
                const bool mips = desc.mipLevels != 1u && !msaa;
                td.MipLevels = mips ? desc.mipLevels : 1u; // 0: the full chain
                td.ArraySize = 1;
                td.Format = resourceFormat(desc.format);
                td.SampleDesc.Count = msaa ? desc.samples : 1u;
                t->dynamic = (desc.usage & UsageDynamic) && !(desc.usage & (UsageRenderTarget | UsageDepth));
                td.Usage = t->dynamic ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_DEFAULT;
                td.CPUAccessFlags = t->dynamic ? D3D11_CPU_ACCESS_WRITE : 0u;
                if (desc.usage & UsageSampled)
                    td.BindFlags |= D3D11_BIND_SHADER_RESOURCE;
                if (desc.usage & UsageRenderTarget)
                    td.BindFlags |= D3D11_BIND_RENDER_TARGET;
                if (desc.usage & UsageDepth)
                    td.BindFlags |= D3D11_BIND_DEPTH_STENCIL;
                if (mips)
                {
                    // generateMips needs a render target and shader view; level 0 is uploaded after creation
                    td.BindFlags |= D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
                    td.MiscFlags |= D3D11_RESOURCE_MISC_GENERATE_MIPS;
                }
                D3D11_SUBRESOURCE_DATA init{data, rowPitch ? rowPitch : td.Width * bytesPerPixel(desc.format), 0};
                if (FAILED(m_device->CreateTexture2D(&td, (data && !mips) ? &init : nullptr, &t->texture)))
                {
                    std::fprintf(stderr, "[rhi] CreateTexture2D %ux%u failed\n", td.Width, td.Height);
                    return nullptr;
                }
                setName(t->texture.Get(), desc.name);
                // PS2X_RHI_LOG_CREATES=1: textures of 256x256 and more as they are created (a target re-created every
                // frame shows as a stream of these)
                static const bool logCreates = sa_env::isSet("PS2X_RHI_LOG_CREATES");
                if (logCreates && td.Width * td.Height >= 256u * 256u)
                {
                    static uint64_t created = 0;
                    if (++created <= 2000u)
                        std::fprintf(stderr, "[rhi] create %ux%u x%u '%s'\n", td.Width, td.Height, td.SampleDesc.Count,
                                     desc.name ? desc.name : "");
                }
                if (desc.usage & UsageSampled)
                {
                    D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
                    sv.Format = shaderViewFormat(desc.format);
                    sv.ViewDimension = msaa ? D3D11_SRV_DIMENSION_TEXTURE2DMS : D3D11_SRV_DIMENSION_TEXTURE2D;
                    sv.Texture2D.MipLevels = mips ? static_cast<UINT>(-1) : 1u;
                    m_device->CreateShaderResourceView(t->texture.Get(), &sv, &t->srv);
                }
                if ((desc.usage & UsageRenderTarget) || mips)
                {
                    D3D11_RENDER_TARGET_VIEW_DESC rv{};
                    rv.Format = resourceFormat(desc.format);
                    rv.ViewDimension = msaa ? D3D11_RTV_DIMENSION_TEXTURE2DMS : D3D11_RTV_DIMENSION_TEXTURE2D;
                    m_device->CreateRenderTargetView(t->texture.Get(), &rv, &t->rtv);
                }
                if (desc.usage & UsageDepth)
                {
                    D3D11_DEPTH_STENCIL_VIEW_DESC dv{};
                    dv.Format = DXGI_FORMAT_D32_FLOAT;
                    dv.ViewDimension = msaa ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
                    m_device->CreateDepthStencilView(t->texture.Get(), &dv, &t->dsv);
                }
                if (mips && data)
                {
                    context()->UpdateSubresource(t->texture.Get(), 0, nullptr, data, init.SysMemPitch, 0);
                    context()->GenerateMips(t->srv.Get());
                }
                return t;
            }

            void updateTexture(Texture &texture, uint32_t x, uint32_t y, uint32_t width, uint32_t height, const void *data,
                               uint32_t rowPitch) override
            {
                auto &t = static_cast<D3DTexture &>(texture);
                const uint32_t bpp = bytesPerPixel(t.desc().format);
                const uint32_t pitch = rowPitch ? rowPitch : width * bpp;
                if (t.dynamic)
                {
                    // dynamic textures are rewritten whole (WRITE_DISCARD)
                    D3D11_MAPPED_SUBRESOURCE m{};
                    if (FAILED(context()->Map(t.texture.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m)))
                        return;
                    for (uint32_t row = 0; row < height; ++row)
                        std::memcpy(static_cast<uint8_t *>(m.pData) + (y + row) * m.RowPitch + x * bpp,
                                    static_cast<const uint8_t *>(data) + row * pitch, width * bpp);
                    context()->Unmap(t.texture.Get(), 0);
                    return;
                }
                const D3D11_BOX box{x, y, 0, x + width, y + height, 1};
                context()->UpdateSubresource(t.texture.Get(), 0, &box, data, pitch, 0);
            }

            bool readTexture(Texture &texture, uint32_t x, uint32_t y, uint32_t width, uint32_t height, void *out,
                             uint32_t rowPitch) override
            {
                auto &t = static_cast<D3DTexture &>(texture);
                D3D11_TEXTURE2D_DESC td{};
                t.texture->GetDesc(&td);
                if (td.SampleDesc.Count > 1u)
                    return false;
                // [stories] a depth buffer is only copied whole, and without a box (copyTexture): the part is taken out of that
                const bool depth = t.desc().format == Format::D32F;
                if (depth && (x + width > td.Width || y + height > td.Height))
                    return false;
                if (!depth)
                {
                    td.Width = width;
                    td.Height = height;
                }
                td.Usage = D3D11_USAGE_STAGING;
                td.BindFlags = 0;
                td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                td.MiscFlags = 0;
                ComPtr<ID3D11Texture2D> staging;
                if (FAILED(m_device->CreateTexture2D(&td, nullptr, &staging)))
                    return false;
                const D3D11_BOX box{x, y, 0, x + width, y + height, 1};
                context()->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, t.texture.Get(), 0, depth ? nullptr : &box);
                D3D11_MAPPED_SUBRESOURCE m{};
                if (FAILED(context()->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m)))
                    return false;
                const uint32_t bpp = bytesPerPixel(t.desc().format);
                const uint32_t pitch = rowPitch ? rowPitch : width * bpp;
                const uint8_t *from = static_cast<const uint8_t *>(m.pData) + (depth ? size_t(y) * m.RowPitch + size_t(x) * bpp : 0u);
                for (uint32_t row = 0; row < height; ++row)
                    std::memcpy(static_cast<uint8_t *>(out) + row * pitch, from + size_t(row) * m.RowPitch, width * bpp);
                context()->Unmap(staging.Get(), 0);
                return true;
            }

            void copyTexture(Texture &dst, uint32_t dstX, uint32_t dstY, Texture &src, uint32_t srcX, uint32_t srcY, uint32_t width,
                             uint32_t height) override
            {
                // [sa] D3D11 copies a depth buffer only as a whole (a part: the call does nothing)
                const TextureDesc &from = src.desc(), &to = dst.desc();
                if (from.format == Format::D32F && from.width == to.width && from.height == to.height)
                {
                    context()->CopySubresourceRegion(static_cast<D3DTexture &>(dst).texture.Get(), 0, 0, 0, 0,
                                                     static_cast<D3DTexture &>(src).texture.Get(), 0, nullptr);
                    return;
                }
                const D3D11_BOX box{srcX, srcY, 0, srcX + width, srcY + height, 1};
                // [sa] a depth buffer is only copied whole, and without a box (Direct3D 11's rule)
                const bool whole = !srcX && !srcY && width == src.desc().width && height == src.desc().height;
                context()->CopySubresourceRegion(static_cast<D3DTexture &>(dst).texture.Get(), 0, dstX, dstY, 0,
                                                 static_cast<D3DTexture &>(src).texture.Get(), 0, whole ? nullptr : &box);
            }

            void resolveTexture(Texture &dst, Texture &src, uint32_t, uint32_t) override
            {
                context()->ResolveSubresource(static_cast<D3DTexture &>(dst).texture.Get(), 0, static_cast<D3DTexture &>(src).texture.Get(),
                                              0, resourceFormat(src.desc().format));
            }

            void generateMips(Texture &texture) override
            {
                if (auto &t = static_cast<D3DTexture &>(texture); t.srv)
                    context()->GenerateMips(t.srv.Get());
            }

            bool freeThreadedCreation() const override { return true; } // only m_device: no immediate-context calls there

            // [stories] shared with the other game's device in the one-process host (rhi.h): a keyed-mutex texture and its
            // legacy shared handle (valid within this process; both devices on the same adapter)
            bool sharedViews(D3DTexture &t)
            {
                D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
                sv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                sv.Texture2D.MipLevels = 1;
                D3D11_RENDER_TARGET_VIEW_DESC rv{};
                rv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                rv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
                return SUCCEEDED(m_device->CreateShaderResourceView(t.texture.Get(), &sv, &t.srv)) &&
                       SUCCEEDED(m_device->CreateRenderTargetView(t.texture.Get(), &rv, &t.rtv)) &&
                       SUCCEEDED(t.texture.As(&t.keyedMutex));
            }

            std::unique_ptr<Texture> createSharedTexture(const TextureDesc &desc, uint64_t &handle) override
            {
                handle = 0;
                TextureDesc d = desc;
                d.format = Format::RGBA8;
                d.usage = UsageSampled | UsageRenderTarget;
                d.samples = 1;
                d.mipLevels = 1;
                auto t = std::make_unique<D3DTexture>(d);
                D3D11_TEXTURE2D_DESC td{};
                td.Width = std::max(1u, d.width);
                td.Height = std::max(1u, d.height);
                td.MipLevels = 1;
                td.ArraySize = 1;
                td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                td.SampleDesc.Count = 1;
                td.Usage = D3D11_USAGE_DEFAULT;
                td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
                td.MiscFlags = D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
                if (FAILED(m_device->CreateTexture2D(&td, nullptr, &t->texture)))
                {
                    std::fprintf(stderr, "[rhi] shared CreateTexture2D %ux%u failed\n", td.Width, td.Height);
                    return nullptr;
                }
                setName(t->texture.Get(), desc.name);
                ComPtr<IDXGIResource> res;
                HANDLE h = nullptr;
                if (FAILED(t->texture.As(&res)) || FAILED(res->GetSharedHandle(&h)) || !h || !sharedViews(*t))
                {
                    std::fprintf(stderr, "[rhi] shared texture: no handle\n");
                    return nullptr;
                }
                handle = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(h));
                return t;
            }

            std::unique_ptr<Texture> openSharedTexture(uint64_t handle, const TextureDesc &desc) override
            {
                TextureDesc d = desc;
                d.format = Format::RGBA8;
                d.usage = UsageSampled | UsageRenderTarget;
                auto t = std::make_unique<D3DTexture>(d);
                if (FAILED(m_device->OpenSharedResource(reinterpret_cast<HANDLE>(static_cast<uintptr_t>(handle)),
                                                        __uuidof(ID3D11Texture2D), reinterpret_cast<void **>(t->texture.GetAddressOf()))) ||
                    !sharedViews(*t))
                {
                    std::fprintf(stderr, "[rhi] OpenSharedResource %llx failed\n", static_cast<unsigned long long>(handle));
                    return nullptr;
                }
                return t;
            }

            bool lockShared(Texture &texture, uint32_t timeoutMs) override
            {
                auto &t = static_cast<D3DTexture &>(texture);
                runDraws();
                return !t.keyedMutex || t.keyedMutex->AcquireSync(0, timeoutMs) == S_OK;
            }

            void unlockShared(Texture &texture) override
            {
                runDraws(); // into it, before the other side has it
                if (auto &t = static_cast<D3DTexture &>(texture); t.keyedMutex)
                    t.keyedMutex->ReleaseSync(0);
            }

            std::unique_ptr<Texture> createTextureLevels(const TextureDesc &desc, const void *const *levels, uint32_t levelCount) override
            {
                TextureDesc sized = desc;
                sized.width = std::max(1u, desc.width);
                sized.height = std::max(1u, desc.height);
                sized.mipLevels = std::max(1u, levelCount);
                auto t = std::make_unique<D3DTexture>(sized);
                D3D11_TEXTURE2D_DESC td{};
                td.Width = sized.width;
                td.Height = sized.height;
                td.MipLevels = sized.mipLevels;
                td.ArraySize = 1;
                td.Format = resourceFormat(Format::RGBA8);
                td.SampleDesc.Count = 1;
                td.Usage = D3D11_USAGE_IMMUTABLE; // written once: the driver may place it as it likes
                td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                D3D11_SUBRESOURCE_DATA init[16]{};
                for (uint32_t i = 0; i < td.MipLevels && i < 16u; ++i)
                    init[i] = {levels[i], std::max(1u, td.Width >> i) * 4u, 0};
                td.MipLevels = std::min(td.MipLevels, 16u);
                if (FAILED(m_device->CreateTexture2D(&td, init, &t->texture)))
                {
                    std::fprintf(stderr, "[rhi] CreateTexture2D %ux%u (%u levels) failed\n", td.Width, td.Height, td.MipLevels);
                    return nullptr;
                }
                setName(t->texture.Get(), desc.name);
                D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
                sv.Format = shaderViewFormat(Format::RGBA8);
                sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                sv.Texture2D.MipLevels = td.MipLevels;
                m_device->CreateShaderResourceView(t->texture.Get(), &sv, &t->srv);
                return t;
            }

            std::unique_ptr<Buffer> createBuffer(const BufferDesc &desc, const void *data) override
            {
                auto b = std::make_unique<D3DBuffer>(desc);
                D3D11_BUFFER_DESC bd{};
                bd.ByteWidth = static_cast<UINT>(desc.usage == BufferUsage::Constant ? (desc.size + 15u) & ~size_t(15) : desc.size);
                bd.Usage = desc.dynamic ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_DEFAULT;
                bd.CPUAccessFlags = desc.dynamic ? D3D11_CPU_ACCESS_WRITE : 0u;
                bd.BindFlags = desc.usage == BufferUsage::Vertex  ? D3D11_BIND_VERTEX_BUFFER
                               : desc.usage == BufferUsage::Index ? D3D11_BIND_INDEX_BUFFER
                                                                  : D3D11_BIND_CONSTANT_BUFFER;
                D3D11_SUBRESOURCE_DATA init{data, 0, 0};
                if (FAILED(m_device->CreateBuffer(&bd, data ? &init : nullptr, &b->buffer)))
                {
                    std::fprintf(stderr, "[rhi] CreateBuffer %u bytes failed\n", bd.ByteWidth);
                    return nullptr;
                }
                setName(b->buffer.Get(), desc.name);
                return b;
            }

            void updateBuffer(Buffer &buffer, const void *data, size_t size) override
            {
                auto &b = static_cast<D3DBuffer &>(buffer);
                if (m_ring && b.desc().dynamic && b.desc().usage == BufferUsage::Constant)
                {
                    b.contents.resize((b.desc().size + 255u) & ~size_t(255)); // VSSetConstantBuffers1 takes multiples of 16 constants
                    std::memcpy(b.contents.data(), data, std::min(size, b.desc().size));
                    b.batch = 0; // placed again by the next draw
                    b.uploaded = !m_batching;
                    if (m_batching)
                        return;
                }
                if (!b.desc().dynamic)
                {
                    context()->UpdateSubresource(b.buffer.Get(), 0, nullptr, data, 0, 0);
                    return;
                }
                D3D11_MAPPED_SUBRESOURCE m{};
                if (FAILED(context()->Map(b.buffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m)))
                    return;
                std::memcpy(m.pData, data, std::min(size, b.desc().size));
                context()->Unmap(b.buffer.Get(), 0);
            }

            std::unique_ptr<Sampler> createSampler(const SamplerDesc &desc) override
            {
                auto s = std::make_unique<D3DSampler>();
                D3D11_SAMPLER_DESC sd{};
                sd.Filter = desc.filter == Filter::Linear ? D3D11_FILTER_MIN_MAG_MIP_LINEAR : D3D11_FILTER_MIN_MAG_MIP_POINT;
                if (desc.filter == Filter::Linear && desc.anisotropy > 1u)
                {
                    sd.Filter = D3D11_FILTER_ANISOTROPIC;
                    sd.MaxAnisotropy = std::min(desc.anisotropy, 16u);
                }
                sd.AddressU = desc.wrapU == Wrap::Repeat ? D3D11_TEXTURE_ADDRESS_WRAP : D3D11_TEXTURE_ADDRESS_CLAMP;
                sd.AddressV = desc.wrapV == Wrap::Repeat ? D3D11_TEXTURE_ADDRESS_WRAP : D3D11_TEXTURE_ADDRESS_CLAMP;
                sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
                sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
                sd.MaxLOD = D3D11_FLOAT32_MAX;
                if (FAILED(m_device->CreateSamplerState(&sd, &s->state)))
                    return nullptr;
                return s;
            }

            std::unique_ptr<Pipeline> createPipeline(const PipelineDesc &desc) override
            {
                auto p = std::make_unique<D3DPipeline>();
                // shader objects are shared by every pipeline made from the same bytecode
                ComPtr<ID3D11VertexShader> &vs = m_vertexShaders[desc.vertex.data];
                ComPtr<ID3D11PixelShader> &ps = m_pixelShaders[desc.pixel.data];
                if ((!vs && FAILED(m_device->CreateVertexShader(desc.vertex.data, desc.vertex.size, nullptr, &vs))) ||
                    (!ps && FAILED(m_device->CreatePixelShader(desc.pixel.data, desc.pixel.size, nullptr, &ps))))
                {
                    std::fprintf(stderr, "[rhi] shaders of pipeline '%s' rejected\n", desc.name ? desc.name : "?");
                    return nullptr;
                }
                p->vs = vs;
                p->ps = ps;
                if (!desc.attributes.empty())
                {
                    std::vector<D3D11_INPUT_ELEMENT_DESC> elements;
                    for (const VertexAttribute &a : desc.attributes)
                        elements.push_back({a.semantic, a.semanticIndex, vertexFormat(a.format), 0, a.offset,
                                            D3D11_INPUT_PER_VERTEX_DATA, 0});
                    if (FAILED(m_device->CreateInputLayout(elements.data(), static_cast<UINT>(elements.size()), desc.vertex.data,
                                                           desc.vertex.size, &p->layout)))
                    {
                        std::fprintf(stderr, "[rhi] input layout of pipeline '%s' rejected\n", desc.name ? desc.name : "?");
                        return nullptr;
                    }
                }
                D3D11_BLEND_DESC bd{};
                auto &rt = bd.RenderTarget[0];
                rt.BlendEnable = desc.blend.enable;
                rt.SrcBlend = blendFactor(desc.blend.srcColor);
                rt.DestBlend = blendFactor(desc.blend.dstColor);
                rt.BlendOp = blendOp(desc.blend.colorOp);
                rt.SrcBlendAlpha = blendFactor(desc.blend.srcAlpha);
                rt.DestBlendAlpha = blendFactor(desc.blend.dstAlpha);
                rt.BlendOpAlpha = blendOp(desc.blend.alphaOp);
                rt.RenderTargetWriteMask = desc.blend.writeMask & 0xF;
                D3D11_DEPTH_STENCIL_DESC dd{};
                dd.DepthEnable = desc.depth.test || desc.depth.write;
                dd.DepthWriteMask = desc.depth.write ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
                dd.DepthFunc = desc.depth.test ? compare(desc.depth.func) : D3D11_COMPARISON_ALWAYS;
                D3D11_RASTERIZER_DESC rd{};
                rd.FillMode = D3D11_FILL_SOLID;
                rd.CullMode = D3D11_CULL_NONE;
                rd.DepthClipEnable = desc.depthClip ? TRUE : FALSE;
                rd.ScissorEnable = TRUE; // beginPass sets the scissor to the whole target
                if (FAILED(m_device->CreateBlendState(&bd, &p->blend)) || FAILED(m_device->CreateDepthStencilState(&dd, &p->depth)) ||
                    FAILED(m_device->CreateRasterizerState(&rd, &p->raster)))
                    return nullptr;
                p->topology = topology(desc.topology);
                p->stride = desc.stride;
                return p;
            }

            // ---- drawing ------------------------------------------------------------------------------------------
            void beginPass(const PassDesc &pass) override
            {
                ID3D11RenderTargetView *rtv = m_backRtv.Get();
                uint32_t w = m_width, h = m_height;
                if (pass.depthOnly)
                {
                    rtv = nullptr;
                    if (pass.depth)
                    {
                        w = pass.depth->desc().width;
                        h = pass.depth->desc().height;
                    }
                }
                else if (pass.color)
                {
                    auto &t = static_cast<D3DTexture &>(*pass.color);
                    rtv = t.rtv.Get();
                    w = t.desc().width;
                    h = t.desc().height;
                }
                ID3D11DepthStencilView *dsv = pass.depth ? static_cast<D3DTexture &>(*pass.depth).dsv.Get() : nullptr;
                // a target may still be bound as a shader input from an earlier pass
                ID3D11ShaderResourceView *none[8] = {};
                context()->PSSetShaderResources(0, 8, none);
                for (uint32_t i = 0; i < kSlots; ++i)
                    m_want.srv[i] = m_bound.srv[i] = nullptr;
                context()->OMSetRenderTargets(rtv ? 1u : 0u, rtv ? &rtv : nullptr, dsv);
                if (pass.clearColor && rtv)
                    context()->ClearRenderTargetView(rtv, pass.clearRgba);
                if (pass.clearDepth && dsv)
                    context()->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, pass.clearDepthValue, 0);
                setViewport(0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h));
                setScissor(0, 0, static_cast<int>(w), static_cast<int>(h));
                if (pass.name)
                    pushMarker(pass.name);
                m_passMarker = pass.name != nullptr;
            }

            void endPass() override
            {
                if (m_passMarker)
                    popMarker();
                m_passMarker = false;
            }

            void setViewport(float x, float y, float width, float height) override
            {
                const D3D11_VIEWPORT vp{x, y, width, height, 0.0f, 1.0f};
                context()->RSSetViewports(1, &vp);
            }

            void setScissor(int x, int y, int width, int height) override
            {
                const D3D11_RECT r{x, y, x + width, y + height};
                m_want.scissor = r;
                if (!m_batching)
                    context()->RSSetScissorRects(1, &r);
            }

            void setBlendConstant(const float rgba[4]) override
            {
                std::memcpy(m_blendConstant, rgba, sizeof(m_blendConstant));
                if (m_pipeline && !m_batching)
                    context()->OMSetBlendState(m_pipeline->blend.Get(), m_blendConstant, 0xFFFFFFFFu);
            }

            void setPipeline(Pipeline &pipeline) override
            {
                auto &p = static_cast<D3DPipeline &>(pipeline);
                if (m_batching)
                {
                    if (m_pipeline != &p)
                        m_pipeIndex = kNone;
                    m_pipeline = &p;
                    return;
                }
                m_pipeline = &p;
                context()->IASetInputLayout(p.layout.Get());
                context()->IASetPrimitiveTopology(p.topology);
                context()->VSSetShader(p.vs.Get(), nullptr, 0);
                context()->PSSetShader(p.ps.Get(), nullptr, 0);
                context()->GSSetShader(nullptr, nullptr, 0);
                context()->OMSetBlendState(p.blend.Get(), m_blendConstant, 0xFFFFFFFFu);
                context()->OMSetDepthStencilState(p.depth.Get(), 0);
                context()->RSSetState(p.raster.Get());
            }

            void setVertexBuffer(Buffer &buffer, uint32_t offset) override
            {
                ID3D11Buffer *b = static_cast<D3DBuffer &>(buffer).buffer.Get();
                const UINT stride = m_pipeline ? m_pipeline->stride : 0u;
                if (m_batching)
                {
                    m_want.vertices = b, m_want.offset = offset, m_want.stride = stride;
                    return;
                }
                context()->IASetVertexBuffers(0, 1, &b, &stride, &offset);
            }

            void setIndexBuffer(Buffer &buffer, bool uint32Indices) override
            {
                if (m_batching)
                {
                    ID3D11Buffer *const b = static_cast<D3DBuffer &>(buffer).buffer.Get();
                    if (b == m_indices && uint32Indices == m_indices32)
                        return; // (a later IASetIndexBuffer by someone else: forgetState)
                    m_indices = b;
                    m_indices32 = uint32Indices;
                }
                context()->IASetIndexBuffer(static_cast<D3DBuffer &>(buffer).buffer.Get(),
                                            uint32Indices ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT, 0);
            }

            void setTexture(uint32_t slot, Texture *texture, Sampler *sampler) override
            {
                ID3D11ShaderResourceView *srv = texture ? static_cast<D3DTexture *>(texture)->srv.Get() : nullptr;
                ID3D11SamplerState *s = sampler ? static_cast<D3DSampler *>(sampler)->state.Get() : nullptr;
                if (m_batching && slot < kSlots)
                {
                    if (slot != 0u && (m_want.srv[slot] != srv || m_want.sampler[slot] != s))
                    {
                        runDraws(); // the waiting draws carry slot 0 only
                        m_moreSlots = true;
                    }
                    m_want.srv[slot] = srv;
                    m_want.sampler[slot] = s;
                    return;
                }
                context()->PSSetShaderResources(slot, 1, &srv);
                context()->PSSetSamplers(slot, 1, &s);
            }

            void setConstants(uint32_t slot, Buffer &buffer) override
            {
                if (m_batching && slot < kConstantSlots)
                {
                    m_want.constants[slot] = static_cast<D3DBuffer *>(&buffer);
                    return;
                }
                if (auto &held = static_cast<D3DBuffer &>(buffer); !held.uploaded) // written while the draws waited
                    updateBuffer(buffer, held.contents.data(), held.desc().size);
                ID3D11Buffer *b = static_cast<D3DBuffer &>(buffer).buffer.Get();
                context()->VSSetConstantBuffers(slot, 1, &b);
                context()->PSSetConstantBuffers(slot, 1, &b);
            }

            void draw(uint32_t vertexCount, uint32_t firstVertex) override
            {
                if (m_batching)
                    addDraw(vertexCount, firstVertex, 0, false);
                else
                    context()->Draw(vertexCount, firstVertex);
            }

            void drawIndexed(uint32_t indexCount, uint32_t firstIndex, int32_t baseVertex) override
            {
                if (m_batching)
                    addDraw(indexCount, firstIndex, baseVertex, true);
                else
                    context()->DrawIndexed(indexCount, firstIndex, baseVertex);
            }

            void pushMarker(const char *name) override
            {
                runDraws(); // a capture shows the draws under their marker
                if (m_annotation)
                    m_annotation->BeginEvent(wide(name).c_str());
                if (gpuTiming())
                    m_timer.push(*this, name);
            }

            void popMarker() override
            {
                runDraws();
                if (m_annotation)
                    m_annotation->EndEvent();
                if (gpuTiming())
                    m_timer.pop(*this);
            }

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
                context()->OMSetRenderTargets(0, nullptr, nullptr);
                m_backRtv.Reset();
                context()->Flush();
                if (m_swapchain && FAILED(m_swapchain->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, m_swapFlags)))
                {
                    std::fprintf(stderr, "[rhi] ResizeBuffers %ux%u failed\n", width, height);
                    makeBackbufferView();
                    return;
                }
                m_width = width;
                m_height = height;
                makeBackbufferView();
            }

            void present(PresentMode mode) override
            {
                const bool tearing = mode == PresentMode::Tearing && (m_swapFlags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING);
                runDraws();
                if (!m_swapchain)
                    context()->Flush();
                const HRESULT hr = m_swapchain ? m_swapchain->Present(mode == PresentMode::Vsync ? 1u : 0u, tearing ? DXGI_PRESENT_ALLOW_TEARING : 0u)
                                               : m_device->GetDeviceRemovedReason();
                if ((hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) && !m_lostReported)
                {
                    m_lostReported = true;
                    std::fprintf(stderr, "[rhi] graphics device lost (0x%08X, reason 0x%08X)\n", static_cast<unsigned>(hr),
                                 static_cast<unsigned>(m_device->GetDeviceRemovedReason()));
                }
                m_pipeline = nullptr; // flip model unbinds the back buffer; state is set again next frame
                forgetState();
                if (const int live = d3dBatching.load(std::memory_order_relaxed); live >= 0)
                    m_batching = live != 0 && m_ring; // between frames: the next one sets every state again
                if (gpuTiming())
                    m_timer.endFrame(*this);
                drainDebugMessages();
            }

            // PS2X_RHI_DEBUG=1: the D3D11 debug layer's messages go to OutputDebugString only; print each kind once (by
            // message ID, with how often it came) to the log as `[rhi] d3d11`
            void drainDebugMessages()
            {
                if (!m_infoQueue)
                    return;
                const UINT64 n = m_infoQueue->GetNumStoredMessages();
                for (UINT64 i = 0; i < n; ++i)
                {
                    SIZE_T size = 0;
                    if (FAILED(m_infoQueue->GetMessage(i, nullptr, &size)) || !size)
                        continue;
                    std::vector<char> buf(size);
                    auto *m = reinterpret_cast<D3D11_MESSAGE *>(buf.data());
                    if (FAILED(m_infoQueue->GetMessage(i, m, &size)))
                        continue;
                    const uint64_t seen = ++m_debugMessagesSeen[static_cast<int>(m->ID)];
                    if (seen == 1u || seen == 100u || seen == 10000u)
                        std::fprintf(stderr, "[rhi] d3d11 %s #%d (%llu times): %.*s\n",
                                     m->Severity <= D3D11_MESSAGE_SEVERITY_ERROR ? "error" : m->Severity == D3D11_MESSAGE_SEVERITY_WARNING ? "warning" : "info",
                                     static_cast<int>(m->ID), static_cast<unsigned long long>(seen), static_cast<int>(m->DescriptionByteLength),
                                     m->pDescription);
                }
                m_infoQueue->ClearStoredMessages();
            }

            // ---- Dear ImGui ---------------------------------------------------------------------------------------
            bool uiInit() override
            {
                if (!m_ui)
                    m_ui = ImGui_ImplDX11_Init(m_device.Get(), context());
                return m_ui;
            }

            void uiNewFrame() override
            {
                if (m_ui)
                    ImGui_ImplDX11_NewFrame();
            }

            void uiRender(void *imDrawData) override
            {
                runDraws();
                if (m_ui && imDrawData)
                    ImGui_ImplDX11_RenderDrawData(static_cast<ImDrawData *>(imDrawData));
                m_pipeline = nullptr; // the backend changed the state
                forgetState();
            }

            void uiShutdown() override
            {
                if (m_ui)
                    ImGui_ImplDX11_Shutdown();
                m_ui = false;
            }

        private:
            // ---- waiting draws ------------------------------------------------------------------------------------
            // [sa] The renderer sets every state before every draw (~3,000 a frame in a city), and each call went through the runtime
            // and the driver: eight for the pipeline, four for the constants, two Map(DISCARD) with a new copy of the buffer each.
            // The draws of a pass wait here instead; then their constants are written with one Map into a ring (NO_OVERWRITE, read
            // at an offset: Direct3D 11.1), and only state that differs from the draw before is set. Every other use of the context
            // goes through context(), which runs them first. PS2X_D3D11_BATCH=0: each call at once, as before (also without 11.1).
            static constexpr uint32_t kSlots = 8, kConstantSlots = 4, kNone = ~0u;
            static constexpr UINT kRingBytes = 8u << 20;
            struct Pipe // a pipeline's parts: the pipeline itself may go before its draws ran
            {
                ID3D11InputLayout *layout = nullptr;
                ID3D11VertexShader *vs = nullptr;
                ID3D11PixelShader *ps = nullptr;
                ID3D11BlendState *blend = nullptr;
                ID3D11DepthStencilState *depth = nullptr;
                ID3D11RasterizerState *raster = nullptr;
                D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
            };
            struct Constants // buffer null: the ring, `at` from the batch's start
            {
                ID3D11Buffer *buffer = nullptr;
                uint32_t at = 0, bytes = 0;
            };
            struct WaitingDraw
            {
                uint32_t pipe, count, first;
                int32_t base;
                ID3D11Buffer *vertices;
                UINT offset, stride;
                ID3D11ShaderResourceView *srv;
                ID3D11SamplerState *sampler;
                Constants constants[kConstantSlots];
                D3D11_RECT scissor;
                float blendConstant[4];
                bool indexed;
            };
            struct State
            {
                ID3D11Buffer *vertices = nullptr;
                UINT offset = 0, stride = 0;
                ID3D11ShaderResourceView *srv[kSlots] = {};
                ID3D11SamplerState *sampler[kSlots] = {};
                D3DBuffer *constants[kConstantSlots] = {};
                D3D11_RECT scissor{};
            };
            struct BoundConstants
            {
                ID3D11Buffer *buffer = nullptr;
                UINT first = 0, count = 0;
            };

            ID3D11DeviceContext *context()
            {
                runDraws();
                return m_context.Get();
            }

            void startBatching()
            {
                D3D11_FEATURE_DATA_D3D11_OPTIONS o{};
                if (FAILED(m_device->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS, &o, sizeof(o))) ||
                    !o.ConstantBufferOffsetting || !o.MapNoOverwriteOnDynamicConstantBuffer || FAILED(m_context.As(&m_context1)))
                    return;
                const CD3D11_BUFFER_DESC bd(kRingBytes, D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC, D3D11_CPU_ACCESS_WRITE);
                if (FAILED(m_device->CreateBuffer(&bd, nullptr, &m_ring)))
                    return;
                setName(m_ring.Get(), "draw constants");
                m_batching = sa_env::defaultOn("PS2X_D3D11_BATCH");
                m_ringAt = kRingBytes; // the first write starts it over (DISCARD)
            }

            Constants constantsOf(D3DBuffer *b)
            {
                if (!b)
                    return {};
                if (!b->desc().dynamic)
                    return {b->buffer.Get(), 0u, 0u};
                if (b->contents.empty())
                    b->contents.resize((b->desc().size + 255u) & ~size_t(255));
                if (b->batch != m_batch)
                {
                    b->batch = m_batch;
                    b->at = static_cast<uint32_t>(m_constantBytes.size());
                    m_constantBytes.insert(m_constantBytes.end(), b->contents.begin(), b->contents.end());
                }
                return {nullptr, b->at, static_cast<uint32_t>(b->contents.size())};
            }

            void addDraw(uint32_t count, uint32_t first, int32_t base, bool indexed)
            {
                if (!m_pipeline)
                    return;
                if (m_constantBytes.size() > kRingBytes / 4u)
                    runDraws();
                if (m_pipeIndex == kNone)
                {
                    const D3DPipeline &p = *m_pipeline;
                    m_pipeIndex = static_cast<uint32_t>(m_pipes.size());
                    m_pipes.push_back({p.layout.Get(), p.vs.Get(), p.ps.Get(), p.blend.Get(), p.depth.Get(), p.raster.Get(), p.topology});
                }
                WaitingDraw &d = m_draws.emplace_back();
                d.pipe = m_pipeIndex, d.count = count, d.first = first, d.base = base, d.indexed = indexed;
                d.vertices = m_want.vertices, d.offset = m_want.offset, d.stride = m_want.stride;
                d.srv = m_want.srv[0], d.sampler = m_want.sampler[0];
                for (uint32_t i = 0; i < kConstantSlots; ++i)
                    d.constants[i] = constantsOf(m_want.constants[i]);
                d.scissor = m_want.scissor;
                std::memcpy(d.blendConstant, m_blendConstant, sizeof(d.blendConstant));
                s_drawsWaiting.store(true, std::memory_order_relaxed);
            }

            void forgetState() // someone else used the context: everything is set again
            {
                m_stateKnown = false;
                m_moreSlots = true;
                m_indices = nullptr;
            }

            void runDraws()
            {
                if (m_draws.empty())
                    return;
                ID3D11DeviceContext *const c = m_context.Get();
                const UINT bytes = static_cast<UINT>(m_constantBytes.size());
                if (bytes)
                {
                    const bool over = m_ringAt + bytes > kRingBytes;
                    if (over)
                        m_ringAt = 0;
                    D3D11_MAPPED_SUBRESOURCE m{};
                    if (SUCCEEDED(c->Map(m_ring.Get(), 0, over ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE, 0, &m)))
                    {
                        std::memcpy(static_cast<uint8_t *>(m.pData) + m_ringAt, m_constantBytes.data(), bytes);
                        c->Unmap(m_ring.Get(), 0);
                    }
                }
                const bool all = !m_stateKnown;
                if (all)
                    c->GSSetShader(nullptr, nullptr, 0);
                if (m_moreSlots)
                {
                    c->PSSetShaderResources(1, kSlots - 1u, m_want.srv + 1);
                    c->PSSetSamplers(1, kSlots - 1u, m_want.sampler + 1);
                    m_moreSlots = false;
                }
                bool first = all;
                for (const WaitingDraw &d : m_draws)
                {
                    const Pipe &p = m_pipes[d.pipe];
                    if (first || p.layout != m_boundPipe.layout)
                        c->IASetInputLayout(p.layout);
                    if (first || p.topology != m_boundPipe.topology)
                        c->IASetPrimitiveTopology(p.topology);
                    if (first || p.vs != m_boundPipe.vs)
                        c->VSSetShader(p.vs, nullptr, 0);
                    if (first || p.ps != m_boundPipe.ps)
                        c->PSSetShader(p.ps, nullptr, 0);
                    if (first || p.blend != m_boundPipe.blend || std::memcmp(m_boundBlend, d.blendConstant, sizeof(m_boundBlend)) != 0)
                    {
                        c->OMSetBlendState(p.blend, d.blendConstant, 0xFFFFFFFFu);
                        std::memcpy(m_boundBlend, d.blendConstant, sizeof(m_boundBlend));
                    }
                    if (first || p.depth != m_boundPipe.depth)
                        c->OMSetDepthStencilState(p.depth, 0);
                    if (first || p.raster != m_boundPipe.raster)
                        c->RSSetState(p.raster);
                    m_boundPipe = p;
                    if (first || d.vertices != m_bound.vertices || d.offset != m_bound.offset || d.stride != m_bound.stride)
                    {
                        c->IASetVertexBuffers(0, 1, &d.vertices, &d.stride, &d.offset);
                        m_bound.vertices = d.vertices, m_bound.offset = d.offset, m_bound.stride = d.stride;
                    }
                    for (uint32_t i = 0; i < kConstantSlots; ++i)
                    {
                        const Constants &k = d.constants[i];
                        const BoundConstants want = k.buffer    ? BoundConstants{k.buffer, 0u, 0u}
                                                    : k.bytes ? BoundConstants{m_ring.Get(), (m_ringAt + k.at) / 16u, k.bytes / 16u}
                                                              : BoundConstants{};
                        BoundConstants &have = m_boundConstants[i];
                        if (!first && want.buffer == have.buffer && want.first == have.first && want.count == have.count)
                            continue;
                        have = want;
                        if (want.count)
                        {
                            m_context1->VSSetConstantBuffers1(i, 1, &want.buffer, &want.first, &want.count);
                            m_context1->PSSetConstantBuffers1(i, 1, &want.buffer, &want.first, &want.count);
                        }
                        else
                        {
                            c->VSSetConstantBuffers(i, 1, &want.buffer);
                            c->PSSetConstantBuffers(i, 1, &want.buffer);
                        }
                    }
                    if (first || d.srv != m_bound.srv[0])
                        c->PSSetShaderResources(0, 1, &d.srv);
                    if (first || d.sampler != m_bound.sampler[0])
                        c->PSSetSamplers(0, 1, &d.sampler);
                    m_bound.srv[0] = d.srv, m_bound.sampler[0] = d.sampler;
                    if (first || std::memcmp(&d.scissor, &m_bound.scissor, sizeof(d.scissor)) != 0)
                    {
                        c->RSSetScissorRects(1, &d.scissor);
                        m_bound.scissor = d.scissor;
                    }
                    if (d.indexed)
                        c->DrawIndexed(d.count, d.first, d.base);
                    else
                        c->Draw(d.count, d.first);
                    first = false;
                }
                m_stateKnown = true;
                m_ringAt += bytes;
                m_constantBytes.clear();
                m_draws.clear();
                m_pipes.clear();
                m_pipeIndex = kNone;
                ++m_batch;
                s_drawsWaiting.store(false, std::memory_order_relaxed);
                std::lock_guard<std::mutex> lock(s_retiredMutex);
                retired().clear();
            }

            bool m_batching = false, m_stateKnown = false, m_moreSlots = true;
            std::vector<WaitingDraw> m_draws;
            std::vector<Pipe> m_pipes;
            std::vector<uint8_t> m_constantBytes;
            ID3D11Buffer *m_indices = nullptr; // bound now
            bool m_indices32 = false;
            uint32_t m_pipeIndex = kNone; // m_pipeline's entry in m_pipes
            uint64_t m_batch = 1;
            ComPtr<ID3D11DeviceContext1> m_context1;
            ComPtr<ID3D11Buffer> m_ring;
            UINT m_ringAt = 0;
            State m_want, m_bound;
            Pipe m_boundPipe;
            float m_boundBlend[4] = {};
            BoundConstants m_boundConstants[kConstantSlots];

            // PS2X_GPU_TIMING=1: GPU time between each pushMarker / popMarker pair (timestamp queries), summed per marker
            // name and reported every 5 s as ms per frame - which passes a frame's GPU time goes to. A marker's time
            // includes the markers inside it.
            static bool gpuTiming()
            {
                static const bool on = sa_env::isSet("PS2X_GPU_TIMING");
                return on;
            }
            struct GpuTimer
            {
                struct Span
                {
                    std::string name;
                    ComPtr<ID3D11Query> begin, end, pixels; // [sa] pixels: PS2X_GPU_TIMING=pixels, the pixel shader runs of the span
                };
                struct FrameQueries
                {
                    ComPtr<ID3D11Query> disjoint;
                    std::vector<Span> spans;
                };
                std::vector<ComPtr<ID3D11Query>> pool;
                std::vector<Span> open;
                FrameQueries current;
                std::vector<FrameQueries> pending;
                std::unordered_map<std::string, std::pair<double, uint64_t>> totals; // ms, spans
                std::unordered_map<std::string, uint64_t> pixels; // [sa] pixel shader runs
                uint64_t frames = 0;
                std::chrono::steady_clock::time_point lastReport = std::chrono::steady_clock::now();

                ComPtr<ID3D11Query> timestamp(D3D11Device &d)
                {
                    ComPtr<ID3D11Query> q;
                    if (!pool.empty())
                    {
                        q = std::move(pool.back());
                        pool.pop_back();
                        return q;
                    }
                    const D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP, 0};
                    d.m_device->CreateQuery(&qd, &q);
                    return q;
                }
                void push(D3D11Device &d, const char *name)
                {
                    if (!current.disjoint)
                    {
                        const D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
                        d.m_device->CreateQuery(&qd, &current.disjoint);
                        if (current.disjoint)
                            d.context()->Begin(current.disjoint.Get());
                    }
                    Span sp;
                    sp.name = name ? name : "?";
                    sp.begin = timestamp(d);
                    if (sp.begin)
                        d.context()->End(sp.begin.Get());
                    static const bool countPixels = sa_env::equalsAny("PS2X_GPU_TIMING", {"pixels"}).value_or(false);
                    if (countPixels) // [sa]
                    {
                        const D3D11_QUERY_DESC qd{D3D11_QUERY_PIPELINE_STATISTICS, 0};
                        d.m_device->CreateQuery(&qd, &sp.pixels);
                        if (sp.pixels)
                            d.context()->Begin(sp.pixels.Get());
                    }
                    open.push_back(std::move(sp));
                }
                void pop(D3D11Device &d)
                {
                    if (open.empty())
                        return;
                    Span sp = std::move(open.back());
                    open.pop_back();
                    if (sp.pixels)
                        d.context()->End(sp.pixels.Get());
                    sp.end = timestamp(d);
                    if (sp.end)
                        d.context()->End(sp.end.Get());
                    if (sp.begin && sp.end)
                        current.spans.push_back(std::move(sp));
                }
                void endFrame(D3D11Device &d)
                {
                    if (current.disjoint && open.empty())
                    {
                        d.context()->End(current.disjoint.Get());
                        pending.push_back(std::move(current));
                        current = {};
                    }
                    while (!pending.empty()) // finished frames, oldest first
                    {
                        FrameQueries &f = pending.front();
                        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
                        if (d.context()->GetData(f.disjoint.Get(), &dj, sizeof(dj), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
                            break;
                        // [sa] with pixel counts: only frames that draw the world, and every count waited for (a comparison needs whole frames)
                        const bool whole = std::any_of(f.spans.begin(), f.spans.end(), [](const Span &s) { return s.pixels && s.name.rfind("draw", 0) == 0; });
                        if (whole || f.spans.empty() || !f.spans.front().pixels)
                            ++frames;
                        for (Span &sp : f.spans)
                        {
                            D3D11_QUERY_DATA_PIPELINE_STATISTICS ps{};
                            HRESULT got = S_FALSE;
                            for (int i = 0; sp.pixels && got == S_FALSE && i < 100000; ++i)
                                got = d.context()->GetData(sp.pixels.Get(), &ps, sizeof(ps), 0);
                            if (got == S_OK)
                                pixels[sp.name] += ps.PSInvocations;
                            UINT64 t0 = 0, t1 = 0;
                            if (!dj.Disjoint && dj.Frequency &&
                                d.context()->GetData(sp.begin.Get(), &t0, sizeof(t0), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
                                d.context()->GetData(sp.end.Get(), &t1, sizeof(t1), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK && t1 >= t0)
                            {
                                auto &t = totals[sp.name];
                                t.first += static_cast<double>(t1 - t0) * 1000.0 / static_cast<double>(dj.Frequency);
                                ++t.second;
                            }
                            pool.push_back(std::move(sp.begin));
                            pool.push_back(std::move(sp.end));
                        }
                        pending.erase(pending.begin());
                    }
                    static const std::chrono::milliseconds every(sa_env::intOr("PS2X_GPU_TIMING_MS", 5000)); // [sa] short for an explosion
                    if (!frames || std::chrono::steady_clock::now() - lastReport < every)
                        return;
                    lastReport = std::chrono::steady_clock::now();
                    std::vector<std::pair<std::string, std::pair<double, uint64_t>>> rows(totals.begin(), totals.end());
                    std::sort(rows.begin(), rows.end(), [](const auto &a, const auto &b) { return a.second.first > b.second.first; });
                    std::fprintf(stderr, "[gpu-timing] %llu frames, GPU ms per frame by marker:\n", static_cast<unsigned long long>(frames));
                    for (const auto &[name, t] : rows)
                        std::fprintf(stderr, "[gpu-timing] %8.3f ms %8.1f spans  %s%s\n", t.first / frames, static_cast<double>(t.second) / frames, name.c_str(),
                                     pixels.count(name) ? ("  [" + std::to_string(pixels[name] / frames / 1000u) + " K pixels]").c_str() : "");
                    pixels.clear();
                    totals.clear();
                    frames = 0;
                }
            };
            GpuTimer m_timer;

            bool makeBackbufferView()
            {
                ComPtr<ID3D11Texture2D> back;
                if (!m_swapchain) // [sa] a hidden run without a window surface
                {
                    const CD3D11_TEXTURE2D_DESC own(kBackbufferFormat, m_width, m_height, 1, 1, D3D11_BIND_RENDER_TARGET);
                    if (FAILED(m_device->CreateTexture2D(&own, nullptr, &back)))
                        return false;
                }
                if ((m_swapchain && FAILED(m_swapchain->GetBuffer(0, IID_PPV_ARGS(&back)))) ||
                    FAILED(m_device->CreateRenderTargetView(back.Get(), nullptr, &m_backRtv)))
                {
                    std::fprintf(stderr, "[rhi] no back buffer view\n");
                    return false;
                }
                return true;
            }

            HWND m_hwnd = nullptr;
            ComPtr<ID3D11Device> m_device;
            ComPtr<ID3D11DeviceContext> m_context;
            ComPtr<ID3DUserDefinedAnnotation> m_annotation;
            ComPtr<ID3D11InfoQueue> m_infoQueue; // PS2X_RHI_DEBUG
            std::unordered_map<int, uint64_t> m_debugMessagesSeen;
            ComPtr<IDXGISwapChain1> m_swapchain;
            ComPtr<ID3D11RenderTargetView> m_backRtv;
            UINT m_swapFlags = 0;
            uint32_t m_width = 0, m_height = 0;
            std::string m_adapterName;
            uint64_t m_ownMemory = 0; // [sa] ownMemoryBytes
            bool m_sharesProcessor = false;
            D3DPipeline *m_pipeline = nullptr;
            float m_blendConstant[4] = {0, 0, 0, 0};
            std::unordered_map<const void *, ComPtr<ID3D11VertexShader>> m_vertexShaders; // by bytecode
            std::unordered_map<const void *, ComPtr<ID3D11PixelShader>> m_pixelShaders;
            bool m_passMarker = false;
            bool m_ui = false;
            bool m_lostReported = false;
        };
    }

    std::unique_ptr<Device> createD3D11Device(const DeviceDesc &desc, std::string &error)
    {
        auto device = std::make_unique<D3D11Device>();
        if (!device->create(desc, error))
            return nullptr;
        return device;
    }

    std::vector<Gpu> listD3D11Gpus()
    {
        std::vector<Gpu> gpus;
        for (const Card &c : enumerateCards())
            gpus.push_back(c.gpu);
        return gpus;
    }
}
