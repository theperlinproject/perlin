# The headers of the session, the player and the mods take longer to compile than most of the files that
# include them. Clang reads only the parts it needs from a precompiled header. GCC loads all of it into every
# compiler process, which is slower than no header at all.
set(PERLIN_PRECOMPILED_HEADER OFF CACHE STRING
    "Precompile headers (Clang only): ON for the largest client headers, LIBRARIES for the ones that rarely change")
if(NOT PERLIN_PRECOMPILED_HEADER)
    return()
endif()
if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang" OR MSVC)
    message(WARNING "PERLIN_PRECOMPILED_HEADER needs Clang; building without it")
    return()
endif()

set(perlin_precompiled_header "${CMAKE_CURRENT_SOURCE_DIR}/cmake/PrecompiledHeader.hpp")
if(PERLIN_PRECOMPILED_HEADER STREQUAL "LIBRARIES")
    set(perlin_precompiled_header "${CMAKE_CURRENT_SOURCE_DIR}/cmake/PrecompiledLibraries.hpp")
endif()
foreach(target IN ITEMS Perlin perlin_client_tests)
    if(TARGET ${target})
        target_precompile_headers(${target} PRIVATE
            "$<$<COMPILE_LANGUAGE:CXX>:${perlin_precompiled_header}>")
        target_compile_options(${target} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:-fpch-instantiate-templates;SHELL:-Xclang -fno-pch-timestamp>")
    endif()
endforeach()

# A precompiled header only fits files with the same options, so files with options of their own (strict
# math above all) are compiled without it.
get_target_property(perlin_all_sources Perlin SOURCES)
foreach(source IN LISTS perlin_all_sources)
    if(source MATCHES "^\\$<")
        continue()
    endif()
    get_source_file_property(options "${source}" COMPILE_OPTIONS)
    get_source_file_property(definitions "${source}" COMPILE_DEFINITIONS)
    # Every source has an option for Debug builds only. It is the same for all of them.
    string(REGEX REPLACE "\\$<\\$<CONFIG:Debug>:[^>]*>" "" options "${options}")
    string(REPLACE "NOTFOUND" "" options "${options}")
    if(options OR definitions)
        set_source_files_properties("${source}" PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
    endif()
endforeach()

# These two replace parts of the client with stubs. lld may take a standard library function from any client
# file, which brings the replaced parts back in as duplicates. The system linker searches in the given order.
foreach(target IN ITEMS perlin_gpu_context_tests render_bench)
    if(TARGET ${target})
        set_target_properties(${target} PROPERTIES LINKER_TYPE SYSTEM)
    endif()
endforeach()
