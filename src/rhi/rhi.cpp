// See rhi.h: backend names and the device factory.
#include "rhi/rhi.h"

#include "util/json_out.h"
#include "util/str.h" // sa_util::lowerAscii
#include "util/env.h" // [sa] SA_DLSS_JITTER_SIGN (the one parser)

#include <atomic>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <mutex>
#include <initializer_list>
#include <cstring>

namespace rhi
{
    Tuning &tuning() // [gta-recomp]
    {
        static Tuning t;
        return t;
    }

    // [sa] rhi/upscale.h: the kinds' names (one table each, one lookup)
    namespace
    {
        template <typename Kind>
        struct NameRow
        {
            Kind kind;
            const char *name;
        };
        constexpr NameRow<UpscalerKind> kUpscalerNames[] = {
            {UpscalerKind::None, "off"},           {UpscalerKind::Fsr1, "fsr1"},   {UpscalerKind::MetalFxSpatial, "metalfx"},
            {UpscalerKind::MetalFxTemporal, "metalfx-temporal"}, {UpscalerKind::Fsr2Temporal, "fsr2"},
            {UpscalerKind::Dlss, "dlss"},          {UpscalerKind::Fsr3, "fsr3"},   {UpscalerKind::XeSS, "xess"},
        };
        constexpr NameRow<FrameGenKind> kFrameGenNames[] = {
            {FrameGenKind::None, "off"}, {FrameGenKind::MetalFxInterpolator, "metalfx-interpolator"}, {FrameGenKind::Lsfg, "lsfg"},
            {FrameGenKind::DlssFrameGen, "dlss-fg"}, {FrameGenKind::Fsr3FrameGen, "fsr3-fg"},
        };
        template <typename Kind, size_t N>
        const char *nameIn(const NameRow<Kind> (&rows)[N], Kind kind)
        {
            for (const NameRow<Kind> &r : rows)
                if (r.kind == kind)
                    return r.name;
            return "?";
        }
    }

    const char *upscalerName(UpscalerKind kind) { return nameIn(kUpscalerNames, kind); }
    const char *frameGenName(FrameGenKind kind) { return nameIn(kFrameGenNames, kind); }

    bool upscalerFromName(const char *name, UpscalerKind &out)
    {
        if (!name || !*name)
            return false;
        const std::string lower = sa_util::lowerAscii(name);
        for (const auto &r : kUpscalerNames)
            if (lower == r.name)
            {
                out = r.kind;
                return true;
            }
        if (lower == "none" || lower == "0")
        {
            out = UpscalerKind::None;
            return true;
        }
        return false;
    }

    // [sa] TEST ONLY: DLSS's jitter sign (upscale.h setDlssJitterSign); SA_DLSS_JITTER_SIGN for both axes, SA_DLSS_JITTER_SIGN_Y for y
    namespace
    {
        std::atomic<float> &jitterSign(int axis)
        {
            static std::atomic<float> sign[2] = {
                {static_cast<float>(sa_env::doubleOr("SA_DLSS_JITTER_SIGN", 1.0))},
                {static_cast<float>(sa_env::doubleOr("SA_DLSS_JITTER_SIGN_Y", sa_env::doubleOr("SA_DLSS_JITTER_SIGN", 1.0)))}};
            return sign[axis];
        }
    }
    void setDlssJitterSign(float sx, float sy) { jitterSign(0).store(sx), jitterSign(1).store(sy); }
    void dlssJitterSign(float &sx, float &sy) { sx = jitterSign(0).load(), sy = jitterSign(1).load(); }

    bool upscalerTemporal(UpscalerKind kind)
    {
        return kind == UpscalerKind::MetalFxTemporal || kind == UpscalerKind::Fsr2Temporal || kind == UpscalerKind::Dlss ||
               kind == UpscalerKind::Fsr3 || kind == UpscalerKind::XeSS;
    }

    const char *backendName(Backend backend) // dup-ok: a switch over this enum, not the mod page's state words
    {
        switch (backend)
        {
        case Backend::D3D11: return "D3D11";
        case Backend::Vulkan: return "Vulkan";
        case Backend::Null: return "null";
        case Backend::Metal: return "Metal";
        }
        return "?";
    }

