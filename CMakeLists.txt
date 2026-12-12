cmake_minimum_required(VERSION 3.28)

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/PerlinToolchain.cmake")
option(PERLIN_BUILD_TESTS "Build unit tests" OFF)

project(Perlin VERSION 1.0.0 LANGUAGES C CXX)

include(cmake/PerlinAndroidAbi.cmake)
include(cmake/PerlinBsd.cmake)

# An actual AppContainer target, not desktop MSIX repackaging.
if(CMAKE_SYSTEM_NAME STREQUAL "WindowsStore")
    set(PERLIN_UWP ON)
    if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR CMAKE_SYSTEM_PROCESSOR MATCHES "ARM|arm|aarch")
        message(FATAL_ERROR "Xbox UWP requires x64")
    endif()
    add_compile_definitions(PERLIN_UWP=1 WINAPI_FAMILY=WINAPI_FAMILY_APP _WIN32_WINNT=0x0A00)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
endif()

option(PERLIN_COMPILER_CACHE "Use ccache or sccache for compilation when one is installed" ON)
option(PERLIN_LTO "Link the Release executable with link-time optimisation" ON)
if(PERLIN_COMPILER_CACHE AND NOT CMAKE_C_COMPILER_LAUNCHER AND NOT CMAKE_CXX_COMPILER_LAUNCHER
        AND NOT (MSVC AND NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang"))
    find_program(PERLIN_COMPILER_CACHE_PROGRAM NAMES ccache sccache)
    if(PERLIN_COMPILER_CACHE_PROGRAM)
        set(CMAKE_C_COMPILER_LAUNCHER "${PERLIN_COMPILER_CACHE_PROGRAM}")
        set(CMAKE_CXX_COMPILER_LAUNCHER "${PERLIN_COMPILER_CACHE_PROGRAM}")
    endif()
endif()

if(WIN32)
    add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
endif()

find_package(Python3 REQUIRED COMPONENTS Interpreter)
# Check inexpensive source invariants before downloading or compiling dependencies.
execute_process(
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_session_sources.py ${CMAKE_CURRENT_SOURCE_DIR}
    RESULT_VARIABLE PERLIN_SESSION_SOURCES_RESULT
    OUTPUT_VARIABLE PERLIN_SESSION_SOURCES_OUTPUT)
if(NOT PERLIN_SESSION_SOURCES_RESULT EQUAL 0)
    message(FATAL_ERROR "Java session source check failed:\n${PERLIN_SESSION_SOURCES_OUTPUT}")
endif()

execute_process(
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_win32_identifiers.py ${CMAKE_CURRENT_SOURCE_DIR}
    RESULT_VARIABLE PERLIN_WIN32_IDENTIFIERS_RESULT
    OUTPUT_VARIABLE PERLIN_WIN32_IDENTIFIERS_OUTPUT)
if(NOT PERLIN_WIN32_IDENTIFIERS_RESULT EQUAL 0)
    message(FATAL_ERROR "Windows SDK identifier collision:\n${PERLIN_WIN32_IDENTIFIERS_OUTPUT}")
endif()

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/PerlinApiPackage.cmake")

if(PERLIN_UWP)
    include(cmake/PerlinUwpApiCheck.cmake)
endif()

set(THREADS_PREFER_PTHREAD_FLAG ON)

if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(ARM64|arm64|aarch64|AARCH64)$" OR CMAKE_OSX_ARCHITECTURES MATCHES "^arm64$"
   OR CMAKE_CXX_COMPILER_TARGET MATCHES "^(aarch64|arm64)")
    set(PERLIN_TARGET_ARM64 ON)
else()
    set(PERLIN_TARGET_ARM64 OFF)
endif()
if(EMSCRIPTEN OR PERLIN_IOS OR PERLIN_BSD OR PERLIN_UWP OR PERLIN_ANDROID_ARM32 OR (WIN32 AND PERLIN_TARGET_ARM64))
    set(PERLIN_WASM3 ON)
else()
    set(PERLIN_WASM3 OFF)
endif()

include(cmake/PerlinBuildVersion.cmake)
include(cmake/PerlinCompilerOptions.cmake)
include(cmake/PerlinOpenSSL.cmake)

# The macOS, iOS, Android, FreeBSD and web builds use libc++, which lacks some C++20/23 library
# features that libstdc++ and MSVC have. Fail at configure time on every platform rather than
# compiling for an hour and failing on only some of them.
execute_process(
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_portability.py ${CMAKE_CURRENT_SOURCE_DIR}
    RESULT_VARIABLE PERLIN_PORTABILITY_RESULT
    OUTPUT_VARIABLE PERLIN_PORTABILITY_OUTPUT)
if(NOT PERLIN_PORTABILITY_RESULT EQUAL 0)
    message(FATAL_ERROR "Non-portable standard library use:\n${PERLIN_PORTABILITY_OUTPUT}")
endif()

include(cmake/CPM.cmake)
include(cmake/Materials.cmake)

include(cmake/PerlinDependencies.cmake)
include(cmake/PerlinJavaShaders.cmake)
include(cmake/PerlinGraphicsBackends.cmake)
include(cmake/PerlinConduit.cmake)
include(cmake/PerlinShaders.cmake)

set(PERLIN_GLM_DIR "${glm_SOURCE_DIR}" CACHE PATH "" FORCE)
add_subdirectory(src/render)
add_subdirectory(src/client/systems/renderer/gpu)

include(cmake/PerlinProtocol.cmake)
include(cmake/PerlinEmbed.cmake)

include(cmake/PerlinApplication.cmake)
include(cmake/PerlinUpdater.cmake)
include(cmake/PerlinLink.cmake)
include(cmake/PerlinSourceGroups.cmake)
include(cmake/PerlinOptimization.cmake)

if(NOT ANDROID)
    install(TARGETS Perlin RUNTIME DESTINATION . BUNDLE DESTINATION .)
endif()
if(UNIX AND NOT APPLE AND NOT ANDROID AND NOT EMSCRIPTEN)
    install(FILES platforms/linux/io.perlin.client.desktop DESTINATION share/applications)
    install(DIRECTORY platforms/linux/icons/ DESTINATION share/icons/hicolor)
endif()

include(cmake/PerlinFFmpeg.cmake)

if(PERLIN_BUILD_TESTS AND NOT EMSCRIPTEN AND NOT ANDROID AND NOT PERLIN_IOS)
    enable_testing()
    include(cmake/PerlinTests.cmake)

    find_package(Python3 QUIET COMPONENTS Interpreter)
    if(Python3_FOUND)
        perlin_api_add_checks(CLIENT "${CMAKE_CURRENT_SOURCE_DIR}/src/client")
    endif()

    get_property(perlin_all_tests DIRECTORY PROPERTY TESTS)
    foreach(perlin_test IN LISTS perlin_all_tests)
        set_property(TEST ${perlin_test} APPEND PROPERTY ENVIRONMENT_MODIFICATION "PERLIN_RESOURCES=set:${CMAKE_CURRENT_SOURCE_DIR}/resources")
    endforeach()
endif()

get_property(PERLIN_LOCAL_TARGETS DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
foreach(PERLIN_LOCAL_TARGET IN LISTS PERLIN_LOCAL_TARGETS)
    if(PERLIN_LOCAL_TARGET MATCHES "^(Perlin|trace_diff)$|selftest$")
        target_include_directories(${PERLIN_LOCAL_TARGET} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
    endif()
endforeach()

option(PERLIN_SINGLEPLAYER "Embed Perlite, the server software, for singleplayer worlds" ON)
if(PERLIN_SINGLEPLAYER AND TARGET Perlin)
    include(cmake/PerlinPerlite.cmake)
    if(TARGET perlite_embed)
        target_sources(Perlin PRIVATE src/client/features/singleplayer/EmbeddedServer.cpp)
        target_compile_definitions(Perlin PRIVATE PERLIN_SINGLEPLAYER=1)
        target_link_libraries(Perlin PRIVATE perlite_embed)
    endif()
endif()
