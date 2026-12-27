# [ios] San Andreas' iOS app (docs/IOS.md): ps2EntryRunner as GTASARecompiled.app, included from the top CMakeLists.txt inside its
# SA_BUILD_GAME_RUNNER block. tools/ios.py configures it (CMAKE_SYSTEM_NAME=iOS, the device or the simulator SDK) and
# signs the bundle afterwards with the user's own identity; nothing here knows a team or a certificate.
set(SA_IOS_BUNDLE_ID "io.github.batinium.sarecomp" CACHE STRING "iOS: the app's bundle identifier (tools/ios.py sets one of your team's)")
set(SA_IOS_DISPLAY_NAME "GTA SA Recomp" CACHE STRING "iOS: the name under the icon")
set(SA_IOS_EXECUTABLE "GTASARecompiled")
set(SA_IOS_VERSION_FILE "${CMAKE_SOURCE_DIR}/VERSION")
set(SA_IOS_MAIN "${CMAKE_SOURCE_DIR}/src/main.cpp")
set(SA_IOS_MAIN_NAME "sa_game_main")
# An iPad app that is not "requires full screen" shares the screen (Split View, Slide Over, Stage Manager windows) and is
# resized by the user at any moment. The launcher and the game follow live (docs/LAUNCHER.md, docs/CONTROLS.md "Turning the
# device"), so it is on; -DSA_IOS_MULTITASKING=OFF makes the app full screen again.
option(SA_IOS_MULTITASKING "iOS: take part in iPad multitasking (the app is resized live)" ON)
set(SA_IOS_PLIST_EXTRA "")
set(RECOMP_PACK_GAMES sa) # RECOMP_PACK_ABI, RECOMP_PACK_HEADERS: the top CMakeLists.txt
include("${CMAKE_SOURCE_DIR}/src/ios/app.cmake")

# The launcher shown before the game: the shared C++ one (launcher/, built here as the library sa_launcher: the SDL3 backend,
# Metal, the phone's set), or - SA_IOS_LEGACY_LAUNCHER=ON, `tools/ios.py build --legacy-launcher` - the old UIKit one
# (RETIRED: it goes when the new one is verified on a device; docs/IOS.md).
option(SA_IOS_LEGACY_LAUNCHER "iOS: the old UIKit launcher instead of the shared C++ one (retired)" OFF)
set(_sa_ios_sources "${CMAKE_SOURCE_DIR}/src/ios/ios_main.mm" "${CMAKE_SOURCE_DIR}/src/ios/ios_game_sa.mm")
set(_sa_ios_launcher_kind "shared C++")
if(SA_IOS_LEGACY_LAUNCHER)
    set(_sa_ios_launcher_kind "legacy UIKit")
    list(APPEND _sa_ios_sources "${CMAKE_SOURCE_DIR}/src/ios/ios_launcher_legacy.mm" "${CMAKE_SOURCE_DIR}/src/ios/ios_mods.mm")
    target_compile_definitions(ps2EntryRunner PRIVATE SA_IOS_LEGACY_LAUNCHER=1)
else()
    list(APPEND _sa_ios_sources "${CMAKE_SOURCE_DIR}/src/ios/ios_launcher.mm")
    set(LAUNCHER_BACKEND sdl3 CACHE STRING "" FORCE)
    set(LAUNCHER_PHONE_SET ON CACHE BOOL "" FORCE)
    add_subdirectory("${CMAKE_SOURCE_DIR}/launcher" launcher)
    target_link_libraries(ps2EntryRunner PRIVATE sa_launcher)
endif()
target_sources(ps2EntryRunner PRIVATE ${_sa_ios_sources})
set_source_files_properties(${_sa_ios_sources} TARGET_DIRECTORY ps2EntryRunner PROPERTIES
                            COMPILE_OPTIONS "-fobjc-arc" SKIP_UNITY_BUILD_INCLUSION ON SKIP_PRECOMPILE_HEADERS ON)
message(STATUS "iOS: ${SA_IOS_PLATFORM} app ${SA_IOS_BUNDLE_ID}, iOS ${SA_IOS_MIN_OS}+, launcher: ${_sa_ios_launcher_kind}")
