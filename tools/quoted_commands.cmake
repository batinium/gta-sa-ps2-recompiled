# Libraries whose add_custom_command has no VERBATIM, in a folder whose name has a letter that the shell reads as its own, as
# "Bully (1)", the name a browser gives a second download: CMake then writes the command unquoted and sh stops at the bracket.
# Such a library is fetched only, and a copy of it in the build folder gets the word (the fetched one can be read-only, or a
# package's). In any other folder nothing here does anything.
#
#   include(".../tools/quoted_commands.cmake")
#   FetchContent_Declare(NAME ... ${SA_FETCH_ONLY})
#   FetchContent_MakeAvailable(NAME)
#   set(places [[text the word goes behind]]...)
#   sa_add_quoted(name FILE places)      name: in lower case, as FetchContent's variables have it
set(SA_FETCH_ONLY)
if(CMAKE_HOST_UNIX AND "${CMAKE_BINARY_DIR}${CMAKE_SOURCE_DIR}" MATCHES "[][()&#;'\"$`*?<>|!{}^~\\]")
    set(SA_FETCH_ONLY SOURCE_SUBDIR sa-fetch-only)  # no such folder: FetchContent_MakeAvailable adds nothing
endif()

function(sa_quoted_copy from to file places)
    file(REMOVE_RECURSE "${to}")
    file(COPY "${from}/" DESTINATION "${to}" PATTERN ".git" EXCLUDE)
    file(READ "${to}/${file}" text)
    foreach(anchor IN LISTS ${places})
        string(FIND "${text}" "${anchor}" at)
        if(at EQUAL -1)
            message(FATAL_ERROR "${file} has changed: no \"${anchor}\" to put VERBATIM behind (tools/quoted_commands.cmake)")
        endif()
        string(REPLACE "${anchor}" "${anchor} VERBATIM" text "${text}")
    endforeach()
    file(CHMOD "${to}/${file}" PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ)
    file(WRITE "${to}/${file}" "${text}")
endfunction()

macro(sa_add_quoted name file places)
    if(SA_FETCH_ONLY)
        sa_quoted_copy("${${name}_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/quoted/${name}" "${file}" "${places}")
        add_subdirectory("${CMAKE_BINARY_DIR}/quoted/${name}" "${${name}_BINARY_DIR}")
    endif()
endmacro()
