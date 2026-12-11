// [sa] NVIDIA Streamline on the Vulkan backend: DLSS Super Resolution (docs/UPSCALING.md "DLSS"). Windows only, built with
// the CMake option SA_STREAMLINE (off by default); compiled only then. Nothing of it runs or is loaded unless the device is
// made with DeviceDesc::streamline (DLSS chosen at the start, or SA_DLSS_PRELOAD=1): the default run never opens a DLL of
// NVIDIA's. Streamline's headers stay in streamline_vk.cpp; the backend (rhi_vulkan.cpp) sees only this.
//
// Order (the SDK's manual-hooking guide): load() before any Vulkan call (sl.interposer.dll next to sa.exe, its NVIDIA
// signature, slInit for Vulkan with manual hooking); volk keeps the system's Vulkan loader (the interposer's create proxies
// would set Streamline up a second time; DLSS Super Resolution needs none of its hooks); the instance and
// the device get what DLSS asks for (instanceExtensions / deviceRequirements); deviceMade() after vkCreateDevice
// (slSetVulkanInfo, then whether DLSS runs on that GPU and driver); createDlss() per input / output size; deviceGone()
// before the device is destroyed (slShutdown).
#pragma once

#include "rhi/rhi.h"

#include <volk.h>

#include <memory>
#include <string>
#include <vector>

namespace rhi::slvk
{
    // Loads and initialises Streamline once per process: the interposer's vkGetInstanceProcAddr (for the hooked calls, unused
    // by DLSS Super Resolution), or null with `why` (no DLL,
    // a signature that is not NVIDIA's, slInit failed): nothing stays loaded then. Later calls return the first result.
    PFN_vkGetInstanceProcAddr load(std::string &why);
    bool loaded();
    // Why DLSS cannot run in this process (empty: it can, once deviceMade said so).
    std::string why();

    // What DLSS needs from the instance (before vkCreateInstance) and the device (before vkCreateDevice), added to `exts`
    // (no duplicates) and to the 1.2 / 1.3 features (only those the GPU has). False: the GPU lacks an extension DLSS needs
    // (why() says which); the device is then made without them.
    void instanceExtensions(std::vector<const char *> &exts);
    bool deviceRequirements(VkPhysicalDevice physical, std::vector<const char *> &exts, VkPhysicalDeviceVulkan12Features &f12,
                            VkPhysicalDeviceVulkan13Features &f13);
    // After vkCreateDevice: slSetVulkanInfo (the game's one graphics queue), then slIsFeatureSupported for this GPU.
    void deviceMade(VkInstance instance, VkPhysicalDevice physical, VkDevice device, uint32_t queueFamily);
    // The interposer's vkQueuePresentKHR (manual hooking: Streamline's per-frame bookkeeping runs in it, "presentCommon"); null
    // without Streamline. Hidden runs draw off-screen and never present: Streamline logs that it saw no present, once.
    PFN_vkQueuePresentKHR presentProxy();
    // Before vkDestroyDevice (the GPU idle): slShutdown.
    void deviceGone();

    // One image as Streamline's Vulkan tags need it (all mandatory: image, view, memory, layout at use, size, format, usage).
    struct Image
    {
        VkImage image = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
        uint32_t width = 0, height = 0;
        VkFormat format = VK_FORMAT_UNDEFINED;
        VkImageUsageFlags usage = 0;
        VkImageCreateFlags flags = 0;
    };

    // What the DLSS upscaler needs from the backend (VulkanDevice).
    class Host
    {
    public:
        virtual ~Host() = default;
        // the frame's command buffer, outside any rendering (between passes)
        virtual VkCommandBuffer slCommands() = 0;
        // `t` moved into `layout` in that command buffer, and described; false: not a texture of this device
        virtual bool slImage(Texture &t, VkImageLayout layout, Image &out) = 0;
        // `t` back into its resting layout
        virtual void slRestore(Texture &t) = 0;
        // an RGBA8 texture that a compute pass writes (storage) and the presenter samples
        virtual std::unique_ptr<Texture> slStorageTexture(uint32_t width, uint32_t height, const char *name) = 0;
        // Streamline recorded its own pipeline and descriptors: the next draw binds everything again
        virtual void slStateLost() = 0;
        // the GPU idle (before slFreeResources)
        virtual void slWaitIdle() = 0;
    };

    // DLSS for one input / output size (desc), or null with `why`. Only after deviceMade said DLSS runs here.
    std::unique_ptr<Upscaler> createDlss(Host &host, const UpscalerDesc &desc, std::string &why);

