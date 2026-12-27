# Host platform layer (docs/NATIVE_RENDERER.md): SDL3 window / input / audio and the Dear ImGui context with its
# input backend. The runtime links it (with src/render) through ps2_host_backend (PS2X_HOST_PLATFORM_TARGET).
include(FetchContent)
include("${CMAKE_CURRENT_SOURCE_DIR}/../../tools/quoted_commands.cmake")

set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
# Linux: XTest only serves SDL's global mouse warp (the game captures the mouse through XInput2's relative motion);
# off, so the build needs one package less (SDL stops at a missing one it was asked for)
set(SDL_X11_XTEST OFF CACHE BOOL "" FORCE)
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(SA_FETCH_ONLY)  # only Linux' Wayland code is written by such a command
endif()
FetchContent_Declare(
    SDL3
    GIT_REPOSITORY "https://github.com/libsdl-org/SDL.git"
    GIT_TAG "release-3.4.18"
    GIT_SHALLOW TRUE
    GIT_PROGRESS TRUE
    ${SA_FETCH_ONLY}
)
FetchContent_MakeAvailable(SDL3)
set(sdl3_places [[ARGS client-header "${_XML}" "${_WAYLAND_PROT_H_CODE}"]]
                [[ARGS "${_CODE_MODE}" "${_XML}" "${_WAYLAND_PROT_C_CODE}"]])
sa_add_quoted(sdl3 cmake/sdlchecks.cmake sdl3_places)

