# A test host for the iOS launcher (tools/ios_launcher_check.py): the launcher library and the app's own shim files in a tiny
# app, without the game. For the iOS Simulator (or a device):
#   cmake -S tests/ios_launcher_host -B build -G Ninja -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT=iphonesimulator ...
cmake_minimum_required(VERSION 3.21)
project(ios_launcher_host LANGUAGES C CXX OBJCXX)
set(CMAKE_CXX_STANDARD 20)
set(SA_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../..")

set(LAUNCHER_BACKEND sdl3 CACHE STRING "" FORCE)
set(LAUNCHER_PHONE_SET ON CACHE BOOL "" FORCE)
add_subdirectory("${SA_ROOT}/launcher" launcher)

set(_host_ios ios_app.mm ios_env.mm ios_launcher.mm ios_share.mm)
list(TRANSFORM _host_ios PREPEND "${SA_ROOT}/src/ios/")
add_executable(ios_launcher_host MACOSX_BUNDLE main.mm ${_host_ios})
set_source_files_properties(main.mm ${_host_ios} PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
target_include_directories(ios_launcher_host PRIVATE "${SA_ROOT}/src")
target_compile_definitions(ios_launcher_host PRIVATE SA_IOS=1)
target_link_libraries(ios_launcher_host PRIVATE sa_launcher SDL3::SDL3-static "-framework UIKit" "-framework Foundation"
                      "-framework UniformTypeIdentifiers" "-framework QuartzCore")
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/Info.plist.in" "${CMAKE_CURRENT_BINARY_DIR}/Info.plist" @ONLY)
set_target_properties(ios_launcher_host PROPERTIES OUTPUT_NAME "LauncherHost" MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_BINARY_DIR}/Info.plist")
