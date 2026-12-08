# The recompiler and the analyzer for Android arm64, as programs an app can run (the on-phone game pack build,
# tools/device_pack.py). The PS2Recomp tree switches both off on Android (it builds only the runtime there); this
# standalone project builds just the two, with sse2neon as the ARM runtime build has it.
# From the same project's GTA Stories port (tools/phonebuild/recomp_android), GPL-3.0 as this repository.
#
#   cmake -S tools/phonebuild/recomp_android -B <out> -G Ninja -DCMAKE_TOOLCHAIN_FILE=<ndk>/build/cmake/android.toolchain.cmake
#     -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 -DANDROID_STL=c++_static -DCMAKE_BUILD_TYPE=Release -DPS2X_CPU=ARM64
#   cmake --build <out> --target ps2_recomp ps2_analyzer
cmake_minimum_required(VERSION 3.21)
project(ps2recomp_android C CXX)
set(CMAKE_CXX_STANDARD 20)
get_filename_component(PS2X_ROOT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../third_party/PS2Recomp" ABSOLUTE)
# the programs ship in the APK: no path of the computer that built them in their file names (__FILE__)
get_filename_component(REPO_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
add_compile_options("-ffile-prefix-map=${REPO_DIR}=." "-ffile-prefix-map=${CMAKE_BINARY_DIR}=build")
include(FetchContent)
FetchContent_Declare(sse2neon GIT_REPOSITORY https://github.com/DLTcollab/sse2neon.git GIT_TAG v1.9.1 GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(sse2neon)
include_directories(${sse2neon_SOURCE_DIR})
add_compile_definitions(USE_SSE2NEON)
include(${PS2X_ROOT_DIR}/ps2xRuntime/cmake/ReleaseMode.cmake)
add_subdirectory(${PS2X_ROOT_DIR}/ps2xRecomp ps2xRecomp)
add_subdirectory(${PS2X_ROOT_DIR}/ps2xAnalyzer ps2xAnalyzer)