    // ---- [sa] P3: DLSS Frame Generation (docs/UPSCALING.md "DLSS Frame Generation"). Off unless asked for before load() -----
    // Before load(): `multiplier` 2..4 also loads DLSS-G, Reflex and PCL (sl.dlss_g.dll, nvngx_dlssg.dll, sl.reflex.dll,
    // sl.pcl.dll, NvLowLatencyVk.dll next to sa.exe); 0 (the default): only DLSS Super Resolution, as before. `offscreen`: no
    // swapchain (hidden runs), so frame generation stays off with a why.
    // [sa] `preload`: DLSS-G is loaded although `multiplier` is 0 (SA_FG_PRELOAD=1), so the multiplier can be switched while playing.
    void requestFrameGen(int multiplier, bool offscreen, bool preload = false);
    // [sa] Reflex as its own feature: before load(), `mode` 1 / 2 (On / On + Boost) loads Reflex and PCL (sl.reflex.dll, sl.pcl.dll,
    // NvLowLatencyVk.dll) with DLSS Super Resolution alone; 0: not loaded unless frame generation needs it. After deviceMade:
    // latencyReady() says Reflex runs on this GPU.
    void requestReflex(int mode, bool offscreen);
    bool latencyReady();
    // live: the user's mode (0 Off, 1 On, 2 On + Boost); frame generation forces at least On
    void reflexSetMode(int mode);
    // the base frame rate guard pauses frame generation (DLSS-G mode off) without changing the multiplier or the swapchain
    void fgSetHold(bool hold);
    // The game thread's markers (rhi::LatencyMark): frame start (a new frame token, slReflexSleep, simulation start), the input
    // sample, frame end (simulation end). The device's thread claims the oldest started frame's token for its render submit /
    // present markers, so one token covers one real frame across the threads. SA_REFLEX_THREADS=0: all of them from the device's
    // thread as before (frameBegin).
    void gameThreadMark(LatencyMark mark);
    // Frame generation is switched on (multiplier 2..4 and DLSS-G ready): the swapchain must present immediate (no V-sync on Vulkan)
    bool frameGenActive();
    // DLSS-G was loaded and runs on this device (after deviceMade)
    bool frameGenReady();
    // The extra queues DLSS-G asks for (added to vkCreateDevice by the backend; 0 without DLSS-G)
    void extraQueues(uint32_t &graphics, uint32_t &compute);
    // Where the backend made them: SL's graphics queues start at graphicsStart in queueFamily, its compute queues at
    // computeStart in computeFamily (before deviceMade)
    void setQueues(uint32_t computeFamily, uint32_t computeStart, uint32_t graphicsStart);
    // The interposer's swapchain / present proxies (manual hooking: DLSS-G intercepts them); false without DLSS-G
    struct SwapchainHooks
    {
        PFN_vkCreateSwapchainKHR create = nullptr;
        PFN_vkDestroySwapchainKHR destroy = nullptr;
        PFN_vkGetSwapchainImagesKHR images = nullptr;
        PFN_vkAcquireNextImageKHR acquire = nullptr;
        PFN_vkQueuePresentKHR present = nullptr;
        PFN_vkDeviceWaitIdle waitIdle = nullptr;
    };
    bool swapchainHooks(VkDevice device, SwapchainHooks &out);
    // The window's surface made through the interposer's vkCreateWin32SurfaceKHR (DLSS-G maps the swapchain to its window
    // there); false without DLSS-G loaded (the platform makes the surface as before)
    bool makeWindowSurface(VkInstance instance, void *hwnd, VkSurfaceKHR &out);
    // Per presented frame, main thread. frameBegin: (SA_REFLEX_THREADS=0 only) a new frame token, Reflex's sleep (its frame limit),
    // simulation start; otherwise the game thread's latencyMark(FrameStart) did that and the device claims the token it made.
    void frameBegin();
    // Before the frame's last submit: the inputs tagged for DLSS-G (null `in.depth`: none this frame, generation paused),
    // constants, options; the PCL markers around submit and present.
    void frameGenTags(Host &host, const FrameGenInputs *in);
    enum class Mark { SubmitEnd, PresentStart, PresentEnd };
    void mark(Mark m);
    // live: 0 off, 2..4 (clamped to what the GPU can); the real frames' limit for Reflex (0: none)
    void setFrameGenMultiplier(int multiplier);
    void fgSetFrameLimitUs(uint32_t us);
    FrameGenStatus fgStatus();
}
