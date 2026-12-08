# Run after every link of the launcher (CMakeLists.txt): the app bundle must hold only the project's own files. Anything
# that looks like it came from the game - a disc image, SLUS_209.46 or another disc file, generated code, saves, the
# disc's models / textures / data / audio - stops the build. The same rules as model/release.cpp (isGameDerived).
#   cmake -DBUNDLE=<path to GTASALauncher.app> -P check_bundle.cmake
if(NOT BUNDLE OR NOT EXISTS "${BUNDLE}")
    message(FATAL_ERROR "check_bundle: BUNDLE not set or missing (${BUNDLE})")
endif()
if(NOT IS_DIRECTORY "${BUNDLE}")
    return()
endif()
file(GLOB_RECURSE _files LIST_DIRECTORIES false RELATIVE "${BUNDLE}" "${BUNDLE}/*")
set(_bad "")
foreach(_f ${_files})
    string(TOLOWER "${_f}" _l)
    get_filename_component(_name "${_l}" NAME)
    if(_l MATCHES "^contents/resources/source/")
        # the project's source (tools/build.py --bundle-source, git-tracked): release.cpp isGameDerivedSource
        if(_l MATCHES "/(generated[^/]*|mc0|mc1|gamefiles|overlays_recomp)/" OR _name MATCHES "^(slus_|sles_|scus_|slpm_|slps_|system\\.cnf|ioprp)"
           OR _name MATCHES "\\.(iso|bin|cue|chd|cso|zso|mdf|nrg|img|elf|irx|mcd|ps2|pss|vag|scm|gxt)$")
            list(APPEND _bad "${_f}")
        endif()
        continue()
    endif()
    if(_l MATCHES "(^|/)(generated[^/]*|mc0|mc1|elf|overlays_recomp|iso|gamefiles|disc|models|anim|audio|movies|save_shots|cache)/"
       OR _name MATCHES "^(slus_|sles_|scus_|slpm_|slps_|system\\.cnf|ioprp)"
       OR _name MATCHES "\\.(iso|bin|cue|chd|cso|zso|mdf|nrg|img|dff|txd|col|ifp|ipl|ide|gxt|fxt|dat|cfg|zon|scm|pss|vag|bnk|rsl|nm|elf|irx|mcd|ps2|ps2x-order)$")
        list(APPEND _bad "${_f}")
    endif()
endforeach()
if(_bad)
    list(JOIN _bad "\n  " _list)
    message(FATAL_ERROR "the launcher's bundle holds files that look game-derived; nothing from the game may be packaged "
                        "with the launcher:\n  ${_list}")
endif()
