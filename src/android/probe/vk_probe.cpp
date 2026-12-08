// [android] The launcher's device check, native half (libsaprobe.so; docs/ANDROID.md "Device support"). Run by
// ProbeService in a process of its own (":probe"), so a GPU driver that crashes while being asked takes down only that
// process, never the launcher. It loads Vulkan the way the game will (the system's libvulkan.so, or the chosen custom
// driver through libadrenotools), makes an instance and lists, for each GPU, what the Vulkan renderer
// (src/rhi/vulkan/rhi_vulkan.cpp) needs and uses: the API version, the extensions, the features, a graphics queue. No
// window, no device: nothing is drawn. The verdict is Java's (DeviceCheck.java); this only reports, as JSON.
//
// Nothing personal is read: GPU and driver names and versions, numbers.
#include <jni.h>

#define VK_NO_PROTOTYPES 1
#include <vulkan/vulkan.h>

#include <dlfcn.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#if defined(SA_HAVE_ADRENOTOOLS)
#include <adrenotools/driver.h>
#endif

namespace
{
    std::string quoted(const std::string &s)
    {
        std::string out = "\"";
        for (char c : s)
        {
            if (c == '"' || c == '\\')
                out += '\\', out += c;
            else if (static_cast<unsigned char>(c) < 0x20)
            {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                out += buf;
            }
            else
                out += c;
        }
        return out + "\"";
    }

    std::string str(JNIEnv *env, jstring s)
    {
        if (!s)
            return {};
        const char *c = env->GetStringUTFChars(s, nullptr);
        std::string out = c ? c : "";
        if (c)
            env->ReleaseStringUTFChars(s, c);
        return out;
    }

    std::string version(uint32_t v)
    {
        return std::to_string(VK_API_VERSION_MAJOR(v)) + "." + std::to_string(VK_API_VERSION_MINOR(v)) + "." +
               std::to_string(VK_API_VERSION_PATCH(v));
    }

    // The renderer's extensions (rhi_vulkan.cpp createInstance / createDevice) and the ones worth knowing about
    const char *const kDeviceExtensions[] = {
        "VK_KHR_swapchain",                // required (a window)
        "VK_KHR_push_descriptor",          // optional: descriptor sets without it (slower)
        "VK_KHR_calibrated_timestamps",    // optional: the input delay stat
        "VK_GOOGLE_display_timing",        // optional: frame generation's pacing
        "VK_KHR_dynamic_rendering",        // core in 1.3 (listed for drivers older than 1.3)
        "VK_KHR_synchronization2",         // core in 1.3
        "VK_EXT_shader_demote_to_helper_invocation", // core in 1.3
    };
    const char *const kInstanceExtensions[] = {"VK_KHR_surface", "VK_KHR_android_surface"};

    std::string run(const std::string &driverDir, const std::string &driverLib, const std::string &hookDir, const std::string &tmpDir)
    {
        std::string out = "{";
        void *lib = nullptr;
        std::string loader = "system";
        if (!driverLib.empty())
        {
#if defined(SA_HAVE_ADRENOTOOLS)
            std::string dir = driverDir;
            if (!dir.empty() && dir.back() != '/')
                dir += '/';
            lib = adrenotools_open_libvulkan(RTLD_NOW | RTLD_LOCAL, ADRENOTOOLS_DRIVER_CUSTOM, tmpDir.empty() ? nullptr : tmpDir.c_str(),
                                             hookDir.c_str(), dir.c_str(), driverLib.c_str(), nullptr, nullptr);
            loader = "custom";
            if (!lib)
                return out + "\"loader\":\"custom\",\"error\":" + quoted("libadrenotools could not load " + driverLib) + "}";
#else
            (void)driverDir, (void)hookDir, (void)tmpDir;
            return out + "\"loader\":\"custom\",\"error\":\"this build has no custom driver support\"}";
#endif
        }
        if (!lib)
            lib = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
        out += "\"loader\":" + quoted(loader);
        if (!lib)
            return out + ",\"error\":\"no Vulkan library (libvulkan.so) on this phone\"}";
        auto gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(lib, "vkGetInstanceProcAddr"));
        if (!gipa)
            return out + ",\"error\":\"the Vulkan library has no vkGetInstanceProcAddr\"}";
        auto enumVersion = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(gipa(nullptr, "vkEnumerateInstanceVersion"));
        uint32_t loaderVersion = VK_API_VERSION_1_0;
        if (enumVersion)
            enumVersion(&loaderVersion);
        out += ",\"loaderVersion\":" + std::to_string(loaderVersion) + ",\"loaderVersionText\":" + quoted(version(loaderVersion));

