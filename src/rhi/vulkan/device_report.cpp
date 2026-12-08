// [sa] See device_report.h.
#include "rhi/vulkan/device_report.h"

#include "util/json_out.h"
#include "util/str.h" // sa_util::join

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace rhi::vkreport
{
    namespace
    {
        using sa_util::JsonOut;
        using sa_util::join; // the parts with a separator between them (util/str.h)

        std::string versionText(uint32_t v)
        {
            return std::to_string(VK_API_VERSION_MAJOR(v)) + "." + std::to_string(VK_API_VERSION_MINOR(v)) + "." +
                   std::to_string(VK_API_VERSION_PATCH(v));
        }

        const char *vendorName(uint32_t id)
        {
            switch (id)
            {
            case 0x1002: return "AMD";
            case 0x1010: return "Imagination (PowerVR)";
            case 0x10DE: return "NVIDIA";
            case 0x13B5: return "Arm (Mali)";
            case 0x5143: return "Qualcomm (Adreno)";
            case 0x144D: return "Samsung (Xclipse)";
            case 0x8086: return "Intel";
            case 0x106B: return "Apple";
            case 0x14E4: return "Broadcom";
            case 0x1AE0: return "Google (SwiftShader)";
            case 0x10005: return "Mesa (software)";
            case 0x1AEE: return "Verisilicon";
            case 0x1957: return "Freescale / NXP";
            case 0x1C5C: return "Think Silicon";
            }
            return "unknown";
        }

        const char *deviceTypeName(VkPhysicalDeviceType t)
        {
            switch (t)
            {
            case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return "integrated";
            case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return "discrete";
            case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return "virtual";
            case VK_PHYSICAL_DEVICE_TYPE_CPU: return "cpu (software)";
            default: return "other";
            }
        }

        // VkDriverId by number (no header constant needed: older headers lack the newest)
        const char *driverIdName(int id)
        {
            static const char *const names[] = {"",
                                                "AMD proprietary", "AMD open source", "Mesa RADV", "NVIDIA proprietary",
                                                "Intel proprietary (Windows)", "Intel open source (Mesa ANV)", "Imagination proprietary",
                                                "Qualcomm proprietary", "Arm proprietary", "Google SwiftShader", "GGP proprietary",
                                                "Broadcom proprietary", "Mesa llvmpipe", "MoltenVK", "CoreAVI proprietary", "Juice",
                                                "Verisilicon proprietary", "Mesa Turnip", "Mesa V3DV", "Mesa PanVK", "Samsung proprietary",
                                                "Mesa Venus", "Mesa Dozen", "Mesa NVK", "Imagination open source (Mesa)", "Mesa Honeykrisp"};
            return id > 0 && id < static_cast<int>(sizeof(names) / sizeof(names[0])) ? names[id] : "unknown";
        }

        std::string driverVersionText(uint32_t vendor, uint32_t v)
        {
            char b[48];
            if (vendor == 0x10DE) // NVIDIA: 10.8.8.6 bits
                std::snprintf(b, sizeof(b), "%u.%u.%u.%u", v >> 22, (v >> 14) & 0xFF, (v >> 6) & 0xFF, v & 0x3F);
            else
                std::snprintf(b, sizeof(b), "%u.%u.%u", VK_API_VERSION_MAJOR(v), VK_API_VERSION_MINOR(v), VK_API_VERSION_PATCH(v));
            return b;
        }

        struct Bit
        {
            uint32_t bit;
            const char *name;
        };
        std::string flagList(uint32_t flags, const Bit *bits, size_t n)
        {
            std::string out;
            for (size_t i = 0; i < n; ++i)
                if (flags & bits[i].bit)
                    out += (out.empty() ? "" : "|") + std::string(bits[i].name);
            return out.empty() ? "-" : out;
        }
        template <size_t N> std::string flagList(uint32_t flags, const Bit (&bits)[N]) { return flagList(flags, bits, N); }

        const Bit kFormatBits[] = {{VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT, "sampled"},
                                   {VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT, "storage"},
                                   {VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT, "color"},
                                   {VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT, "blend"},
                                   {VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT, "depth"},
                                   {VK_FORMAT_FEATURE_BLIT_SRC_BIT, "blit_src"},
                                   {VK_FORMAT_FEATURE_BLIT_DST_BIT, "blit_dst"},
                                   {VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT, "linear"},
                                   {VK_FORMAT_FEATURE_TRANSFER_SRC_BIT, "xfer_src"},
                                   {VK_FORMAT_FEATURE_TRANSFER_DST_BIT, "xfer_dst"}};
        const Bit kMemoryBits[] = {{VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, "device_local"},
                                   {VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, "host_visible"},
                                   {VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, "host_coherent"},
                                   {VK_MEMORY_PROPERTY_HOST_CACHED_BIT, "host_cached"},
                                   {VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT, "lazy"},
                                   {VK_MEMORY_PROPERTY_PROTECTED_BIT, "protected"}};
        const Bit kQueueBits[] = {{VK_QUEUE_GRAPHICS_BIT, "graphics"},
                                  {VK_QUEUE_COMPUTE_BIT, "compute"},
                                  {VK_QUEUE_TRANSFER_BIT, "transfer"},
                                  {VK_QUEUE_SPARSE_BINDING_BIT, "sparse"},
                                  {VK_QUEUE_PROTECTED_BIT, "protected"}};
        const Bit kTransformBits[] = {{VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR, "identity"},
                                      {VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR, "rotate90"},
                                      {VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR, "rotate180"},
                                      {VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR, "rotate270"},
                                      {VK_SURFACE_TRANSFORM_HORIZONTAL_MIRROR_BIT_KHR, "mirror"},
                                      {VK_SURFACE_TRANSFORM_INHERIT_BIT_KHR, "inherit"}};
        const Bit kUsageBits[] = {{VK_IMAGE_USAGE_TRANSFER_SRC_BIT, "xfer_src"},
                                  {VK_IMAGE_USAGE_TRANSFER_DST_BIT, "xfer_dst"},
                                  {VK_IMAGE_USAGE_SAMPLED_BIT, "sampled"},
                                  {VK_IMAGE_USAGE_STORAGE_BIT, "storage"},
                                  {VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, "color"}};
        const Bit kSampleBits[] = {{VK_SAMPLE_COUNT_1_BIT, "1"}, {VK_SAMPLE_COUNT_2_BIT, "2"}, {VK_SAMPLE_COUNT_4_BIT, "4"},
                                   {VK_SAMPLE_COUNT_8_BIT, "8"}, {VK_SAMPLE_COUNT_16_BIT, "16"}};
        const Bit kStageBits[] = {{VK_SHADER_STAGE_VERTEX_BIT, "vertex"},
                                  {VK_SHADER_STAGE_FRAGMENT_BIT, "fragment"},
                                  {VK_SHADER_STAGE_COMPUTE_BIT, "compute"}};
        const Bit kSubgroupOps[] = {{VK_SUBGROUP_FEATURE_BASIC_BIT, "basic"},     {VK_SUBGROUP_FEATURE_VOTE_BIT, "vote"},
                                    {VK_SUBGROUP_FEATURE_ARITHMETIC_BIT, "arithmetic"}, {VK_SUBGROUP_FEATURE_BALLOT_BIT, "ballot"},
                                    {VK_SUBGROUP_FEATURE_SHUFFLE_BIT, "shuffle"}, {VK_SUBGROUP_FEATURE_QUAD_BIT, "quad"}};

        const char *presentModeName(VkPresentModeKHR m)
        {
            switch (m)
            {
            case VK_PRESENT_MODE_IMMEDIATE_KHR: return "immediate";
            case VK_PRESENT_MODE_MAILBOX_KHR: return "mailbox";
            case VK_PRESENT_MODE_FIFO_KHR: return "fifo";
            case VK_PRESENT_MODE_FIFO_RELAXED_KHR: return "fifo_relaxed";
            default: return "other";
            }
        }

        struct NamedFormat
        {
            VkFormat format;
            const char *name;
        };
#define SA_FMT(x) {VK_FORMAT_##x, #x}
        // the formats the game's textures, render targets and swapchain use (gs_hw: PS2 pixel formats and their host forms)
        const NamedFormat kFormats[] = {SA_FMT(R8G8B8A8_UNORM), SA_FMT(B8G8R8A8_UNORM), SA_FMT(R8G8B8A8_SRGB), SA_FMT(R8_UNORM),
                                        SA_FMT(R8G8_UNORM), SA_FMT(R5G6B5_UNORM_PACK16), SA_FMT(A1R5G5B5_UNORM_PACK16),
                                        SA_FMT(R16G16B16A16_SFLOAT), SA_FMT(R32_SFLOAT), SA_FMT(R32G32B32A32_SFLOAT), SA_FMT(R16_UNORM),
                                        SA_FMT(A2B10G10R10_UNORM_PACK32), SA_FMT(D16_UNORM), SA_FMT(D32_SFLOAT), SA_FMT(D24_UNORM_S8_UINT),
                                        SA_FMT(D32_SFLOAT_S8_UINT), SA_FMT(BC1_RGBA_UNORM_BLOCK), SA_FMT(BC3_UNORM_BLOCK),
                                        SA_FMT(ETC2_R8G8B8A8_UNORM_BLOCK), SA_FMT(ASTC_4x4_UNORM_BLOCK)};
#undef SA_FMT

        std::string surfaceFormatName(int f)
        {
            switch (f)
            {
            case VK_FORMAT_R8G8B8A8_UNORM: return "R8G8B8A8_UNORM";
            case VK_FORMAT_B8G8R8A8_UNORM: return "B8G8R8A8_UNORM";
            case VK_FORMAT_R8G8B8A8_SRGB: return "R8G8B8A8_SRGB";
            case VK_FORMAT_B8G8R8A8_SRGB: return "B8G8R8A8_SRGB";
            case VK_FORMAT_R5G6B5_UNORM_PACK16: return "R5G6B5_UNORM_PACK16";
            case VK_FORMAT_A2B10G10R10_UNORM_PACK32: return "A2B10G10R10_UNORM_PACK32";
            case VK_FORMAT_R16G16B16A16_SFLOAT: return "R16G16B16A16_SFLOAT";
            }
            return "format " + std::to_string(f);
        }

        // the extensions whose presence changes what the renderer or a debugger can do, by name
        const char *const kInteresting[] = {"VK_KHR_swapchain", "VK_KHR_push_descriptor", "VK_KHR_calibrated_timestamps",
                                            "VK_EXT_calibrated_timestamps", "VK_KHR_driver_properties", "VK_EXT_device_fault",
                                            "VK_EXT_memory_budget", "VK_EXT_robustness2", "VK_KHR_maintenance5", "VK_KHR_maintenance6",
                                            "VK_KHR_dynamic_rendering_local_read", "VK_EXT_rasterization_order_attachment_access",
                                            "VK_ARM_rasterization_order_attachment_access", "VK_EXT_fragment_density_map",
                                            "VK_QCOM_render_pass_transform", "VK_QCOM_fragment_density_map_offset", "VK_GOOGLE_display_timing",
                                            "VK_KHR_present_wait", "VK_KHR_present_id", "VK_EXT_swapchain_maintenance1",
                                            "VK_KHR_swapchain_mutable_format", "VK_EXT_extended_dynamic_state", "VK_EXT_extended_dynamic_state2",
                                            "VK_EXT_extended_dynamic_state3", "VK_EXT_vertex_input_dynamic_state", "VK_EXT_depth_clip_enable",
                                            "VK_EXT_depth_clip_control", "VK_EXT_provoking_vertex", "VK_EXT_line_rasterization",
                                            "VK_KHR_fragment_shading_rate", "VK_EXT_custom_border_color", "VK_EXT_image_2d_view_of_3d",
                                            "VK_EXT_attachment_feedback_loop_layout", "VK_EXT_pipeline_robustness", "VK_EXT_astc_decode_mode",
                                            "VK_ANDROID_external_memory_android_hardware_buffer", "VK_KHR_shader_float16_int8",
                                            "VK_KHR_8bit_storage", "VK_KHR_16bit_storage", "VK_EXT_scalar_block_layout",
                                            "VK_KHR_shader_non_semantic_info", "VK_EXT_debug_utils"};

        struct Loader
        {
            PFN_vkGetInstanceProcAddr gipa;
            VkInstance instance;
            template <class F> F get(const char *name) const { return reinterpret_cast<F>(gipa(instance, name)); }
        };
    }

    DeviceReport build(const Input &in)
    {
        DeviceReport report;
        report.backend = "Vulkan";
        std::vector<std::string> problems;
        const Loader L{in.getInstanceProcAddr, in.instance};
        auto getProps2 = L.get<PFN_vkGetPhysicalDeviceProperties2>("vkGetPhysicalDeviceProperties2");
        auto getFeat2 = L.get<PFN_vkGetPhysicalDeviceFeatures2>("vkGetPhysicalDeviceFeatures2");
        auto getMem = L.get<PFN_vkGetPhysicalDeviceMemoryProperties>("vkGetPhysicalDeviceMemoryProperties");
        auto getQueues = L.get<PFN_vkGetPhysicalDeviceQueueFamilyProperties>("vkGetPhysicalDeviceQueueFamilyProperties");
        auto getFormat = L.get<PFN_vkGetPhysicalDeviceFormatProperties>("vkGetPhysicalDeviceFormatProperties");
        auto enumDevExt = L.get<PFN_vkEnumerateDeviceExtensionProperties>("vkEnumerateDeviceExtensionProperties");
        auto surfCaps = L.get<PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR>("vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
        auto surfFormats = L.get<PFN_vkGetPhysicalDeviceSurfaceFormatsKHR>("vkGetPhysicalDeviceSurfaceFormatsKHR");
        auto surfModes = L.get<PFN_vkGetPhysicalDeviceSurfacePresentModesKHR>("vkGetPhysicalDeviceSurfacePresentModesKHR");
        auto enumInstVersion = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(in.getInstanceProcAddr(VK_NULL_HANDLE, "vkEnumerateInstanceVersion"));
        auto enumInstExt = reinterpret_cast<PFN_vkEnumerateInstanceExtensionProperties>(
            in.getInstanceProcAddr(VK_NULL_HANDLE, "vkEnumerateInstanceExtensionProperties"));
        if (!getProps2 || !getFeat2 || !getMem || !getQueues || !getFormat || !enumDevExt || !in.physical)
        {
            report.json = "{\"error\": \"the Vulkan entry points of the device report could not be loaded\"}";
            return report;
        }

        // ---- properties: the core 1.1 / 1.2 / 1.3 structs carry the driver, subgroup and descriptor numbers
        VkPhysicalDeviceVulkan13Properties p13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_PROPERTIES};
        VkPhysicalDeviceVulkan12Properties p12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES};
        VkPhysicalDeviceVulkan11Properties p11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_PROPERTIES};
        p12.pNext = &p13;
        p11.pNext = &p12;
        VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        p2.pNext = &p11;
        getProps2(in.physical, &p2);
        const VkPhysicalDeviceProperties &p = p2.properties;
        const VkPhysicalDeviceLimits &lim = p.limits;

        VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        VkPhysicalDeviceVulkan12Features f12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        VkPhysicalDeviceVulkan11Features f11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
        f12.pNext = &f13;
        f11.pNext = &f12;
        VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        f2.pNext = &f11;
        getFeat2(in.physical, &f2);
        const VkPhysicalDeviceFeatures &f = f2.features;

        // ---- extensions
        std::vector<VkExtensionProperties> exts;
        {
            uint32_t n = 0;
            enumDevExt(in.physical, nullptr, &n, nullptr);
            exts.resize(n);
            enumDevExt(in.physical, nullptr, &n, exts.data());
            exts.resize(n);
        }
        std::sort(exts.begin(), exts.end(), [](const VkExtensionProperties &a, const VkExtensionProperties &b) {
            return std::strcmp(a.extensionName, b.extensionName) < 0;
        });
        auto has = [&](const char *name) {
            return std::any_of(exts.begin(), exts.end(), [&](const VkExtensionProperties &e) { return std::strcmp(e.extensionName, name) == 0; });
        };
        auto enabled = [&](const char *name) {
            return std::find(in.enabledDeviceExtensions.begin(), in.enabledDeviceExtensions.end(), name) != in.enabledDeviceExtensions.end();
        };
        uint32_t maxPushDescriptors = 0;
        if (has("VK_KHR_push_descriptor"))
        {
            VkPhysicalDevicePushDescriptorPropertiesKHR pd{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PUSH_DESCRIPTOR_PROPERTIES_KHR};
            VkPhysicalDeviceProperties2 q{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
            q.pNext = &pd;
            getProps2(in.physical, &q);
            maxPushDescriptors = pd.maxPushDescriptors;
        }

        const int driverId = static_cast<int>(p12.driverID);
        const std::string driverVer = driverVersionText(p.vendorID, p.driverVersion);
        const std::string driverName = p12.driverName, driverInfo = p12.driverInfo;
        std::string adapter = p.deviceName;
        if (!driverName.empty())
            adapter += " (" + driverName + " " + driverInfo + ")";
        report.adapter = adapter;

        JsonOut j;
        j.object();
        j.str("kind", "vulkan");
        // ---- the instance
        j.object("instance");
        uint32_t loaderVersion = VK_API_VERSION_1_0;
        if (enumInstVersion)
            enumInstVersion(&loaderVersion);
        j.str("loader_api", versionText(loaderVersion));
        j.array("enabled_extensions");
        for (const std::string &e : in.enabledInstanceExtensions)
            j.str(e);
        j.end();
        if (enumInstExt)
        {
            uint32_t n = 0;
            enumInstExt(nullptr, &n, nullptr);
            std::vector<VkExtensionProperties> ie(n);
            enumInstExt(nullptr, &n, ie.data());
            j.array("available_extensions");
            for (uint32_t i = 0; i < n; ++i)
                j.str(ie[i].extensionName);
            j.end();
        }
        j.end();
        // ---- the device
        j.object("device");
        j.str("name", p.deviceName);
        j.hex("vendor_id", p.vendorID);
        j.str("vendor", vendorName(p.vendorID));
        j.hex("device_id", p.deviceID, 8);
        j.str("type", deviceTypeName(p.deviceType));
        j.str("api_version", versionText(p.apiVersion));
        j.hex("driver_version_raw", p.driverVersion, 8);
        j.str("driver_version", driverVer);
        j.i("driver_id", driverId);
        j.str("driver_id_name", driverIdName(driverId));
        j.str("driver_name", driverName);
        j.str("driver_info", driverInfo);
        char conf[40];
        std::snprintf(conf, sizeof(conf), "%u.%u.%u.%u", p12.conformanceVersion.major, p12.conformanceVersion.minor,
                      p12.conformanceVersion.subminor, p12.conformanceVersion.patch);
        j.str("conformance_version", conf);
        j.u("queue_family_used", in.queueFamily);
        j.end();
        // ---- what the game chose and worked around
        j.object("renderer");
        j.str("custom_gpu_driver", in.customDriver.empty() ? "no (the system's driver)" : in.customDriver);
        if (!in.customDriver.empty())
        {
            // the driver the device really reports must be the package's: Turnip says Mesa Turnip, a Qualcomm package says Qualcomm
            const bool stock = driverId == 8 && in.customDriver.find("Qualcomm") == std::string::npos &&
                               in.customDriver.find("qualcomm") == std::string::npos;
            j.b("custom_driver_reports_as_system_driver", stock);
        }
        j.object("choices");
        for (const auto &c : in.choices)
            j.b(c.first.c_str(), c.second);
        j.end();
        j.str("worked_around", in.degraded.empty() ? "nothing" : in.degraded);
        j.end();
        // ---- features
        j.object("features");
#define SA_F(x) j.b(#x, f.x != VK_FALSE);
        j.object("core");
        SA_F(robustBufferAccess) SA_F(fullDrawIndexUint32) SA_F(imageCubeArray) SA_F(independentBlend) SA_F(geometryShader)
        SA_F(tessellationShader) SA_F(sampleRateShading) SA_F(dualSrcBlend) SA_F(logicOp) SA_F(multiDrawIndirect)
        SA_F(drawIndirectFirstInstance) SA_F(depthClamp) SA_F(depthBiasClamp) SA_F(fillModeNonSolid) SA_F(depthBounds) SA_F(wideLines)
        SA_F(largePoints) SA_F(alphaToOne) SA_F(multiViewport) SA_F(samplerAnisotropy) SA_F(textureCompressionETC2)
        SA_F(textureCompressionASTC_LDR) SA_F(textureCompressionBC) SA_F(occlusionQueryPrecise) SA_F(pipelineStatisticsQuery)
        SA_F(vertexPipelineStoresAndAtomics) SA_F(fragmentStoresAndAtomics) SA_F(shaderImageGatherExtended)
        SA_F(shaderStorageImageExtendedFormats) SA_F(shaderStorageImageMultisample) SA_F(shaderClipDistance) SA_F(shaderCullDistance)
        SA_F(shaderFloat64) SA_F(shaderInt64) SA_F(shaderInt16) SA_F(variableMultisampleRate) SA_F(inheritedQueries)
        j.end();
#undef SA_F
#define SA_F(s, x) j.b(#x, s.x != VK_FALSE);
        j.object("vulkan_1_1");
        SA_F(f11, storageBuffer16BitAccess) SA_F(f11, uniformAndStorageBuffer16BitAccess) SA_F(f11, storagePushConstant16)
        SA_F(f11, multiview) SA_F(f11, samplerYcbcrConversion) SA_F(f11, shaderDrawParameters)
        j.end();
        j.object("vulkan_1_2");
        SA_F(f12, samplerMirrorClampToEdge) SA_F(f12, drawIndirectCount) SA_F(f12, storageBuffer8BitAccess)
        SA_F(f12, uniformAndStorageBuffer8BitAccess) SA_F(f12, shaderFloat16) SA_F(f12, shaderInt8) SA_F(f12, descriptorIndexing)
        SA_F(f12, descriptorBindingPartiallyBound) SA_F(f12, runtimeDescriptorArray) SA_F(f12, samplerFilterMinmax)
        SA_F(f12, scalarBlockLayout) SA_F(f12, imagelessFramebuffer) SA_F(f12, uniformBufferStandardLayout)
        SA_F(f12, separateDepthStencilLayouts) SA_F(f12, hostQueryReset) SA_F(f12, timelineSemaphore) SA_F(f12, bufferDeviceAddress)
        SA_F(f12, vulkanMemoryModel) SA_F(f12, shaderOutputViewportIndex) SA_F(f12, shaderOutputLayer)
        j.end();
        j.object("vulkan_1_3");
        SA_F(f13, robustImageAccess) SA_F(f13, inlineUniformBlock) SA_F(f13, subgroupSizeControl) SA_F(f13, computeFullSubgroups)
        SA_F(f13, synchronization2) SA_F(f13, textureCompressionASTC_HDR) SA_F(f13, shaderZeroInitializeWorkgroupMemory)
        SA_F(f13, dynamicRendering) SA_F(f13, shaderIntegerDotProduct) SA_F(f13, maintenance4) SA_F(f13, shaderDemoteToHelperInvocation)
        SA_F(f13, shaderTerminateInvocation) SA_F(f13, privateData) SA_F(f13, pipelineCreationCacheControl)
        j.end();
#undef SA_F
        j.b("push_descriptor_extension", has("VK_KHR_push_descriptor"));
        j.u("max_push_descriptors", maxPushDescriptors);
        j.end();
        // ---- limits: the ones that differ between drivers and decide a descriptor layout, a vertex format or a buffer
        j.object("limits");
#define SA_L(x) j.u(#x, static_cast<uint64_t>(lim.x));
        SA_L(maxImageDimension2D) SA_L(maxImageArrayLayers) SA_L(maxPushConstantsSize) SA_L(maxBoundDescriptorSets)
        SA_L(maxPerStageDescriptorSamplers) SA_L(maxPerStageDescriptorUniformBuffers) SA_L(maxPerStageDescriptorStorageBuffers)
        SA_L(maxPerStageDescriptorSampledImages) SA_L(maxPerStageResources) SA_L(maxDescriptorSetSamplers)
        SA_L(maxDescriptorSetUniformBuffers) SA_L(maxDescriptorSetSampledImages) SA_L(maxUniformBufferRange)
        SA_L(maxStorageBufferRange) SA_L(maxVertexInputAttributes) SA_L(maxVertexInputBindings) SA_L(maxVertexInputAttributeOffset)
        SA_L(maxVertexInputBindingStride) SA_L(maxVertexOutputComponents) SA_L(maxFragmentInputComponents)
        SA_L(maxFragmentOutputAttachments) SA_L(maxFragmentDualSrcAttachments) SA_L(maxColorAttachments) SA_L(maxFramebufferWidth)
        SA_L(maxFramebufferHeight) SA_L(maxClipDistances) SA_L(maxCullDistances) SA_L(maxCombinedClipAndCullDistances)
        SA_L(maxViewports) SA_L(maxMemoryAllocationCount) SA_L(maxSamplerAllocationCount) SA_L(bufferImageGranularity)
        SA_L(minMemoryMapAlignment) SA_L(minTexelBufferOffsetAlignment) SA_L(minUniformBufferOffsetAlignment)
        SA_L(minStorageBufferOffsetAlignment) SA_L(optimalBufferCopyOffsetAlignment) SA_L(optimalBufferCopyRowPitchAlignment)
        SA_L(nonCoherentAtomSize) SA_L(maxComputeSharedMemorySize) SA_L(maxComputeWorkGroupInvocations) SA_L(maxTexelBufferElements)
        SA_L(timestampComputeAndGraphics) SA_L(discreteQueuePriorities) SA_L(viewportSubPixelBits) SA_L(subPixelPrecisionBits)
        j.num("maxSamplerAnisotropy", lim.maxSamplerAnisotropy);
        j.num("maxSamplerLodBias", lim.maxSamplerLodBias);
        j.num("timestampPeriod_ns", lim.timestampPeriod);
        j.num("pointSizeRange_max", lim.pointSizeRange[1]);
        j.num("lineWidthRange_max", lim.lineWidthRange[1]);
        j.str("framebufferColorSampleCounts", flagList(lim.framebufferColorSampleCounts, kSampleBits));
        j.str("framebufferDepthSampleCounts", flagList(lim.framebufferDepthSampleCounts, kSampleBits));
        j.u("maxMemoryAllocationSize", p11.maxMemoryAllocationSize);
        j.u("maxPerSetDescriptors", p11.maxPerSetDescriptors);
        j.u("maxBufferSize", p13.maxBufferSize);
        j.u("subgroupSize", p11.subgroupSize);
        j.str("subgroupSupportedStages", flagList(p11.subgroupSupportedStages, kStageBits));
        j.str("subgroupSupportedOperations", flagList(p11.subgroupSupportedOperations, kSubgroupOps));
        j.u("minSubgroupSize", p13.minSubgroupSize);
        j.u("maxSubgroupSize", p13.maxSubgroupSize);
#undef SA_L
        j.end();
        // ---- memory
        VkPhysicalDeviceMemoryProperties mem{};
        getMem(in.physical, &mem);
        j.object("memory");
        j.array("heaps");
        uint64_t localMb = 0;
        for (uint32_t i = 0; i < mem.memoryHeapCount; ++i)
        {
            const uint64_t mb = mem.memoryHeaps[i].size >> 20;
            const bool local = (mem.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0;
            if (local)
                localMb += mb;
            j.object().u("index", i).u("size_mb", mb).b("device_local", local).end();
        }
        j.end();
        j.array("types");
        for (uint32_t i = 0; i < mem.memoryTypeCount; ++i)
            j.object().u("index", i).u("heap", mem.memoryTypes[i].heapIndex).str("flags", flagList(mem.memoryTypes[i].propertyFlags, kMemoryBits)).end();
        j.end();
        j.u("device_local_mb", localMb);
        j.b("memory_budget_extension", has("VK_EXT_memory_budget"));
        j.end();
        // ---- queues
        uint32_t qn = 0;
        getQueues(in.physical, &qn, nullptr);
        std::vector<VkQueueFamilyProperties> qf(qn);
        getQueues(in.physical, &qn, qf.data());
        j.array("queue_families");
        for (uint32_t i = 0; i < qn; ++i)
            j.object()
                .u("index", i)
                .str("flags", flagList(qf[i].queueFlags, kQueueBits))
                .u("count", qf[i].queueCount)
                .u("timestamp_valid_bits", qf[i].timestampValidBits)
                .end();
        j.end();
        // ---- formats (optimal tiling): what each of the game's formats can do on this driver
        j.object("formats_optimal");
        for (const NamedFormat &nf : kFormats)
        {
            VkFormatProperties fp{};
            getFormat(in.physical, nf.format, &fp);
            j.str(nf.name, flagList(fp.optimalTilingFeatures, kFormatBits));
        }
        j.end();
        // ---- extensions
        j.object("extensions");
        j.u("count", exts.size());
        j.object("interesting");
        for (const char *name : kInteresting)
            j.str(name, !has(name) ? "no" : enabled(name) ? "yes, enabled" : "yes");
        j.end();
        j.array("all");
        for (const VkExtensionProperties &e : exts)
            j.str(std::string(e.extensionName) + " " + std::to_string(e.specVersion));
        j.end();
        j.array("enabled");
        for (const std::string &e : in.enabledDeviceExtensions)
            j.str(e);
        j.end();
        j.end();
        // ---- the surface
        if (in.surface && surfCaps && surfFormats && surfModes)
        {
            VkSurfaceCapabilitiesKHR c{};
            const VkResult rc = surfCaps(in.physical, in.surface, &c);
            j.object("surface");
            if (rc == VK_SUCCESS)
            {
                j.u("min_image_count", c.minImageCount).u("max_image_count", c.maxImageCount);
                j.str("current_extent", std::to_string(c.currentExtent.width) + "x" + std::to_string(c.currentExtent.height));
                j.str("min_extent", std::to_string(c.minImageExtent.width) + "x" + std::to_string(c.minImageExtent.height));
                j.str("max_extent", std::to_string(c.maxImageExtent.width) + "x" + std::to_string(c.maxImageExtent.height));
                j.str("supported_transforms", flagList(c.supportedTransforms, kTransformBits));
                j.str("current_transform", flagList(c.currentTransform, kTransformBits));
                j.str("supported_usage", flagList(c.supportedUsageFlags, kUsageBits));
            }
            else
                problems.push_back("surface capabilities: VkResult " + std::to_string(rc));
            uint32_t n = 0;
            surfFormats(in.physical, in.surface, &n, nullptr);
            std::vector<VkSurfaceFormatKHR> sf(n);
            surfFormats(in.physical, in.surface, &n, sf.data());
            j.array("formats");
            for (uint32_t i = 0; i < n; ++i)
                j.str(surfaceFormatName(static_cast<int>(sf[i].format)) + " / colorspace " + std::to_string(static_cast<int>(sf[i].colorSpace)));
            j.end();
            n = 0;
            surfModes(in.physical, in.surface, &n, nullptr);
            std::vector<VkPresentModeKHR> pm(n);
            surfModes(in.physical, in.surface, &n, pm.data());
            j.array("present_modes");
            for (uint32_t i = 0; i < n; ++i)
                j.str(presentModeName(pm[i]));
            j.end();
            j.end();
        }
        j.array("problems");
        for (const std::string &s : problems)
            j.str(s);
        j.end();
        j.end();
        report.json = j.text();

        // ---- the same as text for the top of a log: the line a tester's report is searched by, then the table
        auto yn = [](bool b) { return b ? "yes" : "no"; };
        std::string s;
        char line[512];
        std::snprintf(line, sizeof(line), "gpu: %s [%s, vendor 0x%04X device 0x%08X, %s]\n", p.deviceName, vendorName(p.vendorID), p.vendorID,
                      p.deviceID, deviceTypeName(p.deviceType));
        s += line;
        std::snprintf(line, sizeof(line), "  Vulkan %s (loader %s), driver %s (raw 0x%08X), driverID %d %s, \"%s\" \"%s\", conformance %s\n",
                      versionText(p.apiVersion).c_str(), versionText(loaderVersion).c_str(), driverVer.c_str(), p.driverVersion, driverId,
                      driverIdName(driverId), driverName.c_str(), driverInfo.c_str(), conf);
        s += line;
        s += "  driver in use: " + (in.customDriver.empty() ? std::string("the system's") : "custom, " + in.customDriver) + "\n";
        std::string heaps;
        for (uint32_t i = 0; i < mem.memoryHeapCount; ++i)
            heaps += (heaps.empty() ? "" : ", ") + std::to_string(mem.memoryHeaps[i].size >> 20) + " MB" +
                     ((mem.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) ? " device-local" : "");
        s += "  memory heaps: " + heaps + "; " + std::to_string(mem.memoryTypeCount) + " types\n";
        std::snprintf(line, sizeof(line),
                      "  features: dynamicRendering=%s synchronization2=%s demoteToHelper=%s clipDistance=%s dualSrcBlend=%s depthClamp=%s "
                      "samplerAnisotropy=%s independentBlend=%s hostQueryReset=%s timelineSemaphore=%s push_descriptor=%s(max %u) "
                      "storage16=%s shaderFloat16=%s shaderInt8=%s scalarBlockLayout=%s descriptorIndexing=%s textureBC=%s ETC2=%s "
                      "ASTC=%s\n",
                      yn(f13.dynamicRendering), yn(f13.synchronization2), yn(f13.shaderDemoteToHelperInvocation),
                      yn(f.shaderClipDistance), yn(f.dualSrcBlend), yn(f.depthClamp), yn(f.samplerAnisotropy), yn(f.independentBlend),
                      yn(f12.hostQueryReset), yn(f12.timelineSemaphore), yn(has("VK_KHR_push_descriptor")), maxPushDescriptors,
                      yn(f11.storageBuffer16BitAccess), yn(f12.shaderFloat16), yn(f12.shaderInt8), yn(f12.scalarBlockLayout),
                      yn(f12.descriptorIndexing), yn(f.textureCompressionBC), yn(f.textureCompressionETC2),
                      yn(f.textureCompressionASTC_LDR));
        s += line;
        std::snprintf(line, sizeof(line),
                      "  limits: image2D %u, pushConstants %u, descriptorSets %u, perStageSamplers %u, uniformRange %u, vertexAttrs %u/"
                      "bindings %u/stride %u, colorAttachments %u, dualSrcAttachments %u, anisotropy %.0f, uboAlign %llu, ssboAlign %llu, "
                      "copyRowPitchAlign %llu, atomSize %llu, timestampPeriod %.2f ns, subgroup %u\n",
                      lim.maxImageDimension2D, lim.maxPushConstantsSize, lim.maxBoundDescriptorSets, lim.maxPerStageDescriptorSamplers,
                      lim.maxUniformBufferRange, lim.maxVertexInputAttributes, lim.maxVertexInputBindings, lim.maxVertexInputBindingStride,
                      lim.maxColorAttachments, lim.maxFragmentDualSrcAttachments, lim.maxSamplerAnisotropy,
                      static_cast<unsigned long long>(lim.minUniformBufferOffsetAlignment),
                      static_cast<unsigned long long>(lim.minStorageBufferOffsetAlignment),
                      static_cast<unsigned long long>(lim.optimalBufferCopyRowPitchAlignment),
                      static_cast<unsigned long long>(lim.nonCoherentAtomSize), lim.timestampPeriod, p11.subgroupSize);
        s += line;
        s += "  formats (optimal): ";
        for (const NamedFormat &nf : kFormats)
        {
            VkFormatProperties fp{};
            getFormat(in.physical, nf.format, &fp);
            const bool ok = (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) || (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT);
            const bool rt = (fp.optimalTilingFeatures & (VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)) != 0;
            s += std::string(nf.name) + (ok ? (rt ? "=sample+target " : "=sample ") : "=NO ");
        }
        s += "\n";
        std::vector<std::string> interesting;
        for (const char *name : kInteresting)
            if (has(name))
                interesting.push_back(std::string(name).substr(3));
        s += "  extensions (" + std::to_string(exts.size()) + ", of the ones that matter here): " + join(interesting, " ") + "\n";
        s += "  worked around: " + (in.degraded.empty() ? std::string("nothing") : in.degraded) + "\n";
        report.summary = s;
        return report;
    }
}
