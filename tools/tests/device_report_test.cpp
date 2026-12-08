// The Vulkan device report (src/rhi/vulkan/device_report.cpp) against a made-up Arm Mali driver: no GPU, no Vulkan library.
// tools/device_report_check.py builds it with the NDK's Vulkan headers and checks the JSON it prints:
//   clang++ -std=c++20 -I src -isystem <ndk sysroot>/usr/include tools/tests/device_report_test.cpp src/rhi/vulkan/device_report.cpp -o <out>
// Prints the report's JSON, a line "-----", then the summary text.
#include "rhi/vulkan/device_report.h"

#include <cstdio>
#include <cstring>

namespace
{
    VkPhysicalDevice kDevice = reinterpret_cast<VkPhysicalDevice>(0x1234);

    void props2(VkPhysicalDevice, VkPhysicalDeviceProperties2 *p)
    {
        std::strcpy(p->properties.deviceName, "Mali-G715-Immortalis MC11");
        p->properties.vendorID = 0x13B5;
        p->properties.deviceID = 0xD7020000;
        p->properties.apiVersion = VK_MAKE_API_VERSION(0, 1, 3, 279);
        p->properties.driverVersion = VK_MAKE_API_VERSION(0, 48, 1, 0);
        p->properties.deviceType = VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
        p->properties.limits.maxImageDimension2D = 16384;
        p->properties.limits.maxPushConstantsSize = 256;
        p->properties.limits.maxSamplerAnisotropy = 16.0f;
        p->properties.limits.timestampPeriod = 52.0f;
        p->properties.limits.framebufferColorSampleCounts = VK_SAMPLE_COUNT_1_BIT | VK_SAMPLE_COUNT_4_BIT;
        p->properties.limits.maxFragmentDualSrcAttachments = 0;
        for (void *n = p->pNext; n;)
        {
            auto *h = static_cast<VkBaseOutStructure *>(n);
            if (h->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES)
            {
                auto *q = static_cast<VkPhysicalDeviceVulkan12Properties *>(n);
                q->driverID = static_cast<VkDriverId>(9);
                std::strcpy(q->driverName, "Mali-G715-Immortalis MC11");
                std::strcpy(q->driverInfo, "v1.r48p1-01eac0.0123456789abcdef0123456789abcdef");
                q->conformanceVersion = {1, 3, 6, 0};
            }
            else if (h->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_PROPERTIES)
            {
                auto *q = static_cast<VkPhysicalDeviceVulkan11Properties *>(n);
                q->subgroupSize = 16;
                q->subgroupSupportedStages = VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;
                q->subgroupSupportedOperations = VK_SUBGROUP_FEATURE_BASIC_BIT | VK_SUBGROUP_FEATURE_VOTE_BIT;
            }
            else if (h->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PUSH_DESCRIPTOR_PROPERTIES_KHR)
                static_cast<VkPhysicalDevicePushDescriptorPropertiesKHR *>(n)->maxPushDescriptors = 32;
            n = h->pNext;
        }
    }

    void feat2(VkPhysicalDevice, VkPhysicalDeviceFeatures2 *f)
    {
        f->features.samplerAnisotropy = VK_TRUE;
        f->features.depthClamp = VK_FALSE; // Mali drivers: sometimes none
        f->features.dualSrcBlend = VK_FALSE;
        f->features.shaderClipDistance = VK_TRUE;
        for (void *n = f->pNext; n;)
        {
            auto *h = static_cast<VkBaseOutStructure *>(n);
            if (h->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES)
            {
                auto *q = static_cast<VkPhysicalDeviceVulkan13Features *>(n);
                q->dynamicRendering = VK_TRUE;
                q->synchronization2 = VK_TRUE;
                q->shaderDemoteToHelperInvocation = VK_TRUE;
            }
            n = h->pNext;
        }
    }

    void mem(VkPhysicalDevice, VkPhysicalDeviceMemoryProperties *m)
    {
        std::memset(m, 0, sizeof(*m));
        m->memoryHeapCount = 1;
        m->memoryHeaps[0] = {6ull << 30, VK_MEMORY_HEAP_DEVICE_LOCAL_BIT};
        m->memoryTypeCount = 2;
        m->memoryTypes[0] = {VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0};
        m->memoryTypes[1] = {VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0};
    }

    void queues(VkPhysicalDevice, uint32_t *n, VkQueueFamilyProperties *q)
    {
        *n = 1;
        if (q)
        {
            q[0] = {};
            q[0].queueFlags = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT;
            q[0].queueCount = 2;
            q[0].timestampValidBits = 64;
        }
    }

