# [ios] The iOS app (docs/IOS.md): ps2EntryRunner as GTASARecompiled.app, included from the top CMakeLists.txt inside its
# SA_BUILD_GAME_RUNNER block. tools/ios.py configures it (CMAKE_SYSTEM_NAME=iOS, the device or the simulator SDK) and
# signs the bundle afterwards with the user's own identity; nothing here knows a team or a certificate.
set(SA_IOS_BUNDLE_ID "io.github.batinium.sarecomp" CACHE STRING "iOS: the app's bundle identifier (tools/ios.py sets one of your team's)")
set(SA_IOS_DISPLAY_NAME "GTA SA Recomp" CACHE STRING "iOS: the name under the icon")
file(STRINGS "${CMAKE_SOURCE_DIR}/VERSION" _sa_ios_version LIMIT_COUNT 1)
string(REGEX MATCH "^[0-9]+(\\.[0-9]+)*" SA_IOS_SHORT_VERSION "${_sa_ios_version}")
if(NOT SA_IOS_SHORT_VERSION)
    set(SA_IOS_SHORT_VERSION "0.1")
endif()
if(CMAKE_OSX_SYSROOT MATCHES "[Ss]imulator")
    set(SA_IOS_PLATFORM "iPhoneSimulator")
    set(SA_IOS_PLATFORM_NAME "iphonesimulator")
else()
    set(SA_IOS_PLATFORM "iPhoneOS")
    set(SA_IOS_PLATFORM_NAME "iphoneos")
endif()
set(SA_IOS_MIN_OS "${CMAKE_OSX_DEPLOYMENT_TARGET}")
if(NOT SA_IOS_MIN_OS)
    set(SA_IOS_MIN_OS "16.0")
endif()
# An iPad app that is not "requires full screen" shares the screen (Split View, Slide Over, Stage Manager windows) and is
# resized by the user at any moment. The launcher and the game follow live (docs/LAUNCHER.md, docs/CONTROLS.md "Turning the
# device"), so it is on; -DSA_IOS_MULTITASKING=OFF makes the app full screen again.
option(SA_IOS_MULTITASKING "iOS: take part in iPad multitasking (the app is resized live)" ON)
if(SA_IOS_MULTITASKING)
    set(SA_IOS_REQUIRES_FULLSCREEN "<false/>")
else()
    set(SA_IOS_REQUIRES_FULLSCREEN "<true/>")
endif()
configure_file("${CMAKE_SOURCE_DIR}/src/ios/Info.plist.in" "${CMAKE_BINARY_DIR}/ios/Info.plist" @ONLY)

# The launcher shown before the game: the shared C++ one (launcher/, built here as the library sa_launcher: the SDL3 backend,
# Metal, the phone's set), or - SA_IOS_LEGACY_LAUNCHER=ON, `tools/ios.py build --legacy-launcher` - the old UIKit one
# (RETIRED: it goes when the new one is verified on a device; docs/IOS.md).
option(SA_IOS_LEGACY_LAUNCHER "iOS: the old UIKit launcher instead of the shared C++ one (retired)" OFF)
set(_sa_ios_sources
    "${CMAKE_SOURCE_DIR}/src/ios/ios_main.mm"
    "${CMAKE_SOURCE_DIR}/src/ios/ios_app.mm"
    "${CMAKE_SOURCE_DIR}/src/ios/ios_env.mm"
    "${CMAKE_SOURCE_DIR}/src/ios/ios_share.mm")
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
# gameplay recording with the system's encoders (AVFoundation, as on macOS: src/game/sa_record_apple.mm)
target_sources(ps2EntryRunner PRIVATE "${CMAKE_SOURCE_DIR}/src/game/sa_record_apple.mm")
set_source_files_properties("${CMAKE_SOURCE_DIR}/src/game/sa_record_apple.mm" TARGET_DIRECTORY ps2EntryRunner PROPERTIES
                            COMPILE_OPTIONS "-fobjc-arc" SKIP_UNITY_BUILD_INCLUSION ON SKIP_PRECOMPILE_HEADERS ON)
target_link_libraries(ps2EntryRunner PRIVATE "-framework AVFoundation" "-framework CoreMedia" "-framework CoreVideo"
                      "-framework Accelerate")
set_source_files_properties("${CMAKE_SOURCE_DIR}/src/main.cpp" TARGET_DIRECTORY ps2EntryRunner PROPERTIES
                            COMPILE_DEFINITIONS "main=sa_game_main" SKIP_UNITY_BUILD_INCLUSION ON)
set_target_properties(ps2EntryRunner PROPERTIES
    OUTPUT_NAME "GTASARecompiled"
    MACOSX_BUNDLE TRUE
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_BINARY_DIR}/ios/Info.plist"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app")
# SDL3 (static) brings its own frameworks; these are the app shell's (the disc picker, the launcher)
target_link_libraries(ps2EntryRunner PRIVATE SDL3::SDL3-static "-framework UIKit" "-framework Foundation"
                      "-framework UniformTypeIdentifiers" "-framework GameController" "-framework QuartzCore")
message(STATUS "iOS: ${SA_IOS_PLATFORM} app ${SA_IOS_BUNDLE_ID}, iOS ${SA_IOS_MIN_OS}+, launcher: ${_sa_ios_launcher_kind}")