        auto enumInstExt = reinterpret_cast<PFN_vkEnumerateInstanceExtensionProperties>(
            gipa(nullptr, "vkEnumerateInstanceExtensionProperties"));
        std::vector<VkExtensionProperties> instExts;
        if (enumInstExt)
        {
            uint32_t n = 0;
            enumInstExt(nullptr, &n, nullptr);
            instExts.resize(n);
            enumInstExt(nullptr, &n, instExts.data());
            instExts.resize(n);
        }
        out += ",\"instanceExtensions\":[";
        bool first = true;
        for (const char *want : kInstanceExtensions)
            for (const VkExtensionProperties &e : instExts)
                if (std::strcmp(e.extensionName, want) == 0)
                {
                    out += (first ? "" : ",") + quoted(want);
                    first = false;
                }
        out += "]";

        auto createInstance = reinterpret_cast<PFN_vkCreateInstance>(gipa(nullptr, "vkCreateInstance"));
        if (!createInstance)
            return out + ",\"error\":\"no vkCreateInstance\"}";
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.pApplicationName = "device check";
        app.apiVersion = loaderVersion >= VK_API_VERSION_1_3 ? VK_API_VERSION_1_3 : loaderVersion;
        VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        ci.pApplicationInfo = &app;
        VkInstance instance = VK_NULL_HANDLE;
        const VkResult r = createInstance(&ci, nullptr, &instance);
        if (r != VK_SUCCESS)
            return out + ",\"error\":" + quoted("vkCreateInstance failed (" + std::to_string(static_cast<int>(r)) + ")") + "}";

#define SA_PROC(name) auto name = reinterpret_cast<PFN_##name>(gipa(instance, #name))
        SA_PROC(vkDestroyInstance);
        SA_PROC(vkEnumeratePhysicalDevices);
        SA_PROC(vkGetPhysicalDeviceProperties);
        SA_PROC(vkGetPhysicalDeviceProperties2);
        SA_PROC(vkGetPhysicalDeviceFeatures);
        SA_PROC(vkGetPhysicalDeviceFeatures2);
        SA_PROC(vkEnumerateDeviceExtensionProperties);
        SA_PROC(vkGetPhysicalDeviceQueueFamilyProperties);
        SA_PROC(vkGetPhysicalDeviceMemoryProperties);
        SA_PROC(vkGetPhysicalDeviceFormatProperties);
#undef SA_PROC
        uint32_t count = 0;
        if (vkEnumeratePhysicalDevices)
            vkEnumeratePhysicalDevices(instance, &count, nullptr);
        std::vector<VkPhysicalDevice> devices(count);
        if (count)
            vkEnumeratePhysicalDevices(instance, &count, devices.data());
        out += ",\"gpus\":[";
        for (uint32_t i = 0; i < count; ++i)
        {
            VkPhysicalDevice d = devices[i];
            VkPhysicalDeviceProperties p{};
            vkGetPhysicalDeviceProperties(d, &p);
            out += std::string(i ? "," : "") + "{\"name\":" + quoted(p.deviceName) + ",\"vendorId\":" + std::to_string(p.vendorID) +
                   ",\"deviceId\":" + std::to_string(p.deviceID) + ",\"type\":" + std::to_string(static_cast<int>(p.deviceType)) +
                   ",\"apiVersion\":" + std::to_string(p.apiVersion) + ",\"apiVersionText\":" + quoted(version(p.apiVersion)) +
                   ",\"driverVersion\":" + std::to_string(p.driverVersion);
            // the driver's own name and version string (Vulkan 1.2 / VK_KHR_driver_properties)
            if (p.apiVersion >= VK_API_VERSION_1_2 && vkGetPhysicalDeviceProperties2)
            {
                VkPhysicalDeviceDriverProperties driver{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
                VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
                p2.pNext = &driver;
                vkGetPhysicalDeviceProperties2(d, &p2);
                out += ",\"driverId\":" + std::to_string(static_cast<int>(driver.driverID)) + ",\"driverName\":" +
                       quoted(driver.driverName) + ",\"driverInfo\":" + quoted(driver.driverInfo);
            }
            uint32_t n = 0;
            vkEnumerateDeviceExtensionProperties(d, nullptr, &n, nullptr);
            std::vector<VkExtensionProperties> exts(n);
            vkEnumerateDeviceExtensionProperties(d, nullptr, &n, exts.data());
            exts.resize(n);
            out += ",\"extensionCount\":" + std::to_string(n) + ",\"extensions\":[";
            bool firstExt = true;
            for (const char *want : kDeviceExtensions)
                for (const VkExtensionProperties &e : exts)
                    if (std::strcmp(e.extensionName, want) == 0)
                    {
                        out += (firstExt ? "" : ",") + quoted(want);
                        firstExt = false;
                    }
            out += "]";
            // features: Vulkan 1.0's always; 1.3's (dynamic rendering, synchronization2, demote) when the GPU has 1.3
            VkPhysicalDeviceFeatures f{};
            vkGetPhysicalDeviceFeatures(d, &f);
            VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
            const bool has13 = p.apiVersion >= VK_API_VERSION_1_3 && vkGetPhysicalDeviceFeatures2;
            if (has13)
            {
                VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
                f2.pNext = &f13;
                vkGetPhysicalDeviceFeatures2(d, &f2);
            }
            auto b = [](VkBool32 v) { return v ? "true" : "false"; };
            out += std::string(",\"features\":{") + "\"dualSrcBlend\":" + b(f.dualSrcBlend) + ",\"depthClamp\":" + b(f.depthClamp) +
                   ",\"shaderClipDistance\":" + b(f.shaderClipDistance) + ",\"samplerAnisotropy\":" + b(f.samplerAnisotropy) +
                   ",\"textureCompressionBC\":" + b(f.textureCompressionBC);
            if (has13)
                out += std::string(",\"dynamicRendering\":") + b(f13.dynamicRendering) + ",\"synchronization2\":" +
                       b(f13.synchronization2) + ",\"shaderDemoteToHelperInvocation\":" + b(f13.shaderDemoteToHelperInvocation);
            // the renderer's depth buffer: D32F, drawn into and read back (rhi_vulkan.cpp Format::D32F)
            if (vkGetPhysicalDeviceFormatProperties)
            {
                VkFormatProperties depth{};
                vkGetPhysicalDeviceFormatProperties(d, VK_FORMAT_D32_SFLOAT, &depth);
                constexpr VkFormatFeatureFlags need = VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
                out += std::string(",\"depthD32\":") + b((depth.optimalTilingFeatures & need) == need);
            }
            out += "}";
            vkGetPhysicalDeviceQueueFamilyProperties(d, &n, nullptr);
            std::vector<VkQueueFamilyProperties> families(n);
            vkGetPhysicalDeviceQueueFamilyProperties(d, &n, families.data());
            bool graphics = false;
            for (uint32_t k = 0; k < n; ++k)
                graphics = graphics || (families[k].queueFlags & VK_QUEUE_GRAPHICS_BIT);
            out += std::string(",\"graphicsQueue\":") + (graphics ? "true" : "false");
            VkPhysicalDeviceMemoryProperties mem{};
            vkGetPhysicalDeviceMemoryProperties(d, &mem);
            uint64_t local = 0;
            for (uint32_t k = 0; k < mem.memoryHeapCount; ++k)
                if (mem.memoryHeaps[k].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
                    local += mem.memoryHeaps[k].size;
            out += ",\"deviceLocalMb\":" + std::to_string(local >> 20) + "}";
        }
        out += "]";
        if (vkDestroyInstance)
            vkDestroyInstance(instance, nullptr);
        return out + "}";
    }
}

extern "C" JNIEXPORT jstring JNICALL Java_io_github_batinium_sarecomp_ProbeService_nativeProbe(JNIEnv *env, jclass, jstring driverDir,
                                                                                             jstring driverLib, jstring hookDir,
                                                                                             jstring tmpDir)
{
    const std::string json = run(str(env, driverDir), str(env, driverLib), str(env, hookDir), str(env, tmpDir));
    return env->NewStringUTF(json.c_str());
}

extern "C" JNIEXPORT jboolean JNICALL Java_io_github_batinium_sarecomp_ProbeService_nativeHasAdrenotools(JNIEnv *, jclass)
{
#if defined(SA_HAVE_ADRENOTOOLS)
    return JNI_TRUE;
#else
    return JNI_FALSE;
#endif
}
