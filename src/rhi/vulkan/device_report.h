// [sa] The Vulkan device report (docs/DEBUGGING.md "device.json"): everything a tester's log needs to debug a GPU nobody
// here owns (Arm Mali, Imagination PowerVR, Samsung Xclipse, Qualcomm Adreno on other drivers) - the vendor / device ids, the
// driver (version, driverID, driverName / driverInfo from VK_KHR_driver_properties, conformance), the API version, every
// feature the game cares about, the limits that differ between drivers, the memory heaps and types, the queue families, how the
// formats the game uses are supported, the instance and device extensions, the surface's capabilities and what the game
// enabled and worked around. No serial number, no account, no path: a GPU's description and nothing else.
//
// Self-contained: it loads its own entry points through vkGetInstanceProcAddr (the backend's loader, volk, is not needed),
// so the NDK's headers are enough to compile it (tools/device_report_check.py).
#pragma once

#include "rhi/rhi.h"

#include <vulkan/vulkan.h>

#include <string>
#include <utility>
#include <vector>

namespace rhi::vkreport
{
    struct Input
    {
        VkInstance instance = VK_NULL_HANDLE;
        PFN_vkGetInstanceProcAddr getInstanceProcAddr = nullptr;
        VkPhysicalDevice physical = VK_NULL_HANDLE;
        VkSurfaceKHR surface = VK_NULL_HANDLE; // none: the surface part is left out (offscreen runs)
        uint32_t queueFamily = 0;
        std::vector<std::string> enabledInstanceExtensions, enabledDeviceExtensions;
        // what the backend decided: "push_descriptors" -> true ...
        std::vector<std::pair<std::string, bool>> choices;
        std::string degraded;     // what it works around, in words
        std::string customDriver; // the custom GPU driver the player chose ("" = the system's)
    };

    // Never throws; a part that fails is left out and said so in "problems".
    DeviceReport build(const Input &in);
}
