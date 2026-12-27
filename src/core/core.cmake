# The code both games share (docs/SHARED_CODE.md), built once as the object library recomp_core: src/core, src/ui, src/settings,
# src/util, src/debug and src/disc. A game includes this file, hands RECOMP_CORE_SOURCES to the runtime before
# add_subdirectory(third_party/PS2Recomp) (PS2X_RUNNER_CORE_SOURCES: the library is made there, with the runner's flags, and linked
# into ps2EntryRunner) and calls recomp_core_finish() after it. Everything here must build and link in every game; nothing here
# names a game. San Andreas takes these files out of its own src/*.cpp list.
file(GLOB_RECURSE RECOMP_CORE_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_SOURCE_DIR}/src/core/*.cpp"
    "${CMAKE_SOURCE_DIR}/src/ui/*.cpp"
    "${CMAKE_SOURCE_DIR}/src/settings/*.cpp"
    "${CMAKE_SOURCE_DIR}/src/util/*.cpp"
    "${CMAKE_SOURCE_DIR}/src/debug/*.cpp"
    "${CMAKE_SOURCE_DIR}/src/disc/*.cpp")
# The mod manager's files (src/core/mods: zlib, the .7z / .rar reader) and RetroAchievements (src/core/achievements: rcheevos, the
# token store's platform calls) are modules a game takes when it has those features; the launcher builds them for its pages. A game
# that wants one adds SA_CORE_MODS_SOURCES / SA_CORE_ACHIEVEMENTS_SOURCES to its own sources and links what the module needs (San
# Andreas' src/*.cpp list keeps both).
file(GLOB SA_CORE_MODS_SOURCES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/src/core/mods/*.cpp")
file(GLOB SA_CORE_ACHIEVEMENTS_SOURCES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/src/core/achievements/*.cpp")
# Script mods (src/core/scripts: Lua 5.0's compiler from third_party/lua50, the PC script loader's collections, its overlay drawing):
# a game whose scripts are Lua 5.0 adds SA_CORE_SCRIPTS_SOURCES to its sources with recomp_core_scripts_includes(). San Andreas leaves it out.
file(GLOB SA_CORE_SCRIPTS_SOURCES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/src/core/scripts/*.cpp")
# Multiplayer (src/core/net: hosting, joining, the join code, the page; with the protocol and sockets of src/net, docs/MULTIPLAYER.md): a
# game that has it adds SA_CORE_NET_SOURCES to its sources and defines core::host::net and ui::host::mppage. San Andreas' src/*.cpp list has both folders.
file(GLOB SA_CORE_NET_SOURCES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/src/core/net/*.cpp" "${CMAKE_SOURCE_DIR}/src/net/*.cpp")
# Races and fights between players without mod scripts (src/core/net/match.cpp): the rules (src/core/net/rules, San Andreas' too) go into the
# program as text, and Lua 5.4 runs them. In every folder list: SA_CORE_NET_SOURCES holds match.cpp; recomp_core_net_rules() adds the rest.
function(recomp_core_net_rules)
    set(body "")
    foreach(f host race fight track way calm)
        file(READ "${CMAKE_SOURCE_DIR}/src/core/net/rules/${f}.lua" text)
        string(APPEND body "{\"${f}\", R\"RULEDATA(${text})RULEDATA\"},\n")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/src/core/net/rules/${f}.lua")
    endforeach()
    file(WRITE "${CMAKE_BINARY_DIR}/net_rules_data.cpp.tmp" "#include \"core/net/match.h\"\nnamespace core::net\n{\nconst RuleFile kRuleFiles[] = {\n${body}{nullptr, nullptr}};\n}\n")
    execute_process(COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_BINARY_DIR}/net_rules_data.cpp.tmp" "${CMAKE_BINARY_DIR}/net_rules_data.cpp")
    file(GLOB lua_sources CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/third_party/lua/*.c")
    add_library(sa_lua STATIC ${lua_sources})
    target_include_directories(sa_lua PUBLIC "${CMAKE_SOURCE_DIR}/third_party/lua")
    set_target_properties(sa_lua PROPERTIES POSITION_INDEPENDENT_CODE ON)
    if(NOT MSVC)
        target_compile_options(sa_lua PRIVATE -O2 -w)
    endif()
    target_sources(ps2EntryRunner PRIVATE "${CMAKE_BINARY_DIR}/net_rules_data.cpp")
    set_source_files_properties("${CMAKE_BINARY_DIR}/net_rules_data.cpp" TARGET_DIRECTORY ps2EntryRunner PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON SKIP_PRECOMPILE_HEADERS ON)
    target_link_libraries(ps2EntryRunner PRIVATE sa_lua)
endfunction()
list(FILTER RECOMP_CORE_SOURCES EXCLUDE REGEX "/src/core/(mods|achievements|scripts|net)/")

# the include folder of Lua 5.0's sources for the script mods' module; after add_subdirectory(third_party/PS2Recomp)
function(recomp_core_scripts_includes)
    set_property(SOURCE ${SA_CORE_SCRIPTS_SOURCES} TARGET_DIRECTORY ps2EntryRunner APPEND PROPERTY
                 INCLUDE_DIRECTORIES "${CMAKE_SOURCE_DIR}/third_party/lua50")
endfunction()

# RetroAchievements for a game with its own CMakeLists part (San Andreas' takes the files with its src/*.cpp): the module, rcheevos and
# what the token store needs. After add_subdirectory(third_party/PS2Recomp).
function(recomp_core_achievements)
    if(NOT TARGET sa_rcheevos)
        add_subdirectory("${CMAKE_SOURCE_DIR}/third_party/rcheevos" "${CMAKE_BINARY_DIR}/third_party/rcheevos")
    endif()
    target_sources(ps2EntryRunner PRIVATE ${SA_CORE_ACHIEVEMENTS_SOURCES})
    set_source_files_properties(${SA_CORE_ACHIEVEMENTS_SOURCES} TARGET_DIRECTORY ps2EntryRunner PROPERTIES
                                SKIP_UNITY_BUILD_INCLUSION ON SKIP_PRECOMPILE_HEADERS ON
                                INCLUDE_DIRECTORIES "${CMAKE_SOURCE_DIR}/third_party/PS2Recomp/ps2xRuntime/host_include;$<TARGET_PROPERTY:sa_rcheevos,SA_HEADERS>")
    target_link_libraries(ps2EntryRunner PRIVATE sa_rcheevos)
    if(APPLE)
        target_link_libraries(ps2EntryRunner PRIVATE "-framework Security" "-framework CoreFoundation")
    elseif(WIN32)
        target_link_libraries(ps2EntryRunner PRIVATE crypt32)
    elseif(ANDROID)
        target_sources(ps2EntryRunner PRIVATE "${CMAKE_SOURCE_DIR}/src/android/https_android.cpp")
    endif()
endfunction()

# The menus' languages (src/ui/lang/*.lang, ui/gametext.h) go into the game as text: gametext_data.cpp, added to the list `sources`.
# A second argument is a game's own folder of languages (the same file names): its lines, for the texts only that game has, go behind
# the shared ones of the same language (games/stories/lang).
function(recomp_core_languages sources)
    file(GLOB files CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/src/ui/lang/*.lang")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${files})
    set(body "#include \"ui/gametext.h\"\nnamespace ui::gametext\n{\nconst EmbeddedLang kEmbedded[] = {\n")
    set(count 0)
    foreach(f ${files})
        file(READ "${f}" text)
        get_filename_component(name "${f}" NAME)
        if(ARGC GREATER 1 AND EXISTS "${ARGV1}/${name}")
            file(READ "${ARGV1}/${name}" own)
            string(APPEND text "\n${own}")
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ARGV1}/${name}")
        endif()
        string(APPEND body "{R\"LANGDATA(${text})LANGDATA\"},\n")
        math(EXPR count "${count} + 1")
    endforeach()
    string(APPEND body "{\"\"}};\nconst int kEmbeddedCount = ${count};\n}\n")
    file(WRITE "${CMAKE_BINARY_DIR}/gametext_data.cpp.tmp" "${body}")
    execute_process(COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_BINARY_DIR}/gametext_data.cpp.tmp" "${CMAKE_BINARY_DIR}/gametext_data.cpp")
    set(${sources} ${${sources}} "${CMAKE_BINARY_DIR}/gametext_data.cpp" PARENT_SCOPE)
endfunction()

# After add_subdirectory(third_party/PS2Recomp): the include folders of recomp_core (the runtime's own come with it). Nothing when the
# runtime is not built (no generated code: the recompiler only).
function(recomp_core_finish)
    if(TARGET recomp_core)
        target_include_directories(recomp_core PRIVATE "${CMAKE_SOURCE_DIR}/third_party/PS2Recomp/ps2xRuntime/host_include"
                                   "${CMAKE_SOURCE_DIR}/src")
        # libchdr (BSD-3-Clause): compressed disc images (.chd), read by src/disc/chd_reader.cpp alone, so only that file gets its headers
        # (the converted code's command stays as it is). An app's launcher may have added the library already.
        if(NOT TARGET sa_chdr)
            add_subdirectory("${CMAKE_SOURCE_DIR}/third_party/libchdr" "${CMAKE_BINARY_DIR}/third_party/libchdr")
        endif()
        target_link_libraries(recomp_core PUBLIC sa_chdr)
        set_property(SOURCE "${CMAKE_SOURCE_DIR}/src/disc/chd_reader.cpp" TARGET_DIRECTORY recomp_core APPEND PROPERTY
                     COMPILE_DEFINITIONS "SA_HAVE_CHD=1")
        set_property(SOURCE "${CMAKE_SOURCE_DIR}/src/disc/chd_reader.cpp" TARGET_DIRECTORY recomp_core APPEND PROPERTY
                     INCLUDE_DIRECTORIES "$<TARGET_PROPERTY:sa_chdr,SA_HEADERS>")
        if(WIN32) # src/debug: the crash handler and the profiler name host functions
            target_link_libraries(recomp_core PUBLIC dbghelp)
        endif()
        if(MINGW) # llvm-mingw: the profiler's __try / __except need the Microsoft extensions clang-cl has on. San Andreas' debug info
                  # replaces the COMPILE_OPTIONS later and adds this one again (the top CMakeLists.txt)
            set_property(SOURCE "${CMAKE_SOURCE_DIR}/src/debug/profiler.cpp" TARGET_DIRECTORY recomp_core APPEND PROPERTY
                         COMPILE_OPTIONS -fms-extensions)
        endif()
    endif()
endfunction()
