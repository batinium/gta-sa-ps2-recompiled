# DiscTailor (docs/LAUNCHER.md). Finds and checks your disc, runs tools/build.py with a
# progress bar, starts the game, and keeps mods, settings, saves and logs at hand. A project of its own - no generated
# code, no disc, no third-party code - built with:
#   python3 tools/build.py --launcher        (build/launcher; GTASALauncher.app / GTASALauncher[.exe] in the repository root)
# Its own window, renderer and UI, adapted from gta-vcs-recomp's launcher (GPL-3.0, THIRD_PARTY_NOTICES.md). macOS:
# Cocoa, Metal, Core Text. Windows: Win32, Direct3D 11, DirectWrite. Linux: X11 or Wayland, Vulkan, FreeType +
# fontconfig - the system's libraries, nothing downloaded. Layers, each using only those below it:
# screens/ -> ui/ -> render/ -> platform/ -> core/; model/ is the state and the tools it runs.
cmake_minimum_required(VERSION 3.21)
project(sa_launcher LANGUAGES C CXX)
# LAUNCHER_GAME: the game the launcher starts (core/game.h). bully: BullyLauncher, with the scene in games/bully/launcher.
# stories: GTAStoriesLauncher, with the files of games/stories/launcher (model/game_part.h)
set(LAUNCHER_GAME "sa" CACHE STRING "the game: sa, bully or stories")
set_property(CACHE LAUNCHER_GAME PROPERTY STRINGS sa bully stories)
set(SA_LAUNCHER_NAME "DiscTailor")
set(SA_VERSION_FILE "${CMAKE_CURRENT_SOURCE_DIR}/../VERSION")
set(SA_ICON_ART "") # make_icon.py's options, and what it reads besides itself
set(SA_ICON_FILES "")
set(SA_ICON_ICO "${CMAKE_CURRENT_SOURCE_DIR}/launcher.ico")
set(SA_GAME_HEADER "") # what core/game.h includes for this game, and the game's own launcher files
set(SA_GAME_PART_SOURCES "")
set(SA_CATALOGUE_HEADER "") # the game's Mods > Catalogue entries (tools/games/<game>.json "catalogue" header); none: no entries
if(LAUNCHER_GAME STREQUAL "sa")
    set(SA_LAUNCHER GTASALauncher)
    set(SA_CATALOGUE_HEADER "${CMAKE_CURRENT_SOURCE_DIR}/model/mod_packs_data.h")
    set(SA_GAME_OWNED "Grand Theft Auto")
    set(SA_BUNDLE_ID "io.github.gta-sa-recomp.launcher")
elseif(LAUNCHER_GAME STREQUAL "bully")
    set(SA_LAUNCHER BullyLauncher)
    set(SA_GAME_OWNED "Bully")
    set(SA_BUNDLE_ID "io.github.gta-sa-recomp.bully-launcher")
    set(_part "${CMAKE_CURRENT_SOURCE_DIR}/../games/bully")
    set(SA_VERSION_FILE "${_part}/VERSION.txt")
    set(SA_GAME_HEADER "${_part}/launcher.h")
    set(SA_ICON_FILES "${_part}/launcher/icon.py")
    set(SA_ICON_ART --art "${SA_ICON_FILES}")
    set(SA_ICON_ICO "${_part}/res/launcher.ico")
    set(SA_GAME_PART_SOURCES "${_part}/launcher/campus.cpp" "${_part}/launcher/se_pack.cpp" "${_part}/launcher/se_pack_page.cpp")
    set(SA_CATALOGUE_HEADER "${_part}/launcher/mod_packs_data.h")
elseif(LAUNCHER_GAME STREQUAL "stories")
    set(SA_LAUNCHER GTAStoriesLauncher)
    set(SA_GAME_OWNED "Grand Theft Auto")
    set(SA_BUNDLE_ID "io.github.batinium.gtastories.launcher")
    set(_part "${CMAKE_CURRENT_SOURCE_DIR}/../games/stories")
    set(SA_VERSION_FILE "${_part}/VERSION")
    set(SA_GAME_HEADER "${_part}/launcher/game.h")
    set(SA_ICON_FILES "${_part}/launcher/icon.py")
    set(SA_ICON_ART --art "${SA_ICON_FILES}")
    set(SA_ICON_ICO "${_part}/res/launcher.ico")
    set(SA_GAME_PART_SOURCES
        "${_part}/launcher/stories_part.cpp"
        "${_part}/launcher/screens/backdrop.cpp"
        "${_part}/launcher/screens/logo.cpp"
        "${_part}/launcher/screens/mods.cpp"
        "${_part}/launcher/screens/stories.cpp")
    if(IOS)
        list(APPEND SA_GAME_PART_SOURCES "${_part}/common/mods_store.cpp" "${_part}/common/mod_import.cpp")
    endif()
    set(SA_CATALOGUE_HEADER "${_part}/launcher/mod_packs_data.h")
else()
    message(FATAL_ERROR "LAUNCHER_GAME is sa, bully or stories; not '${LAUNCHER_GAME}' here")
