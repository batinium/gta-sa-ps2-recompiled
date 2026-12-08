// [android] See gpu_driver.h.
#include "android/gpu_driver.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#define VK_USE_PLATFORM_ANDROID_KHR 1
#include <vulkan/vulkan.h> // the NDK's headers: this file only needs the types

#include <cstdio>
#include <cstdlib>
#include <dlfcn.h>
#include <mutex>

#if defined(SA_HAVE_ADRENOTOOLS)
#include <adrenotools/driver.h>
#endif

namespace sa_android
{
    namespace
    {
        std::once_flag g_once;
        PFN_vkGetInstanceProcAddr g_gipa = nullptr;

        void noteFallback(const std::string &why)
        {
            std::fprintf(stderr, "[android] custom GPU driver not used: %s; the system driver instead\n", why.c_str());
            const char *app = sa_env::nonEmpty("SA_APP_DIR");
            if (!app)
                return;
            if (std::FILE *f = std::fopen((std::string(app) + "/logs/driver_fallback.txt").c_str(), "w"))
            {
                std::fprintf(f, "%s\n", why.c_str());
                std::fclose(f);
            }
        }

        void load()
        {
            const char *dir = sa_env::nonEmpty("SA_GPU_DRIVER_DIR"), *lib = sa_env::nonEmpty("SA_GPU_DRIVER_LIB");
            if (!dir || !lib)
                return;
            // SA_GPU_DRIVER_OFF=1 (files/env.txt): the system driver for this start whatever the launcher chose, a tester's way
            // back when a chosen driver breaks the game (docs/DEBUGGING.md)
            if (sa_env::nonZero("SA_GPU_DRIVER_OFF"))
            {
                noteFallback("SA_GPU_DRIVER_OFF is set");
                return;
            }
#if defined(SA_HAVE_ADRENOTOOLS)
            std::string folder = dir;
            if (folder.back() != '/')
                folder += '/'; // libadrenotools joins the folder and the name as they are
            const char *hooks = sa_env::nonEmpty("SA_GPU_HOOK_DIR"), *tmp = sa_env::nonEmpty("SA_GPU_TMP_DIR");
            if (!hooks)
            {
                noteFallback("no hook library folder (SA_GPU_HOOK_DIR)");
                return;
            }
            dlerror();
            void *handle = adrenotools_open_libvulkan(RTLD_NOW | RTLD_LOCAL, ADRENOTOOLS_DRIVER_CUSTOM, tmp, hooks, folder.c_str(),
                                                      lib, nullptr, nullptr);
            if (!handle)
            {
                const char *e = dlerror();
                noteFallback(std::string("libadrenotools could not load ") + lib + (e ? std::string(": ") + e : std::string()));
                return;
            }
            g_gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(handle, "vkGetInstanceProcAddr"));
            if (!g_gipa)
            {
                noteFallback(std::string(lib) + " has no vkGetInstanceProcAddr");
                return;
            }
            std::fprintf(stderr, "[android] custom GPU driver %s%s loaded through libadrenotools\n", folder.c_str(), lib);
#else
            noteFallback("this build has no custom driver support (built without libadrenotools)");
#endif
        }
    }

    void *customVulkanLoader()
    {
        std::call_once(g_once, load);
        return reinterpret_cast<void *>(g_gipa);
    }

    bool customDriverActive() { return customVulkanLoader() != nullptr; }

    std::string driverDescription()
    {
        if (!customDriverActive())
            return "system driver";
        const char *name = sa_env::nonEmpty("SA_GPU_DRIVER_NAME");
        return std::string("custom driver ") + (name ? name : sa_env::nonEmpty("SA_GPU_DRIVER_LIB"));
    }

    bool createCustomSurface(void *instance, void *nativeWindow, uint64_t *surface)
    {
        if (!g_gipa || !instance || !nativeWindow)
            return false;
        auto create = reinterpret_cast<PFN_vkCreateAndroidSurfaceKHR>(
            g_gipa(static_cast<VkInstance>(instance), "vkCreateAndroidSurfaceKHR"));
        if (!create)
            return false;
        VkAndroidSurfaceCreateInfoKHR ci{VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR};
        ci.window = static_cast<ANativeWindow *>(nativeWindow);
        VkSurfaceKHR made = VK_NULL_HANDLE;
        const VkResult r = create(static_cast<VkInstance>(instance), &ci, nullptr, &made);
        if (r != VK_SUCCESS)
        {
            std::fprintf(stderr, "[android] vkCreateAndroidSurfaceKHR (custom driver): %d\n", static_cast<int>(r));
            return false;
        }
        *surface = reinterpret_cast<uint64_t>(made);
        return true;
    }
}
