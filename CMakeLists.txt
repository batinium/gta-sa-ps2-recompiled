cmake_minimum_required(VERSION 3.21)
project(sa_recomp LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# FreeBSD: threads need -pthread. PIE as Linux's compilers default to: the crash handler prints module offsets
if(CMAKE_SYSTEM_NAME STREQUAL "FreeBSD")
    add_compile_options(-pthread)
    add_link_options(-pthread)
    include(CheckPIESupported)
    check_pie_supported()
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
endif()

# Linux: several of our headers use ::size_t without including its header. Some C++ libraries bring it in anyway; the
# AppImage's (libstdc++ 12) does not and the build stopped in ps2_vu1.h (0.1.2, Steam Deck). Set here and not in the
# headers: a change below ps2xRuntime/include would change the pack interface and refuse the phone packs players have made.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include cstddef>")
endif()

# Generated C++ from the user's own SLUS_209.46 (tools/recompile.py). Never committed.
set(SA_GENERATED_DIR "${CMAKE_SOURCE_DIR}/generated/ee" CACHE PATH "Recompiled EE code")
# Another game on the same recompiler, runtime and renderer: games/<name>/game.cmake (included below) has its sources.
set(SA_GAME "sa" CACHE STRING "The game: sa, or the name of a folder in games/")

set(PS2X_LTO "THIN" CACHE STRING "Link-time optimisation for the game: THIN (default, the game to play), OFF (quick dev builds), FULL")
set(PS2X_PGO "" CACHE STRING "Profile-guided optimisation: empty (off), GEN (instrumented), or a .profdata path (tools/build.py --opt)")
set(PS2X_CPU "AVX2" CACHE STRING "The CPU the build runs on: AVX2 (Haswell / Zen and newer, the default), AVX (Sandy / Ivy Bridge, Bulldozer) or SSE4 (no AVX); tools/build.py picks it from this PC")
set_property(CACHE PS2X_CPU PROPERTY STRINGS AVX2 AVX SSE4)
option(SA_BUILD_TOOLS "Build the PS2Recomp recompiler/analyzer" ON)
# [android] The recompiler and analyzer are host tools: an Android build (the NDK's toolchain, android/) never makes them
if(ANDROID)
    set(SA_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
endif()
# [ios] iPhone / iPad (docs/IOS.md, tools/ios.py: CMAKE_SYSTEM_NAME=iOS): no host tools either. SA_IOS marks the
# iOS-only code (src/ios, and a few guarded lines elsewhere); the desktop and Android builds are unchanged.
if(IOS)
    set(SA_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
    add_compile_definitions(SA_IOS=1)
endif()

set(PS2X_BUILD_RECOMP ${SA_BUILD_TOOLS} CACHE BOOL "" FORCE)
set(PS2X_BUILD_ANALYZER ${SA_BUILD_TOOLS} CACHE BOOL "" FORCE)
option(PS2X_BUILD_TEST "Build ps2xTest" OFF)
set(PS2X_BUILD_STUDIO OFF CACHE BOOL "" FORCE)

# Linux (docs/LINUX.md) and Windows' llvm-mingw: clang 19+ only - the same compiler as
# clang-cl, and PS2_GUEST_CC needs its preserve_none. Linked with lld (ThinLTO).
# macOS (docs/MACOS.md): Apple's clang (AppleClang 17+ is LLVM 19) and Apple's linker (ld64; Xcode has no lld).
if(APPLE)
    enable_language(OBJC OBJCXX) # the Metal backend (src/rhi/metal)
    if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang" OR CMAKE_CXX_COMPILER_VERSION VERSION_LESS 17)
        message(FATAL_ERROR "The game needs Apple clang 17 or newer (found ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}): "
                            "the Xcode Command Line Tools (xcode-select --install); python3 tools/build.py picks it up")
    endif()
    include(CheckCXXSourceCompiles)
    set(CMAKE_REQUIRED_FLAGS "-Werror")
    check_cxx_source_compiles("__attribute__((preserve_none)) void f(); int main() { return 0; }" SA_HAVE_PRESERVE_NONE)
    unset(CMAKE_REQUIRED_FLAGS)
    if(NOT SA_HAVE_PRESERVE_NONE)
        message(FATAL_ERROR "This clang has no preserve_none calling convention (PS2_GUEST_CC): update the Command Line Tools")
    endif()
elseif(NOT MSVC)
    if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR CMAKE_CXX_COMPILER_VERSION VERSION_LESS 19)
        message(FATAL_ERROR "The game needs clang 19 or newer (found ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}). "
                            "python tools/build.py picks it up (docs/LINUX.md; Windows: llvm-mingw, downloaded)")
    endif()
    add_link_options(-fuse-ld=lld)
endif()
# llvm-mingw: mingw-w64's headers default to Windows 7, the Windows SDK's to Windows 10 - the same APIs as clang-cl's
# build. Every program is linked -static: libc++, libunwind and winpthread inside, only the system's UCRT left.
if(MINGW)
    add_compile_definitions(_WIN32_WINNT=0x0A00 WINVER=0x0A00)
    add_link_options(-static)
endif()
# Linux and macOS: compile and ThinLTO jobs follow the memory - a unity batch of generated code takes up to ~2 GB to compile.
if(NOT WIN32)
    cmake_host_system_information(RESULT _sa_mem_mb QUERY TOTAL_PHYSICAL_MEMORY)
    cmake_host_system_information(RESULT _sa_cores QUERY NUMBER_OF_LOGICAL_CORES)
    math(EXPR _sa_jobs "${_sa_mem_mb} / 2048")
    if(_sa_jobs LESS 1)
        set(_sa_jobs 1)
    endif()
    if(_sa_jobs GREATER _sa_cores)
        set(_sa_jobs ${_sa_cores})
    endif()
    set(SA_COMPILE_JOBS ${_sa_jobs} CACHE STRING "Parallel compile jobs (default: one per 2 GB of memory, at most one per core)")
    set(PS2X_LTO_JOBS ${_sa_jobs} CACHE STRING "Parallel ThinLTO backend jobs at the game's link")
    set_property(GLOBAL APPEND PROPERTY JOB_POOLS sa_compile=${SA_COMPILE_JOBS})
    set(CMAKE_JOB_POOL_COMPILE sa_compile)
    message(STATUS "${CMAKE_SYSTEM_NAME} build: ${SA_COMPILE_JOBS} compile jobs, ${PS2X_LTO_JOBS} ThinLTO jobs (${_sa_mem_mb} MB memory)")
endif()

set(SA_HAVE_GENERATED OFF)
if(EXISTS "${SA_GENERATED_DIR}/register_functions.cpp")
    set(SA_HAVE_GENERATED ON)
endif()
# [android] The runtime / game pack split (docs/ANDROID.md "The game pack"): the APK's libmain.so is the runtime with no
# code from the disc, and the recompiled code is a library of its own, libsa_game.so (the pack, target ps2GameLibrary),
# built only when generated code is there and opened by the app at start. SA_ANDROID_PERSONAL: the old single library
# (the recompiled code inside libmain.so, tools/android.py build --personal). The desktop builds never split.
# [ios] The same split (docs/IOS.md "The game pack"): the app has no code from the disc, the pack is librecomp_game_sa.dylib in its
# Frameworks/, with Android's entry point and loader (src/android/pack_entry.cpp, pack_loader.cpp).
option(SA_ANDROID_PERSONAL "Android: the recompiled code inside libmain.so (a personal APK) instead of a game pack" OFF)
set(SA_SPLIT OFF)
if(IOS OR (ANDROID AND NOT SA_ANDROID_PERSONAL))
    set(SA_SPLIT ON)
endif()
set(SA_BUILD_GAME_RUNNER ${SA_HAVE_GENERATED})
if(SA_SPLIT)
    set(SA_BUILD_GAME_RUNNER ON) # the runtime needs no generated code
    # The pack's interface id (src/android/pack_abi.h): both libraries get it; the app refuses a pack built from other headers.
    # Written to sa_pack_abi.txt for tools/android.py (the APK's and the pack's metadata).
    include("${CMAKE_SOURCE_DIR}/src/core/pack_interface.cmake")
    recomp_pack_interface(SA_PACK_ABI "src/android/pack_abi.h")
    file(WRITE "${CMAKE_BINARY_DIR}/sa_pack_abi.txt" "${SA_PACK_ABI}\n")
    message(STATUS "Runtime / game pack split, pack interface ${SA_PACK_ABI}")
    if(IOS) # there a number says which packs fit, and the id is a hint in the log (src/ios/pack_abi_sa.h)
        set(RECOMP_PACK_HEADERS "${SA_PACK_ABI}")
        recomp_pack_number(RECOMP_PACK_ABI "src/ios/pack_abi_sa.h" SA_IOS_PACK_ABI)
        set(SA_PACK_ABI "ios-${RECOMP_PACK_ABI}")
    endif()
    set(SA_PACK_ELF_SHA1 "" CACHE STRING "The pack: sha1 of the executable the generated code was recompiled from (tools/android.py pack)")
    set(SA_PACK_SOURCE "" CACHE STRING "The pack: the source version it was built from (tools/android.py pack)")
endif()
set(PS2X_RUNNER_SHARED OFF CACHE BOOL "" FORCE)
set(PS2X_BUILD_RUNTIME ${SA_BUILD_GAME_RUNNER} CACHE BOOL "" FORCE)
set(PS2X_SPLIT_RUNTIME ${SA_SPLIT} CACHE BOOL "" FORCE)

if(NOT SA_GAME STREQUAL "sa")
    if(NOT EXISTS "${CMAKE_SOURCE_DIR}/games/${SA_GAME}/game.cmake")
        message(FATAL_ERROR "SA_GAME=${SA_GAME}: games/${SA_GAME}/game.cmake not found")
    endif()
    include("${CMAKE_SOURCE_DIR}/games/${SA_GAME}/game.cmake")
    return() # everything below is San Andreas
endif()

file(GLOB_RECURSE SA_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_SOURCE_DIR}/src/*.cpp"
)
list(REMOVE_ITEM SA_SOURCES "${CMAKE_SOURCE_DIR}/src/main.cpp")
# The platform layer, RHI and renderer are their own libraries (src/*/CMakeLists.txt), linked into the runtime.
list(FILTER SA_SOURCES EXCLUDE REGEX "/src/(platform|rhi|render)/")
# [android] src/android: the Android-only pieces (logcat, the entry point, the graphics test), added below for Android only
list(FILTER SA_SOURCES EXCLUDE REGEX "/src/android/")
# [ios] src/ios: the iOS app shell, added below for iOS only
list(FILTER SA_SOURCES EXCLUDE REGEX "/src/ios/")
# The code both games share (src/core, src/ui, src/settings, src/util, src/debug, src/disc; docs/SHARED_CODE.md) is the object
# library recomp_core (src/core/core.cmake), made by the runtime with the runner's flags and linked into the game on every platform
# (desktop, libmain.so, the iOS app); the mod manager's and RetroAchievements' files of src/core stay in this list.
include(src/core/core.cmake)
list(REMOVE_ITEM SA_SOURCES ${RECOMP_CORE_SOURCES})
list(FILTER SA_SOURCES EXCLUDE REGEX "/src/core/net/match\\.cpp$") # San Andreas' mods run the same rules themselves (src/core/net/rules)
list(FILTER SA_SOURCES EXCLUDE REGEX "/src/core/scripts/") # the script mods' module: games with Lua 5.0 scripts (core.cmake)
list(FILTER SA_SOURCES EXCLUDE REGEX "/src/core/mods/menu/") # the in-game Mods tab module (Bully; SA keeps its own sa_modmgr_ui)
# [sa] The in-game menus' languages (src/ui/lang/*.lang, ui/gametext.h) are built into the game as text: every platform (desktop, the
# .app, Android, iOS) has them with no file to find; a file in <data folder>/lang/ with the same code replaces one. A new file here is
# one more language (the configure step runs again by itself).
recomp_core_languages(SA_SOURCES)
# [sa] The races of multiplayer: the example mod examples/mods/multiplayer-race is built into the game as text, like the languages, so every
# platform has it with nothing to install (game/sa_lua.cpp runs it while this game is connected).
file(GLOB SA_RACE_FILES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/examples/mods/multiplayer-race/scripts/*.lua")
list(LENGTH SA_RACE_FILES SA_RACE_COUNT)
if(SA_RACE_COUNT EQUAL 0)
    message(FATAL_ERROR "examples/mods/multiplayer-race is missing: the game's races are built from it")
endif()
list(APPEND SA_RACE_FILES "${CMAKE_SOURCE_DIR}/examples/mods/multiplayer-race/mod.ini")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${SA_RACE_FILES})
set(SA_RACE_BODY "#include \"game/sa_lua_builtin.h\"\nnamespace gtasa::lua\n{\nconst BuiltinFile kRaceFiles[] = {\n")
foreach(f ${SA_RACE_FILES})
    file(READ "${f}" SA_RACE_TEXT)
    get_filename_component(SA_RACE_NAME "${f}" NAME)
    string(APPEND SA_RACE_BODY "{\"${SA_RACE_NAME}\", R\"RACEDATA(${SA_RACE_TEXT})RACEDATA\"},\n")
endforeach()
string(APPEND SA_RACE_BODY "{nullptr, nullptr}};\n}\n")
file(WRITE "${CMAKE_BINARY_DIR}/race_data.cpp.tmp" "${SA_RACE_BODY}")
execute_process(COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_BINARY_DIR}/race_data.cpp.tmp" "${CMAKE_BINARY_DIR}/race_data.cpp")
list(APPEND SA_SOURCES "${CMAKE_BINARY_DIR}/race_data.cpp")
# [sa] The other multiplayer modes: every folder of modes/ (docs/MULTIPLAYER_MODES.md) the same way, and modes/lib, what their scripts share and the
# races use too. modes/template is only there to be copied.
file(GLOB_RECURSE SA_MODE_FILES CONFIGURE_DEPENDS RELATIVE "${CMAKE_SOURCE_DIR}/modes" "${CMAKE_SOURCE_DIR}/modes/*.lua" "${CMAKE_SOURCE_DIR}/modes/*/mod.ini")
if(NOT "lib/mode.lua" IN_LIST SA_MODE_FILES)
    message(FATAL_ERROR "modes/lib is missing: the races and the other multiplayer modes are built from it")
endif()
set(SA_MODE_BODY "")
set(SA_LIB_BODY "")
foreach(f ${SA_MODE_FILES})
    if(f MATCHES "^lib/[^/]+\\.lua$")
        file(READ "${CMAKE_SOURCE_DIR}/modes/${f}" SA_MODE_TEXT)
        string(APPEND SA_LIB_BODY "{\"${f}\", R\"MODEDATA(${SA_MODE_TEXT})MODEDATA\"},\n")
    elseif(NOT f MATCHES "^template/" AND f MATCHES "^([^/]+)/(scripts/(.+\\.lua)|mod\\.ini)$")
        set(SA_MODE_FOLDER "${CMAKE_MATCH_1}")
        set(SA_MODE_NAME "${CMAKE_MATCH_3}")
        if(SA_MODE_NAME STREQUAL "")
            set(SA_MODE_NAME "mod.ini")
        endif()
        file(READ "${CMAKE_SOURCE_DIR}/modes/${f}" SA_MODE_TEXT)
        string(APPEND SA_MODE_BODY "{\"${SA_MODE_FOLDER}\", \"${SA_MODE_NAME}\", R\"MODEDATA(${SA_MODE_TEXT})MODEDATA\"},\n")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/modes/${f}")
endforeach()
# the rules every game with multiplayer shares (src/core/net/rules): lib/race, lib/fight, lib/track, lib/way, lib/calm
foreach(f race fight track way calm)
    file(READ "${CMAKE_SOURCE_DIR}/src/core/net/rules/${f}.lua" SA_MODE_TEXT)
    string(APPEND SA_LIB_BODY "{\"lib/${f}.lua\", R\"MODEDATA(${SA_MODE_TEXT})MODEDATA\"},\n")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/src/core/net/rules/${f}.lua")
endforeach()
file(WRITE "${CMAKE_BINARY_DIR}/modes_data.cpp.tmp" "#include \"game/sa_lua_modes.h\"\nnamespace gtasa::lua\n{\nconst ModeFile kModeFiles[] = {\n${SA_MODE_BODY}{nullptr, nullptr, nullptr}};\nconst BuiltinFile kLibFiles[] = {\n${SA_LIB_BODY}{nullptr, nullptr}};\n}\n")
execute_process(COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_BINARY_DIR}/modes_data.cpp.tmp" "${CMAKE_BINARY_DIR}/modes_data.cpp")
list(APPEND SA_SOURCES "${CMAKE_BINARY_DIR}/modes_data.cpp")
# VU1 microprograms compiled to C++ by tools/vu1_recomp.py (from the user's ELF; see game/sa/vu1_uploads.txt)
# (next to the EE code: generated/vu1 for generated/ee)
get_filename_component(SA_GENERATED_ROOT "${SA_GENERATED_DIR}" DIRECTORY)
set(SA_VU1_COMPILED "${SA_GENERATED_ROOT}/vu1/vu1_compiled.cpp")
# the tables and registration are vu1_compiled.cpp; the code itself is in vu1_compiled_partNN.cpp (about 2 MB each, so they compile in parallel)
file(GLOB _sa_vu1_parts CONFIGURE_DEPENDS "${SA_GENERATED_ROOT}/vu1/vu1_compiled_part*.cpp")
set(SA_VU1_SOURCES "")
if(EXISTS "${SA_VU1_COMPILED}")
    # the last parts hold the big untimed programs, the slowest files of the build: listed first, so they start first
    list(REVERSE _sa_vu1_parts)
    set(SA_VU1_SOURCES ${_sa_vu1_parts} "${SA_VU1_COMPILED}")
endif()
# [android] the split build: the generated sources go to the pack, never into libmain.so
set(SA_PACK_SOURCES "")
if(SA_VU1_SOURCES)
    if(SA_SPLIT)
        list(APPEND SA_PACK_SOURCES ${SA_VU1_SOURCES})
    else()
        list(INSERT SA_SOURCES 0 ${SA_VU1_SOURCES})
    endif()
endif()
# [sa] Recompiled .NM code overlays (generated-sa/overlays/*.cpp)
set(_sa_overlay_registry "${SA_GENERATED_ROOT}/overlays/sa_overlay_registry.cpp")
if(EXISTS "${_sa_overlay_registry}")
    file(GLOB _sa_overlay_sources CONFIGURE_DEPENDS "${SA_GENERATED_ROOT}/overlays/*.cpp")
    if(SA_SPLIT)
        list(APPEND SA_PACK_SOURCES ${_sa_overlay_sources})
    else()
        list(APPEND SA_SOURCES ${_sa_overlay_sources})
    endif()
endif()
# [sa] Second versions of the busiest functions, registers kept in host registers (generated-sa/fast/*.cpp, tools/fast_functions.py)
# and of the untimed VU1 programs (vu1_fast_*.cpp, tools/vu1_fast.py)
file(GLOB _sa_fast_sources CONFIGURE_DEPENDS "${SA_GENERATED_ROOT}/fast/fast_*.cpp" "${SA_GENERATED_ROOT}/fast/vu1_fast_*.cpp")
if(_sa_fast_sources)
    if(SA_SPLIT)
        list(APPEND SA_PACK_SOURCES ${_sa_fast_sources})
    else()
        list(APPEND SA_SOURCES ${_sa_fast_sources})
    endif()
endif()

# [sa] Faster register access and direct calls in the converted code (ps2xRuntime/host_include/runtime/ps2_guest_fast.h): which function
# runs at each address, from the converted code's own header; the second version (above) where there is one. Not on phones: the game
# pack's code stays what it is (tools/pack_content.py).
option(SA_GUEST_FAST "The converted code with its own register access and direct calls (OFF: as the headers have them)" ON)
set(PS2X_RUNNER_PCH_LAST "" CACHE INTERNAL "")
if(SA_GUEST_FAST AND SA_BUILD_GAME_RUNNER AND NOT ANDROID AND NOT IOS AND
   EXISTS "${SA_GENERATED_DIR}/ps2_recompiled_functions.h")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${SA_GENERATED_DIR}/ps2_recompiled_functions.h")
    file(STRINGS "${SA_GENERATED_DIR}/ps2_recompiled_functions.h" _sa_functions REGEX "void [A-Za-z0-9_]+_0x[0-9a-f]+\\(")
    list(TRANSFORM _sa_functions REPLACE "^.*void ([A-Za-z0-9_]+_0x([0-9a-f]+))[(].*$" "PS2_GUEST_FUNCTION(0x\\2u, \\1)")
    list(JOIN _sa_functions "\n" _sa_functions)
    set(_sa_second "")
    if(_sa_fast_sources AND EXISTS "${SA_GENERATED_ROOT}/fast/fast_table.cpp")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${SA_GENERATED_ROOT}/fast/fast_table.cpp")
        file(STRINGS "${SA_GENERATED_ROOT}/fast/fast_table.cpp" _sa_second REGEX "void fast_[0-9A-F]+\\(")
        list(TRANSFORM _sa_second REPLACE "^.*void fast_([0-9A-F]+)[(].*$" "PS2_GUEST_SECOND(0x\\1u, fast_\\1)")
        list(JOIN _sa_second "\n" _sa_second)
    endif()
    set(_sa_guest_fast "${CMAKE_BINARY_DIR}/guest_fast/ps2_guest_fast_pch.h")
    file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/guest_fast/ps2_guest_functions.inc" CONTENT "${_sa_functions}\n${_sa_second}\n" @ONLY)
    file(CONFIGURE OUTPUT "${_sa_guest_fast}" CONTENT
         "#pragma once\n#define PS2_GUEST_FUNCTIONS \"${CMAKE_BINARY_DIR}/guest_fast/ps2_guest_functions.inc\"
#include \"${CMAKE_SOURCE_DIR}/third_party/PS2Recomp/ps2xRuntime/host_include/runtime/ps2_guest_fast.h\"\n" @ONLY)
    set(PS2X_RUNNER_PCH_LAST "${_sa_guest_fast}" CACHE INTERNAL "")
endif()

if(SA_SPLIT)
    # libmain.so: no generated code (an empty runner folder); the pack: the EE code, VU1, overlays and its entry point
    set(_sa_no_generated "${CMAKE_BINARY_DIR}/sa-no-generated")
    file(MAKE_DIRECTORY "${_sa_no_generated}")
    set(PS2X_RUNNER_SOURCE_DIR "${_sa_no_generated}" CACHE PATH "" FORCE)
    if(SA_HAVE_GENERATED)
        file(GLOB _sa_generated_ee CONFIGURE_DEPENDS "${SA_GENERATED_DIR}/*.cpp")
        list(APPEND SA_PACK_SOURCES ${_sa_generated_ee} "${CMAKE_SOURCE_DIR}/src/android/pack_entry.cpp")
        if(IOS)
            list(APPEND SA_PACK_SOURCES "${CMAKE_SOURCE_DIR}/src/ios/game_pack_stamp.cpp")
        endif()
    else()
        set(SA_PACK_SOURCES "")
    endif()
    set(PS2X_GAME_LIBRARY_SOURCES "${SA_PACK_SOURCES}" CACHE STRING "" FORCE)
    set(PS2X_GAME_LIBRARY_SOURCE_DIR "${SA_GENERATED_DIR}" CACHE PATH "" FORCE)
else()
    set(PS2X_RUNNER_SOURCE_DIR "${SA_GENERATED_DIR}" CACHE PATH "" FORCE)
    set(PS2X_GAME_LIBRARY_SOURCES "" CACHE STRING "" FORCE)
endif()
# [sa] F5 > Mods > Profile: the launcher's mods_meta.json model (the same file as tools/mod_profiles.py) is the game's too, not a second copy
list(APPEND SA_SOURCES "${CMAKE_SOURCE_DIR}/launcher/model/mod_meta.cpp")
set(PS2X_RUNNER_EXTRA_SOURCES "${SA_SOURCES}" CACHE STRING "" FORCE)
set(PS2X_RUNNER_CORE_SOURCES "${RECOMP_CORE_SOURCES}" CACHE STRING "" FORCE)
set(PS2X_RUNNER_MAIN "${CMAKE_SOURCE_DIR}/src/main.cpp" CACHE FILEPATH "" FORCE)

set(PS2X_PARALLEL_GS_DIR "${CMAKE_SOURCE_DIR}/third_party/parallel-gs" CACHE PATH "" FORCE)
# [android] The APK's native libraries (docs/ANDROID.md), one loaded per run by SDL's Java activity (SAActivity):
# libsmoke.so, the graphics test on the platform layer, the Vulkan RHI and the presenter (always), and libmain.so, the
# game (below, with the generated code). SDL3 is linked whole into each: its JNI entry points are only reached from Java.
if(ANDROID)
    add_subdirectory(src/platform)
    add_subdirectory(src/rhi)
    add_subdirectory(src/render)
    include(src/android/app.cmake)
    recomp_android_smoke("GTA San Andreas Recompiled" "sa")
    recomp_android_probe()
    recomp_android_build_malloc()
endif()
if(SA_BUILD_GAME_RUNNER)
    if(NOT ANDROID) # [android] added above
        add_subdirectory(src/platform)
        add_subdirectory(src/rhi)
        add_subdirectory(src/render)
    endif()
    add_library(sa_host INTERFACE)
    target_link_libraries(sa_host INTERFACE sa_platform sa_render)
    set(PS2X_HOST_PLATFORM_TARGET sa_host CACHE STRING "" FORCE)
endif()
add_subdirectory(third_party/PS2Recomp)
recomp_core_finish() # its include folders
if(TARGET ps2x_tests)
    target_sources(ps2x_tests PRIVATE "${CMAKE_SOURCE_DIR}/src/debug/watch.cpp")
endif()
include(src/util/win_utf8.cmake) # [sa] Windows: paths and names in any alphabet
sa_windows_utf8(ps2EntryRunner)
sa_windows_utf8(ps2_recomp)
sa_windows_utf8(ps2_analyzer)

if(SA_BUILD_GAME_RUNNER)
    set_target_properties(ps2EntryRunner PROPERTIES OUTPUT_NAME "sa")
    # The main build tree (build/release) puts sa.exe, its DLLs and sa.ini at the top of build/ instead of
    # build/release/third_party/PS2Recomp/ps2xRuntime; other trees (PGO training's build/pgo-gen) keep theirs.
    # SA_GAME_DIR: the build folder chosen elsewhere (tools/toolchain.py passes it for the main tree).
    set(SA_GAME_DIR "" CACHE PATH "Where sa.exe, its DLLs and sa.ini go (empty: build/ for build/release)")
    string(TOLOWER "${CMAKE_BINARY_DIR}" _sa_binary_dir)
    string(TOLOWER "${CMAKE_SOURCE_DIR}/build/release" _sa_main_tree)
    if(SA_GAME_DIR)
        set_target_properties(ps2EntryRunner PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${SA_GAME_DIR}")
    elseif(_sa_binary_dir STREQUAL _sa_main_tree)
        set_target_properties(ps2EntryRunner PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/build")
    endif()
    target_include_directories(ps2EntryRunner PRIVATE "${CMAKE_SOURCE_DIR}/src")
    # [sa] DLSS (src/rhi/CMakeLists.txt SA_STREAMLINE): NVIDIA's signed DLLs next to sa.exe, loaded only when DLSS is chosen
    if(SA_STREAMLINE_DLLS)
        list(TRANSFORM SA_STREAMLINE_DLLS PREPEND "${SA_STREAMLINE_BIN}/" OUTPUT_VARIABLE _sa_sl_files)
        add_custom_target(sa_streamline_dlls
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${_sa_sl_files} "$<TARGET_FILE_DIR:ps2EntryRunner>"
            VERBATIM)
        add_dependencies(ps2EntryRunner sa_streamline_dlls)
    endif()
    # [sa] wide ids stage 0: where the recompiled code reads the model-info table (tools/relocate_tables.py rewrote it; the
    # generated folder's relocate_tables.json says where). 0x7A8780 = the PS2 game's own address (no relocation pass).
    set(SA_MODELINFO_PTRS_BASE "0x007A8780" CACHE STRING "Guest address of CModelInfo::ms_modelInfoPtrs in the recompiled code (tools/relocate_tables.py)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_MODELINFO_PTRS_BASE=${SA_MODELINFO_PTRS_BASE}u")
    set(SA_STREAMINFO_BASE "0x007C3C70" CACHE STRING "Guest address of CStreamingInfo[] in the recompiled code (tools/relocate_tables.py)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_STREAMINFO_BASE=${SA_STREAMINFO_BASE}u")
    set(SA_CARGEN_BASE "0x007BC770" CACHE STRING "Guest address of CTheCarGenerators::CarGeneratorArray in the recompiled code (tools/relocate_tables.py)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_CARGEN_BASE=${SA_CARGEN_BASE}u")
    set(SA_CARGEN_CAPACITY "400" CACHE STRING "Capacity of CTheCarGenerators::CarGeneratorArray (400 unrelocated, 1000 relocated)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_CARGEN_CAPACITY=${SA_CARGEN_CAPACITY}u")
    set(SA_IMAGE_BASE "0x007FE850" CACHE STRING "Guest address of CStreaming::ms_files in the recompiled code (tools/relocate_tables.py)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_IMAGE_BASE=${SA_IMAGE_BASE}u")
    set(SA_IMAGE_CAPACITY "8" CACHE STRING "Capacity of CStreaming::ms_files (8 unrelocated, 120 relocated)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_IMAGE_CAPACITY=${SA_IMAGE_CAPACITY}u")
    set(SA_OBJECTDAT_BASE "0x006A2F70" CACHE STRING "Guest address of CObjectData::ms_aObjectInfo in the recompiled code (tools/relocate_tables.py)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_OBJECTDAT_BASE=${SA_OBJECTDAT_BASE}u")
    set(SA_OBJECTDAT_CAPACITY "160" CACHE STRING "Capacity of CObjectData::ms_aObjectInfo (160 unrelocated, 500 relocated)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_OBJECTDAT_CAPACITY=${SA_OBJECTDAT_CAPACITY}u")
    set(SA_CARCOLS_BASE "0x007B7320" CACHE STRING "Guest address of CVehicleModelInfo::ms_vehicleColourTable in the recompiled code (tools/relocate_tables.py)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_CARCOLS_BASE=${SA_CARCOLS_BASE}u")
    set(SA_CARCOLS_CAPACITY "128" CACHE STRING "Capacity of CVehicleModelInfo::ms_vehicleColourTable (128 unrelocated, 400 relocated)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_CARCOLS_CAPACITY=${SA_CARCOLS_CAPACITY}u")
    set(SA_DARKEL_BASE "0x008014E0" CACHE STRING "Guest address of CDarkel::RegisteredKills in the recompiled code (tools/relocate_tables.py)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_DARKEL_BASE=${SA_DARKEL_BASE}u")
    set(SA_DARKEL_CAPACITY "800" CACHE STRING "Capacity of CDarkel::RegisteredKills (800 unrelocated, 15080 + SA_ID_EXTRA relocated)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_DARKEL_CAPACITY=${SA_DARKEL_CAPACITY}u")
    set(SA_RENDERLISTS_WIDE "1" CACHE STRING "Widen CRenderer visible/LOD/invisible lists (1 = wide, 0 = original)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_RENDERLISTS_WIDE=${SA_RENDERLISTS_WIDE}")
    set(SA_VISLIST_BASE "0x00703BC0" CACHE STRING "Guest address of CRenderer::ms_aVisibleEntityPtrs in the recompiled code (tools/relocate_tables.py)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_VISLIST_BASE=${SA_VISLIST_BASE}u")
    set(SA_VISLIST_CAPACITY "1000" CACHE STRING "Capacity of CRenderer::ms_aVisibleEntityPtrs (1000 unrelocated, 3000 relocated)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_VISLIST_CAPACITY=${SA_VISLIST_CAPACITY}u")
    set(SA_LODLIST_BASE "0x00704B80" CACHE STRING "Guest address of CRenderer::ms_aVisibleLodPtrs in the recompiled code (tools/relocate_tables.py)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_LODLIST_BASE=${SA_LODLIST_BASE}u")
    set(SA_LODLIST_CAPACITY "1000" CACHE STRING "Capacity of CRenderer::ms_aVisibleLodPtrs (1000 unrelocated, 3000 relocated)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_LODLIST_CAPACITY=${SA_LODLIST_CAPACITY}u")
    set(SA_INVLIST_BASE "0x00705C40" CACHE STRING "Guest address of CRenderer::ms_aInVisibleEntityPtrs in the recompiled code (tools/relocate_tables.py)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_INVLIST_BASE=${SA_INVLIST_BASE}u")
    set(SA_INVLIST_CAPACITY "149" CACHE STRING "Capacity of CRenderer::ms_aInVisibleEntityPtrs (149 unrelocated, 300 relocated)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_INVLIST_CAPACITY=${SA_INVLIST_CAPACITY}u")
    set(SA_SCRATCHLOD_BASE "0x70000018" CACHE STRING "Guest address of scratchpad LOD render list in the recompiled code (tools/relocate_tables.py)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_SCRATCHLOD_BASE=${SA_SCRATCHLOD_BASE}u")
    set(SA_SCRATCHLOD_CAPACITY "1019" CACHE STRING "Capacity of scratchpad LOD render list (1019 unrelocated, 4096 relocated)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_SCRATCHLOD_CAPACITY=${SA_SCRATCHLOD_CAPACITY}u")
    set(SA_LOADEDVEH_WIDE "1" CACHE STRING "Widen CStreaming::ms_pedsLoaded, the loaded pedestrian models (1 = wide, 0 = original)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_LOADEDVEH_WIDE=${SA_LOADEDVEH_WIDE}")
    set(SA_LOADEDVEH_BASE "0x007FE6B0" CACHE STRING "Guest address of CStreaming::ms_pedsLoaded in the recompiled code (tools/relocate_tables.py)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_LOADEDVEH_BASE=${SA_LOADEDVEH_BASE}u")
    set(SA_LOADEDVEH_CAPACITY "8" CACHE STRING "Capacity of CStreaming::ms_pedsLoaded (8 unrelocated, 64 relocated)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_LOADEDVEH_CAPACITY=${SA_LOADEDVEH_CAPACITY}u")
    set(SA_CARGRP_WIDE "1" CACHE STRING "Widen CPopulation::m_CarGroups (1 = wide, 0 = original)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_CARGRP_WIDE=${SA_CARGRP_WIDE}")
    set(SA_CARMODS_SLOTS "18" CACHE STRING "Upgrade slots per vehicle model (18 inline, 64 with the host side table; tools/relocate_tables.py carmods)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_CARMODS_SLOTS=${SA_CARMODS_SLOTS}u")
    set(SA_CARGRP_BASE "0x006A1FF0" CACHE STRING "Guest address of CPopulation::m_CarGroups in the recompiled code (tools/relocate_tables.py)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_CARGRP_BASE=${SA_CARGRP_BASE}u")
    set(SA_CARGRP_CAPACITY "34" CACHE STRING "Group count capacity of CPopulation::m_CarGroups (34 unrelocated, 64 relocated)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_CARGRP_CAPACITY=${SA_CARGRP_CAPACITY}u")
    set(SA_CARGRP_MEMBERS "23" CACHE STRING "Member stride of CPopulation::m_CarGroups (23 unrelocated, 64 relocated)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_CARGRP_MEMBERS=${SA_CARGRP_MEMBERS}u")
    set(SA_CARGRPCNT_BASE "0x006A2690" CACHE STRING "Guest address of CPopulation::m_nNumCarsInGroup in the recompiled code (tools/relocate_tables.py)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_CARGRPCNT_BASE=${SA_CARGRPCNT_BASE}u")
    set(SA_PEDGRP_BASE "0x006A1690" CACHE STRING "Guest address of CPopulation::m_PedGroups in the recompiled code (tools/relocate_tables.py)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_PEDGRP_BASE=${SA_PEDGRP_BASE}u")
    set(SA_PEDGRP_CAPACITY "57" CACHE STRING "Group count capacity of CPopulation::m_PedGroups (57 unrelocated, 64 relocated)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_PEDGRP_CAPACITY=${SA_PEDGRP_CAPACITY}u")
    set(SA_PEDGRPCNT_BASE "0x006A2610" CACHE STRING "Guest address of CPopulation::m_nNumPedsInGroup in the recompiled code (tools/relocate_tables.py)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_PEDGRPCNT_BASE=${SA_PEDGRPCNT_BASE}u")
    set(SA_ID_EXTRA "5900" CACHE STRING "Wide ids (S-layout): W extra model ids, the stream kind bases move up by W (tools/relocate_tables.py --shift W)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_ID_EXTRA=${SA_ID_EXTRA}u")
    set(SA_TXD_EXTRA "2390" CACHE STRING "Wide ids: extra TXD slots beyond 3610 (tools/relocate_tables.py --shift-txd)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_TXD_EXTRA=${SA_TXD_EXTRA}u")
    set(SA_COL_EXTRA "145" CACHE STRING "Wide ids: extra COL slots beyond 255, default on (145 = 400 slots + CColModel slot widening; 0 = original 255) (tools/relocate_tables.py --shift-col)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_COL_EXTRA=${SA_COL_EXTRA}u")
    set(SA_IPL_EXTRA "0" CACHE STRING "Wide ids: extra IPL slots beyond 256 (tools/relocate_tables.py --shift-ipl)")
    target_compile_definitions(ps2EntryRunner PRIVATE "SA_IPL_EXTRA=${SA_IPL_EXTRA}u")
    # [sa] A phone build must be given the recompiled code's numbers (tools/table_layout.py: tools/android.py and tools/ios.py
    # pass them; build.py on a computer). The defaults above are the disc's own tables, which no pack's code reads any more:
    # 0.1.0 and 0.1.1 shipped like that. sa_wideids.h has the same check for every compiler.
    if((ANDROID OR IOS) AND SA_ID_EXTRA GREATER 0 AND (SA_MODELINFO_PTRS_BASE STREQUAL "0x007A8780" OR SA_STREAMINFO_BASE STREQUAL "0x007C3C70"))
        message(FATAL_ERROR "SA_MODELINFO_PTRS_BASE / SA_STREAMINFO_BASE are the disc's own addresses, but the recompiled code "
                            "has its tables moved: the app would read other memory than its game pack. Build with tools/android.py "
                            "or tools/ios.py, which pass the numbers of tools/relocate_tables.py (python3 tools/table_layout.py print)")
    endif()
    # [android] the game as libmain.so: SDL's activity calls SDL_main (src/android/game_main.cpp), which runs main.cpp's
    # main, renamed sa_game_main there (kept out of the unity batches, so the rename stays in it)
    if(ANDROID)
        recomp_android_main("${CMAKE_SOURCE_DIR}/src/main.cpp" sa_game_main
                            "${CMAKE_SOURCE_DIR}/src/android/android_game_sa.cpp" "${CMAKE_SOURCE_DIR}/src/android/https_android.cpp")
    endif()
    # [ios] the game as an app bundle (docs/IOS.md); the recompiled code is a library in it (SA_SPLIT), signed with the app, as
    # iOS runs no other code. src/ios/ios_main.mm is the entry point (SDL's UIKit app
    # delegate calls it); main.cpp's main is renamed sa_game_main there, as on Android. tools/ios.py signs the bundle.
    if(IOS)
        include("${CMAKE_SOURCE_DIR}/src/ios/ios.cmake")
    endif()
    if(SA_SPLIT)
        # libmain.so: the pack loader, and the overlay dispatcher's calls compiled in (they reach the pack's overlays)
        recomp_pack_loader()
        target_sources(ps2EntryRunner PRIVATE src/android/pack_overlays_sa.cpp)
        set_source_files_properties(src/android/pack_overlays_sa.cpp TARGET_DIRECTORY ps2EntryRunner PROPERTIES
                                    SKIP_UNITY_BUILD_INCLUSION ON SKIP_PRECOMPILE_HEADERS ON)
        set_property(SOURCE "${CMAKE_SOURCE_DIR}/src/game/sa_overrides.cpp" TARGET_DIRECTORY ps2EntryRunner
                     APPEND PROPERTY COMPILE_DEFINITIONS "SA_HAVE_SA_OVERLAYS=1;SA_SPLIT_RUNTIME=1")
        if(TARGET ps2GameLibrary)
            # the pack: libsa_game.so. Its overlay registry's namespace renamed: libmain.so's sa_overlays:: functions
            # (pack_loader.cpp) are exported and would otherwise be bound in its place
            set_target_properties(ps2GameLibrary PROPERTIES OUTPUT_NAME "sa_game") # iOS: recomp_ios_pack_library
            target_include_directories(ps2GameLibrary PRIVATE "${CMAKE_SOURCE_DIR}/src")
            set(_sa_pack_defs "SA_PACK_ABI=\"${SA_PACK_ABI}\"" "SA_PACK_ELF_SHA1=\"${SA_PACK_ELF_SHA1}\""
                              "SA_PACK_SOURCE=\"${SA_PACK_SOURCE}\"")
            # VU1 and the overlays out of the unity batches, as in the single-library build
            set(_sa_pack_own ${_sa_overlay_sources})
            list(APPEND _sa_pack_own ${SA_VU1_SOURCES} ${_sa_fast_sources})
            if(_sa_fast_sources)
                set_property(SOURCE ${_sa_fast_sources} TARGET_DIRECTORY ps2GameLibrary APPEND PROPERTY INCLUDE_DIRECTORIES
                             "${CMAKE_SOURCE_DIR}/third_party/PS2Recomp/ps2xRuntime/host_include")
            endif()
            if(_sa_pack_own)
                set_source_files_properties(${_sa_pack_own} TARGET_DIRECTORY ps2GameLibrary PROPERTIES
                                            SKIP_UNITY_BUILD_INCLUSION ON SKIP_PRECOMPILE_HEADERS ON)
            endif()
            if(EXISTS "${_sa_overlay_registry}")
                list(APPEND _sa_pack_defs SA_PACK_HAVE_OVERLAYS=1)
                set_source_files_properties("${_sa_overlay_registry}" TARGET_DIRECTORY ps2GameLibrary PROPERTIES
                                            COMPILE_DEFINITIONS "sa_overlays=sa_overlays_pack" SKIP_UNITY_BUILD_INCLUSION ON)
            endif()
            set_source_files_properties(src/android/pack_entry.cpp TARGET_DIRECTORY ps2GameLibrary PROPERTIES
                                        COMPILE_DEFINITIONS "${_sa_pack_defs}" SKIP_UNITY_BUILD_INCLUSION ON
                                        SKIP_PRECOMPILE_HEADERS ON)
            # every undefined symbol must be the runtime's (libmain.so): a missing one fails the link, not the phone
            if(IOS) # there the app's symbols are looked up when the library is loaded
                recomp_ios_pack_library(sa)
            else()
                target_link_options(ps2GameLibrary PRIVATE "LINKER:--no-undefined")
            endif()
        endif()
    elseif(EXISTS "${_sa_overlay_registry}")
        set_property(SOURCE "${CMAKE_SOURCE_DIR}/src/game/sa_overrides.cpp" TARGET_DIRECTORY ps2EntryRunner
                     APPEND PROPERTY COMPILE_DEFINITIONS "SA_HAVE_SA_OVERLAYS=1")
    endif()
    # [sa] the build the bug capture's state.txt and the run log name (src/game/sa_bugshot.cpp, sa_diag.cpp; the capture itself is src/core/capture/problem_capture.cpp): VERSION and the commit at configure time
    # read again when it changes: multiplayer lets only equal versions play together, and a tree that kept the old number was refused by the others
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/VERSION")
    file(STRINGS "${CMAKE_SOURCE_DIR}/VERSION" _sa_version LIMIT_COUNT 1)
    # a git checkout: git describe. A tree made by the launcher's update or a GitHub tarball has no .git (and may sit inside
    # somebody else's repository, which must not name it): the commit the update wrote to .sa-source-commit, else the one in the
    # folder's name ("<owner>-<repo>-<sha>" is what GitHub's tarballs unpack to), else empty - VERSION alone
    set(_sa_commit "")
    if(EXISTS "${CMAKE_SOURCE_DIR}/.git")
        execute_process(COMMAND git describe --always --dirty WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
                        OUTPUT_VARIABLE _sa_commit OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    endif()
    if(NOT _sa_commit AND EXISTS "${CMAKE_SOURCE_DIR}/.sa-source-commit")
        file(STRINGS "${CMAKE_SOURCE_DIR}/.sa-source-commit" _sa_commit LIMIT_COUNT 1)
        string(SUBSTRING "${_sa_commit}" 0 7 _sa_commit)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/.sa-source-commit")
    endif()
    if(NOT _sa_commit)
        get_filename_component(_sa_dirname "${CMAKE_SOURCE_DIR}" NAME)
        if(_sa_dirname MATCHES "-([0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f]+)$")
            string(SUBSTRING "${CMAKE_MATCH_1}" 0 7 _sa_commit)
        endif()
    endif()
    set_property(SOURCE "${CMAKE_SOURCE_DIR}/src/game/sa_bugshot.cpp" "${CMAKE_SOURCE_DIR}/src/game/sa_diag.cpp" "${CMAKE_SOURCE_DIR}/src/main.cpp" TARGET_DIRECTORY ps2EntryRunner APPEND PROPERTY
                 COMPILE_DEFINITIONS "SA_BUILD_VERSION=\"${_sa_version}\"" "SA_BUILD_COMMIT=\"${_sa_commit}\""
                 "SA_BUILD_TYPE=\"${CMAKE_BUILD_TYPE}\"")
    target_link_libraries(ps2EntryRunner PRIVATE sa_host) # main.cpp: settings menu (Dear ImGui), presenter aspect
    if(CMAKE_SYSTEM_NAME STREQUAL "FreeBSD")
        target_link_libraries(ps2EntryRunner PRIVATE execinfo) # backtrace() (src/debug/crash.cpp)
    endif()
    # [sa] Lua 5.4 core for mod scripts (src/game/sa_lua.cpp, docs/MODS.md); third_party/lua holds only what is built here
    file(GLOB _sa_lua_sources CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/third_party/lua/*.c")
    add_library(sa_lua STATIC ${_sa_lua_sources})
    target_include_directories(sa_lua PUBLIC "${CMAKE_SOURCE_DIR}/third_party/lua")
    if(NOT MSVC)
        target_compile_options(sa_lua PRIVATE -O2 -w)
    endif()
    target_link_libraries(ps2EntryRunner PRIVATE sa_lua)
    # [sa] rcheevos (RetroAchievements client, MIT; src/core/achievements, docs/ACHIEVEMENTS.md): linked into the game / the phone's
    # host library (libmain.so), never into the game pack (ps2GameLibrary). Idle unless the achievements switch is on.
    add_subdirectory(third_party/rcheevos)
    target_link_libraries(ps2EntryRunner PRIVATE sa_rcheevos) # its headers: _sa_own below
    # [sa] the token store's platform calls (src/core/achievements/store.cpp): the Keychain / CoreFoundation (Apple), DPAPI (Windows)
    if(APPLE)
        target_link_libraries(ps2EntryRunner PRIVATE "-framework Security" "-framework CoreFoundation")
    elseif(WIN32)
        target_link_libraries(ps2EntryRunner PRIVATE crypt32)
    endif()
    # [sa] gameplay recording (src/core/capture/record.cpp, docs/RECORDING.md): macOS encodes with AVFoundation (H.264 / AAC)
    if(APPLE AND NOT IOS)
        target_sources(ps2EntryRunner PRIVATE "${CMAKE_SOURCE_DIR}/src/core/capture/record_apple.mm")
        set_source_files_properties("${CMAKE_SOURCE_DIR}/src/core/capture/record_apple.mm" TARGET_DIRECTORY ps2EntryRunner PROPERTIES
                                    COMPILE_OPTIONS "-fobjc-arc" SKIP_UNITY_BUILD_INCLUSION ON SKIP_PRECOMPILE_HEADERS ON)
        target_link_libraries(ps2EntryRunner PRIVATE "-framework AVFoundation" "-framework CoreMedia" "-framework CoreVideo"
                              "-framework Accelerate" "-framework Foundation")
    endif()
    # [sa] The function table's registration (register_functions.cpp, and register_functions_partNN.cpp when the recompiler
    # split it: about 2 MB each) is compiled one file per job: in a unity batch the parts would be one 30 MB translation
    # unit again, alone on one core at the end of the build. An older unsplit tree is just register_functions.cpp.
    file(GLOB _sa_register_sources CONFIGURE_DEPENDS "${SA_GENERATED_DIR}/register_functions*.cpp")
    if(_sa_register_sources)
        set_source_files_properties(${_sa_register_sources} TARGET_DIRECTORY ps2EntryRunner
                                    PROPERTIES SKIP_UNITY_BUILD_INCLUSION TRUE)
        if(TARGET ps2GameLibrary)
            set_source_files_properties(${_sa_register_sources} TARGET_DIRECTORY ps2GameLibrary
                                        PROPERTIES SKIP_UNITY_BUILD_INCLUSION TRUE)
        endif()
    endif()
    # Our own sources aren't generated code; keep them out of the unity batches.
    set_source_files_properties(${SA_SOURCES} "${CMAKE_SOURCE_DIR}/src/main.cpp"
        TARGET_DIRECTORY ps2EntryRunner
        PROPERTIES SKIP_UNITY_BUILD_INCLUSION TRUE SKIP_PRECOMPILE_HEADERS TRUE)
    # [sa] The converted code is in the same target, and Ninja compiles a file again when its command is another one: an include
    # folder, definition or option added to the TARGET makes every player's next update compile the whole game again (20 minutes to
    # hours). What only our own sources need goes to them alone, here. tools/generated_command_check.py compares the converted code's
    # command with the last release's.
    set(_sa_own "${CMAKE_SOURCE_DIR}/src/main.cpp")
    if(_sa_fast_sources AND NOT SA_SPLIT)
        list(APPEND _sa_own ${_sa_fast_sources})
        if(PS2X_RUNNER_PCH_LAST)
            set_property(SOURCE ${_sa_fast_sources} TARGET_DIRECTORY ps2EntryRunner APPEND PROPERTY COMPILE_DEFINITIONS
                         "PS2_GUEST_FAST_HEADER=\"${PS2X_RUNNER_PCH_LAST}\"")
        endif()
    endif()
    foreach(_sa_source ${SA_SOURCES})
        string(FIND "${_sa_source}" "${SA_GENERATED_ROOT}/" _sa_at)
        if(NOT _sa_at EQUAL 0)
            list(APPEND _sa_own "${_sa_source}")
        endif()
    endforeach()
    set_property(SOURCE ${_sa_own} TARGET_DIRECTORY ps2EntryRunner APPEND PROPERTY INCLUDE_DIRECTORIES
                 "${CMAKE_SOURCE_DIR}/third_party/PS2Recomp/ps2xRuntime/host_include" "$<TARGET_PROPERTY:sa_rcheevos,SA_HEADERS>")
else()
    message(STATUS "No generated code in ${SA_GENERATED_DIR}: building tools only. Run python tools/build.py --recompile.")
endif()

# Debug symbols for the runtime and our code (not the 240 MB of generated code),
# so the sampling profiler and debuggers can name host functions.
option(SA_RUNTIME_DEBUG_INFO "Emit CodeView debug info for runtime + launcher" ON)
if(SA_RUNTIME_DEBUG_INFO AND MSVC)
    foreach(t ps2_runtime ps2_iop)
        if(TARGET ${t})
            target_compile_options(${t} PRIVATE /Z7)
        endif()
    endforeach()
    if(SA_BUILD_GAME_RUNNER)
        set_source_files_properties(${SA_SOURCES} ${RECOMP_CORE_SOURCES} "${CMAKE_SOURCE_DIR}/src/main.cpp"
            TARGET_DIRECTORY ps2EntryRunner PROPERTIES COMPILE_OPTIONS "/Z7")
        target_link_options(ps2EntryRunner PRIVATE /DEBUG)
        target_link_libraries(ps2EntryRunner PRIVATE dbghelp)
    endif()
elseif(SA_RUNTIME_DEBUG_INFO AND MINGW)
    # llvm-mingw: CodeView in a PDB, as clang-cl's /Z7 /DEBUG - dbghelp (src/debug: crash handler, profiler) and
    # tools/minidbg.py read it the same way
    foreach(t ps2_runtime ps2_iop)
        if(TARGET ${t})
            target_compile_options(${t} PRIVATE -g -gcodeview)
        endif()
    endforeach()
    if(SA_BUILD_GAME_RUNNER)
        set_source_files_properties(${SA_SOURCES} ${RECOMP_CORE_SOURCES} "${CMAKE_SOURCE_DIR}/src/main.cpp"
            TARGET_DIRECTORY ps2EntryRunner PROPERTIES COMPILE_OPTIONS "-g;-gcodeview")
        target_link_options(ps2EntryRunner PRIVATE -g -Wl,--pdb=)
        target_link_libraries(ps2EntryRunner PRIVATE dbghelp)
    endif()
elseif(SA_RUNTIME_DEBUG_INFO)
    # Linux: line tables for the crash handler / profiler (src/debug, symbolized with llvm-symbolizer); frame pointers
    # for their backtraces
    foreach(t ps2_runtime ps2_iop)
        if(TARGET ${t})
            target_compile_options(${t} PRIVATE -gline-tables-only -fno-omit-frame-pointer)
        endif()
    endforeach()
    if(SA_BUILD_GAME_RUNNER)
        set_source_files_properties(${SA_SOURCES} ${RECOMP_CORE_SOURCES} "${CMAKE_SOURCE_DIR}/src/main.cpp"
            TARGET_DIRECTORY ps2EntryRunner PROPERTIES COMPILE_OPTIONS "-gline-tables-only;-fno-omit-frame-pointer")
        target_link_options(ps2EntryRunner PRIVATE -rdynamic)
    endif()
endif()
# A sanitizer build for hunting memory bugs (SA_SANITIZE=address through tools/build.py, default off; docs/DEBUGGING.md):
# the host code is instrumented - src/ (main.cpp, the game layer, platform, RHI, renderer, Dear ImGui) and the runtime
# (ps2_runtime, ps2_iop) - while the generated game code (EE functions, VU1 programs, overlays) is not: it stays
# buildable and fast, and its own memory is the guest's RAM anyway. Desktop clang only; never for a release.
set(SA_SANITIZE "" CACHE STRING "Sanitizer for the host code: empty (off) or address")
if(SA_SANITIZE AND SA_BUILD_GAME_RUNNER AND NOT MSVC AND NOT ANDROID)
    if(NOT SA_SANITIZE STREQUAL "address")
        message(FATAL_ERROR "SA_SANITIZE=${SA_SANITIZE}: only 'address' is supported")
    endif()
    set(_sa_san_flags -fsanitize=address -fno-omit-frame-pointer -fno-optimize-sibling-calls -g)
    message(STATUS "SA_SANITIZE=address: host code instrumented with AddressSanitizer (generated code is not)")
    foreach(t ps2_runtime ps2_iop sa_platform sa_render sa_rhi imgui)
        if(TARGET ${t})
            target_compile_options(${t} PRIVATE ${_sa_san_flags})
        endif()
    endforeach()
    # our own sources in the runner (SA_SOURCES also lists the generated VU1 parts and overlays: those stay plain)
    set(_sa_san_sources "${CMAKE_SOURCE_DIR}/src/main.cpp")
    foreach(_src IN LISTS SA_SOURCES RECOMP_CORE_SOURCES)
        if(_src MATCHES "^${CMAKE_SOURCE_DIR}/src/")
            list(APPEND _sa_san_sources "${_src}")
        endif()
    endforeach()
    set_property(SOURCE ${_sa_san_sources} TARGET_DIRECTORY ps2EntryRunner APPEND PROPERTY COMPILE_OPTIONS ${_sa_san_flags})
    target_link_options(ps2EntryRunner PRIVATE -fsanitize=address)
endif()
# [sa] the instrumented build (tools/build.py --opt pgo --train) leaves the compiled VU1 programs out: they run on the render worker, each
# takes minutes to compile with counters, and the training run would crawl
if(SA_VU1_SOURCES AND SA_BUILD_GAME_RUNNER AND PS2X_PGO STREQUAL "GEN")
    set_property(SOURCE ${SA_VU1_SOURCES} TARGET_DIRECTORY ps2EntryRunner APPEND PROPERTY COMPILE_OPTIONS -fno-profile-instr-generate)
endif()
# [sa] The VU1 programs were half of the whole compile. What the game runs is their fast version (vu1_fast_part*.cpp): the same speed without
# the passes that take most of the time. The untimed versions (vu1u_*, behind it: SA_UNTIMED_FAST=0) and the exact ones (PS2X_VU1_FAST=0) are
# only compiled lightly. All of them outside link-time optimisation: one big function each, the linker would do the work again. The rest of
# the parts (vu1c_*_t, what runs on the VU1) stays as it was. tools/device_pack.py has the same flags for the phone.
if(SA_VU1_SOURCES AND _sa_fast_sources AND SA_BUILD_GAME_RUNNER AND CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND NOT CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
    set(_sa_vu1_light "-fno-lto" "-fno-unroll-loops")
    set(_sa_vu1_fast "")
    # LLVM's own switches come and go with its versions (clang 23 has no -enable-pre): each only where this compiler takes it
    include(CheckCXXSourceCompiles)
    foreach(_switch rotation-max-header-size=0 enable-misched=false enable-load-pre=false enable-pre=false)
        string(MAKE_C_IDENTIFIER "SA_LLVM_${_switch}" _known)
        set(CMAKE_REQUIRED_FLAGS "-mllvm -${_switch}")
        set(CMAKE_REQUIRED_QUIET ON)
        check_cxx_source_compiles("int main() { return 0; }" ${_known})
        unset(CMAKE_REQUIRED_FLAGS)
        unset(CMAKE_REQUIRED_QUIET)
        if(${_known} AND _switch MATCHES "pre=")
            list(APPEND _sa_vu1_fast -mllvm "-${_switch}")
        elseif(${_known})
            list(APPEND _sa_vu1_light -mllvm "-${_switch}")
        endif()
    endforeach()
    set(_sa_vu1_target ps2EntryRunner)
    if(SA_SPLIT)
        set(_sa_vu1_target ps2GameLibrary)
    endif()
    foreach(_part IN LISTS _sa_vu1_parts)
        file(STRINGS "${_part}" _sa_timed REGEX "^Vu1CompiledResult vu1c_[a-z0-9_]+_t[(]" LIMIT_COUNT 1)
        if(NOT _sa_timed)
            set_property(SOURCE "${_part}" TARGET_DIRECTORY ${_sa_vu1_target} APPEND PROPERTY COMPILE_OPTIONS "-O1" ${_sa_vu1_light})
        endif()
    endforeach()
    foreach(_part IN LISTS _sa_fast_sources)
        if(_part MATCHES "/vu1_fast_part[0-9]+[.]cpp$")
            set_property(SOURCE "${_part}" TARGET_DIRECTORY ${_sa_vu1_target} APPEND PROPERTY COMPILE_OPTIONS
                         "-O2" ${_sa_vu1_light} ${_sa_vu1_fast})
        endif()
    endforeach()
endif()
# [sa] Clang 23 ThinLTO CodeGenPrepare crashes (0xC0000005 in llvm::salvageDebugInfo / RecursivelyDeleteDeadPHINode)
# on vu1c_p172_c0_t in llvm-mingw 20261020. Identify the generated VU1 part defining it by symbol/content rather than
# by part number, and keep that translation unit outside ThinLTO. Also honour SA_NO_LTO_SOURCES for crash recovery.
set(SA_NO_LTO_SOURCES "" CACHE STRING "Source files compiled without LTO (-fno-lto)")
if(SA_BUILD_GAME_RUNNER AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
        set(_sa_no_lto_flag "/clang:-fno-lto")
    else()
        set(_sa_no_lto_flag "-fno-lto")
    endif()
    set(_sa_no_lto_target ps2EntryRunner)
    if(SA_SPLIT AND TARGET ps2GameLibrary)
        set(_sa_no_lto_target ps2GameLibrary)
    endif()
    set(_sa_no_lto_list ${SA_NO_LTO_SOURCES})
    if(SA_VU1_SOURCES AND _sa_vu1_parts)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_sa_vu1_parts})
        foreach(_part IN LISTS _sa_vu1_parts)
            file(STRINGS "${_part}" _sa_cgp_crash REGEX "^Vu1CompiledResult vu1c_p172_c0_t[(]" LIMIT_COUNT 1)
            if(_sa_cgp_crash)
                list(APPEND _sa_no_lto_list "${_part}")
            endif()
        endforeach()
    endif()
    if(_sa_no_lto_list AND TARGET ${_sa_no_lto_target})
        list(REMOVE_DUPLICATES _sa_no_lto_list)
        foreach(_src IN LISTS _sa_no_lto_list)
            get_property(_src_opts SOURCE "${_src}" TARGET_DIRECTORY ${_sa_no_lto_target} PROPERTY COMPILE_OPTIONS)
            if(NOT "${_sa_no_lto_flag}" IN_LIST _src_opts)
                set_property(SOURCE "${_src}" TARGET_DIRECTORY ${_sa_no_lto_target} APPEND PROPERTY COMPILE_OPTIONS "${_sa_no_lto_flag}")
            endif()
        endforeach()
    endif()
endif()
# [sa] Faster frames (src/game/sa_pardraw.cpp: a frame's drawing on a second thread) needs a scratchpad per thread in the recompiled
# code too. On computers it is always in; SA_PARDRAW_BUILD=0 through tools/build.py leaves it out (the whole game is compiled again).
# Not on phones: the game packs are compiled without it.
option(SA_PARDRAW_BUILD "A scratchpad per thread, for Faster frames (graphics.draw_ahead)" ON)
if(SA_PARDRAW_BUILD AND SA_BUILD_GAME_RUNNER AND NOT ANDROID AND NOT IOS)
    set(_sa_spr "${CMAKE_SOURCE_DIR}/third_party/PS2Recomp/ps2xRuntime/host_include/runtime/ps2_side_scratchpad.h")
    message(STATUS "SA_PARDRAW_BUILD: a scratchpad per thread")
    foreach(t ps2_runtime ps2EntryRunner)
        if(MSVC)
            target_compile_options(${t} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/FI${_sa_spr}>")
        else()
            target_compile_options(${t} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include \"${_sa_spr}\">") # quoted: the folder may have a space
        endif()
    endforeach()
endif()
# [sa] Linux (libstdc++): ps2_vu1.h names size_t, which <array> alone does not declare, and the generated VU1 parts include it
# first. The header (its text is the pack interface id) and tools/vu1_recomp.py (a recompile stamp input) stay as released, so
# the generated files get <cstddef> from the compiler line. APPENDed here, after the debug info's COMPILE_OPTIONS above, which
# would replace it. Nothing changes on the other systems.
if(SA_VU1_SOURCES AND SA_BUILD_GAME_RUNNER AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set_property(SOURCE ${SA_VU1_SOURCES} TARGET_DIRECTORY ps2EntryRunner APPEND PROPERTY COMPILE_OPTIONS -include cstddef)
endif()
# llvm-mingw: the profiler's __try / __except (src/debug/profiler.cpp) need the Microsoft extensions clang-cl has on
# (here, after the debug info's COMPILE_OPTIONS above, which would replace them)
if(MINGW AND SA_BUILD_GAME_RUNNER)
    set_property(SOURCE "${CMAKE_SOURCE_DIR}/src/debug/profiler.cpp" TARGET_DIRECTORY ps2EntryRunner APPEND PROPERTY
                 COMPILE_OPTIONS -fms-extensions)
endif()