endif()
if(ANDROID)
    # the Android app's launcher is a library, libsa_launcher.so, which LauncherActivity (an SDLActivity) loads and whose
    # SDL_main is launcherMain; built in a tree of its own by tools/android.py (docs/ANDROID.md "The launcher")
    set(SA_LAUNCHER sa_launcher)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(SA_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/..")
include("${CMAKE_CURRENT_SOURCE_DIR}/core/library_catalog.cmake")
set(SA_LAUNCHER_SHADERS "${CMAKE_CURRENT_BINARY_DIR}/shaders")
file(MAKE_DIRECTORY "${SA_LAUNCHER_SHADERS}")
set(SA_UI_HLSL "${CMAKE_CURRENT_SOURCE_DIR}/render/d3d11/ui.hlsl")

# the languages (lang/*.lang) are built into the launcher as text (core/i18n.h)
file(GLOB SA_LANG_FILES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/lang/*.lang")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${SA_LANG_FILES}) # an edited file re-runs the configure
set(SA_LANG_BODY "#include \"core/i18n.h\"\nnamespace i18n\n{\nconst EmbeddedLang kEmbedded[] = {\n")
set(SA_LANG_COUNT 0)
foreach(f ${SA_LANG_FILES})
    file(READ "${f}" SA_LANG_TEXT)
    string(APPEND SA_LANG_BODY "{R\"LANGDATA(${SA_LANG_TEXT})LANGDATA\"},\n")
    math(EXPR SA_LANG_COUNT "${SA_LANG_COUNT} + 1")
endforeach()
string(APPEND SA_LANG_BODY "{\"\"}};\nconst int kEmbeddedCount = ${SA_LANG_COUNT};\n}\n")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/lang_data.cpp.tmp" "${SA_LANG_BODY}")
execute_process(COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_CURRENT_BINARY_DIR}/lang_data.cpp.tmp" "${CMAKE_CURRENT_BINARY_DIR}/lang_data.cpp")

# LAUNCHER_PHONE_SET=ON: the set a phone's launcher is made of - no tasks_tools.cpp (the Python tools' command lines;
# model/tasks_phone.cpp stands in) and the mods commands native only. For the desktop it is a check that the phone's
# files stand alone (`--self-test --caps mobile`); the phone builds (phase 2) use the same switch.
if(ANDROID)
    set(_sa_phone_default ON)
else()
    set(_sa_phone_default OFF)
endif()
option(LAUNCHER_PHONE_SET "build without the Python tool runner (the phone set)" ${_sa_phone_default})
if(LAUNCHER_PHONE_SET)
    set(SA_LAUNCHER_TASKS model/tasks_phone.cpp)
else()
    set(SA_LAUNCHER_TASKS model/tasks_tools.cpp model/tasks_update.cpp model/tasks_update_job.cpp) # the tools, and updating from GitHub
endif()

# LAUNCHER_BACKEND: the platform layer. native (default): Cocoa / Win32 / X11 + Wayland, as the desktop launcher has always
# been. sdl3: launcher/platform/platform_sdl3.cpp on the SDL3 the game pins (src/platform/CMakeLists.txt): the backend a phone
# uses (fingers, safe area, soft keyboard, lifecycle), run on a Mac for testing (tools/launcher_sdl3_check.py). Built on
# macOS for now; the Android and iOS builds (phase 2b) use it too.
set(LAUNCHER_BACKEND "native" CACHE STRING "the platform layer: native or sdl3")
set_property(CACHE LAUNCHER_BACKEND PROPERTY STRINGS native sdl3)
if(ANDROID)
    set(LAUNCHER_BACKEND "sdl3" CACHE STRING "the platform layer: native or sdl3" FORCE) # the only one a phone has
endif()
if(NOT LAUNCHER_BACKEND STREQUAL "native" AND NOT LAUNCHER_BACKEND STREQUAL "sdl3")
    message(FATAL_ERROR "LAUNCHER_BACKEND is native or sdl3, not '${LAUNCHER_BACKEND}'")
endif()
if(LAUNCHER_BACKEND STREQUAL "sdl3")
    if(NOT APPLE AND NOT ANDROID)
        message(FATAL_ERROR "LAUNCHER_BACKEND=sdl3 is built on macOS and for Android so far (iOS comes with its toolchain); "
                            "Windows and Linux use the native backends")
    endif()
    if(NOT TARGET SDL3::SDL3-static) # the iOS app's build has the game's SDL3 already: its options stay as the game set them
    include(FetchContent)
    if(APPLE)
        enable_language(OBJCXX) # before SDL's own project() enables Objective-C: the other order leaves the OBJCXX archiver unset
    endif()
    # the game's SDL3, the same tag (read from src/platform/CMakeLists.txt, so one place changes it); FETCHCONTENT_SOURCE_DIR_SDL3
    # points at a copy that is already there (a build/<kind>/_deps/sdl3-src, deps/sdl3) and nothing is downloaded
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/../src/platform/CMakeLists.txt" _sa_sdl_cmake)
    if(NOT _sa_sdl_cmake MATCHES "SDL3[^)]*GIT_TAG \"([^\"]+)\"")
        message(FATAL_ERROR "src/platform/CMakeLists.txt: no SDL3 GIT_TAG found")
    endif()
    set(_sa_sdl_tag "${CMAKE_MATCH_1}")
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
    set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
    set(SDL_TESTS OFF CACHE BOOL "" FORCE)
    set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
    # what the launcher never uses: no sound, camera, GPU API, 2D renderer, haptics (the renderers are its own).
    # Not on Android: SDLActivity's Java side calls the native audio, controller and haptic entry points of SDL_android.c
    # at start, and the game's own SDL (src/platform/CMakeLists.txt) is the default one there
    if(NOT ANDROID)
        set(SDL_JOYSTICK ON CACHE BOOL "" FORCE)
        set(SDL_HIDAPI ON CACHE BOOL "" FORCE)
        foreach(_sa_sdl_off SDL_AUDIO SDL_CAMERA SDL_GPU SDL_RENDER SDL_HAPTIC SDL_SENSOR SDL_OPENGL
                SDL_OPENGLES SDL_VULKAN)
            set(${_sa_sdl_off} OFF CACHE BOOL "" FORCE)
        endforeach()
    endif()
    FetchContent_Declare(SDL3 GIT_REPOSITORY "https://github.com/libsdl-org/SDL.git" GIT_TAG "${_sa_sdl_tag}" GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(SDL3)
    endif()
endif()
if(IOS AND NOT LAUNCHER_BACKEND STREQUAL "sdl3")
    message(FATAL_ERROR "the iOS launcher is built on the SDL3 backend: -DLAUNCHER_BACKEND=sdl3")
endif()
# the game's own build includes this folder (src/ios/ios.cmake) and its unity batches would merge the launcher's files
set(CMAKE_UNITY_BUILD OFF)

# LAUNCHER_BUNDLED_FONT: carry the UI font (Inter, OFL 1.1, the game menus' font: launcher/fonts/
# Inter-Regular.ttf, OFL.txt, THIRD_PARTY_NOTICES.md) inside the launcher, for a platform without a system font to ask (Android: no fontconfig).
# On with the SDL3 backend (the phone's), off for the desktop's native one, which uses the fonts the system has.
if(LAUNCHER_BACKEND STREQUAL "sdl3")
    set(_sa_font_default ON)
else()
    set(_sa_font_default OFF)
endif()
option(LAUNCHER_BUNDLED_FONT "bundle the UI font (core/bundled_font.h)" ${_sa_font_default})
set(SA_LAUNCHER_FONT_FILE "${SA_ROOT}/launcher/fonts/Inter-Regular.ttf")
set(SA_LAUNCHER_FONT_INC "${SA_LAUNCHER_SHADERS}/launcher_font_inter.inc")
if(LAUNCHER_BUNDLED_FONT)
    if(NOT EXISTS "${SA_LAUNCHER_FONT_FILE}")
        message(FATAL_ERROR "LAUNCHER_BUNDLED_FONT: ${SA_LAUNCHER_FONT_FILE} is missing")
    endif()
    add_custom_command(
        OUTPUT "${SA_LAUNCHER_FONT_INC}"
        COMMAND "${CMAKE_COMMAND}" "-DIN=${SA_LAUNCHER_FONT_FILE}" "-DOUT=${SA_LAUNCHER_FONT_INC}"
                -P "${SA_ROOT}/src/platform/embed_font.cmake"
        DEPENDS "${SA_LAUNCHER_FONT_FILE}" "${SA_ROOT}/src/platform/embed_font.cmake"
        COMMENT "Embedding the UI font"
        VERBATIM)
    set(SA_LAUNCHER_FONT_SOURCES "${SA_LAUNCHER_FONT_INC}")
endif()

# Only the reviewed gallery files travel with the launcher. No network or
# access to a game's files is needed when browsing a preview.
set(SA_GALLERY_IMAGES)
foreach(_photo IN ITEMS bully/campus bully/gate_disc bully/gate_hd_pack)
    set(_image "${CMAKE_CURRENT_SOURCE_DIR}/data/gallery/${_photo}.jpg")
    string(REPLACE "/" "_" _symbol "${_photo}")
    set(_output "${SA_LAUNCHER_SHADERS}/gallery_${_symbol}.inc")
    add_custom_command(OUTPUT "${_output}"
        COMMAND "${CMAKE_COMMAND}" "-DIN=${_image}" "-DOUT=${_output}" "-DNAME=${_symbol}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/core/embed_photo.cmake"
        DEPENDS "${_image}" "${CMAKE_CURRENT_SOURCE_DIR}/core/embed_photo.cmake"
        VERBATIM)
    list(APPEND SA_GALLERY_IMAGES "${_output}")
endforeach()

set(SA_LAUNCHER_COMMON
    main.cpp
    ${SA_GAME_PART_SOURCES}
    core/png.cpp
    core/bundled_font.cpp
    ${SA_LAUNCHER_FONT_SOURCES}
    ${SA_GALLERY_IMAGES}
    core/i18n.cpp
    platform/touch.cpp
    platform/pad.cpp
    "${CMAKE_CURRENT_BINARY_DIR}/lang_data.cpp"
    render/draw.cpp
    render/font.cpp
    render/icons.cpp
    ui/ui.cpp
    ui/widgets.cpp
    ui/text_field.cpp
    screens/screens.cpp
    screens/kit.cpp
    model/library.cpp
    model/library_covers.cpp
    model/image_decode.cpp
    model/library_catalog.cpp
    screens/library.cpp
    screens/other_games.cpp
    screens/game_backup.cpp
    screens/backdrop.cpp
    screens/titlebar.cpp
    screens/setup.cpp
    screens/home.cpp
    screens/release_notes.cpp
    screens/task.cpp
    screens/sheets.cpp
    screens/mobile.cpp
    screens/mods.cpp
    screens/mod_profiles.cpp
    screens/mod_packs.cpp
    screens/mod_widgets.cpp
    screens/mod_keys.cpp
    screens/overlays.cpp
    screens/file_picker.cpp
    screens/game_window.cpp
    screens/gallery.cpp
    screens/library_gallery.cpp
    screens/report.cpp
    screens/media_page.cpp
    screens/offline_page.cpp
    screens/graphics_page.cpp
    screens/game_settings.cpp
    screens/multiplayer.cpp
    model/media.cpp
    model/offline.cpp
    model/thumbs.cpp
    model/notes_images.cpp                      # the release notes' pictures (stb_image from third_party/stb, https.h)
    model/report_plan.cpp
    model/report_make.cpp
    model/report_share.cpp
    "${SA_ROOT}/src/debug/bundle.cpp"           # the report zip a phone makes by itself (no Python), the game's own C++
    "${SA_ROOT}/src/debug/scrub.cpp"            # ... scrubbed like tools/bugreport.py
    model/tasks_core.cpp
    model/graphics.cpp
    model/game_settings.cpp
    ${SA_LAUNCHER_TASKS}
    model/caps.cpp
    model/documents.cpp
    model/pack_status.cpp
    model/phone_build.cpp
    model/readiness.cpp
    model/mobile_flow.cpp
    model/game_launcher.cpp
    model/netplay.cpp
    model/process.cpp
    model/disc_check.cpp
    model/build_clean.cpp
    model/disc_shrink.cpp
    model/disc_icon.cpp
    model/release.cpp
    model/json.cpp
    model/mod_about.cpp
    model/mod_category.cpp
    model/modlog.cpp
    model/tasklog.cpp
    model/mods_native.cpp
    model/mod_packs.cpp
    model/catalogue_view.cpp
    model/saves_native.cpp
    model/saves_formats.cpp
    model/save_convert.cpp
    model/tasks_saves.cpp
    model/mod_meta.cpp
    "${SA_ROOT}/src/core/mods/mod_install.cpp"  # the phone installer (plain C++), shared
    "${SA_ROOT}/src/core/mods/mod_clickteam.cpp" # it reads an Install Creator installer (.exe) as an archive
    "${SA_ROOT}/src/util/unarc.cpp"             # its .7z / .rar reader
    "${SA_ROOT}/src/core/display/gpu_pick.cpp"  # which GPUs are low end (Setup's "very slow" note), headless, shared with the game
    "${SA_ROOT}/src/disc/iso_image.cpp"
    "${SA_ROOT}/src/disc/chd_reader.cpp"
    "${SA_ROOT}/src/net/udp.cpp"                # this computer's own addresses for the invite; the launcher opens no port
    "${SA_ROOT}/src/net/reach.cpp"              # "Check connection": asks a friend's game whether it can be reached (shared with the game)
    "${SA_ROOT}/src/net/finder.cpp"             # the games in the home network, as the game's own page finds them
    "${SA_ROOT}/src/net/firewall.cpp"           # Windows: whether its firewall lets friends in to the game; only reads
    "${SA_ROOT}/src/settings/profiles.cpp"      # profiles, backups, migration (shared with the game)
    "${SA_ROOT}/src/core/mods/mod_keymap_core.cpp" # a mod's key changes (modkeys.ini): the one reader / writer, shared with the game
    "${SA_ROOT}/src/core/mods/mod_keys_scan.cpp"   # which keys a mod's scripts use (the mod's Settings)
    "${SA_ROOT}/src/settings/look.cpp"          # the Look choice: its table and rules (shared with the game)
    "${SA_ROOT}/src/platform/memory.cpp"        # the computer's memory (the Mod packs page says what a big part needs), shared
    "${SA_ROOT}/src/util/update_check.cpp"      # the update check's logic (shared)
    "${SA_ROOT}/src/util/update_apply.cpp"      # what Update does: hash, URLs, protected paths, the swap (shared)
    "${SA_ROOT}/src/platform/touch/touch_json.cpp" # their JSON reader
    model/achievements.cpp                      # RetroAchievements: the switch, the sign-in, the list (docs/ACHIEVEMENTS.md "The launcher's page")
    screens/achievements_page.cpp
)
# The achievements module, shared with the game (src/core/achievements/, docs/ACHIEVEMENTS.md): the sign-in, the token store,
# the network and the read-only list; rcheevos (below) builds and parses its requests. The https function runs the system's curl
# (a desktop) or the app's own client (Android: src/android/https_android.cpp; iOS: the game's, see below). On iOS the launcher's
# objects are sealed into the game's app, which has all of this already: the launcher takes the game's copy (its symbols resolve at the
# app's link; src/ios/ios_https.mm sets the backend there), so nothing of the module is compiled here for it.
if(NOT IOS)
    list(APPEND SA_LAUNCHER_COMMON
        "${SA_ROOT}/src/core/achievements/account.cpp"
        "${SA_ROOT}/src/core/achievements/catalog.cpp"
        "${SA_ROOT}/src/core/achievements/client.cpp"  # buildUserAgent and the server types (rc_client itself is never created here)
        "${SA_ROOT}/src/core/achievements/journal.cpp" # read only (the count of unlocks waiting to be sent)
        "${SA_ROOT}/src/core/achievements/net.cpp"
        "${SA_ROOT}/src/core/achievements/store.cpp"
        "${SA_ROOT}/src/ui/achievement_card_core.cpp"    # sanitizeText: the one sanitiser of website text
        "${SA_ROOT}/src/util/https.cpp"
        "${SA_ROOT}/src/util/spawn.cpp")
endif()

if(WIN32)
    # the shader, compiled at build time into headers (no runtime compiler, shader errors are build errors): Windows'
    # own d3dcompiler_47.dll through tools/hlsl_dxbc.py, fxc's DXBC without the Windows SDK
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    foreach(stage vs ps)
        add_custom_command(
            OUTPUT "${SA_LAUNCHER_SHADERS}/ui_${stage}.h"
            COMMAND "${Python3_EXECUTABLE}" -I -X utf8 "${SA_ROOT}/tools/hlsl_dxbc.py" --profile ${stage}_4_0 --entry ${stage}_main
                    --name g_ui_${stage} --out "${SA_LAUNCHER_SHADERS}/ui_${stage}.h" "${SA_UI_HLSL}"
            DEPENDS "${SA_UI_HLSL}" "${SA_ROOT}/tools/hlsl_dxbc.py"
            COMMENT "hlsl_dxbc ui.hlsl ${stage}_main"
            VERBATIM)
    endforeach()

    add_executable(${SA_LAUNCHER} WIN32
        ${SA_LAUNCHER_COMMON}
        platform/platform_win32.cpp
        render/font_dwrite.cpp
        render/d3d11/renderer_d3d11.cpp
        model/process_win32.cpp
        model/system_win32.cpp
        "${SA_LAUNCHER_SHADERS}/ui_vs.h"
        "${SA_LAUNCHER_SHADERS}/ui_ps.h"
        launcher.rc
    )
    # the resource compiler doesn't report the files it embeds: a redrawn icon would otherwise not rebuild
    set_source_files_properties(launcher.rc PROPERTIES OBJECT_DEPENDS "${SA_ICON_ICO}")
    include("${SA_ROOT}/src/util/win_utf8.cmake") # paths and names in any alphabet
    sa_windows_utf8(${SA_LAUNCHER})
    target_link_libraries(${SA_LAUNCHER} PRIVATE d3d11 dxgi dwrite dwmapi ole32 shell32 uuid oleaut32 winmm advapi32 ws2_32 iphlpapi)
    target_compile_definitions(${SA_LAUNCHER} PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
    if(MINGW)  # mingw-w64's headers default to Windows 7; the Windows SDK's (and the launcher) to Windows 10
        target_compile_definitions(${SA_LAUNCHER} PRIVATE _WIN32_WINNT=0x0A00 WINVER=0x0A00)
    endif()
elseif(APPLE)
    # macOS (docs/LAUNCHER.md "macOS"): Cocoa, Metal, Core Text - the system's frameworks, nothing downloaded.
    # ${SA_LAUNCHER}.app in the repository root. The shader is the one ui.hlsl as MSL (tools/hlsl_msl.py, the compilers
    # tools/shader_tools.py builds), compiled by the OS when the launcher starts.
    # An iOS target takes the same ui_*.msl.h (MSL 3.0 = iOS 16, compiled by the device at start-up, nothing offline):
    # tools/launcher_render_check.py compiles them with `metal` for both iOS SDKs.
    enable_language(OBJCXX)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    if(NOT SA_GLSLANG OR NOT SA_SPIRV_CROSS)
        message(FATAL_ERROR "SA_GLSLANG / SA_SPIRV_CROSS not set: python3 tools/build.py --launcher finds or builds them")
    endif()
    foreach(stage vs ps)
        if(stage STREQUAL "vs")
            set(_msl_stage vert)
        else()
            set(_msl_stage frag)
        endif()
        add_custom_command(
            OUTPUT "${SA_LAUNCHER_SHADERS}/ui_${stage}.msl.h"
            COMMAND "${Python3_EXECUTABLE}" -I -X utf8 "${SA_ROOT}/tools/hlsl_msl.py" --glslang "${SA_GLSLANG}"
                    --spirv-cross "${SA_SPIRV_CROSS}" --stage ${_msl_stage} --entry ${stage}_main
                    --name g_ui_${stage}_msl --out "${SA_LAUNCHER_SHADERS}/ui_${stage}.msl.h" "${SA_UI_HLSL}"
            DEPENDS "${SA_UI_HLSL}" "${SA_ROOT}/tools/hlsl_msl.py" "${SA_ROOT}/tools/hlsl_spirv.py"
            COMMENT "msl ui.hlsl ${stage}_main"
            VERBATIM)
    endforeach()
    # the app's icon, drawn by make_icon.py
    set(SA_ICNS "${SA_LAUNCHER_SHADERS}/launcher.icns")
    add_custom_command(
        OUTPUT "${SA_ICNS}"
        COMMAND "${Python3_EXECUTABLE}" -I -X utf8 "${CMAKE_CURRENT_SOURCE_DIR}/make_icon.py" ${SA_ICON_ART} --icns "${SA_ICNS}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/make_icon.py" ${SA_ICON_FILES}
        COMMENT "make_icon.py --icns"
        VERBATIM)
    set_source_files_properties("${SA_ICNS}" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)

    if(LAUNCHER_BACKEND STREQUAL "sdl3")
        set(_sa_platform_src platform/platform_sdl3.cpp)
    else()
        set(_sa_platform_src platform/platform_macos.mm platform/pad_macos.mm)
        set(_sa_platform_objcxx ${_sa_platform_src})
    endif()
    set(_vcs_objcxx
        ${_sa_platform_objcxx}
        render/font_coretext.mm
        render/metal/renderer_metal.mm)
    if(IOS)
        # iOS (docs/LAUNCHER.md "In an app"): not an app of its own but the launcher's objects, which the game's app links as
        # one sealed library (below): the sandbox's folders, SDL's open / clipboard, the library's entry (embed.cpp)
        list(APPEND _vcs_objcxx model/system_ios.mm platform/platform_sdl3_uikit.mm) # [sa] IPADKBD: the window's release at the handover
        add_library(${SA_LAUNCHER} OBJECT
            ${SA_LAUNCHER_COMMON}
            ${_vcs_objcxx}
            ${_sa_platform_src}
            embed.cpp
            model/system_sdl_common.cpp
            model/process_posix.cpp
            "${SA_LAUNCHER_SHADERS}/ui_vs.msl.h"
            "${SA_LAUNCHER_SHADERS}/ui_ps.msl.h")
        target_compile_definitions(${SA_LAUNCHER} PRIVATE SA_LAUNCHER_LIBRARY=1)
        target_compile_options(${SA_LAUNCHER} PRIVATE -fno-lto) # the sealed object below is a plain relocatable object
    else()
        list(APPEND _vcs_objcxx model/system_macos.mm model/text_share_macos.mm)
        add_executable(${SA_LAUNCHER} MACOSX_BUNDLE
            ${SA_LAUNCHER_COMMON}
            ${_vcs_objcxx}
            ${_sa_platform_src}
            model/process_posix.cpp
            "${SA_LAUNCHER_SHADERS}/ui_vs.msl.h"
            "${SA_LAUNCHER_SHADERS}/ui_ps.msl.h"
            "${SA_ICNS}"
        )
    endif()
    set_source_files_properties(${_vcs_objcxx} PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    if(LAUNCHER_BACKEND STREQUAL "sdl3")
        target_link_libraries(${SA_LAUNCHER} PRIVATE SDL3::SDL3-static)
        target_compile_definitions(${SA_LAUNCHER} PRIVATE SA_LAUNCHER_SDL3=1)
    endif()
    if(NOT IOS)
        target_link_libraries(${SA_LAUNCHER} PRIVATE "-framework AppKit" "-framework Metal" "-framework QuartzCore"
                              "-framework CoreText" "-framework CoreGraphics" "-framework IOKit" "-framework GameController"
                              "-framework UniformTypeIdentifiers" "-framework Carbon")
        target_link_options(${SA_LAUNCHER} PRIVATE $<$<CONFIG:Release>:-Wl,-dead_strip>)
        set_property(TARGET ${SA_LAUNCHER} PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
    endif()
    target_compile_options(${SA_LAUNCHER} PRIVATE -Wall -Wextra -Wno-missing-field-initializers -Wno-unused-parameter
                           -fvisibility=hidden)
elseif(ANDROID)
    # Android (docs/ANDROID.md "The launcher"): libsa_launcher.so, loaded by LauncherActivity (SDL's activity; SDL3 is linked
    # whole, its JNI entry points are only reached from Java). SDL_main is launcherMain (platform_sdl3.cpp). The Vulkan
    # renderer draws into the activity's ANativeWindow; the NDK has the Vulkan headers and libandroid / liblog, and the loader
    # is opened at run time. FreeType (no system copy on Android) is built from sources: SA_FREETYPE_DIR, which
    # tools/android.py clones once, else fetched here. The text is the bundled font (no fontconfig).
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    find_program(SA_GLSLANG NAMES glslangValidator glslang HINTS "$ENV{VULKAN_SDK}/bin")
    if(NOT SA_GLSLANG)
        message(FATAL_ERROR "glslangValidator not found (the launcher's shader): set SA_GLSLANG (tools/android.py does)")
    endif()
    foreach(stage vs ps)
        if(stage STREQUAL "vs")
            set(_glsl_stage vert)
        else()
            set(_glsl_stage frag)
        endif()
        add_custom_command(
            OUTPUT "${SA_LAUNCHER_SHADERS}/ui_${stage}.spv.h"
            COMMAND "${Python3_EXECUTABLE}" -I -X utf8 "${SA_ROOT}/tools/hlsl_spirv.py" --glslang "${SA_GLSLANG}"
                    --target-env vulkan1.1 --stage ${_glsl_stage} --entry ${stage}_main --name g_ui_${stage}_spv
                    --out "${SA_LAUNCHER_SHADERS}/ui_${stage}.spv.h" "${SA_UI_HLSL}"
            DEPENDS "${SA_UI_HLSL}" "${SA_ROOT}/tools/hlsl_spirv.py"
            COMMENT "glslang ui.hlsl ${stage}_main"
            VERBATIM)
    endforeach()

    set(SA_FREETYPE_DIR "" CACHE PATH "FreeType's sources (empty: fetched; tools/android.py passes a clone)")
    set(SA_FREETYPE_TAG "VER-2-13-3" CACHE STRING "FreeType's tag when fetched")
    foreach(_ft_off FT_DISABLE_ZLIB FT_DISABLE_BZIP2 FT_DISABLE_PNG FT_DISABLE_HARFBUZZ FT_DISABLE_BROTLI)
        set(${_ft_off} ON CACHE BOOL "" FORCE)
    endforeach()
    set(SKIP_INSTALL_ALL ON CACHE BOOL "" FORCE)
    if(SA_FREETYPE_DIR)
        set(FETCHCONTENT_SOURCE_DIR_FREETYPE "${SA_FREETYPE_DIR}")
    endif()
    FetchContent_Declare(freetype GIT_REPOSITORY "https://gitlab.freedesktop.org/freetype/freetype.git"
                         GIT_TAG "${SA_FREETYPE_TAG}" GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(freetype)

    add_library(${SA_LAUNCHER} SHARED
        ${SA_LAUNCHER_COMMON}
        platform/platform_sdl3.cpp
        render/font_freetype.cpp
        render/vulkan/renderer_vulkan.cpp
        model/process_posix.cpp
        model/system_android.cpp
        model/system_sdl_common.cpp
        model/android_bridge.cpp
        model/phone_build_android.cpp # the on-phone pack build's service, JNI end
        "${SA_LAUNCHER_SHADERS}/ui_vs.spv.h"
        "${SA_LAUNCHER_SHADERS}/ui_ps.spv.h"
    )
    target_include_directories(${SA_LAUNCHER} PRIVATE "${SA_LAUNCHER_SHADERS}")
    target_link_libraries(${SA_LAUNCHER} PRIVATE "$<LINK_LIBRARY:WHOLE_ARCHIVE,SDL3::SDL3-static>" freetype android log
                          ${CMAKE_DL_LIBS})
    target_compile_definitions(${SA_LAUNCHER} PRIVATE SA_LAUNCHER_SDL3=1 SA_LAUNCHER_NO_FONTCONFIG=1)
    # the interface id the game pack must have been built against (tools/android.py reads it from the runtime's tree)
    set(SA_PACK_ABI_VALUE "" CACHE STRING "the pack interface id (sa_pack_abi.txt of the runtime's build)")
    if(SA_PACK_ABI_VALUE)
        target_compile_definitions(${SA_LAUNCHER} PRIVATE "SA_PACK_ABI=\"${SA_PACK_ABI_VALUE}\"")
    endif()
    # what else a pack is held to (launcher/model/pack_status.h Expect; tools/pack_content.py makes the values, the same way for
    # the pack): the content id (a different one only says "a newer pack is available"), the table layout, the minimum revision
    set(SA_PACK_CONTENT_VALUE "" CACHE STRING "the content id of the source the app is built from (tools/pack_content.py)")
    if(SA_PACK_CONTENT_VALUE)
        target_compile_definitions(${SA_LAUNCHER} PRIVATE "SA_PACK_CONTENT=\"${SA_PACK_CONTENT_VALUE}\"")
    endif()
    set(SA_PACK_LAYOUT_VALUE "" CACHE STRING "the guest addresses of the relocated tables (tools/pack_content.py layout_from_flags: what libmain.so was compiled with)")
    if(SA_PACK_LAYOUT_VALUE)
        target_compile_definitions(${SA_LAUNCHER} PRIVATE "SA_PACK_LAYOUT=\"${SA_PACK_LAYOUT_VALUE}\"")
    endif()
    set(SA_PACK_MIN_REVISION_VALUE "0" CACHE STRING "the oldest pack content revision the app works with (tools/pack_content.py MIN_REVISION)")
    target_compile_definitions(${SA_LAUNCHER} PRIVATE "SA_PACK_MIN_REVISION=${SA_PACK_MIN_REVISION_VALUE}")
    set(SA_PACK_REVISION_VALUE "0" CACHE STRING "the fix a pack has to have, or the player is asked to make it again (tools/pack_content.py PACK_REVISION)")
    target_compile_definitions(${SA_LAUNCHER} PRIVATE "SA_PACK_REVISION=${SA_PACK_REVISION_VALUE}")
    target_compile_options(${SA_LAUNCHER} PRIVATE -Wall -Wextra -Wno-missing-field-initializers -Wno-unused-parameter
                           -fvisibility=hidden)
elseif(ANDROID)
    # Android (docs/ANDROID.md "The launcher"): libsa_launcher.so, loaded by LauncherActivity (SDL's activity; SDL3 is linked
    # whole, its JNI entry points are only reached from Java). SDL_main is launcherMain (platform_sdl3.cpp). The Vulkan
    # renderer draws into the activity's ANativeWindow; the NDK has the Vulkan headers and libandroid / liblog, and the loader
    # is opened at run time. FreeType (no system copy on Android) is built from sources: SA_FREETYPE_DIR, which
    # tools/android.py clones once, else fetched here. The text is the bundled font (no fontconfig).
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    find_program(SA_GLSLANG NAMES glslangValidator glslang HINTS "$ENV{VULKAN_SDK}/bin")
    if(NOT SA_GLSLANG)
        message(FATAL_ERROR "glslangValidator not found (the launcher's shader): set SA_GLSLANG (tools/android.py does)")
    endif()
    foreach(stage vs ps)
        if(stage STREQUAL "vs")
            set(_glsl_stage vert)
        else()
            set(_glsl_stage frag)
        endif()
        add_custom_command(
            OUTPUT "${SA_LAUNCHER_SHADERS}/ui_${stage}.spv.h"
            COMMAND "${Python3_EXECUTABLE}" -I -X utf8 "${SA_ROOT}/tools/hlsl_spirv.py" --glslang "${SA_GLSLANG}"
                    --target-env vulkan1.1 --stage ${_glsl_stage} --entry ${stage}_main --name g_ui_${stage}_spv
                    --out "${SA_LAUNCHER_SHADERS}/ui_${stage}.spv.h" "${SA_UI_HLSL}"
            DEPENDS "${SA_UI_HLSL}" "${SA_ROOT}/tools/hlsl_spirv.py"
            COMMENT "glslang ui.hlsl ${stage}_main"
            VERBATIM)
    endforeach()

    set(SA_FREETYPE_DIR "" CACHE PATH "FreeType's sources (empty: fetched; tools/android.py passes a clone)")
    set(SA_FREETYPE_TAG "VER-2-13-3" CACHE STRING "FreeType's tag when fetched")
    foreach(_ft_off FT_DISABLE_ZLIB FT_DISABLE_BZIP2 FT_DISABLE_PNG FT_DISABLE_HARFBUZZ FT_DISABLE_BROTLI)
        set(${_ft_off} ON CACHE BOOL "" FORCE)
    endforeach()
    set(SKIP_INSTALL_ALL ON CACHE BOOL "" FORCE)
    if(SA_FREETYPE_DIR)
        set(FETCHCONTENT_SOURCE_DIR_FREETYPE "${SA_FREETYPE_DIR}")
    endif()
    FetchContent_Declare(freetype GIT_REPOSITORY "https://gitlab.freedesktop.org/freetype/freetype.git"
                         GIT_TAG "${SA_FREETYPE_TAG}" GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(freetype)

    add_library(${SA_LAUNCHER} SHARED
        ${SA_LAUNCHER_COMMON}
        platform/platform_sdl3.cpp
        render/font_freetype.cpp
        render/vulkan/renderer_vulkan.cpp
        model/process_posix.cpp
        model/system_android.cpp
        model/system_sdl_common.cpp
        model/android_bridge.cpp
        model/phone_build_android.cpp # the on-phone pack build's service, JNI end
        "${SA_LAUNCHER_SHADERS}/ui_vs.spv.h"
        "${SA_LAUNCHER_SHADERS}/ui_ps.spv.h"
    )
    target_include_directories(${SA_LAUNCHER} PRIVATE "${SA_LAUNCHER_SHADERS}")
    target_link_libraries(${SA_LAUNCHER} PRIVATE "$<LINK_LIBRARY:WHOLE_ARCHIVE,SDL3::SDL3-static>" freetype android log
                          ${CMAKE_DL_LIBS})
    target_compile_definitions(${SA_LAUNCHER} PRIVATE SA_LAUNCHER_SDL3=1 SA_LAUNCHER_NO_FONTCONFIG=1)
    # the interface id the game pack must have been built against (tools/android.py reads it from the runtime's tree)
    set(SA_PACK_ABI_VALUE "" CACHE STRING "the pack interface id (sa_pack_abi.txt of the runtime's build)")
    if(SA_PACK_ABI_VALUE)
        target_compile_definitions(${SA_LAUNCHER} PRIVATE "SA_PACK_ABI=\"${SA_PACK_ABI_VALUE}\"")
    endif()
    set(SA_PACK_COMMIT_VALUE "" CACHE STRING "the git commit of the source the app is built from (a pack made from another commit is refused)")
    if(SA_PACK_COMMIT_VALUE)
        target_compile_definitions(${SA_LAUNCHER} PRIVATE "SA_PACK_COMMIT=\"${SA_PACK_COMMIT_VALUE}\"")
    endif()
    target_compile_options(${SA_LAUNCHER} PRIVATE -Wall -Wextra -Wno-missing-field-initializers -Wno-unused-parameter)
    # the library carries only what the app needs: stripped by tools/android.py when it is copied into the APK
else()
    # Linux. Everything comes from the distribution (python3 tools/build.py --check-deps lists the packages):
    # pkg-config modules for the window systems, fonts and D-Bus; Vulkan headers (the loader is opened at run time);
    # glslang for the shader; wayland-scanner for the Wayland protocols.
    find_package(PkgConfig REQUIRED)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    pkg_check_modules(SA_LAUNCHER_LIBS REQUIRED IMPORTED_TARGET
        x11 xcursor xrandr wayland-client wayland-cursor xkbcommon freetype2 fontconfig dbus-1)
    # the protocols' XML: the system's, or a newer wayland-protocols unpacked somewhere (a release built on an older
    # distribution: CI's Ubuntu 22.04 has 1.25, without fractional-scale and cursor-shape)
    set(SA_WAYLAND_PROTOCOLS_DIR "" CACHE PATH "wayland-protocols' XML folder (empty: the system's)")
    if(NOT SA_WAYLAND_PROTOCOLS_DIR)
        pkg_check_modules(SA_WAYLAND_PROTOCOLS REQUIRED wayland-protocols)
        pkg_get_variable(SA_WAYLAND_PROTOCOLS_DIR wayland-protocols pkgdatadir)
    endif()
    find_program(SA_WAYLAND_SCANNER wayland-scanner REQUIRED)
    find_path(SA_VULKAN_INCLUDE vulkan/vulkan_core.h HINTS "$ENV{VULKAN_SDK}/include")
    if(NOT SA_VULKAN_INCLUDE)
        message(FATAL_ERROR "the Vulkan headers were not found: install libvulkan-dev (Debian / Ubuntu), "
                            "vulkan-headers (Fedora / Arch) - docs/LAUNCHER.md")
    endif()
    find_program(SA_GLSLANG NAMES glslangValidator glslang HINTS "$ENV{VULKAN_SDK}/bin")
    if(NOT SA_GLSLANG)
        message(FATAL_ERROR "glslangValidator not found (the launcher's shader): install glslang-tools (Debian / "
                            "Ubuntu), glslang (Fedora / Arch) - docs/LAUNCHER.md")
    endif()

    # the one ui.hlsl, as SPIR-V for Vulkan 1.1 (tools/hlsl_spirv.py: the D3D registers' bindings)
    foreach(stage vs ps)
        if(stage STREQUAL "vs")
            set(_glsl_stage vert)
        else()
            set(_glsl_stage frag)
        endif()
        add_custom_command(
            OUTPUT "${SA_LAUNCHER_SHADERS}/ui_${stage}.spv.h"
            COMMAND "${Python3_EXECUTABLE}" -I -X utf8 "${SA_ROOT}/tools/hlsl_spirv.py" --glslang "${SA_GLSLANG}"
                    --target-env vulkan1.1 --stage ${_glsl_stage} --entry ${stage}_main --name g_ui_${stage}_spv
                    --out "${SA_LAUNCHER_SHADERS}/ui_${stage}.spv.h" "${SA_UI_HLSL}"
            DEPENDS "${SA_UI_HLSL}" "${SA_ROOT}/tools/hlsl_spirv.py"
            COMMENT "glslang ui.hlsl ${stage}_main"
            VERBATIM)
    endforeach()

    # the X11 window icon, drawn by make_icon.py (Wayland's comes from the .desktop entry: the app id)
    add_custom_command(
        OUTPUT "${SA_LAUNCHER_SHADERS}/launcher_icon.h"
        COMMAND "${Python3_EXECUTABLE}" -I -X utf8 "${CMAKE_CURRENT_SOURCE_DIR}/make_icon.py" ${SA_ICON_ART} --header "${SA_LAUNCHER_SHADERS}/launcher_icon.h"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/make_icon.py" ${SA_ICON_FILES}
        COMMENT "make_icon.py --header"
        VERBATIM)

    # the Wayland protocols the launcher speaks, generated from the system's XML (stable first, else where older
    # wayland-protocols releases keep them)
    set(SA_PROTOCOL_DIR "${CMAKE_CURRENT_BINARY_DIR}/protocols")
    file(MAKE_DIRECTORY "${SA_PROTOCOL_DIR}")
    set(SA_PROTOCOL_SOURCES)
    foreach(protocol
            "xdg-shell:stable/xdg-shell/xdg-shell.xml"
            "viewporter:stable/viewporter/viewporter.xml"
            "xdg-decoration-unstable-v1:unstable/xdg-decoration/xdg-decoration-unstable-v1.xml"
            "fractional-scale-v1:staging/fractional-scale/fractional-scale-v1.xml"
            "xdg-activation-v1:staging/xdg-activation/xdg-activation-v1.xml"
            "cursor-shape-v1:staging/cursor-shape/cursor-shape-v1.xml"
            "tablet-v2:stable/tablet/tablet-v2.xml|unstable/tablet/tablet-unstable-v2.xml" # cursor-shape refers to it
            "?xdg-toplevel-icon-v1:staging/xdg-toplevel-icon/xdg-toplevel-icon-v1.xml") # ? optional (1.37+)
        set(_optional FALSE)
        if(protocol MATCHES "^\\?")
            set(_optional TRUE)
            string(SUBSTRING "${protocol}" 1 -1 protocol)
        endif()
        string(REPLACE ":" ";" _parts "${protocol}")
        list(GET _parts 0 _name)
        list(GET _parts 1 _paths)
        string(REPLACE "|" ";" _paths "${_paths}")
        set(_xml "")
        foreach(_candidate ${_paths})
            if(NOT _xml AND EXISTS "${SA_WAYLAND_PROTOCOLS_DIR}/${_candidate}")
                set(_xml "${SA_WAYLAND_PROTOCOLS_DIR}/${_candidate}")
            endif()
        endforeach()
        if(NOT _xml AND _optional)
            message(STATUS "wayland-protocols without ${_name}: left out")
            continue()
        endif()
        if(NOT _xml)
            message(FATAL_ERROR "${SA_WAYLAND_PROTOCOLS_DIR} has no ${_name} (wayland-protocols 1.32 or newer needed)")
        endif()
        if(_name STREQUAL "xdg-toplevel-icon-v1")
            set(SA_HAVE_TOPLEVEL_ICON ON)
        endif()
        add_custom_command(
            OUTPUT "${SA_PROTOCOL_DIR}/${_name}-client-protocol.h" "${SA_PROTOCOL_DIR}/${_name}-protocol.c"
            COMMAND "${SA_WAYLAND_SCANNER}" client-header "${_xml}" "${SA_PROTOCOL_DIR}/${_name}-client-protocol.h"
            COMMAND "${SA_WAYLAND_SCANNER}" private-code "${_xml}" "${SA_PROTOCOL_DIR}/${_name}-protocol.c"
            DEPENDS "${_xml}"
            COMMENT "wayland-scanner ${_name}"
            VERBATIM)
        list(APPEND SA_PROTOCOL_SOURCES "${SA_PROTOCOL_DIR}/${_name}-protocol.c" "${SA_PROTOCOL_DIR}/${_name}-client-protocol.h")
    endforeach()

    add_executable(${SA_LAUNCHER}
        ${SA_LAUNCHER_COMMON}
        platform/platform_linux.cpp
        platform/linux/x11.cpp
        platform/linux/wayland.cpp
        platform/linux/dbus.cpp
        render/font_freetype.cpp
        render/vulkan/renderer_vulkan.cpp
        model/process_posix.cpp
        model/system_linux.cpp
        "${SA_LAUNCHER_SHADERS}/ui_vs.spv.h"
        "${SA_LAUNCHER_SHADERS}/ui_ps.spv.h"
        "${SA_LAUNCHER_SHADERS}/launcher_icon.h"
        ${SA_PROTOCOL_SOURCES}
    )
    target_include_directories(${SA_LAUNCHER} PRIVATE "${SA_PROTOCOL_DIR}" "${SA_VULKAN_INCLUDE}")
    if(SA_HAVE_TOPLEVEL_ICON)
        target_compile_definitions(${SA_LAUNCHER} PRIVATE SA_HAVE_TOPLEVEL_ICON=1)
    endif()
    target_link_libraries(${SA_LAUNCHER} PRIVATE PkgConfig::SA_LAUNCHER_LIBS ${CMAKE_DL_LIBS})
    target_compile_options(${SA_LAUNCHER} PRIVATE -Wall -Wextra -Wno-missing-field-initializers -fvisibility=hidden)
    # small and self-contained: stripped; the C++ runtime linked in, so the binary needs only glibc's version of the
    # system it was built on - not that system's libstdc++
    target_link_options(${SA_LAUNCHER} PRIVATE $<$<CONFIG:Release>:-s> -Wl,--as-needed)
    if(CMAKE_SYSTEM_NAME STREQUAL "FreeBSD")
        # the C++ runtime is the base system's libc++
        target_compile_options(${SA_LAUNCHER} PRIVATE -pthread)
        target_link_options(${SA_LAUNCHER} PRIVATE -pthread)
    else()
        target_link_options(${SA_LAUNCHER} PRIVATE -static-libstdc++ -static-libgcc)
    endif()
    # on 64-bit ARM, Debian's LLVM has no plugin for GNU ld, so a ThinLTO link needs lld (the game is linked with it everywhere)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64" AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        target_link_options(${SA_LAUNCHER} PRIVATE -fuse-ld=lld)
    endif()
    set_property(TARGET ${SA_LAUNCHER} PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
endif()

# rcheevos (MIT, third_party/rcheevos): the request builders and parsers of the achievements module (never an rc_client here).
# One build of it in a tree that also has the game (the iOS app).
if(NOT IOS)
    if(NOT TARGET sa_rcheevos)
        add_subdirectory("${SA_ROOT}/third_party/rcheevos" rcheevos_build)
    endif()
    target_link_libraries(${SA_LAUNCHER} PRIVATE sa_rcheevos)
    target_include_directories(${SA_LAUNCHER} PRIVATE "$<TARGET_PROPERTY:sa_rcheevos,SA_HEADERS>")
    if(APPLE)
        target_link_libraries(${SA_LAUNCHER} PRIVATE "-framework Security" "-framework CoreFoundation") # the token store's Keychain calls
    elseif(WIN32)
        target_link_libraries(${SA_LAUNCHER} PRIVATE crypt32) # DPAPI: the sealed token file
    elseif(ANDROID)
        # the app's own HTTPS and Keystore through Java (the shim is shared with the game's library; its JNI entry is the launcher's own)
        target_sources(${SA_LAUNCHER} PRIVATE "${SA_ROOT}/src/android/https_android.cpp")
        target_compile_definitions(${SA_LAUNCHER} PRIVATE SA_ANDROID_HTTPS_LAUNCHER=1)
    endif()
endif()

# libchdr (BSD-3-Clause, third_party/libchdr): compressed disc images (src/disc/chd_reader.cpp), as in the game
if(NOT TARGET sa_chdr)
    add_subdirectory("${SA_ROOT}/third_party/libchdr" libchdr_build)
endif()
target_link_libraries(${SA_LAUNCHER} PRIVATE sa_chdr)
set_property(SOURCE "${SA_ROOT}/src/disc/chd_reader.cpp" APPEND PROPERTY COMPILE_DEFINITIONS "SA_HAVE_CHD=1")
set_property(SOURCE "${SA_ROOT}/src/disc/chd_reader.cpp" APPEND PROPERTY INCLUDE_DIRECTORIES "$<TARGET_PROPERTY:sa_chdr,SA_HEADERS>")

# the native mods code (model/mods_native.cpp, the phone installer): zip entries are deflated, so zlib (the system's) when
# there is one; without it a .zip is refused with a message and folders and single files still install
find_package(ZLIB QUIET)
if(ZLIB_FOUND)
    target_link_libraries(${SA_LAUNCHER} PRIVATE ZLIB::ZLIB)
    target_compile_definitions(${SA_LAUNCHER} PRIVATE SA_MODS_ZLIB=1)
elseif(ANDROID)
    # the NDK ships libz: a .zip in the inbox must install on the phone, so it is never left out there
    target_link_libraries(${SA_LAUNCHER} PRIVATE z)
    target_compile_definitions(${SA_LAUNCHER} PRIVATE SA_MODS_ZLIB=1)
elseif(WIN32)
    # Windows has no zlib of its own: the game's (the same tag, read from src/platform/CMakeLists.txt), or a zip of saves could not be
    # imported. Only its static library is built
    include(FetchContent)
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/../src/platform/CMakeLists.txt" _sa_zlib_cmake)
    if(NOT _sa_zlib_cmake MATCHES "zlib.git\"[^)]*GIT_TAG \"([^\"]+)\"")
        message(FATAL_ERROR "src/platform/CMakeLists.txt: no zlib GIT_TAG found")
    endif()
    set(ZLIB_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(zlib GIT_REPOSITORY "https://github.com/madler/zlib.git" GIT_TAG "${CMAKE_MATCH_1}" GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(zlib)
    set_target_properties(zlib PROPERTIES EXCLUDE_FROM_ALL TRUE)
    target_include_directories(${SA_LAUNCHER} PRIVATE "${zlib_SOURCE_DIR}" "${zlib_BINARY_DIR}")
    target_link_libraries(${SA_LAUNCHER} PRIVATE zlibstatic)
    target_compile_definitions(${SA_LAUNCHER} PRIVATE SA_MODS_ZLIB=1)
endif()
# the installer is C++17 code (std::filesystem::u8path); the launcher is C++20, where that is deprecated
if(NOT MSVC)
    set_source_files_properties("${SA_ROOT}/src/core/mods/mod_install.cpp" PROPERTIES COMPILE_OPTIONS "-Wno-deprecated-declarations")
endif()

# the version (VERSION in the repository root, the one number of a release; a game with releases of its own has its own file) in the exe's
# version information
get_filename_component(SA_VERSION_FILE "${SA_VERSION_FILE}" ABSOLUTE) # no ../: in an app the game depends on the same file, and Ninja takes two spellings for two files
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${SA_VERSION_FILE}")
file(STRINGS "${SA_VERSION_FILE}" SA_VERSION LIMIT_COUNT 1)
string(REGEX MATCH "^([0-9]+)\\.([0-9]+)\\.([0-9]+)" _sa_version_numbers "${SA_VERSION}")
if(NOT _sa_version_numbers)
    message(FATAL_ERROR "VERSION must start with major.minor.patch (it holds '${SA_VERSION}')")
endif()
target_compile_definitions(${SA_LAUNCHER} PRIVATE SA_VERSION_MAJOR=${CMAKE_MATCH_1} SA_VERSION_MINOR=${CMAKE_MATCH_2}
                           SA_VERSION_PATCH=${CMAKE_MATCH_3})
if(ANDROID)
    target_compile_definitions(${SA_LAUNCHER} PRIVATE "SA_LAUNCHER_VERSION=\"${SA_VERSION}\"")
    # NEWS (next to the version file; a game need not have one): the one sentence "New in X.Y.Z" shows once after an update; an app
    # without source carries it
    get_filename_component(_sa_news "${SA_VERSION_FILE}" DIRECTORY)
    set(_sa_news "${_sa_news}/NEWS")
    set(SA_NEWS "")
    if(EXISTS "${_sa_news}")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_sa_news}")
        file(STRINGS "${_sa_news}" SA_NEWS LIMIT_COUNT 1)
    endif()
    string(REPLACE "\\" "\\\\" SA_NEWS "${SA_NEWS}")
    string(REPLACE "\"" "\\\"" SA_NEWS "${SA_NEWS}")
    target_compile_definitions(${SA_LAUNCHER} PRIVATE "SA_LAUNCHER_NEWS=\"${SA_NEWS}\"")
endif()
# the text from a header: a quoted define on the command line loses its quotes in llvm-windres (llvm-mingw)
file(CONFIGURE OUTPUT "${SA_LAUNCHER_SHADERS}/launcher_version.h" CONTENT "#define SA_VERSION_TEXT \"${SA_VERSION}\"
#define SA_LAUNCHER_NAME \"${SA_LAUNCHER_NAME}\"
#define SA_GAME_COPYRIGHT \"GPL-3.0. Unofficial; ${SA_GAME_OWNED} is property of Rockstar Games / Take-Two Interactive\"
#define SA_LAUNCHER_FILE \"${SA_LAUNCHER}.exe\"
#define SA_LAUNCHER_ICON \"${SA_ICON_ICO}\"
")

target_include_directories(${SA_LAUNCHER} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}" "${SA_ROOT}/src" "${SA_LAUNCHER_SHADERS}")
# as seen from the file that includes it: CMake leaves out a definition with a # in it, and in a folder named "Games #2" the
# launcher of every game would be San Andreas'
if(SA_GAME_HEADER)
    file(RELATIVE_PATH SA_GAME_HEADER "${CMAKE_CURRENT_SOURCE_DIR}/core" "${SA_GAME_HEADER}")
    target_compile_definitions(${SA_LAUNCHER} PRIVATE "SA_LAUNCHER_GAME_HEADER=\"${SA_GAME_HEADER}\"")
endif()
if(SA_CATALOGUE_HEADER)
    file(RELATIVE_PATH SA_CATALOGUE_HEADER "${CMAKE_CURRENT_SOURCE_DIR}/model" "${SA_CATALOGUE_HEADER}")
    target_compile_definitions(${SA_LAUNCHER} PRIVATE "SA_LAUNCHER_CATALOGUE_HEADER=\"${SA_CATALOGUE_HEADER}\"")
endif()
if(SA_GAME_PART_SOURCES)
    target_compile_definitions(${SA_LAUNCHER} PRIVATE SA_LAUNCHER_GAME_PART=1)
endif()
if(NOT LAUNCHER_BUNDLED_FONT)
    target_compile_definitions(${SA_LAUNCHER} PRIVATE SA_LAUNCHER_NO_BUNDLED_FONT=1)
endif()
if(LAUNCHER_PHONE_SET)
    target_compile_definitions(${SA_LAUNCHER} PRIVATE SA_NO_TOOLS=1)
endif()
# next to tools/ and the source, where a release has it (the launcher finds the repository from its own folder)
set(SA_LAUNCHER_OUTPUT_DIR "${SA_ROOT}" CACHE PATH "where the launcher is put (tests build into a scratch folder)")
set_target_properties(${SA_LAUNCHER} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${SA_LAUNCHER_OUTPUT_DIR}")
if(APPLE AND NOT IOS)
    set(SA_VERSION_SHORT "${CMAKE_MATCH_1}.${CMAKE_MATCH_2}.${CMAKE_MATCH_3}")
    # CFBundleVersion: a number that grows with VERSION (major * 10000 + minor * 100 + patch; 0.1.0 is 100);
    # SA_BUILD_NUMBER in the environment replaces it (a CI run number, say)
    math(EXPR SA_BUILD_NUMBER "${CMAKE_MATCH_1} * 10000 + ${CMAKE_MATCH_2} * 100 + ${CMAKE_MATCH_3}")
    if(DEFINED ENV{SA_BUILD_NUMBER} AND NOT "$ENV{SA_BUILD_NUMBER}" STREQUAL "")
        set(SA_BUILD_NUMBER "$ENV{SA_BUILD_NUMBER}")
    endif()
    # What the app needs on the Mac: the launcher itself runs on macOS 13 (its deployment target, tools/toolchain.py), but
    # the first thing it does is build the game with Apple clang 17, which comes with Xcode 16.3's Command Line Tools,
    # and those need macOS 14.5. Apple Silicon only (the game's build is arm64; LSArchitecturePriority says so too).
    set(SA_MACOS_MINIMUM "14.5")
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/Info.plist.in" "${CMAKE_CURRENT_BINARY_DIR}/Info.plist" @ONLY)
    set_target_properties(${SA_LAUNCHER} PROPERTIES MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_BINARY_DIR}/Info.plist")
    # the bundle holds the project's own files only: anything that looks game-derived stops the build (model/release.h)
    add_custom_command(TARGET ${SA_LAUNCHER} POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -DBUNDLE=$<TARGET_BUNDLE_DIR:${SA_LAUNCHER}> -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/check_bundle.cmake"
        COMMENT "check_bundle: no game files in ${SA_LAUNCHER}.app"
        VERBATIM)
endif()
if(MSVC)
    # one self-contained exe: the static C++ runtime, nothing to install
    set_property(TARGET ${SA_LAUNCHER} PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")
    target_compile_options(${SA_LAUNCHER} PRIVATE /W3 /utf-8)
elseif(MINGW)
    # llvm-mingw: the same - libc++, libunwind and winpthread linked in, only the system's UCRT left; wWinMain needs
    # -municode
    target_compile_options(${SA_LAUNCHER} PRIVATE -Wall -Wno-missing-field-initializers -Wno-unknown-pragmas)
    target_link_options(${SA_LAUNCHER} PRIVATE -municode -static $<$<CONFIG:Release>:-s>)
endif()

if(IOS)
    # sa_launcher: the launcher's objects as one sealed library for the game's app (src/ios/ios.cmake links it). The launcher
    # and the game both have a `platform::` (and more: shutdown(), window, ...), so the objects are joined with `ld -r` that
    # exports the two C functions listed below and makes every other symbol local: the two sets of names never meet at the app's link.
    set(_sa_ios_triple "arm64-apple-ios${CMAKE_OSX_DEPLOYMENT_TARGET}")
    if(CMAKE_OSX_SYSROOT MATCHES "[Ss]imulator")
        string(APPEND _sa_ios_triple "-simulator")
    endif()
    if(IS_DIRECTORY "${CMAKE_OSX_SYSROOT}")
        set(_sa_sdk_path "${CMAKE_OSX_SYSROOT}")
    else()
        execute_process(COMMAND xcrun --sdk "${CMAKE_OSX_SYSROOT}" --show-sdk-path OUTPUT_VARIABLE _sa_sdk_path
                        OUTPUT_STRIP_TRAILING_WHITESPACE)
    endif()
    set(_sa_sealed "${CMAKE_CURRENT_BINARY_DIR}/sa_launcher_sealed.o")
    set(_sa_exports "${CMAKE_CURRENT_BINARY_DIR}/sa_launcher_exports.txt")
    file(WRITE "${_sa_exports}" "_sa_launcher_run\n_sa_ios_fix_sdl_view_frame\n") # the second: the game keeps SDL's view the window's size (platform_sdl3_uikit.mm)
    add_custom_command(
        OUTPUT "${_sa_sealed}"
        COMMAND "${CMAKE_CXX_COMPILER}" -r -nostdlib -target ${_sa_ios_triple} -isysroot "${_sa_sdk_path}" -Wl,-exported_symbols_list,${_sa_exports}
                $<TARGET_OBJECTS:${SA_LAUNCHER}> -o "${_sa_sealed}"
        DEPENDS ${SA_LAUNCHER} "${_sa_exports}"
        COMMAND_EXPAND_LISTS
        COMMENT "sealing the launcher (only its two C entry points are exported)"
        VERBATIM)
    set_source_files_properties("${_sa_sealed}" PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
    add_library(sa_launcher STATIC "${_sa_sealed}")
    set_target_properties(sa_launcher PROPERTIES LINKER_LANGUAGE CXX)
    target_link_libraries(sa_launcher INTERFACE SDL3::SDL3-static "-framework Metal" "-framework QuartzCore"
                          "-framework CoreText" "-framework CoreGraphics" "-framework UIKit" "-framework Foundation")
    if(ZLIB_FOUND)
        target_link_libraries(sa_launcher INTERFACE ZLIB::ZLIB)
    endif()
endif()
