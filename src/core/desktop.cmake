# Shared desktop adapter. The game supplies its host sources and the generated EE directory.
include("${CMAKE_SOURCE_DIR}/src/util/win_utf8.cmake")
if(NOT SA_HAVE_GENERATED)
    set(PS2X_BUILD_RUNTIME OFF CACHE BOOL "" FORCE)
    add_subdirectory(third_party/PS2Recomp)
    sa_windows_utf8(ps2_recomp)
    sa_windows_utf8(ps2_analyzer)
    return()
endif()

include("${CMAKE_SOURCE_DIR}/src/core/core.cmake")
if(NOT PORT_MAIN)
    message(FATAL_ERROR "Desktop port needs PORT_MAIN")
endif()
# The starter host implements the desktop menu contract. Extra modules opt in below.
list(FILTER RECOMP_CORE_SOURCES INCLUDE REGEX "/src/(core/boot|disc|settings)/")
list(APPEND RECOMP_CORE_SOURCES "${CMAKE_SOURCE_DIR}/src/core/input/button_art.cpp"
                               "${CMAKE_SOURCE_DIR}/src/core/input/prompt_device.cpp"
                               "${CMAKE_SOURCE_DIR}/src/core/input/prompt_names.cpp"
                               "${CMAKE_SOURCE_DIR}/src/core/guest/heap.cpp"
                               "${CMAKE_SOURCE_DIR}/src/debug/watch.cpp"
                               "${CMAKE_SOURCE_DIR}/src/debug/watchdog.cpp"
                               "${CMAKE_SOURCE_DIR}/src/core/display/picture_rows.cpp"
                               "${CMAKE_SOURCE_DIR}/src/core/display/aspect.cpp"
                               "${CMAKE_SOURCE_DIR}/src/core/rw/flip_pacing.cpp"
                               "${CMAKE_SOURCE_DIR}/src/ui/theme_size.cpp")
foreach(menu_unit IN ITEMS
        achievement_card_core gametext help_card list_scroll menu_fit menu_fit_draw
        menu_settings menu_touch menu_touch_draw overlay_exit pad_nav
        pad_typer page_icons prompts prompts_core prompts_menus
        settings_menu settings_search settings_search_view settings_search_words stats_bar
        stats_bar_core stats_bar_rows tab_menu theme toast
        unified_menu_draw unified_nav)
    list(APPEND RECOMP_CORE_SOURCES "${CMAKE_SOURCE_DIR}/src/ui/${menu_unit}.cpp")
endforeach()
list(APPEND RECOMP_CORE_SOURCES ${PORT_CORE_SOURCES})
# Expose only the profile's declarations to the control channel. A runtime
# hook or a live check may still report that a declared feature is unavailable.
set(port_profile "${CMAKE_SOURCE_DIR}/tools/games/${SA_GAME}.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${port_profile}")
file(READ "${port_profile}" port_description)
string(JSON port_features GET "${port_description}" desktop features)
string(JSON port_count LENGTH "${port_features}")
math(EXPR port_last "${port_count} - 1")
set(port_report "")
foreach(idx RANGE ${port_last})
    string(JSON feature MEMBER "${port_features}" ${idx})
    string(JSON state GET "${port_features}" "${feature}")
    if(NOT feature MATCHES "^[a-z_]+$" OR NOT state MATCHES "^(enabled|unavailable|experimental|partial)$")
        message(FATAL_ERROR "Invalid desktop capability")
    endif()
    string(APPEND port_report " ${feature}=${state}")
endforeach()
recomp_core_languages(RECOMP_CORE_SOURCES)
add_subdirectory(src/platform)
add_subdirectory(src/rhi)
add_subdirectory(src/render)
add_library(sa_host INTERFACE)
target_link_libraries(sa_host INTERFACE sa_platform sa_render)
set(PS2X_HOST_PLATFORM_TARGET sa_host CACHE STRING "" FORCE)
set(PS2X_PARALLEL_GS_DIR "${CMAKE_SOURCE_DIR}/third_party/parallel-gs" CACHE PATH "" FORCE)
set(PS2X_RUNNER_SOURCE_DIR "${SA_GENERATED_DIR}" CACHE PATH "" FORCE)
set(PS2X_RUNNER_CORE_SOURCES "${RECOMP_CORE_SOURCES}" CACHE STRING "" FORCE)
set(PS2X_RUNNER_MAIN "${PORT_MAIN}" CACHE FILEPATH "" FORCE)
# The runtime checks the resident bytes before using each compiled piece.
get_filename_component(port_generated_root "${SA_GENERATED_DIR}" DIRECTORY)
file(GLOB port_vu1 CONFIGURE_DEPENDS "${port_generated_root}/vu1/vu1_compiled*.cpp")
set(PS2X_RUNNER_EXTRA_SOURCES "${PORT_SOURCES};${port_vu1}" CACHE STRING "" FORCE)
add_subdirectory(third_party/PS2Recomp)
recomp_core_finish()
sa_windows_utf8(ps2EntryRunner)
sa_windows_utf8(ps2_recomp)
sa_windows_utf8(ps2_analyzer)
target_link_libraries(ps2EntryRunner PRIVATE sa_host)
set_target_properties(ps2EntryRunner PROPERTIES OUTPUT_NAME "${SA_GAME}")
if(SA_GAME_DIR)
    set_target_properties(ps2EntryRunner PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${SA_GAME_DIR}")
endif()

# Keep host headers out of guest code, and the generated registration units separate.
file(GLOB port_register CONFIGURE_DEPENDS "${SA_GENERATED_DIR}/register_functions*.cpp")
set_source_files_properties(${port_register} TARGET_DIRECTORY ps2EntryRunner PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
set_source_files_properties("${PS2X_RUNNER_MAIN}" ${PS2X_RUNNER_EXTRA_SOURCES} TARGET_DIRECTORY ps2EntryRunner PROPERTIES
    SKIP_UNITY_BUILD_INCLUSION ON SKIP_PRECOMPILE_HEADERS ON
    INCLUDE_DIRECTORIES "${CMAKE_SOURCE_DIR}/src;${CMAKE_SOURCE_DIR}/third_party/PS2Recomp/ps2xRuntime/host_include;${CMAKE_SOURCE_DIR}/third_party/PS2Recomp/ps2xRuntime/src/lib")
set_property(SOURCE "${PORT_MAIN}" TARGET_DIRECTORY ps2EntryRunner APPEND PROPERTY
    COMPILE_DEFINITIONS "PORT_DECLARED_FEATURES=\"${port_report}\"")