# Same version the runtime's debug panel was written against; the runtime reuses this target.
FetchContent_Declare(
    imgui
    GIT_REPOSITORY "https://github.com/ocornut/imgui.git"
    GIT_TAG "v1.92.7-docking"
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(imgui)
add_library(imgui STATIC
    "${imgui_SOURCE_DIR}/imgui.cpp"
    "${imgui_SOURCE_DIR}/imgui_draw.cpp"
    "${imgui_SOURCE_DIR}/imgui_tables.cpp"
    "${imgui_SOURCE_DIR}/imgui_widgets.cpp"
    "${imgui_SOURCE_DIR}/imgui_demo.cpp"
)
target_include_directories(imgui PUBLIC "${imgui_SOURCE_DIR}")
set(SA_IMGUI_BACKENDS_DIR "${imgui_SOURCE_DIR}/backends" CACHE INTERNAL "")

# zlib for compressed screenshots (writePng); only the static library is built for us.
set(ZLIB_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    zlib
    GIT_REPOSITORY "https://github.com/madler/zlib.git"
    GIT_TAG "v1.3.1"
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(zlib)

# The touch controls (docs/PLATFORM_RULES.md): one implementation for every platform; their layout (layouts/default.json)
# is compiled in as a string.
set(_sa_touch_json "${CMAKE_CURRENT_SOURCE_DIR}/touch/layouts/default.json")
if(SA_TOUCH_LAYOUT_FILE) # another game's buttons (games/<name>/game.cmake)
    set(_sa_touch_json "${SA_TOUCH_LAYOUT_FILE}")
endif()
set(_sa_touch_inc "${CMAKE_CURRENT_BINARY_DIR}/touch_gen/touch_layout_default.inc")
add_custom_command(OUTPUT "${_sa_touch_inc}"
                   COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/touch_gen"
                   COMMAND "${CMAKE_COMMAND}" "-DIN=${_sa_touch_json}" "-DOUT=${_sa_touch_inc}"
                           -P "${CMAKE_CURRENT_SOURCE_DIR}/touch/embed_layout.cmake"
                   DEPENDS "${_sa_touch_json}" "${CMAKE_CURRENT_SOURCE_DIR}/touch/embed_layout.cmake"
                   COMMENT "Embedding the touch controls' layout" VERBATIM)

# [sa] TOUCHICONS: the buttons' action icons (touch/icons/*.svg), compiled in the same way.
file(GLOB _sa_touch_svgs CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/touch/icons/*.svg")
set(_sa_icons_inc "${CMAKE_CURRENT_BINARY_DIR}/touch_gen/touch_icons.inc")
add_custom_command(OUTPUT "${_sa_icons_inc}"
                   COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/touch_gen"
                   COMMAND "${CMAKE_COMMAND}" "-DIN=${CMAKE_CURRENT_SOURCE_DIR}/touch/icons" "-DOUT=${_sa_icons_inc}"
                           -P "${CMAKE_CURRENT_SOURCE_DIR}/touch/embed_icons.cmake"
                   DEPENDS ${_sa_touch_svgs} "${CMAKE_CURRENT_SOURCE_DIR}/touch/embed_icons.cmake"
                   COMMENT "Embedding the touch controls' icons" VERBATIM)

# The overlay UI's font (ui_font.h): Inter (SIL Open Font License 1.1, THIRD_PARTY_NOTICES.md), compiled in as bytes.
set(_sa_ui_font "${CMAKE_SOURCE_DIR}/launcher/fonts/Inter-Regular.ttf")
set(_sa_ui_font_inc "${CMAKE_CURRENT_BINARY_DIR}/touch_gen/ui_font_inter.inc")
set(_sa_ui_font_deps "${CMAKE_CURRENT_SOURCE_DIR}/embed_font.cmake")
if(EXISTS "${_sa_ui_font}")
    list(APPEND _sa_ui_font_deps "${_sa_ui_font}")
endif()
add_custom_command(OUTPUT "${_sa_ui_font_inc}"
                   COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/touch_gen"
                   COMMAND "${CMAKE_COMMAND}" "-DIN=${_sa_ui_font}" "-DOUT=${_sa_ui_font_inc}"
                           -P "${CMAKE_CURRENT_SOURCE_DIR}/embed_font.cmake"
                   DEPENDS ${_sa_ui_font_deps}
                   COMMENT "Embedding the UI font" VERBATIM)

add_library(sa_platform STATIC
    platform_sdl3.cpp
    exit_game.cpp
    launcher_link.cpp
    second_screen.cpp
    ui_font.cpp
    "${_sa_ui_font_inc}"
    input_router.cpp
    input_devices.cpp
    pad_assign.cpp
    share.cpp
    cpu.cpp
    memory.cpp
    env_file.cpp
    orientation.cpp
    touch/touch.cpp
    touch/touch_controller.cpp
    touch/touch_editor.cpp
    touch/touch_slots.cpp
    touch/touch_gestures.cpp
    touch/touch_json.cpp
    touch/touch_layout.cpp
    touch/touch_overlay.cpp
    touch/touch_icon_pack.cpp
    touch/touch_icons.cpp
    "${_sa_touch_inc}"
    "${_sa_icons_inc}"
    "${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp"
)
target_include_directories(sa_platform PUBLIC "${CMAKE_SOURCE_DIR}/src"
                           PRIVATE "${imgui_SOURCE_DIR}/backends" "${zlib_SOURCE_DIR}" "${zlib_BINARY_DIR}"
                                   "${CMAKE_CURRENT_BINARY_DIR}/touch_gen")
# ON: the program is a library that is loaded into another one that has SDL and the phone's glue (src/android) already; both
# come from there, one copy for the process. The library must be linked so that these names may stay open.
option(SA_PLATFORM_HOSTED "SDL and src/android come from the program this library is loaded into" OFF)
if(SA_PLATFORM_HOSTED)
    target_link_libraries(sa_platform PUBLIC imgui PRIVATE SDL3::Headers zlibstatic)
else()
    target_link_libraries(sa_platform PUBLIC imgui PRIVATE SDL3::SDL3-static zlibstatic)
endif()
if(IOS)
    target_sources(sa_platform PRIVATE "${CMAKE_SOURCE_DIR}/src/ios/ios_orientation.mm")
    set_source_files_properties("${CMAKE_SOURCE_DIR}/src/ios/ios_orientation.mm" PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
endif()
# [android] The on-screen controls' JNI bridge (docs/ANDROID.md "Touch controls"): in the platform library, so the
# graphics test and the game both have it (platform_sdl3.cpp's references pull it, and its JNI entry points, out of the
# archive). The frame rate strip's GPU time and the log's frame line (platform::beginFrame counts the frames), the controller chooser and power and
# heat (ADPF hints, thermal readings from platform::waitNextFrame) likewise.
if(ANDROID AND NOT SA_PLATFORM_HOSTED)
    target_sources(sa_platform PRIVATE "${CMAKE_SOURCE_DIR}/src/android/touch_controls.cpp"
                                       "${CMAKE_SOURCE_DIR}/src/android/stats.cpp"
                                       "${CMAKE_SOURCE_DIR}/src/android/gamepads.cpp"
                                       "${CMAKE_SOURCE_DIR}/src/android/power.cpp"
                                       "${CMAKE_SOURCE_DIR}/src/android/device_status.cpp"
                                       "${CMAKE_SOURCE_DIR}/src/android/share.cpp"
                                       "${CMAKE_SOURCE_DIR}/src/android/second_screen.cpp"
                                       "${CMAKE_SOURCE_DIR}/src/android/gpu_driver.cpp")
    target_link_libraries(sa_platform PRIVATE android log)
    # Custom GPU drivers on Adreno (src/android/gpu_driver.h): libadrenotools (BSD-2-Clause, THIRD_PARTY_NOTICES.md),
    # its sources fetched at a pinned commit by tools/android.py. Without them the build goes on with the system's
    # driver only (the launcher then says custom drivers are not part of this build).
    set(SA_ADRENOTOOLS_DIR "" CACHE PATH "libadrenotools' sources (custom GPU drivers on Adreno; tools/android.py fetches them)")
    if(SA_ADRENOTOOLS_DIR AND EXISTS "${SA_ADRENOTOOLS_DIR}/CMakeLists.txt")
        if(NOT TARGET adrenotools)
            add_subdirectory("${SA_ADRENOTOOLS_DIR}" "${CMAKE_BINARY_DIR}/adrenotools" EXCLUDE_FROM_ALL)
        endif()
        target_link_libraries(sa_platform PRIVATE adrenotools)
        target_compile_definitions(sa_platform PRIVATE SA_HAVE_ADRENOTOOLS=1)
        message(STATUS "Android: custom GPU drivers through libadrenotools (${SA_ADRENOTOOLS_DIR})")
    else()
        message(STATUS "Android: no libadrenotools (SA_ADRENOTOOLS_DIR): the system GPU driver only")
    endif()
endif()
