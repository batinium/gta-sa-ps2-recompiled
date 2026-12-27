# [ios] The app bundle every game's iOS build makes from ps2EntryRunner (docs/IOS.md): its Info.plist, the shared shell's sources and
# the system's frameworks. Included by a game's ios.cmake after it has set:
#   SA_IOS_EXECUTABLE     the program's and the bundle's name (<name>.app)
#   SA_IOS_BUNDLE_ID, SA_IOS_DISPLAY_NAME, SA_IOS_VERSION_FILE, SA_IOS_MULTITASKING
#   SA_IOS_MAIN           the game's main.cpp and the name its main() gets there (the app's entry point is ios_main.mm)
#   SA_IOS_MAIN_NAME
#   SA_IOS_PLIST_EXTRA    more Info.plist entries ("" for none)
# and for a game whose code is a pack (docs/IOS.md "The game pack"; game_pack.h): RECOMP_PACK_ABI, RECOMP_PACK_HEADERS and
# RECOMP_PACK_GAMES (the ids the app can run); RECOMP_PACK_LAYOUT for a game whose tables the recompiler moves (tools/ios.py passes
# it: tools/ios_pack.py layout_id). Nothing here knows a team or a certificate: tools/ios.py signs.
file(STRINGS "${SA_IOS_VERSION_FILE}" _sa_ios_version LIMIT_COUNT 1)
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
if(SA_IOS_MULTITASKING)
    set(SA_IOS_REQUIRES_FULLSCREEN "<false/>")
else()
    set(SA_IOS_REQUIRES_FULLSCREEN "<true/>")
endif()
set(_sa_ios_shell
    "${CMAKE_SOURCE_DIR}/src/ios/ios_app.mm"
    "${CMAKE_SOURCE_DIR}/src/ios/ios_env.mm"
    "${CMAKE_SOURCE_DIR}/src/ios/ios_https.mm"
    "${CMAKE_SOURCE_DIR}/src/ios/ios_share.mm"
    "${CMAKE_SOURCE_DIR}/src/core/capture/record_apple.mm") # gameplay recording with the system's encoders, as on macOS
target_sources(ps2EntryRunner PRIVATE ${_sa_ios_shell})
set_source_files_properties(${_sa_ios_shell} TARGET_DIRECTORY ps2EntryRunner PROPERTIES
                            COMPILE_OPTIONS "-fobjc-arc" SKIP_UNITY_BUILD_INCLUSION ON SKIP_PRECOMPILE_HEADERS ON)
string(PREPEND SA_IOS_PLIST_EXTRA "
    <!-- multiplayer, every game's (docs/MULTIPLAYER.md): iOS asks before an app may talk to the home network -->
    <key>NSLocalNetworkUsageDescription</key><string>To play together with people in your network. Only used when you start or join a multiplayer game.</string>")
set(RECOMP_PACK_LAYOUT "" CACHE STRING "iOS: where the recompiled code has the game's tables (tools/ios.py)")
if(RECOMP_PACK_ABI)
    set(_sa_ios_layout "")
    if(RECOMP_PACK_LAYOUT)
        set(_sa_ios_layout "<key>layout</key><string>${RECOMP_PACK_LAYOUT}</string>")
    endif()
    string(REPLACE ";" "</string><string>" _sa_ios_pack_games "${RECOMP_PACK_GAMES}")
    string(APPEND SA_IOS_PLIST_EXTRA
        "\n    <!-- what a game pack put into this app must be made for -->\n    <key>RecompGamePack</key>\n    <dict><key>format</key><integer>1</integer>"
        "<key>container</key><string>framework-v1</string><key>abi</key><integer>${RECOMP_PACK_ABI}</integer><key>headers</key><string>${RECOMP_PACK_HEADERS}</string>${_sa_ios_layout}"
        "<key>games</key><array><string>${_sa_ios_pack_games}</string></array></dict>")
    set(_sa_ios_pack "${CMAKE_SOURCE_DIR}/src/ios/game_pack.cpp")
    target_sources(ps2EntryRunner PRIVATE "${_sa_ios_pack}")
    set_source_files_properties("${_sa_ios_pack}" TARGET_DIRECTORY ps2EntryRunner PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON
                                COMPILE_DEFINITIONS "RECOMP_PACK_ABI=${RECOMP_PACK_ABI};RECOMP_PACK_HEADERS=\"${RECOMP_PACK_HEADERS}\";RECOMP_PACK_LAYOUT=\"${RECOMP_PACK_LAYOUT}\"")
endif()
configure_file("${CMAKE_SOURCE_DIR}/src/ios/Info.plist.in" "${CMAKE_BINARY_DIR}/ios/Info.plist" @ONLY)
set_property(SOURCE "${SA_IOS_MAIN}" TARGET_DIRECTORY ps2EntryRunner APPEND PROPERTY COMPILE_DEFINITIONS "main=${SA_IOS_MAIN_NAME}")
set_source_files_properties("${SA_IOS_MAIN}" TARGET_DIRECTORY ps2EntryRunner PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
set_target_properties(ps2EntryRunner PROPERTIES
    OUTPUT_NAME "${SA_IOS_EXECUTABLE}"
    MACOSX_BUNDLE TRUE
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_BINARY_DIR}/ios/Info.plist"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app")
# SDL3 (static) brings its own frameworks; these are the app shell's (the disc picker, the launcher, the recorder)
target_link_libraries(ps2EntryRunner PRIVATE SDL3::SDL3-static "-framework UIKit" "-framework Foundation"
                      "-framework UniformTypeIdentifiers" "-framework GameController" "-framework QuartzCore"
                      "-framework AVFoundation" "-framework CoreMedia" "-framework CoreVideo" "-framework Accelerate")
# the game pack's library: the target ps2GameLibrary, made by ps2xRuntime from the generated code
function(recomp_ios_pack_library game)
    set_source_files_properties("${CMAKE_SOURCE_DIR}/src/ios/game_pack_stamp.cpp" TARGET_DIRECTORY ps2GameLibrary PROPERTIES
                                SKIP_UNITY_BUILD_INCLUSION ON SKIP_PRECOMPILE_HEADERS ON
                                COMPILE_DEFINITIONS "RECOMP_PACK_ABI=${RECOMP_PACK_ABI};RECOMP_PACK_HEADERS=\"${RECOMP_PACK_HEADERS}\";RECOMP_PACK_GAME=\"${game}\"")
    if(RECOMP_PACK_LAYOUT)
        set_property(SOURCE "${CMAKE_SOURCE_DIR}/src/ios/game_pack_stamp.cpp" TARGET_DIRECTORY ps2GameLibrary APPEND PROPERTY
                     COMPILE_DEFINITIONS "RECOMP_PACK_LAYOUT=\"${RECOMP_PACK_LAYOUT}\"")
    endif()
    target_include_directories(ps2GameLibrary PRIVATE "${CMAKE_SOURCE_DIR}/src")
    set_target_properties(ps2GameLibrary PROPERTIES OUTPUT_NAME "RecompGame_${game}" PREFIX "" SUFFIX ""
                          LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
                          INSTALL_NAME_DIR "@rpath/RecompGame_${game}.framework" BUILD_WITH_INSTALL_NAME_DIR TRUE)
endfunction()
