# Render hardware interface (rhi.h) and its backends. Only rhi/d3d11 sees D3D11 / DXGI, only rhi/vulkan sees Vulkan,
# only rhi/metal sees Metal (macOS, its only one).
# D3D11: Windows (its default). Vulkan: Linux (the only one there), opt-in on Windows to compare with D3D11 on the same
# machine. The null backend (SA_RHI=null) is always there: no GPU work, for bring-up and tests of the CPU side.
include(FetchContent)

if(WIN32 OR APPLE)  # macOS draws with Metal (rhi/metal, docs/MACOS.md)
    set(_sa_vulkan_default OFF)
else()
    set(_sa_vulkan_default ON)
endif()
option(SA_RHI_VULKAN "Build the Vulkan RHI backend" ${_sa_vulkan_default})
set(SA_RHI_D3D11 ${WIN32} CACHE INTERNAL "")
set(SA_RHI_METAL ${APPLE} CACHE INTERNAL "")

add_library(sa_rhi STATIC rhi.cpp present_log.cpp null/rhi_null.cpp)
target_include_directories(sa_rhi PUBLIC "${CMAKE_SOURCE_DIR}/src" PRIVATE "${SA_IMGUI_BACKENDS_DIR}")
target_link_libraries(sa_rhi PUBLIC imgui)

if(SA_RHI_D3D11)
    target_sources(sa_rhi PRIVATE d3d11/rhi_d3d11.cpp "${SA_IMGUI_BACKENDS_DIR}/imgui_impl_dx11.cpp")
    target_compile_definitions(sa_rhi PUBLIC SA_HAVE_D3D11=1)
    target_link_libraries(sa_rhi PRIVATE d3d11 dxgi d3dcompiler dxguid)
endif()

