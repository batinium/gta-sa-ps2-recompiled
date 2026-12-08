cmake_minimum_required(VERSION 3.20)
project(PS2Analyzer VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)

FetchContent_Declare(
    nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG v3.11.3
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(nlohmann_json)

set(PS2ANALYZER_LIB_SOURCES
    src/analysis_passes.cpp
    src/elf_analysis_context.cpp
    src/elf_analyzer.cpp
    src/function_classifier.cpp
    src/sce_symbol_scanner.cpp
    src/toml_generator.cpp
)

# [sa] The Sony SDK symbol table (a 12 MB header made from Sony's libraries) is not part of this repository.
# ON: compile your own copy of sce_symbol_database_data.h from PS2X_SCE_SYMBOLS_DIR. OFF: a stub; the analyzer
# still runs, and can read a database from disk (third argument), see docs/ANALYZER_SYMBOLS.md.
option(PS2X_WITH_SCE_SYMBOLS "Compile the SCE symbol database from PS2X_SCE_SYMBOLS_DIR into the analyzer" OFF)
set(PS2X_SCE_SYMBOLS_DIR "${PS2X_ROOT_DIR}/../../internal/local-data" CACHE PATH
    "Folder with sce_symbol_database_data.h (used when PS2X_WITH_SCE_SYMBOLS is ON)")

add_library(ps2_analyzer_lib STATIC ${PS2ANALYZER_LIB_SOURCES})

target_include_directories(ps2_analyzer_lib PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${PS2X_ROOT_DIR}/ps2xRecomp/include
    ${PS2X_ROOT_DIR}/ps2xRuntime/include
)

if(PS2X_WITH_SCE_SYMBOLS)
    if(NOT EXISTS "${PS2X_SCE_SYMBOLS_DIR}/sce_symbol_database_data.h")
        message(FATAL_ERROR "PS2X_WITH_SCE_SYMBOLS=ON but ${PS2X_SCE_SYMBOLS_DIR}/sce_symbol_database_data.h is missing; "
                            "generate it from your own SDK (docs/ANALYZER_SYMBOLS.md) or set PS2X_WITH_SCE_SYMBOLS=OFF")
    endif()
    target_include_directories(ps2_analyzer_lib PRIVATE "${PS2X_SCE_SYMBOLS_DIR}")
    target_compile_definitions(ps2_analyzer_lib PRIVATE PS2X_WITH_SCE_SYMBOLS=1)
endif()

target_link_libraries(ps2_analyzer_lib PUBLIC
    ps2_recomp_lib
    nlohmann_json::nlohmann_json
)

add_executable(ps2_analyzer
    src/analyzer_main.cpp
)

target_link_libraries(ps2_analyzer PRIVATE
    ps2_analyzer_lib
)

install(TARGETS ps2_analyzer ps2_analyzer_lib
    RUNTIME DESTINATION bin
    LIBRARY DESTINATION lib
    ARCHIVE DESTINATION lib
)

include("${PS2X_ROOT_DIR}/ps2xRuntime/cmake/ReleaseMode.cmake")

if(CMAKE_BUILD_TYPE STREQUAL "Release" OR CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
    EnableFastReleaseMode(ps2_analyzer_lib)
    EnableFastReleaseMode(ps2_analyzer)
endif()
