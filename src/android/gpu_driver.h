// [android] Custom GPU drivers on Qualcomm Adreno phones (docs/ANDROID.md "Custom GPU driver"), as the Switch / PS2
// emulators do: a driver package the player imported in the launcher (Mesa Turnip or a Qualcomm build: meta.json and
// the driver's .so) is loaded through libadrenotools (BSD-2-Clause, fetched at a pinned commit by tools/android.py;
// SA_HAVE_ADRENOTOOLS) instead of the system's Vulkan driver. SAActivity sets, for the game's process:
//
//   SA_GPU_DRIVER_DIR   files/gpu_drivers/<id>/ (the app's private folder: the linker refuses shared storage)
//   SA_GPU_DRIVER_LIB   the package's libraryName
//   SA_GPU_HOOK_DIR     the APK's native library folder (libadrenotools' hook libraries)
//   SA_GPU_TMP_DIR      a writable cache folder
//
// None set, or a build without libadrenotools: the system driver, loaded by volk as before.
#pragma once

#include <cstdint>
#include <string>

namespace sa_android
{
    // vkGetInstanceProcAddr of the custom driver (a PFN_vkGetInstanceProcAddr), or null: no custom driver chosen, or
    // it could not be loaded (then the system's driver is used, the reason is logged and written to
    // files/logs/driver_fallback.txt for the launcher). Loaded once.
    void *customVulkanLoader();
    bool customDriverActive();
    // "Mesa Turnip ..." from the env's package, or "system driver"
    std::string driverDescription();
    // A VkSurfaceKHR for `nativeWindow` (ANativeWindow *) on `instance` with the custom driver's own entry points (SDL
    // would call the system loader's with an instance it doesn't know).
    bool createCustomSurface(void *instance, void *nativeWindow, uint64_t *surface);
}