if(SA_RHI_METAL)
    # Objective-C++ with ARC; the MSL shaders are compiled by the device at run time (rhi_metal.mm)
    target_sources(sa_rhi PRIVATE metal/rhi_metal.mm)
    set_source_files_properties(metal/rhi_metal.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_compile_definitions(sa_rhi PUBLIC SA_HAVE_METAL=1)
    target_link_libraries(sa_rhi PRIVATE "-framework Metal" "-framework QuartzCore" "-framework Foundation")
    # [sa] MetalFX upscaling (docs/UPSCALING.md): weak, so the game still starts where the framework is missing; the
    # backend checks for its classes before use. [sa] IPADKBD: linked only when the SDK has it (the iOS 26.5 Simulator SDK
    # has no MetalFX.framework: its link failed); rhi_metal.mm builds without it (__has_include)
    find_library(SA_METALFX_FRAMEWORK MetalFX)
    if(SA_METALFX_FRAMEWORK)
        target_link_libraries(sa_rhi PRIVATE "-weak_framework MetalFX")
    else()
        message(STATUS "MetalFX: not in this SDK, the Metal backend is built without it")
    endif()
endif()

if(SA_RHI_VULKAN)
    # Headers, loader (volk: no link against libvulkan, no SDK needed) and allocator, all from source
    FetchContent_Declare(
        VulkanHeaders
        GIT_REPOSITORY "https://github.com/KhronosGroup/Vulkan-Headers.git"
        GIT_TAG "vulkan-sdk-1.4.350.1"
        GIT_SHALLOW TRUE
    )
    FetchContent_Declare(
        volk
        GIT_REPOSITORY "https://github.com/zeux/volk.git"
        GIT_TAG "vulkan-sdk-1.4.350.1"
        GIT_SHALLOW TRUE
        SOURCE_SUBDIR "no-cmake" # sources only: volk.c is built into sa_rhi below
    )
    FetchContent_Declare(
        VulkanMemoryAllocator
        GIT_REPOSITORY "https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator.git"
        GIT_TAG "v3.3.0"
        GIT_SHALLOW TRUE
        SOURCE_SUBDIR "no-cmake" # header only
    )
    FetchContent_MakeAvailable(VulkanHeaders volk VulkanMemoryAllocator)

    # Dear ImGui is drawn through the RHI (render/ui_renderer.cpp); the window's surface comes from the platform layer
    # (rhi::VulkanWindow)
    target_sources(sa_rhi PRIVATE vulkan/rhi_vulkan.cpp vulkan/device_report.cpp "${volk_SOURCE_DIR}/volk.c")
    target_include_directories(sa_rhi PRIVATE "${volk_SOURCE_DIR}" "${vulkanmemoryallocator_SOURCE_DIR}/include")
    target_compile_definitions(sa_rhi PUBLIC SA_HAVE_VULKAN=1 PRIVATE VK_NO_PROTOTYPES)
    target_link_libraries(sa_rhi PRIVATE Vulkan::Headers ${CMAKE_DL_LIBS})
    if(ANDROID) # [android] the frame rate strip's GPU time a frame (src/android/stats.cpp, in sa_platform)
        target_link_libraries(sa_rhi PRIVATE sa_platform)
    endif()

    # [android] Lossless Scaling frame generation (docs/ANDROID.md "Frame generation (LSFG)"): vulkan/lsfg is
    # GPL-3.0-or-later (lsfg/LICENSE.md). The shaders come from the user's own Lossless.dll at run
    # time (SA_LSFG_DLL), never from here. Android only for now: the present pacing is VK_GOOGLE_display_timing's.
    option(SA_LSFG "Lossless Scaling frame generation in the Vulkan present (GPL-3.0-or-later, Android; the player brings the Lossless.dll)" ${ANDROID})
    if(SA_LSFG)
        target_sources(sa_rhi PRIVATE vulkan/framegen.cpp vulkan/lsfg/lsfg_chain.c vulkan/lsfg/lsfg_dll.c vulkan/lsfg/lsfg_pacer.c
                                       vulkan/lsfg/lsfg_vk.c)
        target_compile_definitions(sa_rhi PRIVATE SA_LSFG=1 PUBLIC SA_HAVE_LSFG=1)
        target_link_libraries(sa_rhi PRIVATE m)
        message(STATUS "Vulkan: LSFG frame generation built in (SA_LSFG)")
    endif()

    # [sa] NVIDIA DLSS Super Resolution through Streamline (docs/UPSCALING.md "DLSS"): Windows + Vulkan only, off by default.
    # The SDK is NVIDIA's (MIT for Streamline's own code; the DLSS DLL under the NVIDIA RTX SDKs licence): never in git,
    # fetched by `python tools/deps.py streamline` into deps-nvidia/streamline. Only its headers are compiled in; the DLLs are
    # loaded at run time (no import library) and copied next to sa.exe (sa_streamline_copy_dlls, top-level CMakeLists.txt).
    option(SA_STREAMLINE "DLSS through NVIDIA Streamline (Windows, Vulkan; tools/deps.py streamline)" OFF)
    set(SA_STREAMLINE_DIR "${CMAKE_SOURCE_DIR}/deps-nvidia/streamline" CACHE PATH "The unpacked Streamline SDK (tools/deps.py streamline)")
    if(SA_STREAMLINE AND WIN32)
        if(NOT EXISTS "${SA_STREAMLINE_DIR}/include/sl.h")
            message(FATAL_ERROR "SA_STREAMLINE: no Streamline SDK in ${SA_STREAMLINE_DIR} (run: python tools/deps.py streamline)")
        endif()
        target_sources(sa_rhi PRIVATE vulkan/streamline_vk.cpp)
        target_include_directories(sa_rhi PRIVATE "${SA_STREAMLINE_DIR}/include")
        target_compile_definitions(sa_rhi PRIVATE SA_STREAMLINE=1 PUBLIC SA_HAVE_STREAMLINE=1)
        target_link_libraries(sa_rhi PRIVATE wintrust crypt32) # nvngx_dlss.dll's code signature (streamline_vk.cpp signedByNvidia)
        # [sa] P3: DLSS Frame Generation's (DLSS-G, Reflex, PCL); loaded only when frame generation is chosen at the start
        set(SA_STREAMLINE_DLLS sl.interposer.dll sl.common.dll sl.dlss.dll nvngx_dlss.dll
            sl.dlss_g.dll nvngx_dlssg.dll sl.reflex.dll sl.pcl.dll NvLowLatencyVk.dll)
        set(SA_STREAMLINE_BIN "${SA_STREAMLINE_DIR}/bin/x64" CACHE INTERNAL "")
        set(SA_STREAMLINE_DLLS "${SA_STREAMLINE_DLLS}" CACHE INTERNAL "")
        message(STATUS "Vulkan: DLSS through Streamline built in (SA_STREAMLINE, ${SA_STREAMLINE_DIR})")
    elseif(SA_STREAMLINE)
        message(STATUS "Vulkan: SA_STREAMLINE is Windows only: ignored")
    endif()
endif()
if(NOT SA_STREAMLINE OR NOT WIN32 OR NOT SA_RHI_VULKAN)
    unset(SA_STREAMLINE_DLLS CACHE)
endif()