    bool backendFromName(const char *name, Backend &out)
    {
        if (!name)
            return false;
        char lower[16] = {};
        for (size_t i = 0; name[i] && i + 1 < sizeof(lower); ++i)
            lower[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(name[i])));
        if (std::strcmp(lower, "d3d11") == 0)
            out = Backend::D3D11;
        else if (std::strcmp(lower, "vulkan") == 0)
            out = Backend::Vulkan;
        else if (std::strcmp(lower, "null") == 0)
            out = Backend::Null;
        else if (std::strcmp(lower, "metal") == 0)
            out = Backend::Metal;
        else
            return false;
        return true;
    }

    bool backendBuilt(Backend backend)
    {
        switch (backend)
        {
#if defined(SA_HAVE_D3D11)
        case Backend::D3D11: return true;
#endif
#if defined(SA_HAVE_VULKAN)
        case Backend::Vulkan: return true;
#endif
#if defined(SA_HAVE_METAL)
        case Backend::Metal: return true;
#endif
        case Backend::Null: return true;
        default: return false;
        }
    }

    Backend defaultBackend()
    {
#if defined(SA_HAVE_D3D11)
        return Backend::D3D11;
#elif defined(SA_HAVE_METAL)
        return Backend::Metal;
#elif defined(SA_HAVE_VULKAN)
        return Backend::Vulkan;
#else
        return Backend::Null;
#endif
    }

    int gpuId(uint32_t vendorId, uint32_t deviceId, int ordinal)
    {
        // FNV-1a over the three numbers: stable across starts, builds and backends; positive (a settings choice value)
        uint32_t h = 2166136261u;
        for (uint32_t v : {vendorId, deviceId, static_cast<uint32_t>(ordinal)})
            for (int i = 0; i < 4; ++i)
                h = (h ^ ((v >> (8 * i)) & 0xffu)) * 16777619u;
        const int id = static_cast<int>(h & 0x7fffffffu);
        return id ? id : 1;
    }

    void numberGpus(std::vector<Gpu> &gpus)
    {
        for (size_t i = 0; i < gpus.size(); ++i)
        {
            int ordinal = 0;
            for (size_t j = 0; j < i; ++j)
                if (gpus[j].vendorId == gpus[i].vendorId && gpus[j].deviceId == gpus[i].deviceId)
                    ++ordinal;
            gpus[i].id = gpuId(gpus[i].vendorId, gpus[i].deviceId, ordinal);
            if (ordinal)
                gpus[i].name += " #" + std::to_string(ordinal + 1);
        }
    }

    std::vector<Gpu> listGpus()
    {
#if defined(SA_HAVE_D3D11)
        return listD3D11Gpus();
#elif defined(SA_HAVE_METAL)
        return listMetalGpus();
#elif defined(SA_HAVE_VULKAN)
        return listVulkanGpus();
#else
        return {};
#endif
    }

    std::unique_ptr<Device> createDevice(const DeviceDesc &desc, std::string &error)
    {
        switch (desc.backend)
        {
#if defined(SA_HAVE_D3D11)
        case Backend::D3D11: return createD3D11Device(desc, error);
#endif
#if defined(SA_HAVE_VULKAN)
        case Backend::Vulkan: return createVulkanDevice(desc, error);
#endif
#if defined(SA_HAVE_METAL)
        case Backend::Metal: return createMetalDevice(desc, error);
#endif
        case Backend::Null: return createNullDevice(desc, error);
        default: break;
        }
        error = std::string("the ") + backendName(desc.backend) + " renderer is not part of this build";
        return nullptr;
    }

    // [sa] readTextureAsync for backends without an asynchronous copy: read now (one GPU wait), hand back the result
    namespace
    {
        class ReadNow final : public Readback
        {
        public:
            std::vector<uint8_t> bytes;
            bool ok = false;
            bool done() const override { return true; }
            bool failed() const override { return !ok; }
            const uint8_t *data() const override { return bytes.data(); }
            uint32_t rowPitch() const override { return width * 4u; }
        };
    }

    std::shared_ptr<Readback> Device::readTextureAsync(Texture &texture, uint32_t x, uint32_t y, uint32_t width, uint32_t height)
    {
        auto r = std::make_shared<ReadNow>();
        r->width = width;
        r->height = height;
        r->bytes.resize(static_cast<size_t>(width) * height * 4u);
        r->ok = width && height && readTexture(texture, x, y, width, height, r->bytes.data());
        return r;
    }

    // ---- the device report and the graphics events (rhi.h) --------------------------------------------------------------
    namespace
    {
        struct Events
        {
            struct One
            {
                double seconds = 0.0;
                std::string kind, text;
                int count = 1;
            };
            std::mutex mutex;
            std::vector<One> list; // at most kMax, the newest kept
            DeviceReport report;
            const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
            static constexpr size_t kMax = 48;
        };
        Events &events()
        {
            static Events e;
            return e;
        }
    }

    void setDeviceReport(const DeviceReport &report)
    {
        Events &e = events();
        std::lock_guard<std::mutex> lock(e.mutex);
        // a backend that only knows its names does not wipe the Vulkan table
        if (!report.backend.empty())
            e.report.backend = report.backend;
        if (!report.adapter.empty())
            e.report.adapter = report.adapter;
        if (!report.json.empty())
            e.report.json = report.json;
        if (!report.summary.empty())
            e.report.summary = report.summary;
    }

    DeviceReport deviceReport()
    {
        Events &e = events();
        std::lock_guard<std::mutex> lock(e.mutex);
        return e.report;
    }

    void noteGpuEvent(const char *kind, const std::string &text)
    {
        Events &e = events();
        bool first = true;
        {
            std::lock_guard<std::mutex> lock(e.mutex);
            for (Events::One &o : e.list)
                if (o.kind == kind && o.text == text)
                {
                    ++o.count;
                    first = false;
                    break;
                }
            if (first)
            {
                if (e.list.size() >= Events::kMax)
                    e.list.erase(e.list.begin());
                e.list.push_back({std::chrono::duration<double>(std::chrono::steady_clock::now() - e.start).count(), kind, text, 1});
            }
        }
        if (first)
            std::fprintf(stderr, "[gpu-event] %s: %s\n", kind, text.c_str());
    }

    std::string gpuEventsJson()
    {
        Events &e = events();
        std::lock_guard<std::mutex> lock(e.mutex);
        sa_util::JsonOut j;
        j.array();
        for (const Events::One &o : e.list)
            j.object().num("seconds", o.seconds).str("kind", o.kind).str("text", o.text).i("count", o.count).end();
        j.end();
        return j.text();
    }

    std::string gpuEventsText()
    {
        Events &e = events();
        std::lock_guard<std::mutex> lock(e.mutex);
        std::string out;
        char b[48];
        for (const Events::One &o : e.list)
        {
            std::snprintf(b, sizeof(b), "%8.1f s  ", o.seconds);
            out += b + o.kind + ": " + o.text + (o.count > 1 ? " (x" + std::to_string(o.count) + ")" : std::string()) + "\n";
        }
        return out;
    }
}