    void format(VkPhysicalDevice, VkFormat f, VkFormatProperties *p)
    {
        p->optimalTilingFeatures = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        if (f == VK_FORMAT_R8G8B8A8_UNORM || f == VK_FORMAT_B8G8R8A8_UNORM)
            p->optimalTilingFeatures |= VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT;
        if (f == VK_FORMAT_D24_UNORM_S8_UINT)
            p->optimalTilingFeatures = 0; // Mali: no D24S8
        if (f == VK_FORMAT_BC1_RGBA_UNORM_BLOCK)
            p->optimalTilingFeatures = 0;
    }

    VkResult devExt(VkPhysicalDevice, const char *, uint32_t *n, VkExtensionProperties *e)
    {
        static const char *const names[] = {"VK_KHR_swapchain", "VK_KHR_driver_properties", "VK_EXT_device_fault", "VK_KHR_push_descriptor",
                                            "VK_ARM_rasterization_order_attachment_access"};
        *n = 5;
        if (e)
            for (int i = 0; i < 5; ++i)
            {
                std::strcpy(e[i].extensionName, names[i]);
                e[i].specVersion = 1;
            }
        return VK_SUCCESS;
    }

    VkResult instVersion(uint32_t *v)
    {
        *v = VK_API_VERSION_1_3;
        return VK_SUCCESS;
    }

    VkResult caps(VkPhysicalDevice, VkSurfaceKHR, VkSurfaceCapabilitiesKHR *c)
    {
        *c = {};
        c->minImageCount = 3;
        c->maxImageCount = 8;
        c->currentExtent = {1080, 2400};
        c->supportedTransforms = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR | VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR;
        c->currentTransform = VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR;
        c->supportedUsageFlags = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        return VK_SUCCESS;
    }
    VkResult sformats(VkPhysicalDevice, VkSurfaceKHR, uint32_t *n, VkSurfaceFormatKHR *f)
    {
        *n = 1;
        if (f)
            f[0] = {VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
        return VK_SUCCESS;
    }
    VkResult smodes(VkPhysicalDevice, VkSurfaceKHR, uint32_t *n, VkPresentModeKHR *m)
    {
        *n = 2;
        if (m)
        {
            m[0] = VK_PRESENT_MODE_FIFO_KHR;
            m[1] = VK_PRESENT_MODE_MAILBOX_KHR;
        }
        return VK_SUCCESS;
    }

    PFN_vkVoidFunction VKAPI_CALL gipa(VkInstance, const char *name)
    {
        struct Entry
        {
            const char *name;
            PFN_vkVoidFunction fn;
        };
#define E(n, f) {n, reinterpret_cast<PFN_vkVoidFunction>(f)}
        static const Entry table[] = {E("vkGetPhysicalDeviceProperties2", props2),
                                      E("vkGetPhysicalDeviceFeatures2", feat2),
                                      E("vkGetPhysicalDeviceMemoryProperties", mem),
                                      E("vkGetPhysicalDeviceQueueFamilyProperties", queues),
                                      E("vkGetPhysicalDeviceFormatProperties", format),
                                      E("vkEnumerateDeviceExtensionProperties", devExt),
                                      E("vkEnumerateInstanceVersion", instVersion),
                                      E("vkGetPhysicalDeviceSurfaceCapabilitiesKHR", caps),
                                      E("vkGetPhysicalDeviceSurfaceFormatsKHR", sformats),
                                      E("vkGetPhysicalDeviceSurfacePresentModesKHR", smodes)};
#undef E
        for (const Entry &e : table)
            if (std::strcmp(e.name, name) == 0)
                return e.fn;
        return nullptr;
    }
}

int main(int argc, char **argv)
{
    rhi::vkreport::Input in;
    in.instance = reinterpret_cast<VkInstance>(0x1);
    in.getInstanceProcAddr = gipa;
    in.physical = kDevice;
    in.surface = reinterpret_cast<VkSurfaceKHR>(0x2);
    in.enabledInstanceExtensions = {"VK_KHR_surface", "VK_KHR_android_surface"};
    in.enabledDeviceExtensions = {"VK_KHR_swapchain", "VK_KHR_push_descriptor"};
    in.choices = {{"push_descriptors", true}, {"depth_clamp", false}, {"dual_source_blend", false}};
    in.degraded = "no depth clamp: clipped instead; no dual-source blend";
    if (argc > 1)
        in.customDriver = argv[1];
    const rhi::DeviceReport r = rhi::vkreport::build(in);
    std::printf("%s\n-----\n%s", r.json.c_str(), r.summary.c_str());
    return 0;
}
