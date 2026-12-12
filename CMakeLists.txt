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

set(PERLIN_BUNDLE_VERSION "${PROJECT_VERSION}" CACHE STRING "CFBundleShortVersionString / CFBundleVersion")
# Only the window-title translation unit depends on the revision.
set(PERLIN_BUILD_CHANNEL "" CACHE STRING "Window title ref override")
set(PERLIN_TITLE_COMMIT "" CACHE STRING "Window title commit override")
set(_perlin_channel "${PERLIN_BUILD_CHANNEL}")
set(_perlin_commit "${PERLIN_TITLE_COMMIT}")
if(_perlin_commit STREQUAL "" AND DEFINED PERLIN_BUILD_COMMIT)
    set(_perlin_commit "${PERLIN_BUILD_COMMIT}")
endif()
if(_perlin_channel STREQUAL "")
    set(_perlin_channel "$ENV{GITHUB_REF_NAME}")
endif()
if(_perlin_commit STREQUAL "")
    set(_perlin_commit "$ENV{GITHUB_SHA}")
endif()
find_package(Git QUIET)
if(GIT_FOUND AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.git")
    if(_perlin_commit STREQUAL "")
        execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse HEAD WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" OUTPUT_VARIABLE _perlin_commit OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    endif()
    if(_perlin_channel STREQUAL "")
        execute_process(COMMAND "${GIT_EXECUTABLE}" describe --exact-match --tags HEAD WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" OUTPUT_VARIABLE _perlin_channel OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        if(_perlin_channel STREQUAL "")
            execute_process(COMMAND "${GIT_EXECUTABLE}" symbolic-ref --short HEAD WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" OUTPUT_VARIABLE _perlin_channel OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        endif()
    endif()
endif()
if(_perlin_channel STREQUAL "")
    set(_perlin_channel "dev")
endif()
string(REGEX REPLACE "[^a-zA-Z0-9._+/-]" "_" _perlin_channel "${_perlin_channel}")
string(SUBSTRING "${_perlin_channel}" 0 64 _perlin_channel)
if(_perlin_commit MATCHES "^[0-9a-fA-F]+$")
    string(SUBSTRING "${_perlin_commit}" 0 6 _perlin_commit)
else()
    set(_perlin_commit "")
endif()
set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/client/platform/sdl/AppPlatform_SDL.cpp" APPEND PROPERTY COMPILE_DEFINITIONS
    "PERLIN_BUILD_CHANNEL=\"${_perlin_channel}\"" "PERLIN_TITLE_COMMIT=\"${_perlin_commit}\"")

if(WIN32 AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
    set(PERLIN_CLANG_CL_BUILD ON)
    message(STATUS "Perlin: compiler is clang-cl ${CMAKE_CXX_COMPILER_VERSION}")
else()
    set(PERLIN_CLANG_CL_BUILD OFF)
endif()

if(CMAKE_GENERATOR MATCHES "^Visual Studio")
    set(CMAKE_VS_GLOBALS "UseMultiToolTask=true" "EnforceProcessCountAcrossBuilds=true")
    if(MSVC AND NOT PERLIN_CLANG_CL_BUILD AND NOT CMAKE_GENERATOR_TOOLSET MATCHES "ClangCL")
        add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:/MP>)
    endif()
endif()

set(CMAKE_POLICY_VERSION_MINIMUM 3.10)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

include(CheckCXXCompilerFlag)
option(PERLIN_MAX_OPT "Extra Release optimisation: whole-program LTO, CPU baseline and codegen flags" ON)
set(PERLIN_CPU_BASELINE "x86-64-v2" CACHE STRING "Minimum x86-64 CPU level for Release builds (x86-64, x86-64-v2, x86-64-v3, native, or empty)")
option(PERLIN_WASM_SIMD "Use WebAssembly SIMD in web builds" ON)
set(PERLIN_PGO "" CACHE STRING "Profile-guided optimisation: empty, generate or use")
set(PERLIN_PGO_DIR "${CMAKE_BINARY_DIR}/pgo" CACHE PATH "Where PGO profiles are written and read")
set(PERLIN_RELEASE_FLAGS "")
set(PERLIN_RELEASE_LINK_FLAGS "")
if(MSVC AND NOT PERLIN_CLANG_CL_BUILD)
    list(APPEND PERLIN_RELEASE_FLAGS /O2 /Ob3 /Oi /Ot /GS- /Gy /Gw)
    list(APPEND PERLIN_RELEASE_LINK_FLAGS /OPT:REF /OPT:ICF)
elseif(PERLIN_CLANG_CL_BUILD)
    list(APPEND PERLIN_RELEASE_FLAGS /O2 /Ob2 /Oi /GS- /Gy /Gw)
else()
    list(APPEND PERLIN_RELEASE_FLAGS -O3 -fno-math-errno -fno-trapping-math)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        list(APPEND PERLIN_RELEASE_FLAGS -fno-semantic-interposition)
    endif()
    if(NOT APPLE AND NOT EMSCRIPTEN AND NOT WIN32)
        check_cxx_compiler_flag(-fno-plt PERLIN_HAS_NO_PLT)
        if(PERLIN_HAS_NO_PLT)
            list(APPEND PERLIN_RELEASE_FLAGS -fno-plt)
        endif()
        if(NOT PERLIN_NEW_BSD)
            list(APPEND PERLIN_RELEASE_LINK_FLAGS -Wl,-O2 -Wl,--hash-style=gnu)
        endif()
    endif()
    if(EMSCRIPTEN AND PERLIN_WASM_SIMD)
        list(APPEND PERLIN_RELEASE_FLAGS -msimd128)
    endif()
    if(PERLIN_CPU_BASELINE AND NOT EMSCRIPTEN AND NOT ANDROID AND NOT PERLIN_IOS AND NOT PERLIN_TARGET_ARM64
       AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$" AND NOT CMAKE_OSX_ARCHITECTURES MATCHES "arm64")
        check_cxx_compiler_flag("-march=${PERLIN_CPU_BASELINE}" PERLIN_HAS_CPU_BASELINE)
        if(PERLIN_HAS_CPU_BASELINE)
            list(APPEND PERLIN_RELEASE_FLAGS "-march=${PERLIN_CPU_BASELINE}")
            if(NOT PERLIN_CPU_BASELINE STREQUAL "native")
                list(APPEND PERLIN_RELEASE_FLAGS -mtune=generic)
            endif()
        endif()
    endif()
endif()
if(PERLIN_PGO)
    include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/PerlinPgo.cmake")
endif()
if(PERLIN_MAX_OPT)
    add_compile_options("$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:${PERLIN_RELEASE_FLAGS}>")
    add_link_options("$<$<CONFIG:Release>:${PERLIN_RELEASE_LINK_FLAGS}>")
endif()
if(PERLIN_MAX_OPT AND PERLIN_LTO AND NOT EMSCRIPTEN AND NOT ANDROID AND NOT PERLIN_IOS)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT PERLIN_GLOBAL_IPO OUTPUT PERLIN_GLOBAL_IPO_LOG LANGUAGES C CXX)
    if(PERLIN_GLOBAL_IPO)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
    endif()
endif()

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

if(WIN32 AND NOT PERLIN_UWP)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

add_compile_definitions(GLM_FORCE_DEPTH_ZERO_TO_ONE)

set(PERLIN_BUILD_APP ON)

if(EMSCRIPTEN)
    # Some dependencies (Tint, SPIRV-Tools, etc.) append -fno-exceptions.
    # Emscripten 4.0.10 otherwise selects JS SjLj for those translation units,
    # even though the inherited -fwasm-exceptions flag is still present.
    # Keep the longjmp ABI native Wasm throughout compilation and linking.
    add_compile_options(-pthread -fwasm-exceptions -sSUPPORT_LONGJMP=wasm)
    string(REPLACE "." ";" PERLIN_EMSCRIPTEN_VERSION_PARTS "${EMSCRIPTEN_VERSION}")
    list(GET PERLIN_EMSCRIPTEN_VERSION_PARTS 0 PERLIN_EM_MAJOR)
    list(GET PERLIN_EMSCRIPTEN_VERSION_PARTS 1 PERLIN_EM_MINOR)
    list(GET PERLIN_EMSCRIPTEN_VERSION_PARTS 2 PERLIN_EM_TINY)
    string(REGEX REPLACE "[^0-9].*" "" PERLIN_EM_TINY "${PERLIN_EM_TINY}")
    add_compile_definitions(
        __EMSCRIPTEN_MAJOR__=${PERLIN_EM_MAJOR}
        __EMSCRIPTEN_MINOR__=${PERLIN_EM_MINOR}
        __EMSCRIPTEN_TINY__=${PERLIN_EM_TINY})
    add_link_options(-pthread -fwasm-exceptions -sSUPPORT_LONGJMP=wasm)
endif()

set(PERLIN_ANDROID_OPENSSL_BASE "" CACHE PATH "Directory holding one OpenSSL install per Android ABI")
if(ANDROID AND PERLIN_ANDROID_OPENSSL_BASE AND NOT OPENSSL_ROOT_DIR)
    set(OPENSSL_ROOT_DIR "${PERLIN_ANDROID_OPENSSL_BASE}/${ANDROID_ABI}" CACHE PATH "OpenSSL root" FORCE)
endif()

if(WIN32 AND NOT PERLIN_UWP AND NOT OPENSSL_ROOT_DIR)
    foreach(root "$ENV{VCPKG_INSTALLATION_ROOT}" "$ENV{VCPKG_ROOT}")
        if(root AND EXISTS "${root}/installed/x64-windows-static/include/openssl")
            set(OPENSSL_ROOT_DIR "${root}/installed/x64-windows-static" CACHE PATH "OpenSSL root")
            break()
        endif()
    endforeach()
endif()

if(APPLE AND NOT PERLIN_IOS AND NOT OPENSSL_ROOT_DIR)
    message(WARNING "OPENSSL_ROOT_DIR not set: falling back to Homebrew OpenSSL (built for a newer macOS than ${CMAKE_OSX_DEPLOYMENT_TARGET})")
    foreach(candidate /opt/homebrew/opt/openssl@3 /usr/local/opt/openssl@3)
        if(EXISTS "${candidate}")
            set(OPENSSL_ROOT_DIR "${candidate}" CACHE PATH "OpenSSL root")
            break()
        endif()
    endforeach()
endif()

if(OPENSSL_ROOT_DIR)
    file(TO_CMAKE_PATH "${OPENSSL_ROOT_DIR}" OPENSSL_ROOT_DIR)
endif()

if(NOT DEFINED OPENSSL_USE_STATIC_LIBS)
    set(OPENSSL_USE_STATIC_LIBS ON)
endif()
if(WIN32)
    if(PERLIN_UWP)
        set(OPENSSL_MSVC_STATIC_RT OFF)
    else()
        set(OPENSSL_MSVC_STATIC_RT ON)
    endif()
endif()
if((EMSCRIPTEN OR ANDROID OR PERLIN_IOS) AND OPENSSL_ROOT_DIR)
    list(APPEND CMAKE_FIND_ROOT_PATH "${OPENSSL_ROOT_DIR}")
endif()
if(PERLIN_BUILD_APP)
    if(PERLIN_NEW_BSD)
        # The client uses OpenSSL APIs. On OpenBSD the base libssl is LibreSSL;
        # require an explicitly selected OpenSSL installation, not mixed headers/libs.
        if(PERLIN_OPENBSD AND NOT OPENSSL_ROOT_DIR)
            message(FATAL_ERROR "OpenBSD requires an OpenSSL 3 installation: set OPENSSL_ROOT_DIR (see docs/bsd.md)")
        endif()
        find_package(OpenSSL 3.0 REQUIRED)
        include(CheckCXXSourceCompiles)
        include(CMakePushCheckState)
        cmake_push_check_state(RESET)
        set(CMAKE_REQUIRED_LIBRARIES OpenSSL::SSL OpenSSL::Crypto)
        unset(PERLIN_BSD_OPENSSL_OK CACHE)
        check_cxx_source_compiles([=[
#include <openssl/opensslv.h>
#include <openssl/ssl.h>
#if defined(LIBRESSL_VERSION_NUMBER) || !defined(OPENSSL_VERSION_MAJOR) || OPENSSL_VERSION_MAJOR < 3
#error Perlin requires OpenSSL 3 or newer
#endif
int main() { return OPENSSL_init_ssl(0, nullptr) == 1 ? 0 : 1; }
]=] PERLIN_BSD_OPENSSL_OK)
        cmake_pop_check_state()
        if(NOT PERLIN_BSD_OPENSSL_OK)
            message(FATAL_ERROR "OpenSSL headers and libraries are incompatible; set the matching OpenSSL paths (docs/bsd.md)")
        endif()
    else()
        find_package(OpenSSL REQUIRED)
    endif()
    find_package(Threads REQUIRED)
endif()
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

if(PERLIN_BUILD_APP)
CPMAddPackage("gh:stephenberry/glaze@7.1.1")
CPMAddPackage("gh:cameron314/concurrentqueue@1.0.4")
CPMAddPackage("gh:g-truc/glm#1.0.1")
CPMAddPackage(NAME stb GITHUB_REPOSITORY nothings/stb GIT_TAG master DOWNLOAD_ONLY YES)
include(cmake/PerlinWasm.cmake)
if(NOT EMSCRIPTEN)
CPMAddPackage(NAME httplib GITHUB_REPOSITORY yhirose/cpp-httplib GIT_TAG v0.60.1 DOWNLOAD_ONLY YES)
endif()
endif()

if(PERLIN_BUILD_APP AND NOT EMSCRIPTEN)
set(DATACHANNEL_TESTS OFF CACHE BOOL "" FORCE)
set(DBUILD_TESTS OFF CACHE BOOL "" FORCE)
set(NO_EXAMPLES ON CACHE BOOL "" FORCE)
set(NO_TESTS ON CACHE BOOL "" FORCE)
set(LIBSRTP_TEST_APPS OFF CACHE BOOL "" FORCE)
set(ENABLE_WARNINGS_AS_ERRORS OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS ON CACHE BOOL "" FORCE)

set(PERLIN_SAVED_PIC "${CMAKE_POSITION_INDEPENDENT_CODE}")
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
CPMAddPackage(
    NAME libdatachannel
    GITHUB_REPOSITORY paullouisageneau/libdatachannel
    GIT_TAG v0.23.2
    EXCLUDE_FROM_ALL YES
    OPTIONS "USE_GNUTLS OFF" "USE_NICE OFF" "NO_TESTS ON" "NO_EXAMPLES ON"
)
set(CMAKE_POSITION_INDEPENDENT_CODE "${PERLIN_SAVED_PIC}")
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
endif()

if(PERLIN_BUILD_APP)
CPMAddPackage(NAME miniz GITHUB_REPOSITORY richgel999/miniz GIT_TAG 3.0.2)

if(EMSCRIPTEN)
    set(SDL_PTHREADS ON CACHE BOOL "" FORCE)
endif()
if(ANDROID OR PERLIN_UWP)
    set(SDL_SHARED ON CACHE BOOL "" FORCE)
    set(SDL_STATIC OFF CACHE BOOL "" FORCE)
else()
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
endif()
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
if(PERLIN_UWP)
    # SDL's WinRT sources are C++/CX (/ZW), which MSVC cannot compile in
    # C++20 or C++23 mode. Do not downgrade Perlin or Conduit.
    set(_perlin_saved_cxx_standard "${CMAKE_CXX_STANDARD}")
    set(CMAKE_CXX_STANDARD 17)
    set(PERLIN_UWP_SDL_REPOSITORY "theperlinproject/SDL3-uwp" CACHE STRING "SDL UWP GitHub owner/repository")
    set(PERLIN_UWP_SDL_REF "uwp-3.4.20" CACHE STRING "SDL UWP revision (prefer an immutable commit)")
    set(PERLIN_UWP_SDL_SOURCE_DIR "" CACHE PATH "Optional corrected local SDL UWP checkout")
    if(PERLIN_UWP_SDL_APPLY_PATCHES)
        message(DEPRECATION "PERLIN_UWP_SDL_APPLY_PATCHES is obsolete; use the corrected SDL UWP fork. No dependency source will be modified.")
    endif()
    include(cmake/PerlinUwpSdlInput.cmake)
    if(PERLIN_UWP_SDL_SOURCE_DIR)
        get_filename_component(_perlin_uwp_sdl_source "${PERLIN_UWP_SDL_SOURCE_DIR}" ABSOLUTE)
        perlin_require_uwp_sdl_input("${_perlin_uwp_sdl_source}")
        CPMAddPackage(NAME SDL3 SOURCE_DIR "${_perlin_uwp_sdl_source}")
        unset(_perlin_uwp_sdl_source)
    else()
        CPMAddPackage(NAME SDL3 GITHUB_REPOSITORY "${PERLIN_UWP_SDL_REPOSITORY}" GIT_TAG "${PERLIN_UWP_SDL_REF}" GIT_SHALLOW NO)
    endif()
    # Check the source actually selected by CPM, including local overrides.
    perlin_require_uwp_sdl_input("${SDL3_SOURCE_DIR}")
    include(cmake/PerlinUwpSdl.cmake)
    perlin_configure_uwp_sdl()
    set(CMAKE_CXX_STANDARD "${_perlin_saved_cxx_standard}")
    unset(_perlin_saved_cxx_standard)
else()
    CPMAddPackage(NAME SDL3 GITHUB_REPOSITORY libsdl-org/SDL GIT_TAG release-3.4.18)
endif()

endif()

CPMAddPackage(NAME glslang GITHUB_REPOSITORY KhronosGroup/glslang GIT_TAG e2bb10631198bc9d73daf752d9170608d5e2c8bd GIT_SHALLOW NO DOWNLOAD_ONLY YES)
CPMAddPackage(NAME SPIRV-Cross GITHUB_REPOSITORY KhronosGroup/SPIRV-Cross GIT_TAG 300681bbcb8365a8d1eacdacdbdd0249bbf1d6b1 GIT_SHALLOW NO DOWNLOAD_ONLY YES)
option(PERLIN_SPIRV_OPT "Optimize converted java pack shaders with SPIRV-Tools" ON)
if(EMSCRIPTEN)
    set(PERLIN_SPIRV_OPT OFF)
endif()
if(PERLIN_SPIRV_OPT)
    CPMAddPackage(NAME SPIRV-Headers GITHUB_REPOSITORY KhronosGroup/SPIRV-Headers GIT_TAG 496543121ce6419f23d6fa5d7194ba66c36212d2 GIT_SHALLOW NO DOWNLOAD_ONLY YES)
    CPMAddPackage(NAME SPIRV-Tools GITHUB_REPOSITORY KhronosGroup/SPIRV-Tools GIT_TAG ef96ed763b43b59b33b31b362f09a02b729fa1c9 GIT_SHALLOW NO DOWNLOAD_ONLY YES)
endif()
include(cmake/PerlinJavaShaders.cmake)

include(cmake/PerlinGraphicsBackends.cmake)

include(cmake/PerlinConduit.cmake)
include(cmake/PerlinShaders.cmake)

set(PERLIN_GLM_DIR "${glm_SOURCE_DIR}" CACHE PATH "" FORCE)
add_subdirectory(src/render)
add_subdirectory(src/client/systems/renderer/gpu)

include(cmake/PerlinProtocol.cmake)

include(cmake/PerlinEmbed.cmake)

file(GLOB_RECURSE PERLIN_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")
list(FILTER PERLIN_SOURCES EXCLUDE REGEX "/src/network/Nbt\\.cpp")
list(FILTER PERLIN_SOURCES EXCLUDE REGEX "/src/client/features/singleplayer/EmbeddedServer\\.cpp$")
list(FILTER PERLIN_SOURCES EXCLUDE REGEX "/src/rhi/")
if(NOT ANDROID AND NOT PERLIN_IOS)
    list(FILTER PERLIN_SOURCES EXCLUDE REGEX "/src/client/platform/sdl/MobileImport[.]cpp$")
endif()
list(FILTER PERLIN_SOURCES EXCLUDE REGEX "/src/client/systems/renderer/shader/")
list(FILTER PERLIN_SOURCES EXCLUDE REGEX "/src/client/systems/renderer/gpu/")
list(FILTER PERLIN_SOURCES EXCLUDE REGEX "/src/util/GraphicsDebugger\\.cpp$")
list(FILTER PERLIN_SOURCES EXCLUDE REGEX "/src/render/")
list(FILTER PERLIN_SOURCES EXCLUDE REGEX "/src/client/systems/javashaders/")
list(FILTER PERLIN_SOURCES EXCLUDE REGEX "/src/mods/")
list(FILTER PERLIN_SOURCES EXCLUDE REGEX "/src/(src|tests)/")
if(PERLIN_WASM3)
    list(APPEND PERLIN_SOURCES ${PERLIN_API_HOST_CORE_SOURCES} ${PERLIN_API_HOST_WASM3_SOURCES})
else()
    list(APPEND PERLIN_SOURCES ${PERLIN_API_HOST_CORE_SOURCES} ${PERLIN_API_HOST_WASMEDGE_SOURCES})
endif()
if(EMSCRIPTEN)
    list(FILTER PERLIN_SOURCES EXCLUDE REGEX "/src/network/(NetherNet|Http)\\.cpp")
else()
    list(FILTER PERLIN_SOURCES EXCLUDE REGEX "_web\\.cpp$")
endif()

if(ANDROID)
    add_library(Perlin SHARED ${PERLIN_SOURCES} ${PERLIN_EMBED_SOURCE} ${PERLIN_EMBED_NAMES_SOURCE})
    set_target_properties(Perlin PROPERTIES OUTPUT_NAME main)
elseif(PERLIN_UWP)
    enable_language(RC)
    # SDL WinRT uses resource 5000 for a transparent cursor: a null CoreCursor
    # can prevent pointer events on Xbox when relative mouse mode is enabled.
    set(PERLIN_UWP_CURSOR_RC "${CMAKE_CURRENT_BINARY_DIR}/perlin_uwp_cursor.rc")
    file(WRITE "${PERLIN_UWP_CURSOR_RC}" "5000 CURSOR \"${CMAKE_CURRENT_SOURCE_DIR}/packaging/xbox/blank.cur\"\n")
    set_source_files_properties("${PERLIN_UWP_CURSOR_RC}" PROPERTIES OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/packaging/xbox/blank.cur")
    add_executable(Perlin WIN32 ${PERLIN_SOURCES} ${PERLIN_EMBED_SOURCE} ${PERLIN_EMBED_NAMES_SOURCE} "${PERLIN_UWP_CURSOR_RC}")
elseif(WIN32)
    enable_language(RC)
    set(PERLIN_ICON_RC "${CMAKE_CURRENT_BINARY_DIR}/perlin_icon.rc")
    file(WRITE "${PERLIN_ICON_RC}" "101 ICON \"${CMAKE_CURRENT_SOURCE_DIR}/packaging/windows/perlin.ico\"\n")
    set_source_files_properties("${PERLIN_ICON_RC}" PROPERTIES OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/packaging/windows/perlin.ico")
    add_executable(Perlin WIN32 ${PERLIN_SOURCES} ${PERLIN_EMBED_SOURCE} ${PERLIN_EMBED_NAMES_SOURCE} "${PERLIN_ICON_RC}")
elseif(PERLIN_IOS)
    add_executable(Perlin MACOSX_BUNDLE ${PERLIN_SOURCES} ${PERLIN_EMBED_SOURCE} ${PERLIN_EMBED_NAMES_SOURCE})
    set_target_properties(Perlin PROPERTIES
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/packaging/ios/Info.plist.in"
        MACOSX_BUNDLE_BUNDLE_NAME "Perlin"
        MACOSX_BUNDLE_GUI_IDENTIFIER "io.perlin.client"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PERLIN_BUNDLE_VERSION}"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PERLIN_BUNDLE_VERSION}")

    file(GLOB PERLIN_IOS_ICONS "${CMAKE_CURRENT_SOURCE_DIR}/packaging/ios/AppIcon*.png")
    set(PERLIN_IOS_BUNDLE_FILES ${PERLIN_IOS_ICONS})

    set(PERLIN_IOS_CA_BUNDLE "/etc/ssl/cert.pem" CACHE FILEPATH "PEM bundle of trusted root certificates shipped in the app")
    if(EXISTS "${PERLIN_IOS_CA_BUNDLE}")
        configure_file("${PERLIN_IOS_CA_BUNDLE}" "${CMAKE_CURRENT_BINARY_DIR}/ios/cacert.pem" COPYONLY)
        list(APPEND PERLIN_IOS_BUNDLE_FILES "${CMAKE_CURRENT_BINARY_DIR}/ios/cacert.pem")
    else()
        message(WARNING "PERLIN_IOS_CA_BUNDLE not found: HTTPS (sign-in, downloads) will fail certificate checks")
    endif()

    set(PERLIN_ASSET_MANIFEST "" CACHE FILEPATH "assets-manifest.json to ship in the app")
    if(PERLIN_ASSET_MANIFEST AND EXISTS "${PERLIN_ASSET_MANIFEST}")
        list(APPEND PERLIN_IOS_BUNDLE_FILES "${PERLIN_ASSET_MANIFEST}")
    endif()
    add_custom_command(TARGET Perlin POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${PERLIN_IOS_BUNDLE_FILES} "$<TARGET_BUNDLE_DIR:Perlin>"
        VERBATIM)
elseif(APPLE)
    set(PERLIN_ICNS "${CMAKE_CURRENT_SOURCE_DIR}/packaging/macos/Perlin.icns")
    set_source_files_properties("${PERLIN_ICNS}" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    add_executable(Perlin MACOSX_BUNDLE ${PERLIN_SOURCES} ${PERLIN_EMBED_SOURCE} ${PERLIN_EMBED_NAMES_SOURCE} "${PERLIN_ICNS}")
    set_target_properties(Perlin PROPERTIES
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/packaging/macos/Info.plist.in"
        MACOSX_BUNDLE_BUNDLE_NAME "Perlin"
        MACOSX_BUNDLE_GUI_IDENTIFIER "io.perlin.client"
        MACOSX_BUNDLE_ICON_FILE "Perlin.icns"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PERLIN_BUNDLE_VERSION}"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PERLIN_BUNDLE_VERSION}")
else()
    add_executable(Perlin ${PERLIN_SOURCES} ${PERLIN_EMBED_SOURCE} ${PERLIN_EMBED_NAMES_SOURCE})
endif()

target_compile_features(Perlin PRIVATE cxx_std_23)
# Java Edition server addresses resolve _minecraft._tcp SRV records, as ServerAddress does.
if(WIN32 AND NOT PERLIN_UWP)
    target_link_libraries(Perlin PRIVATE dnsapi)
    target_compile_definitions(Perlin PRIVATE PERLIN_JAVA_SRV=1)
elseif(UNIX AND NOT ANDROID AND NOT EMSCRIPTEN AND NOT PERLIN_IOS)
    find_library(PERLIN_RESOLV_LIBRARY resolv)
    if(PERLIN_RESOLV_LIBRARY)
        target_link_libraries(Perlin PRIVATE "${PERLIN_RESOLV_LIBRARY}")
    endif()
    target_compile_definitions(Perlin PRIVATE PERLIN_JAVA_SRV=1)
endif()

set(PERLIN_BUILD_COMMIT "" CACHE STRING "git commit this build is made from (nightly builds)")
set(PERLIN_UPDATE_REPO "" CACHE STRING "owner/repo whose 'nightly' release the updater follows")
if(ANDROID)
    set(_perlin_asset "${PERLIN_ANDROID_UPDATE_ASSET}")
elseif(PERLIN_IOS)
    set(_perlin_asset "Perlin.ipa")
elseif(EMSCRIPTEN)
    set(_perlin_asset "")
elseif(WIN32)
    if(PERLIN_TARGET_ARM64)
        set(_perlin_asset "Perlin-windows-arm64.zip")
    else()
        set(_perlin_asset "Perlin-windows-x64.zip")
    endif()
elseif(APPLE)
    if(PERLIN_TARGET_ARM64)
        set(_perlin_asset "Perlin-macos-arm64.zip")
    else()
        set(_perlin_asset "Perlin-macos-x64.zip")
    endif()
elseif(PERLIN_BSD)
    set(_perlin_asset "${PERLIN_BSD_UPDATE_ASSET}")
elseif(PERLIN_TARGET_ARM64)

    set(_perlin_asset "Perlin-linux-arm64.zip")
else()
    set(_perlin_asset "Perlin-linux-x64.zip")
endif()
set(PERLIN_UPDATE_ASSET "${_perlin_asset}" CACHE STRING "release asset this platform installs")
if(ANDROID AND NOT PERLIN_UPDATE_ASSET STREQUAL PERLIN_ANDROID_UPDATE_ASSET)
    message(FATAL_ERROR "Android update asset must match the ABI: ${PERLIN_ANDROID_UPDATE_ASSET}; clear the old CMake cache")
endif()
if(PERLIN_NEW_BSD AND NOT PERLIN_UPDATE_ASSET STREQUAL PERLIN_BSD_UPDATE_ASSET)
    message(FATAL_ERROR "BSD update asset must match the target: ${PERLIN_BSD_UPDATE_ASSET}; clear the old CMake cache")
endif()
set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/client/services/update/Updater.cpp" APPEND PROPERTY COMPILE_DEFINITIONS
    "PERLIN_BUILD_COMMIT=\"${PERLIN_BUILD_COMMIT}\"" "PERLIN_UPDATE_REPO=\"${PERLIN_UPDATE_REPO}\""
    "PERLIN_UPDATE_ASSET=\"${PERLIN_UPDATE_ASSET}\"")

target_sources(Perlin PRIVATE ${PERLIN_PROTOCOL_JSON})
if(MSVC)
    set_source_files_properties(${PERLIN_PROTOCOL_JSON} PROPERTIES COMPILE_OPTIONS "/w;/bigobj")
else()
    set_source_files_properties(${PERLIN_PROTOCOL_JSON} PROPERTIES COMPILE_OPTIONS "-w")
endif()

target_include_directories(Perlin PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    ${PERLIN_API_INCLUDE_DIRS}
    "${stb_SOURCE_DIR}"
    "${concurrentqueue_SOURCE_DIR}"
    "${glm_SOURCE_DIR}"
)
if(NOT EMSCRIPTEN)
    target_include_directories(Perlin PRIVATE "${httplib_SOURCE_DIR}" "${libdatachannel_SOURCE_DIR}/include")
endif()

target_compile_definitions(Perlin PRIVATE PERLIN_SOURCE_DIR="${CMAKE_SOURCE_DIR}" PERLIN_VERSION="${PROJECT_VERSION}"
    GLM_FORCE_DEPTH_ZERO_TO_ONE
    OPENSSL_SUPPRESS_DEPRECATED
)
if(NOT EMSCRIPTEN)
    target_compile_definitions(Perlin PRIVATE CPPHTTPLIB_OPENSSL_SUPPORT)
endif()
# Bedrock's HTTP stack never sends "Expect: 100-continue". Some signaling
# servers answer such a request early and close it, which cpp-httplib then
# reports as a read failure instead of the server's response.
target_compile_definitions(Perlin PRIVATE CPPHTTPLIB_EXPECT_100_THRESHOLD=0)

if(WIN32)
    target_compile_definitions(Perlin PRIVATE _WIN32_WINNT=0x0A00)
endif()

target_link_libraries(Perlin PRIVATE
    perlin_glslang perlin_spirv_cross
    ${PERLIN_WASM_ENGINE}
    perlin_protocol
    glaze::glaze
    miniz
    OpenSSL::Crypto
    Threads::Threads
    SDL3::SDL3
    perlin_gpu
)
add_dependencies(Perlin perlin_shader_pack)
if(NOT EMSCRIPTEN)
    target_link_libraries(Perlin PRIVATE datachannel-static OpenSSL::SSL)
endif()

if(EMSCRIPTEN)
    set(PERLIN_WEB_DIR "${CMAKE_CURRENT_SOURCE_DIR}/web")
    set_target_properties(Perlin PROPERTIES OUTPUT_NAME index SUFFIX ".html")
    target_link_options(Perlin PRIVATE
        -sWASMFS=1
        -sFORCE_FILESYSTEM=1
        -sMAX_WEBGL_VERSION=2
        -sMIN_WEBGL_VERSION=2
        -sFULL_ES3=1
        -sALLOW_MEMORY_GROWTH=1
        -sINITIAL_MEMORY=1024MB
        -sMAXIMUM_MEMORY=4GB
        -sSTACK_SIZE=8MB
        -sDEFAULT_PTHREAD_STACK_SIZE=2MB
        -sPTHREAD_POOL_SIZE=20
        -sPTHREAD_POOL_SIZE_STRICT=0
        -sFETCH=1
        -sEXIT_RUNTIME=0
        -sASSERTIONS=0
        -sENVIRONMENT=web,worker
        -sTEXTDECODER=1
        "-sEXPORTED_FUNCTIONS=_main,_malloc,_free,_perlin_nn_on_message,_perlin_nn_on_closed,_perlin_web_file_picked,_perlin_web_version,_perlin_web_has_tint"
        "-sEXPORTED_RUNTIME_METHODS=FS,callMain,ccall,cwrap,UTF8ToString,stringToUTF8,lengthBytesUTF8"
        "--js-library=${PERLIN_WEB_DIR}/library_nethernet.js"
        "--shell-file=${PERLIN_WEB_DIR}/shell.html")
    # Compile Java packs directly in C++/WASM with Tint, without a sidecar.
    option(PERLIN_WEB_JAVA_SHADERS "Build the browser Java-to-WGSL compiler" ${CONDUIT_WEBGPU})
    option(PERLIN_WEB_TINT_SELFTEST "Build the Emscripten Tint translator test CLI" OFF)
    if(PERLIN_WEB_JAVA_SHADERS AND CONDUIT_WEBGPU)
        include(cmake/PerlinWebTint.cmake)
        perlin_add_web_tint()
        target_link_libraries(perlin_gpu PRIVATE perlin_web_tint)
        target_compile_definitions(perlin_gpu PRIVATE PERLIN_HAS_TINT_TRANSLATOR=1)
        if(PERLIN_WEB_TINT_SELFTEST)
            add_executable(perlin_tint_selftest tests/web_java_shader_translator_cli.cpp)
            set_target_properties(perlin_tint_selftest PROPERTIES SUFFIX ".js")
            target_link_libraries(perlin_tint_selftest PRIVATE perlin_web_tint)
            target_link_options(perlin_tint_selftest PRIVATE -sENVIRONMENT=node -sNODERAWFS=1
                -sEXIT_RUNTIME=1 -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=8MB)
        endif()
    endif()
    option(PERLIN_WEB_PROFILING "Keep function names and enable runtime checks in the web build" OFF)
    if(PERLIN_WEB_PROFILING)
        target_link_options(Perlin PRIVATE --profiling-funcs -sASSERTIONS=1 -sSTACK_OVERFLOW_CHECK=2)
    endif()
    # Keep JS/CSS in the package synchronized with the linked engine, even
    # when only the static web bridge changed in an incremental build.
    file(GLOB_RECURSE PERLIN_WEB_STATIC_FILES CONFIGURE_DEPENDS "${PERLIN_WEB_DIR}/static/*")
    set_property(TARGET Perlin APPEND PROPERTY LINK_DEPENDS "${PERLIN_WEB_DIR}/library_nethernet.js" "${PERLIN_WEB_DIR}/shell.html" ${PERLIN_WEB_STATIC_FILES})
    add_custom_command(TARGET Perlin POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_directory "${PERLIN_WEB_DIR}/static" "$<TARGET_FILE_DIR:Perlin>")
elseif(PERLIN_UWP)
    target_link_libraries(Perlin PRIVATE windowsapp runtimeobject d3d12 dxgi d3dcompiler ws2_32 crypt32 bcrypt iphlpapi winhttp xaudio2)
    target_link_options(Perlin PRIVATE /APPCONTAINER)
    # Stage the exact game binary and its CMake-known runtime dependencies.
    add_custom_target(perlin_uwp_stage
        COMMAND ${CMAKE_COMMAND} -E rm -rf "${CMAKE_BINARY_DIR}/uwp-stage"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/uwp-stage"
        COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:Perlin>" "${CMAKE_BINARY_DIR}/uwp-stage/Perlin.exe"
        COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_RUNTIME_DLLS:Perlin> "${CMAKE_BINARY_DIR}/uwp-stage"
        DEPENDS Perlin perlin_uwp_api_check COMMAND_EXPAND_LISTS VERBATIM)
elseif(WIN32)
    target_link_libraries(Perlin PRIVATE ws2_32 crypt32 dbghelp advapi32 user32 gdi32 bcrypt iphlpapi winhttp)
elseif(PERLIN_IOS)

    set(PERLIN_IOS_OBJC "${CMAKE_CURRENT_SOURCE_DIR}/src/client/platform/ios/DocumentPicker.mm")
    target_sources(Perlin PRIVATE "${PERLIN_IOS_OBJC}")
    set_source_files_properties("${PERLIN_IOS_OBJC}" PROPERTIES LANGUAGE CXX COMPILE_OPTIONS "-x;objective-c++;-fobjc-arc")
    target_link_libraries(Perlin PRIVATE "-framework Security" "-framework CoreFoundation" "-framework Foundation"
        "-framework UIKit" "-framework QuartzCore" "-framework Metal" "-framework GameController" "-framework AVFoundation"
        "-framework UniformTypeIdentifiers")
elseif(APPLE)
    target_link_libraries(Perlin PRIVATE "-framework Security" "-framework CoreFoundation")
    target_compile_definitions(Perlin PRIVATE CPPHTTPLIB_USE_CERTS_FROM_MACOSX_KEYCHAIN)
elseif(ANDROID)
    target_link_libraries(Perlin PRIVATE log android)
    if(PERLIN_ANDROID_ARM32)
        # Some 64-bit atomic operations on ILP32 require the NDK atomic runtime.
        target_link_libraries(Perlin PRIVATE atomic)
    endif()
    target_link_options(Perlin PRIVATE -Wl,--build-id=none -Wl,-z,max-page-size=16384)
elseif(NOT EMSCRIPTEN)
    target_link_libraries(Perlin PRIVATE ${CMAKE_DL_LIBS})
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_link_options(Perlin PRIVATE -static-libstdc++ -static-libgcc)
    endif()
endif()

option(PERLIN_DEBUG_OPT "Optimise Perlin's own sources in Debug builds" ON)
if(PERLIN_DEBUG_OPT)
    if(MSVC)
        set_source_files_properties(${PERLIN_SOURCES} PROPERTIES COMPILE_OPTIONS "$<$<CONFIG:Debug>:/O2;/Ob2>")
    else()
        set_source_files_properties(${PERLIN_SOURCES} PROPERTIES COMPILE_OPTIONS "$<$<CONFIG:Debug>:-O2>")
    endif()
endif()

foreach(PERLIN_PHYSICS_SOURCE IN ITEMS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/world/movement/PlayerPhysics.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/world/movement/Java1201Physics.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/world/movement/VehiclePhysics.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/LocalPlayer.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/shared/JavaSession.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/shared/packets/Player.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/shared/packets/Entities.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/shared/packets/World.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/shared/packets/Interface.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/Session.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/1.8.9/Session.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/1.12.2/Session.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/1.12.2/Play.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/network/Java1201.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/network/Java1201Traits.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/1.20.1/Session.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/1.20.1/JavaSession1201.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/1.20.1/JavaSession1201Play.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/1.20.1/JavaSession1201Send.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/1.20.1/JavaSession1201World.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/shared/JavaSessionEntities.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/shared/JavaSessionInventory.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/shared/JavaSessionMovement.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/shared/JavaSessionSkins.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/shared/JavaSessionWorld.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/PlayerFov.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/camera/CameraEffects.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/resources/BlockOffsetDefinition.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/resources/BlockBoxDefinition.cpp")
    if(MSVC)
        set_property(SOURCE "${PERLIN_PHYSICS_SOURCE}" APPEND PROPERTY COMPILE_OPTIONS /fp:strict)
    else()
        set_property(SOURCE "${PERLIN_PHYSICS_SOURCE}" APPEND PROPERTY COMPILE_OPTIONS
            -fno-fast-math -ffp-contract=off)
    endif()
endforeach()

if(MSVC)
    target_compile_options(Perlin PRIVATE /W4 /permissive- /EHsc /Zc:__cplusplus)
    if(PERLIN_CLANG_CL_BUILD)
        target_compile_options(Perlin PRIVATE -Wno-unused-parameter -Wno-microsoft-cast -Wno-microsoft-enum-value
                               -Wno-language-extension-token -Wno-c++98-compat -Wno-pragma-pack)
    endif()
    target_compile_options(Perlin PRIVATE /Zi)
    target_link_options(Perlin PRIVATE /DEBUG /OPT:REF /OPT:ICF)
    string(REGEX REPLACE "[/-]RTC1" "" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
    set_property(TARGET Perlin PROPERTY MSVC_RUNTIME_CHECKS "")
    file(GLOB_RECURSE PERLIN_HOT_SOURCES
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/renderer/chunk/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/network/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/world/*.cpp")
    # Keep the source-specific floating-point rules above when optimizing hot
    # Windows files. Replacing this property removed /fp:strict from physics.
    set_property(SOURCE ${PERLIN_HOT_SOURCES} APPEND PROPERTY COMPILE_OPTIONS /O2 /Ob2)
else()
    target_compile_options(Perlin PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

if(MSVC AND NOT PERLIN_CLANG_CL_BUILD)
    target_compile_options(Perlin PRIVATE "$<$<CONFIG:Release>:/Gy;/Gw;/Zc:inline;/Oi>")
elseif(PERLIN_CLANG_CL_BUILD)
    target_compile_options(Perlin PRIVATE "$<$<CONFIG:Release>:/Gy;/Gw;/Zc:inline>")
else()
    target_compile_options(Perlin PRIVATE "$<$<CONFIG:Release>:-fno-math-errno;-fno-trapping-math;-ffunction-sections;-fdata-sections>")
    # OpenBSD and NetBSD need their native ELF identification notes at exec time.
    if(NOT APPLE AND NOT EMSCRIPTEN AND NOT PERLIN_NEW_BSD)
        target_link_options(Perlin PRIVATE "$<$<CONFIG:Release>:-Wl,--gc-sections;-Wl,--as-needed>")
    endif()
endif()

if(PERLIN_OPENBSD)
    set(_perlin_openbsd_notes "${CMAKE_CURRENT_SOURCE_DIR}/cmake/openbsd-notes.ld")
    target_link_options(Perlin PRIVATE "LINKER:-T,${_perlin_openbsd_notes}")
    set_property(TARGET Perlin APPEND PROPERTY LINK_DEPENDS "${_perlin_openbsd_notes}")
    unset(_perlin_openbsd_notes)
elseif(PERLIN_NETBSD)
    set(_perlin_netbsd_notes "${CMAKE_CURRENT_SOURCE_DIR}/cmake/netbsd-notes.ld")
    target_link_options(Perlin PRIVATE "LINKER:-T,${_perlin_netbsd_notes}")
    set_property(TARGET Perlin APPEND PROPERTY LINK_DEPENDS "${_perlin_netbsd_notes}")
    unset(_perlin_netbsd_notes)
endif()

option(PERLIN_FAST_MATH "Relax floating-point rules (faster maths, results differ in the last digits)" OFF)
if(PERLIN_FAST_MATH)
    if(MSVC AND NOT PERLIN_CLANG_CL_BUILD)
        target_compile_options(Perlin PRIVATE /fp:fast)
    else()
        target_compile_options(Perlin PRIVATE -fno-signed-zeros -freciprocal-math -ffp-contract=fast)
    endif()
    message(STATUS "Perlin: fast math is ON")
endif()

foreach(PERLIN_STRICT_MATH_SOURCE IN ITEMS
        src/client/systems/player/HeldBuild.cpp
        src/client/systems/gfx/BedrockLighting.cpp)
    if(MSVC AND NOT PERLIN_CLANG_CL_BUILD)
        set_property(SOURCE "${PERLIN_STRICT_MATH_SOURCE}" APPEND PROPERTY COMPILE_OPTIONS /fp:strict)
    else()
        set_property(SOURCE "${PERLIN_STRICT_MATH_SOURCE}" APPEND PROPERTY COMPILE_OPTIONS -fno-fast-math -ffp-contract=off)
    endif()
endforeach()

include(CheckIPOSupported)
if(EMSCRIPTEN OR ANDROID OR PERLIN_IOS)
    set(PERLIN_IPO OFF)
else()
    check_ipo_supported(RESULT PERLIN_IPO OUTPUT PERLIN_IPO_LOG)
endif()
if(PERLIN_IPO AND PERLIN_LTO)
    set_property(TARGET Perlin PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        set_property(SOURCE src/client/systems/entity/EntityRenderer.cpp APPEND PROPERTY COMPILE_OPTIONS -fno-lto)
    elseif(MSVC)
        set_property(SOURCE src/client/systems/entity/EntityRenderer.cpp APPEND PROPERTY COMPILE_OPTIONS /GL-)
    endif()
endif()

if(NOT ANDROID)
    install(TARGETS Perlin RUNTIME DESTINATION . BUNDLE DESTINATION .)
endif()
if(UNIX AND NOT APPLE AND NOT ANDROID AND NOT EMSCRIPTEN)
    install(FILES packaging/linux/io.perlin.client.desktop DESTINATION share/applications)
    install(DIRECTORY packaging/linux/icons/ DESTINATION share/icons/hicolor)
endif()

include(cmake/PerlinFFmpeg.cmake)
if(PERLIN_BUILD_TESTS AND NOT EMSCRIPTEN AND NOT ANDROID AND NOT PERLIN_IOS)
    enable_testing()
    add_executable(skin_lifetime_selftest tests/skin_lifetime_selftest.cpp src/client/systems/model/EntityTracker.cpp)
    target_include_directories(skin_lifetime_selftest PRIVATE src "${glm_SOURCE_DIR}")
    target_compile_features(skin_lifetime_selftest PRIVATE cxx_std_23)
    add_test(NAME skin_lifetime_selftest COMMAND skin_lifetime_selftest)
    add_executable(entity_geometry_policy_selftest tests/entity_geometry_policy_selftest.cpp)
    target_include_directories(entity_geometry_policy_selftest PRIVATE src)
    target_compile_features(entity_geometry_policy_selftest PRIVATE cxx_std_23)
    add_test(NAME entity_geometry_policy_selftest COMMAND entity_geometry_policy_selftest)
    add_executable(render_capture_policy_selftest tests/render_capture_policy_selftest.cpp)
    target_include_directories(render_capture_policy_selftest PRIVATE src)
    target_link_libraries(render_capture_policy_selftest PRIVATE conduit::conduit)
    target_compile_features(render_capture_policy_selftest PRIVATE cxx_std_23)
    add_test(NAME render_capture_policy_selftest COMMAND render_capture_policy_selftest)
    add_executable(ui_label_selftest tests/ui_label_selftest.cpp)
    target_include_directories(ui_label_selftest PRIVATE src)
    target_compile_features(ui_label_selftest PRIVATE cxx_std_23)
    add_test(NAME ui_label_selftest COMMAND ui_label_selftest)
    add_executable(strings_selftest tests/strings_selftest.cpp)
    target_include_directories(strings_selftest PRIVATE src)
    target_compile_features(strings_selftest PRIVATE cxx_std_23)
    add_test(NAME strings_selftest COMMAND strings_selftest)
    add_executable(android_performance_selftest tests/android_performance_selftest.cpp
        src/util/AndroidPerformance.cpp src/client/systems/config/AndroidVideoDefaults.cpp
        src/client/systems/bindings/KeyMapping.cpp src/client/systems/bindings/Keys.cpp)
    target_include_directories(android_performance_selftest PRIVATE src)
    target_compile_features(android_performance_selftest PRIVATE cxx_std_23)
    add_test(NAME android_performance_selftest COMMAND android_performance_selftest)
    add_executable(android_arm32_selftest tests/android_arm32_selftest.cpp)
    target_include_directories(android_arm32_selftest PRIVATE src)
    target_compile_features(android_arm32_selftest PRIVATE cxx_std_23)
    target_link_libraries(android_arm32_selftest PRIVATE Threads::Threads)
    add_test(NAME android_arm32_selftest COMMAND android_arm32_selftest)
    add_test(NAME android_abi_selftest COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/android_abi_selftest.py")
    add_test(NAME android_signing_selftest COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/android_signing_selftest.py")
    add_test(NAME gradle_wrapper_selftest COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/gradle_wrapper_selftest.py")
    add_test(NAME api_contract_selftest COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/api_contract_selftest.py" --sdk "${PERLIN_API_DIR}")
    add_executable(render_workers_selftest tests/render_workers_selftest.cpp)
    target_include_directories(render_workers_selftest PRIVATE src)
    target_compile_features(render_workers_selftest PRIVATE cxx_std_23)
    target_link_libraries(render_workers_selftest PRIVATE Threads::Threads)
    add_test(NAME render_workers_selftest COMMAND render_workers_selftest)
    add_executable(render_memory_selftest tests/render_memory_selftest.cpp src/client/systems/gfx/Tessellator.cpp)
    target_include_directories(render_memory_selftest PRIVATE tests/render_memory_stubs src)
    target_compile_features(render_memory_selftest PRIVATE cxx_std_23)
    target_link_libraries(render_memory_selftest PRIVATE Threads::Threads)
    add_test(NAME render_memory_selftest COMMAND render_memory_selftest)
    add_executable(terrain_lossless_selftest tests/terrain_lossless_selftest.cpp)
    target_include_directories(terrain_lossless_selftest PRIVATE src)
    target_compile_features(terrain_lossless_selftest PRIVATE cxx_std_23)
    add_test(NAME terrain_lossless_selftest COMMAND terrain_lossless_selftest)
    add_executable(render_hotpath_selftest tests/render_hotpath_selftest.cpp)
    target_include_directories(render_hotpath_selftest PRIVATE src)
    target_compile_features(render_hotpath_selftest PRIVATE cxx_std_23)
    add_test(NAME render_hotpath_selftest COMMAND render_hotpath_selftest)
    add_executable(frustum_header_selftest tests/frustum_header_selftest.cpp)
    target_include_directories(frustum_header_selftest PRIVATE src "${glm_SOURCE_DIR}")
    target_compile_features(frustum_header_selftest PRIVATE cxx_std_23)
    if(NOT WIN32)
        target_compile_definitions(frustum_header_selftest PRIVATE "near=" "far=" "small=char")
    endif()
    add_test(NAME frustum_header_selftest COMMAND frustum_header_selftest)
    add_test(NAME win32_identifiers_selftest COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/win32_identifiers_selftest.py)
    add_executable(chat_mention_selftest tests/chat_mention_selftest.cpp
        src/client/ui/ChatLog.cpp src/client/ui/TextEdit.cpp src/client/ui/UiExpr.cpp
        src/client/systems/text/McFont.cpp src/client/systems/text/FontProviderTables.cpp
        src/client/systems/text/FormatCodes.cpp src/util/JsonValue.cpp src/util/Resources.cpp src/util/Paths.cpp)
    target_include_directories(chat_mention_selftest PRIVATE src "${concurrentqueue_SOURCE_DIR}")
    target_compile_features(chat_mention_selftest PRIVATE cxx_std_23)
    target_compile_definitions(chat_mention_selftest PRIVATE PERLIN_UI_VISUAL_BITMAP_ONLY)
    if(ANDROID)
        target_link_libraries(chat_mention_selftest PRIVATE SDL3::SDL3)
    endif()
    add_test(NAME chat_mention_selftest COMMAND chat_mention_selftest)
    add_executable(fps_v6_selftest tests/fps_v6_selftest.cpp
        src/client/systems/model/EntityTracker.cpp src/client/systems/renderer/DynamicLights.cpp)
    target_include_directories(fps_v6_selftest PRIVATE src "${glm_SOURCE_DIR}")
    target_compile_features(fps_v6_selftest PRIVATE cxx_std_23)
    target_link_libraries(fps_v6_selftest PRIVATE Threads::Threads)
    add_test(NAME fps_v6_selftest COMMAND fps_v6_selftest)
    add_executable(fps_v7_selftest tests/fps_v7_selftest.cpp
        src/world/level/Level.cpp src/client/systems/renderer/DynamicLights.cpp)
    target_include_directories(fps_v7_selftest PRIVATE src "${glm_SOURCE_DIR}")
    target_compile_features(fps_v7_selftest PRIVATE cxx_std_23)
    target_link_libraries(fps_v7_selftest PRIVATE Threads::Threads)
    add_test(NAME fps_v7_selftest COMMAND fps_v7_selftest)
    add_executable(fps_v3_selftest tests/fps_v3_selftest.cpp)
    target_include_directories(fps_v3_selftest PRIVATE tests/fps_v3_stubs src)
    target_compile_features(fps_v3_selftest PRIVATE cxx_std_23)
    add_test(NAME fps_v3_selftest COMMAND fps_v3_selftest)
    add_executable(render_prepare_selftest tests/render_prepare_selftest.cpp)
    target_include_directories(render_prepare_selftest PRIVATE src)
    target_link_libraries(render_prepare_selftest PRIVATE conduit::conduit)
    target_compile_features(render_prepare_selftest PRIVATE cxx_std_23)
    add_test(NAME render_prepare_selftest COMMAND render_prepare_selftest)
    add_test(NAME terrain_history_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/terrain_history_selftest.py")
    add_test(NAME terrain_coarse_reuse_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/terrain_coarse_reuse_selftest.py")
    add_test(NAME taa_history_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/taa_history_selftest.py")
    add_executable(fps_v4_selftest tests/fps_v4_selftest.cpp)
    target_include_directories(fps_v4_selftest PRIVATE src)
    target_compile_features(fps_v4_selftest PRIVATE cxx_std_23)
    add_test(NAME fps_v4_selftest COMMAND fps_v4_selftest)
    add_executable(profile_settings_selftest tests/profile_settings_selftest.cpp)
    target_include_directories(profile_settings_selftest PRIVATE src)
    target_compile_features(profile_settings_selftest PRIVATE cxx_std_23)
    add_test(NAME profile_settings_selftest COMMAND profile_settings_selftest)
    add_executable(fps_v13_selftest tests/fps_v13_selftest.cpp src/client/systems/attachable/Molang.cpp)
    target_include_directories(fps_v13_selftest PRIVATE src)
    target_compile_features(fps_v13_selftest PRIVATE cxx_std_23)
    add_test(NAME fps_v13_selftest COMMAND fps_v13_selftest)
    add_executable(fps_v14_selftest tests/fps_v14_selftest.cpp src/client/systems/attachable/Molang.cpp)
    target_include_directories(fps_v14_selftest PRIVATE src)
    target_link_libraries(fps_v14_selftest PRIVATE conduit::conduit)
    target_compile_features(fps_v14_selftest PRIVATE cxx_std_23)
    add_test(NAME fps_v14_selftest COMMAND fps_v14_selftest)
    add_executable(skin_palette_selftest tests/skin_palette_selftest.cpp)
    target_include_directories(skin_palette_selftest PRIVATE src)
    target_compile_features(skin_palette_selftest PRIVATE cxx_std_23)
    add_test(NAME skin_palette_selftest COMMAND skin_palette_selftest)
    add_executable(skin_history_selftest tests/skin_history_selftest.cpp)
    target_include_directories(skin_history_selftest PRIVATE src)
    target_compile_features(skin_history_selftest PRIVATE cxx_std_23)
    add_test(NAME skin_history_selftest COMMAND skin_history_selftest)
    add_executable(java_grass_selftest tests/java_grass_selftest.cpp)
    target_include_directories(java_grass_selftest PRIVATE src)
    target_compile_features(java_grass_selftest PRIVATE cxx_std_23)
    add_test(NAME java_grass_selftest COMMAND java_grass_selftest)
    add_executable(uwp_input_policy_selftest tests/uwp_input_policy_selftest.cpp)
    target_include_directories(uwp_input_policy_selftest PRIVATE src)
    target_compile_features(uwp_input_policy_selftest PRIVATE cxx_std_23)
    add_test(NAME uwp_input_policy_selftest COMMAND uwp_input_policy_selftest)
    add_executable(display_metrics_selftest tests/display_metrics_selftest.cpp)
    target_include_directories(display_metrics_selftest PRIVATE src)
    target_compile_features(display_metrics_selftest PRIVATE cxx_std_23)
    add_test(NAME display_metrics_selftest COMMAND display_metrics_selftest)
    add_executable(fullscreen_resolution_selftest tests/fullscreen_resolution_selftest.cpp
        src/client/systems/bindings/KeyMapping.cpp src/client/systems/bindings/Keys.cpp)
    target_include_directories(fullscreen_resolution_selftest PRIVATE src)
    target_compile_features(fullscreen_resolution_selftest PRIVATE cxx_std_23)
    add_test(NAME fullscreen_resolution_selftest COMMAND fullscreen_resolution_selftest)
    add_executable(settings_diagnostics_selftest tests/settings_diagnostics_selftest.cpp)
    target_include_directories(settings_diagnostics_selftest PRIVATE src)
    target_compile_features(settings_diagnostics_selftest PRIVATE cxx_std_23)
    add_test(NAME settings_diagnostics_selftest COMMAND settings_diagnostics_selftest)
    add_executable(sound_pack_quality_selftest tests/sound_pack_quality_selftest.cpp src/util/JsonValue.cpp)
    target_include_directories(sound_pack_quality_selftest PRIVATE src)
    target_compile_features(sound_pack_quality_selftest PRIVATE cxx_std_23)
    add_test(NAME sound_pack_quality_selftest COMMAND sound_pack_quality_selftest)
    add_executable(mobile_import_selftest tests/mobile_import_selftest.cpp
        src/client/platform/sdl/MobileImport.cpp src/util/Paths.cpp)
    target_include_directories(mobile_import_selftest PRIVATE src)
    target_compile_features(mobile_import_selftest PRIVATE cxx_std_23)
    target_link_libraries(mobile_import_selftest PRIVATE SDL3::SDL3)
    add_test(NAME mobile_import_selftest COMMAND mobile_import_selftest)
    add_test(NAME mobile_platform_selftest COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/mobile_platform_selftest.py")
    add_test(NAME android_storage_migration_selftest COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/android_storage_migration_selftest.py")
    set_tests_properties(android_storage_migration_selftest PROPERTIES SKIP_RETURN_CODE 77)
    add_test(NAME uwp_pointer_selftest COMMAND ${CMAKE_COMMAND}
        -DPERLIN_SOURCE=${CMAKE_CURRENT_SOURCE_DIR} -DTEST_BINARY=${CMAKE_CURRENT_BINARY_DIR}/uwp-pointer-test
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/uwp_pointer_selftest.cmake)
    add_test(NAME uwp_sdl_standard_selftest COMMAND ${CMAKE_COMMAND}
        -DPERLIN_SOURCE=${CMAKE_CURRENT_SOURCE_DIR} -DTEST_BINARY=${CMAKE_CURRENT_BINARY_DIR}/uwp-sdl-test
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/uwp_sdl_standard_selftest.cmake)
    add_executable(fps_v11_selftest tests/fps_v11_selftest.cpp src/world/level/Level.cpp)
    target_include_directories(fps_v11_selftest PRIVATE src)
    target_compile_features(fps_v11_selftest PRIVATE cxx_std_23)
    target_link_libraries(fps_v11_selftest PRIVATE Threads::Threads)
    add_test(NAME fps_v11_selftest COMMAND fps_v11_selftest)
    add_executable(fps_v8_selftest tests/fps_v8_selftest.cpp)
    target_compile_features(fps_v8_selftest PRIVATE cxx_std_23)
    add_test(NAME fps_v8_selftest COMMAND fps_v8_selftest)
    add_executable(fps_v5_selftest tests/fps_v5_selftest.cpp)
    target_include_directories(fps_v5_selftest PRIVATE src)
    target_compile_features(fps_v5_selftest PRIVATE cxx_std_23)
    add_test(NAME fps_v5_selftest COMMAND fps_v5_selftest)
    add_executable(game_performance_selftest tests/game_performance_selftest.cpp src/util/GamePerformance.cpp)
    target_include_directories(game_performance_selftest PRIVATE src)
    target_compile_features(game_performance_selftest PRIVATE cxx_std_23)
    target_link_libraries(game_performance_selftest PRIVATE Threads::Threads)
    add_test(NAME game_performance_selftest COMMAND game_performance_selftest)
    add_test(NAME game_performance_off_selftest COMMAND game_performance_selftest)
    set_tests_properties(game_performance_off_selftest PROPERTIES ENVIRONMENT "PERLIN_GAME_PERFORMANCE=off")
    add_executable(util_selftest tests/util_selftest.cpp src/util/JsonValue.cpp)
    target_include_directories(util_selftest PRIVATE src)
    target_compile_features(util_selftest PRIVATE cxx_std_23)
    add_test(NAME util_selftest COMMAND util_selftest)
    add_executable(task_group_selftest tests/task_group_selftest.cpp)
    target_include_directories(task_group_selftest PRIVATE src)
    target_compile_features(task_group_selftest PRIVATE cxx_std_23)
    target_link_libraries(task_group_selftest PRIVATE Threads::Threads)
    add_test(NAME task_group_selftest COMMAND task_group_selftest)
    add_executable(threading_selftest tests/threading_selftest.cpp)
    target_include_directories(threading_selftest PRIVATE src)
    target_compile_features(threading_selftest PRIVATE cxx_std_23)
    target_link_libraries(threading_selftest PRIVATE Threads::Threads)
    add_test(NAME threading_selftest COMMAND threading_selftest)
    add_executable(java_program_cache_selftest tests/java_program_cache_selftest.cpp
        src/client/systems/renderer/gpu/JavaProgramCache.cpp)
    target_include_directories(java_program_cache_selftest PRIVATE src "${glm_SOURCE_DIR}")
    target_compile_features(java_program_cache_selftest PRIVATE cxx_std_23)
    add_test(NAME java_program_cache_selftest COMMAND java_program_cache_selftest)
    add_executable(websocket_selftest tests/websocket_selftest.cpp src/util/WebSocket.cpp src/util/ModSocket.cpp)
    target_include_directories(websocket_selftest PRIVATE src)
    target_compile_features(websocket_selftest PRIVATE cxx_std_23)
    target_link_libraries(websocket_selftest PRIVATE Threads::Threads)
    if(WIN32)
        target_link_libraries(websocket_selftest PRIVATE ws2_32)
    endif()
    add_test(NAME websocket_selftest COMMAND websocket_selftest)
    set_tests_properties(websocket_selftest PROPERTIES TIMEOUT 120)
    add_executable(level_dat_utf8_selftest tests/level_dat_utf8_selftest.cpp src/util/NbtLE.cpp)
    target_include_directories(level_dat_utf8_selftest PRIVATE src)
    target_compile_features(level_dat_utf8_selftest PRIVATE cxx_std_23)
    add_test(NAME level_dat_utf8_selftest COMMAND level_dat_utf8_selftest)
    add_executable(java189_world_transition_selftest tests/java189_world_transition_selftest.cpp)
    target_include_directories(java189_world_transition_selftest PRIVATE src)
    target_compile_features(java189_world_transition_selftest PRIVATE cxx_std_23)
    add_test(NAME java189_world_transition_selftest COMMAND java189_world_transition_selftest)
    add_executable(java189_wire_selftest tests/java189_wire_selftest.cpp src/network/JavaWire.cpp)
    target_include_directories(java189_wire_selftest PRIVATE src)
    target_compile_features(java189_wire_selftest PRIVATE cxx_std_23)
    add_test(NAME java189_wire_selftest COMMAND java189_wire_selftest)
    add_executable(java1122_wire_selftest tests/java1122_wire_selftest.cpp src/network/JavaWire.cpp)
    target_include_directories(java1122_wire_selftest PRIVATE src)
    target_compile_features(java1122_wire_selftest PRIVATE cxx_std_23)
    add_test(NAME java1122_wire_selftest COMMAND java1122_wire_selftest)
    add_library(java1201_test_traits OBJECT src/network/Java1201Traits.cpp)
    target_include_directories(java1201_test_traits PRIVATE src)
    target_compile_features(java1201_test_traits PRIVATE cxx_std_23)

    add_executable(java1122_session_selftest tests/java1122_session_selftest.cpp
        src/network/JavaCreative.cpp
        src/network/JavaInventory.cpp src/util/JsonValue.cpp)
    target_include_directories(java1122_session_selftest PRIVATE src)
    target_compile_features(java1122_session_selftest PRIVATE cxx_std_23)
    add_test(NAME java1122_session_selftest COMMAND java1122_session_selftest)
    add_executable(java189_protocol_selftest tests/java189_protocol_selftest.cpp src/network/JavaTarget.cpp src/network/JavaProtocol.cpp)
    target_include_directories(java189_protocol_selftest PRIVATE src)
    target_compile_features(java189_protocol_selftest PRIVATE cxx_std_23)
    target_link_libraries(java189_protocol_selftest PRIVATE miniz OpenSSL::Crypto)
    add_test(NAME java189_protocol_selftest COMMAND java189_protocol_selftest)
    add_executable(java189_events_selftest tests/java189_events_selftest.cpp
        src/network/JavaChat.cpp
        src/util/JsonValue.cpp src/client/systems/model/BlockEntities.cpp)
    target_include_directories(java189_events_selftest PRIVATE src)
    target_compile_features(java189_events_selftest PRIVATE cxx_std_23)
    target_link_libraries(java189_events_selftest PRIVATE Threads::Threads)
    add_test(NAME java189_events_selftest COMMAND java189_events_selftest)
    add_executable(java189_play_selftest tests/java189_play_selftest.cpp
        src/util/JsonValue.cpp src/client/systems/model/BlockEntities.cpp src/world/movement/PlayerPhysics.cpp)
    target_include_directories(java189_play_selftest PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_compile_features(java189_play_selftest PRIVATE cxx_std_23)
    target_link_libraries(java189_play_selftest PRIVATE Threads::Threads)
    add_test(NAME java189_play_selftest COMMAND java189_play_selftest)
    add_executable(java189_mining_selftest tests/java189_mining_selftest.cpp)
    target_include_directories(java189_mining_selftest PRIVATE src)
    target_compile_features(java189_mining_selftest PRIVATE cxx_std_23)
    add_test(NAME java189_mining_selftest COMMAND java189_mining_selftest)
    add_executable(java189_world_selftest tests/java189_world_selftest.cpp src/world/movement/PlayerPhysics.cpp)
    target_include_directories(java189_world_selftest PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_compile_features(java189_world_selftest PRIVATE cxx_std_23)
    add_test(NAME java189_world_selftest COMMAND java189_world_selftest)
    add_executable(java189_movement_selftest tests/java189_movement_selftest.cpp
        src/world/movement/Java1201Physics.cpp src/world/movement/PlayerPhysics.cpp)
    target_include_directories(java189_movement_selftest PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_compile_features(java189_movement_selftest PRIVATE cxx_std_23)
    add_test(NAME java189_movement_selftest COMMAND java189_movement_selftest)

    add_executable(java189_parity_selftest tests/java189_parity_selftest.cpp
        src/world/movement/PlayerPhysics.cpp src/world/level/Level.cpp src/util/JsonValue.cpp)
    target_include_directories(java189_parity_selftest PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_compile_features(java189_parity_selftest PRIVATE cxx_std_23)
    target_link_libraries(java189_parity_selftest PRIVATE Threads::Threads)
    add_test(NAME java189_parity_selftest COMMAND java189_parity_selftest)
    add_executable(java1122_physics_selftest tests/java1122_physics_selftest.cpp src/world/movement/PlayerPhysics.cpp)
    target_include_directories(java1122_physics_selftest PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_compile_features(java1122_physics_selftest PRIVATE cxx_std_23)
    add_test(NAME java1122_physics_selftest COMMAND java1122_physics_selftest)
    add_executable(java1122_boat_selftest tests/java1122_boat_selftest.cpp src/world/movement/PlayerPhysics.cpp)
    target_include_directories(java1122_boat_selftest PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_compile_features(java1122_boat_selftest PRIVATE cxx_std_23)
    add_test(NAME java1122_boat_selftest COMMAND java1122_boat_selftest)
    foreach(java_physics_test java1122_boat_selftest java1122_physics_selftest java189_world_selftest java189_movement_selftest java189_parity_selftest java189_play_selftest)
        if(MSVC)
            target_compile_options(${java_physics_test} PRIVATE /fp:strict)
        else()
            target_compile_options(${java_physics_test} PRIVATE -fno-fast-math -ffp-contract=off)
        endif()
    endforeach()
    add_executable(java189_oauth_selftest tests/java189_oauth_selftest.cpp
        src/client/services/account/JavaLogin.cpp src/util/JsonValue.cpp)
    target_include_directories(java189_oauth_selftest PRIVATE src)
    target_compile_features(java189_oauth_selftest PRIVATE cxx_std_23)
    target_link_libraries(java189_oauth_selftest PRIVATE Threads::Threads)
    add_test(NAME java189_oauth_selftest COMMAND java189_oauth_selftest)
    add_executable(java189_inventory_selftest tests/java189_inventory_selftest.cpp
        src/network/JavaChat.cpp
        src/network/JavaInventory.cpp src/network/JavaTarget.cpp src/util/JsonValue.cpp)
    target_include_directories(java189_inventory_selftest PRIVATE src)
    target_compile_features(java189_inventory_selftest PRIVATE cxx_std_23)
    add_test(NAME java189_inventory_selftest COMMAND java189_inventory_selftest)
    add_test(NAME java_session_sources_selftest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/java_session_sources_selftest.py)
    add_executable(java189_controller_selftest tests/java189_controller_selftest.cpp
        src/network/JavaChat.cpp
        src/network/JavaInventory.cpp src/util/JsonValue.cpp)
    target_include_directories(java189_controller_selftest PRIVATE src)
    target_compile_features(java189_controller_selftest PRIVATE cxx_std_23)
    add_test(NAME java189_controller_selftest COMMAND java189_controller_selftest)
    add_executable(java189_screens_selftest tests/java189_screens_selftest.cpp
        src/network/JavaInventory.cpp)
    target_include_directories(java189_screens_selftest PRIVATE src)
    target_compile_features(java189_screens_selftest PRIVATE cxx_std_23)
    add_test(NAME java189_screens_selftest COMMAND java189_screens_selftest)
    add_executable(java189_teams_selftest tests/java189_teams_selftest.cpp src/network/JavaProtocol.cpp)
    target_include_directories(java189_teams_selftest PRIVATE src)
    target_compile_features(java189_teams_selftest PRIVATE cxx_std_23)
    target_link_libraries(java189_teams_selftest PRIVATE miniz OpenSSL::Crypto)
    add_test(NAME java189_teams_selftest COMMAND java189_teams_selftest)
    add_executable(title_protocol_picker_selftest tests/title_protocol_picker_selftest.cpp
        src/client/ui/TitleProtocolPicker.cpp src/network/JavaTarget.cpp
        src/client/ui/SceneKit.cpp src/client/ui/Scene.cpp src/client/systems/text/FormatCodes.cpp)
    target_include_directories(title_protocol_picker_selftest PRIVATE src)
    target_compile_features(title_protocol_picker_selftest PRIVATE cxx_std_23)
    add_test(NAME title_protocol_picker_selftest COMMAND title_protocol_picker_selftest)
    add_executable(java189_gui_backdrop_selftest tests/java189_gui_backdrop_selftest.cpp
        src/client/ui/SceneKit.cpp src/client/ui/Scene.cpp src/client/systems/text/FormatCodes.cpp)
    target_include_directories(java189_gui_backdrop_selftest PRIVATE src)
    target_compile_features(java189_gui_backdrop_selftest PRIVATE cxx_std_23)
    add_test(NAME java189_gui_backdrop_selftest COMMAND java189_gui_backdrop_selftest)
    add_executable(java1201_selftest tests/java1201_selftest.cpp
        src/client/ui/JavaAdvancements.cpp src/client/ui/SceneKit.cpp
        src/client/ui/Scene.cpp src/client/systems/text/FormatCodes.cpp
        src/network/JavaCreative.cpp
        src/network/JavaChat.cpp
        src/network/JavaInventory.cpp src/util/JsonValue.cpp
        src/network/Java1201Chat.cpp src/network/Java1201Pack.cpp
        src/network/Java1201Play.cpp src/network/Java1201Recipes.cpp
        src/network/Java1201.cpp src/network/JavaTarget.cpp src/network/JavaProtocol.cpp
        src/network/JavaConnection.cpp src/network/JavaWire.cpp src/util/ModSocket.cpp src/util/WebSocket.cpp)
    target_include_directories(java1201_selftest PRIVATE src)
    target_compile_features(java1201_selftest PRIVATE cxx_std_23)
    target_link_libraries(java1201_selftest PRIVATE miniz OpenSSL::Crypto Threads::Threads)
    if(WIN32)
        target_link_libraries(java1201_selftest PRIVATE ws2_32)
    endif()
    add_test(NAME java1201_selftest COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/java1201_connection_fixture.py" "$<TARGET_FILE:java1201_selftest>")
    set_tests_properties(java1201_selftest PROPERTIES TIMEOUT 30)

    add_library(java_session_test_objects OBJECT
        src/network/JavaChat.cpp
        src/client/systems/multiplayer/java/Session.cpp
        src/client/systems/multiplayer/java/1.8.9/Session.cpp
        src/client/systems/multiplayer/java/1.12.2/Session.cpp
        src/client/systems/multiplayer/java/1.20.1/Session.cpp
        src/network/Java1201.cpp src/network/Java1201Play.cpp src/network/Java1201Recipes.cpp
        src/network/JavaInventory.cpp
        src/network/JavaTarget.cpp src/network/JavaWire.cpp src/util/JsonValue.cpp)
    target_include_directories(java_session_test_objects PRIVATE src)
    target_compile_features(java_session_test_objects PRIVATE cxx_std_23)
    target_link_libraries(java_session_test_objects PRIVATE miniz OpenSSL::Crypto Threads::Threads)
    add_executable(java_version_session_selftest tests/java_version_session_selftest.cpp
        $<TARGET_OBJECTS:java_session_test_objects>
        src/network/JavaProtocol.cpp src/network/JavaConnection.cpp src/util/ModSocket.cpp src/util/WebSocket.cpp)
    target_include_directories(java_version_session_selftest PRIVATE src)
    target_compile_features(java_version_session_selftest PRIVATE cxx_std_23)
    target_link_libraries(java_version_session_selftest PRIVATE miniz OpenSSL::Crypto Threads::Threads)
    if(WIN32)
        target_link_libraries(java_version_session_selftest PRIVATE ws2_32)
    endif()
    add_test(NAME java_version_session_selftest COMMAND java_version_session_selftest)
    add_executable(java189_connection_selftest tests/java189_connection_selftest.cpp
        $<TARGET_OBJECTS:java_session_test_objects>
        src/network/JavaProtocol.cpp src/network/JavaConnection.cpp src/util/ModSocket.cpp src/util/WebSocket.cpp)
    target_include_directories(java189_connection_selftest PRIVATE src)
    target_compile_features(java189_connection_selftest PRIVATE cxx_std_23)
    target_link_libraries(java189_connection_selftest PRIVATE miniz OpenSSL::Crypto Threads::Threads)
    if(WIN32)
        target_link_libraries(java189_connection_selftest PRIVATE ws2_32)
    endif()
    add_test(NAME java189_connection_selftest COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/java189_connection_fixture.py" "$<TARGET_FILE:java189_connection_selftest>")
    set_tests_properties(java189_connection_selftest PROPERTIES TIMEOUT 30)
    add_executable(java1122_connection_selftest tests/java1122_connection_selftest.cpp
        $<TARGET_OBJECTS:java_session_test_objects>
        src/network/JavaProtocol.cpp src/network/JavaConnection.cpp src/util/ModSocket.cpp src/util/WebSocket.cpp)
    target_include_directories(java1122_connection_selftest PRIVATE src)
    target_compile_features(java1122_connection_selftest PRIVATE cxx_std_23)
    target_link_libraries(java1122_connection_selftest PRIVATE miniz OpenSSL::Crypto Threads::Threads)
    if(WIN32)
        target_link_libraries(java1122_connection_selftest PRIVATE ws2_32)
    endif()
    add_test(NAME java1122_connection_selftest COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/java1122_connection_fixture.py" "$<TARGET_FILE:java1122_connection_selftest>")
    set_tests_properties(java1122_connection_selftest PROPERTIES TIMEOUT 30)
    foreach(java_test IN ITEMS java1122_session_selftest java189_movement_selftest
            java189_inventory_selftest java189_controller_selftest java189_screens_selftest
            java1201_selftest java_version_session_selftest java189_connection_selftest java1122_connection_selftest)
        target_sources(${java_test} PRIVATE $<TARGET_OBJECTS:java1201_test_traits>)
    endforeach()
    add_executable(utc_time_selftest tests/utc_time_selftest.cpp)
    target_include_directories(utc_time_selftest PRIVATE src)
    target_compile_features(utc_time_selftest PRIVATE cxx_std_23)
    add_test(NAME utc_time_selftest COMMAND utc_time_selftest)
    add_executable(scrollbar_selftest tests/scrollbar_selftest.cpp)
    target_include_directories(scrollbar_selftest PRIVATE src)
    target_compile_features(scrollbar_selftest PRIVATE cxx_std_23)
    add_test(NAME scrollbar_selftest COMMAND scrollbar_selftest)
    add_executable(mod_support_selftest tests/mod_support_selftest.cpp src/client/systems/mods/ModSupport.cpp)
    target_include_directories(mod_support_selftest PRIVATE src ${PERLIN_API_INCLUDE_DIRS})
    target_compile_features(mod_support_selftest PRIVATE cxx_std_23)
    add_test(NAME mod_support_selftest COMMAND mod_support_selftest)
    add_executable(actor_lerp_selftest tests/actor_lerp_selftest.cpp src/client/systems/model/EntityTracker.cpp)
    target_include_directories(actor_lerp_selftest PRIVATE src "${glm_SOURCE_DIR}")
    target_compile_features(actor_lerp_selftest PRIVATE cxx_std_23)
    add_test(NAME actor_lerp_selftest COMMAND actor_lerp_selftest)
    add_executable(block_palette_selftest tests/block_palette_selftest.cpp
        src/world/level/block/BlockPalette.cpp src/util/Json.cpp)
    target_include_directories(block_palette_selftest PRIVATE src)
    target_link_libraries(block_palette_selftest PRIVATE glaze::glaze)
    target_compile_features(block_palette_selftest PRIVATE cxx_std_23)
    add_test(NAME block_palette_selftest COMMAND block_palette_selftest "${CMAKE_CURRENT_SOURCE_DIR}/resources/data/blocks/block_states.json" "${CMAKE_CURRENT_SOURCE_DIR}/resources/data/blocks/block_versions.json")
    add_executable(entity_render_selftest tests/entity_render_selftest.cpp
        src/client/systems/particle/ParticleSystem.cpp src/client/systems/particle/JavaParticles.cpp
        src/client/systems/entity/EntityQuery.cpp src/client/systems/model/EntityTracker.cpp src/client/systems/entity/BlockEntityView.cpp
        src/client/systems/model/BlockEntities.cpp src/client/systems/attachable/Geometry.cpp
        src/client/systems/attachable/Animation.cpp src/client/systems/attachable/Molang.cpp src/util/JsonValue.cpp
        src/world/level/block/BlockPalette.cpp src/util/Json.cpp)
    target_include_directories(entity_render_selftest PRIVATE src "${glm_SOURCE_DIR}")
    target_link_libraries(entity_render_selftest PRIVATE glaze::glaze)
    target_compile_features(entity_render_selftest PRIVATE cxx_std_23)
    add_test(NAME entity_render_selftest COMMAND entity_render_selftest)
    add_executable(molang_query_selftest tests/molang_query_selftest.cpp
        src/client/systems/entity/EntityQuery.cpp src/client/systems/model/EntityTracker.cpp src/client/systems/entity/BlockEntityView.cpp
        src/client/systems/model/BlockEntities.cpp src/client/systems/attachable/Geometry.cpp
        src/client/systems/attachable/Animation.cpp src/client/systems/attachable/Molang.cpp src/util/JsonValue.cpp
        src/world/level/block/BlockPalette.cpp src/util/Json.cpp)
    target_include_directories(molang_query_selftest PRIVATE src "${glm_SOURCE_DIR}")
    target_link_libraries(molang_query_selftest PRIVATE glaze::glaze)
    target_compile_features(molang_query_selftest PRIVATE cxx_std_23)
    add_test(NAME molang_query_selftest COMMAND molang_query_selftest)
    add_executable(player_fov_selftest tests/player_fov_selftest.cpp src/client/systems/player/PlayerFov.cpp)
    target_include_directories(player_fov_selftest PRIVATE src)
    target_compile_features(player_fov_selftest PRIVATE cxx_std_23)
    add_test(NAME player_fov_selftest COMMAND player_fov_selftest)
    add_executable(java_world_parity_selftest tests/java_world_parity_selftest.cpp)
    target_include_directories(java_world_parity_selftest PRIVATE src)
    target_compile_features(java_world_parity_selftest PRIVATE cxx_std_23)
    add_test(NAME java_world_parity_selftest COMMAND java_world_parity_selftest)
    add_executable(panorama_blur_selftest tests/panorama_blur_selftest.cpp src/client/ui/TitlePanorama.cpp)
    target_include_directories(panorama_blur_selftest PRIVATE src)
    target_compile_features(panorama_blur_selftest PRIVATE cxx_std_23)
    add_test(NAME panorama_blur_selftest COMMAND panorama_blur_selftest)
    add_executable(format_codes_selftest tests/format_codes_selftest.cpp src/util/JsonValue.cpp src/client/ui/UiExpr.cpp
        src/client/ui/JsonUi.cpp src/client/ui/UiLayout.cpp src/client/systems/text/McFont.cpp src/client/systems/text/FontProviderTables.cpp src/client/ui/TenFont.cpp
        src/client/ui/SceneEmit.cpp src/client/ui/SceneKit.cpp src/client/ui/Scene.cpp src/client/systems/text/FormatCodes.cpp src/client/ui/HudData.cpp src/client/systems/model/EffectData.cpp
        src/client/systems/i18n/Lang.cpp src/client/systems/resources/ServerPackRegistry.cpp src/client/systems/i18n/BuiltinEnglish.cpp
        src/util/Resources.cpp src/util/Paths.cpp)
    target_include_directories(format_codes_selftest PRIVATE src "${stb_SOURCE_DIR}")
    target_compile_features(format_codes_selftest PRIVATE cxx_std_23)
    add_test(NAME format_codes_selftest COMMAND format_codes_selftest)
    add_executable(form_entrance_selftest tests/form_entrance_selftest.cpp src/util/JsonValue.cpp src/client/ui/UiExpr.cpp
        src/client/ui/JsonUi.cpp src/client/ui/UiLayout.cpp src/client/systems/text/McFont.cpp src/client/systems/text/FontProviderTables.cpp src/client/ui/TenFont.cpp
        src/client/ui/SceneEmit.cpp src/client/ui/SceneKit.cpp src/client/ui/Scene.cpp src/client/systems/text/FormatCodes.cpp src/client/ui/HudData.cpp src/client/systems/model/EffectData.cpp
        src/client/systems/i18n/Lang.cpp src/client/systems/resources/ServerPackRegistry.cpp src/client/systems/i18n/BuiltinEnglish.cpp
        src/util/Resources.cpp src/util/Paths.cpp)
    target_include_directories(form_entrance_selftest PRIVATE src "${stb_SOURCE_DIR}")
    target_compile_features(form_entrance_selftest PRIVATE cxx_std_23)
    add_test(NAME form_entrance_selftest COMMAND form_entrance_selftest)
    add_executable(form_interaction_selftest tests/form_interaction_selftest.cpp src/util/JsonValue.cpp)
    target_include_directories(form_interaction_selftest PRIVATE src)
    target_compile_features(form_interaction_selftest PRIVATE cxx_std_23)
    add_test(NAME form_interaction_selftest COMMAND form_interaction_selftest)
    add_executable(block_box_definition_selftest tests/block_box_definition_selftest.cpp
        src/client/systems/resources/BlockBoxDefinition.cpp src/util/JsonValue.cpp)
    target_include_directories(block_box_definition_selftest PRIVATE src "${glm_SOURCE_DIR}")
    target_compile_features(block_box_definition_selftest PRIVATE cxx_std_23)
    add_test(NAME block_box_definition_selftest COMMAND block_box_definition_selftest)
    add_executable(hud_dump tests/hud_dump.cpp src/util/JsonValue.cpp src/client/ui/UiExpr.cpp src/client/ui/JsonUi.cpp
        src/client/ui/UiLayout.cpp src/client/systems/text/McFont.cpp src/client/systems/text/FontProviderTables.cpp src/client/ui/TenFont.cpp src/client/ui/SceneEmit.cpp src/client/ui/SceneKit.cpp src/client/ui/Scene.cpp src/client/systems/text/FormatCodes.cpp src/client/ui/HudData.cpp
        src/client/ui/HudRenderers.cpp src/client/systems/model/EffectData.cpp src/client/systems/i18n/Lang.cpp src/client/systems/resources/ServerPackRegistry.cpp src/client/systems/i18n/BuiltinEnglish.cpp src/util/Resources.cpp src/util/Paths.cpp)
    target_include_directories(hud_dump PRIVATE src "${stb_SOURCE_DIR}")
    target_compile_features(hud_dump PRIVATE cxx_std_23)
    add_test(NAME hud_boss_bindings COMMAND hud_dump --boss-selftest)
    add_test(NAME hud_backdrop_rendering COMMAND hud_dump --backdrop-selftest)
    add_executable(hud_text_background_selftest tests/hud_text_background_selftest.cpp
        src/client/ui/HudData.cpp src/util/JsonValue.cpp src/client/systems/i18n/Lang.cpp
        src/client/systems/i18n/BuiltinEnglish.cpp src/client/systems/resources/ServerPackRegistry.cpp
        src/util/Resources.cpp src/util/Paths.cpp)
    target_include_directories(hud_text_background_selftest PRIVATE src)
    target_compile_features(hud_text_background_selftest PRIVATE cxx_std_23)
    add_test(NAME hud_text_background_selftest COMMAND hud_text_background_selftest)
    add_executable(screen_dump tests/screen_dump.cpp src/util/JsonValue.cpp src/client/ui/UiExpr.cpp src/client/ui/JsonUi.cpp
        src/client/ui/UiLayout.cpp src/client/systems/text/McFont.cpp src/client/systems/text/FontProviderTables.cpp src/client/ui/TenFont.cpp src/client/ui/SceneEmit.cpp src/client/ui/SceneKit.cpp src/client/ui/Scene.cpp src/client/systems/text/FormatCodes.cpp src/client/ui/HudData.cpp src/client/systems/model/EffectData.cpp
        src/client/systems/i18n/Lang.cpp src/client/systems/resources/ServerPackRegistry.cpp src/client/systems/i18n/BuiltinEnglish.cpp src/util/Resources.cpp src/util/Paths.cpp)
    target_include_directories(screen_dump PRIVATE src "${stb_SOURCE_DIR}")
    target_compile_features(screen_dump PRIVATE cxx_std_23)
    foreach(size small normal large extra_large)
        add_test(NAME ui_font_${size} COMMAND screen_dump "font_sizes.${size}_screen" 320 240
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/ui_font_sizes")
        set_tests_properties(ui_font_${size} PROPERTIES ENVIRONMENT "SCREEN_TREE=1")
    endforeach()
    set_tests_properties(ui_font_small PROPERTIES PASS_REGULAR_EXPRESSION "sample .*13.0x4.5")
    set_tests_properties(ui_font_normal PROPERTIES PASS_REGULAR_EXPRESSION "sample .*25.0x9.0")
    set_tests_properties(ui_font_large PROPERTIES PASS_REGULAR_EXPRESSION "sample .*49.0x18.0")
    set_tests_properties(ui_font_extra_large PROPERTIES PASS_REGULAR_EXPRESSION "sample .*97.0x36.0")
    add_test(NAME ui_repeated_routes COMMAND screen_dump routes.routing_screen 320 240
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/ui_routes")
    set_tests_properties(ui_repeated_routes PROPERTIES ENVIRONMENT "SCREEN_TREE=1;SCREEN_VARS={\"#title_text\":\"middle\"}"
        PASS_REGULAR_EXPRESSION "text=EXPECTED_MIDDLE_ROUTE"
        FAIL_REGULAR_EXPRESSION "text=WRONG_FIRST_ROUTE;text=WRONG_LAST_ROUTE")
    add_test(NAME ui_stack_vertical COMMAND screen_dump stack_regression.vertical_screen 320 240
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/ui_stack")
    set_tests_properties(ui_stack_vertical PROPERTIES ENVIRONMENT "SCREEN_TREE=1"
        PASS_REGULAR_EXPRESSION "content.*320[.]0x221[.]0")
    add_test(NAME ui_stack_horizontal COMMAND screen_dump stack_regression.horizontal_screen 320 240
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/ui_stack")
    set_tests_properties(ui_stack_horizontal PROPERTIES ENVIRONMENT "SCREEN_TREE=1"
        PASS_REGULAR_EXPRESSION "content.*301[.]0x240[.]0")
    add_test(NAME ui_deferred_text COMMAND screen_dump regression.deferred_screen 320 240
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/ui_deferred")
    set_tests_properties(ui_deferred_text PROPERTIES ENVIRONMENT "SCREEN_TREE=1"
        PASS_REGULAR_EXPRESSION "text=deferred-label-correct")
    add_executable(gpu_level_unload_selftest tests/gpu_context_test.cpp tests/gpu_context_stubs.cpp
        src/client/systems/gfx/Tessellator.cpp src/client/systems/gfx/SkyGeometry.cpp src/client/systems/gfx/MaterialDb.cpp
        src/util/JsonValue.cpp src/util/Paths.cpp src/util/Resources.cpp)
    target_sources(gpu_level_unload_selftest PRIVATE
        src/client/systems/javashaders/PackSource.cpp src/client/systems/javashaders/PackSourceZip.cpp
        src/client/systems/javashaders/Properties.cpp src/client/systems/javashaders/Cond.cpp
        src/client/systems/resources/TextureLoader.cpp src/world/level/block/BlockPalette.cpp src/util/Json.cpp)
    target_include_directories(gpu_level_unload_selftest PRIVATE "${stb_SOURCE_DIR}")
    target_link_libraries(gpu_level_unload_selftest PRIVATE glaze::glaze miniz)
    target_include_directories(gpu_level_unload_selftest BEFORE PRIVATE tests/stubs src "${glm_SOURCE_DIR}")
    target_link_libraries(gpu_level_unload_selftest PRIVATE perlin_gpu)
    add_dependencies(gpu_level_unload_selftest perlin_shader_pack)
    add_test(NAME gpu_level_unload_selftest COMMAND gpu_level_unload_selftest "${PERLIN_SHADER_PACK}")
    option(PERLIN_REQUIRE_INDEXED_ATLAS_TEST "Require native indexed-atlas pixel regression hardware" OFF)
    foreach(_api VULKAN D3D12)
        if(CONDUIT_${_api} AND PERLIN_BUILD_INDEXED_ATLAS)
            string(TOLOWER ${_api} _id)
            add_test(NAME indexed_atlas_gpu_${_id} COMMAND gpu_level_unload_selftest
                "${PERLIN_SHADER_PACK}" ${_id} --indexed-atlas)
            set_tests_properties(indexed_atlas_gpu_${_id} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 180)
            if(PERLIN_REQUIRE_INDEXED_ATLAS_TEST)
                set_tests_properties(indexed_atlas_gpu_${_id} PROPERTIES ENVIRONMENT "PERLIN_REQUIRE_INDEXED_ATLAS_TEST=1")
            endif()
        endif()
    endforeach()
    if(PERLIN_REQUIRE_INDEXED_ATLAS_TEST AND (NOT PERLIN_BUILD_INDEXED_ATLAS OR (NOT CONDUIT_VULKAN AND NOT CONDUIT_D3D12)))
        message(FATAL_ERROR "Indexed atlas regression requires native Vulkan or DX12 variants")
    endif()
    add_executable(ui_batch_selftest tests/ui_batch_selftest.cpp tests/gpu_context_stubs.cpp
        src/client/systems/gfx/Tessellator.cpp src/client/systems/gfx/SkyGeometry.cpp src/client/systems/gfx/MaterialDb.cpp
        src/util/JsonValue.cpp src/util/Paths.cpp src/util/Resources.cpp
        src/client/systems/javashaders/PackSource.cpp src/client/systems/javashaders/PackSourceZip.cpp
        src/client/systems/javashaders/Properties.cpp src/client/systems/javashaders/Cond.cpp
        src/client/systems/resources/TextureLoader.cpp src/world/level/block/BlockPalette.cpp src/util/Json.cpp)
    target_include_directories(ui_batch_selftest PRIVATE "${stb_SOURCE_DIR}")
    target_link_libraries(ui_batch_selftest PRIVATE glaze::glaze miniz perlin_gpu)
    target_include_directories(ui_batch_selftest BEFORE PRIVATE tests/stubs src "${glm_SOURCE_DIR}")
    add_test(NAME ui_batch_selftest COMMAND ui_batch_selftest "${PERLIN_SHADER_PACK}")
    add_executable(cull_work_policy_selftest tests/cull_work_policy_selftest.cpp)
    target_include_directories(cull_work_policy_selftest PRIVATE src)
    add_test(NAME cull_work_policy_selftest COMMAND cull_work_policy_selftest)
    add_executable(terrain_work_selftest tests/terrain_work_selftest.cpp)
    target_include_directories(terrain_work_selftest PRIVATE src)
    add_test(NAME terrain_work_selftest COMMAND terrain_work_selftest)
    add_executable(near_stream_plan_selftest tests/near_stream_plan_selftest.cpp)
    target_include_directories(near_stream_plan_selftest PRIVATE src)
    target_compile_features(near_stream_plan_selftest PRIVATE cxx_std_23)
    add_test(NAME near_stream_plan_selftest COMMAND near_stream_plan_selftest)
    add_executable(streaming_pacer_selftest tests/streaming_pacer_selftest.cpp)
    target_include_directories(streaming_pacer_selftest PRIVATE src)
    target_compile_features(streaming_pacer_selftest PRIVATE cxx_std_23)
    add_test(NAME streaming_pacer_selftest COMMAND streaming_pacer_selftest)
    add_executable(device_tuner_selftest tests/device_tuner_selftest.cpp)
    target_include_directories(device_tuner_selftest PRIVATE src)
    target_compile_features(device_tuner_selftest PRIVATE cxx_std_23)
    add_test(NAME device_tuner_selftest COMMAND device_tuner_selftest)
    add_test(NAME world_clear_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/world_clear_selftest.py")
    add_executable(terrain_prepass_gpu_selftest tests/terrain_prepass_gpu_selftest.cpp)
    target_include_directories(terrain_prepass_gpu_selftest PRIVATE src "${glm_SOURCE_DIR}")
    target_compile_features(terrain_prepass_gpu_selftest PRIVATE cxx_std_23)
    target_link_libraries(terrain_prepass_gpu_selftest PRIVATE conduit::conduit)
    add_dependencies(terrain_prepass_gpu_selftest perlin_shader_pack)
    add_test(NAME terrain_prepass_gpu_selftest COMMAND terrain_prepass_gpu_selftest "${PERLIN_SHADER_PACK}")
    set_tests_properties(terrain_prepass_gpu_selftest PROPERTIES SKIP_RETURN_CODE 77)
    add_executable(renderer_cost_selftest tests/renderer_cost_selftest.cpp)
    target_include_directories(renderer_cost_selftest PRIVATE src)
    add_test(NAME renderer_cost_selftest COMMAND renderer_cost_selftest)
    add_executable(renderer_round7_selftest tests/renderer_round7_selftest.cpp)
    target_include_directories(renderer_round7_selftest PRIVATE src)
    add_test(NAME renderer_round7_selftest COMMAND renderer_round7_selftest)
    add_executable(renderer_round8_selftest tests/renderer_round8_selftest.cpp)
    target_include_directories(renderer_round8_selftest PRIVATE src)
    target_compile_features(renderer_round8_selftest PRIVATE cxx_std_23)
    target_link_libraries(renderer_round8_selftest PRIVATE Threads::Threads)
    add_test(NAME renderer_round8_selftest COMMAND renderer_round8_selftest)
    add_executable(indexed_atlas_selftest tests/indexed_atlas_selftest.cpp)
    target_include_directories(indexed_atlas_selftest PRIVATE src)
    target_compile_features(indexed_atlas_selftest PRIVATE cxx_std_23)
    target_link_libraries(indexed_atlas_selftest PRIVATE conduit::conduit Threads::Threads)
    add_test(NAME indexed_atlas_selftest COMMAND indexed_atlas_selftest)
    add_executable(renderer_round9_selftest tests/renderer_round9_selftest.cpp)
    target_include_directories(renderer_round9_selftest PRIVATE src)
    target_compile_features(renderer_round9_selftest PRIVATE cxx_std_23)
    target_link_libraries(renderer_round9_selftest PRIVATE Threads::Threads conduit::conduit)
    add_test(NAME renderer_round9_selftest COMMAND renderer_round9_selftest)
    set_tests_properties(renderer_round9_selftest PROPERTIES TIMEOUT 60)
    add_executable(renderer_round10_selftest tests/renderer_round10_selftest.cpp)
    target_include_directories(renderer_round10_selftest PRIVATE src)
    target_compile_features(renderer_round10_selftest PRIVATE cxx_std_23)
    add_test(NAME renderer_round10_selftest COMMAND renderer_round10_selftest)
    add_executable(renderer_round11_selftest tests/renderer_round11_selftest.cpp)
    target_include_directories(renderer_round11_selftest PRIVATE src)
    target_compile_features(renderer_round11_selftest PRIVATE cxx_std_23)
    add_test(NAME renderer_round11_selftest COMMAND renderer_round11_selftest)
    add_executable(renderer_round12_selftest tests/renderer_round12_selftest.cpp)
    target_include_directories(renderer_round12_selftest PRIVATE src)
    target_compile_features(renderer_round12_selftest PRIVATE cxx_std_23)
    add_test(NAME renderer_round12_selftest COMMAND renderer_round12_selftest)
    add_executable(translucent_sort_selftest tests/translucent_sort_selftest.cpp)
    target_include_directories(translucent_sort_selftest PRIVATE src)
    add_test(NAME translucent_sort_selftest COMMAND translucent_sort_selftest)
    add_executable(atlas_dirty_rect_selftest tests/atlas_dirty_rect_selftest.cpp)
    target_include_directories(atlas_dirty_rect_selftest PRIVATE src)
    add_test(NAME atlas_dirty_rect_selftest COMMAND atlas_dirty_rect_selftest)
    add_executable(menu_blur_selftest tests/menu_blur_selftest.cpp)
    target_include_directories(menu_blur_selftest PRIVATE src)
    add_test(NAME menu_blur_selftest COMMAND menu_blur_selftest)
    add_test(NAME gpu_followup_math_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/gpu_followup_math_selftest.py")
    add_test(NAME ffmpeg_build_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/ffmpeg_build_selftest.py")
    add_test(NAME hiz_batch_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/hiz_batch_selftest.py")
    add_test(NAME shader_filter_math_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/shader_filter_math_selftest.py")
    add_test(NAME shader_fast_paths_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/shader_fast_paths_selftest.py")
    add_test(NAME performance_gate_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/performance_gate_selftest.py")
    add_executable(gpu_features_selftest tests/gpu_features_selftest.cpp src/client/systems/renderer/gpu/GpuFeatures.cpp)
    target_link_libraries(gpu_features_selftest PRIVATE perlin_gpu)
    target_include_directories(gpu_features_selftest BEFORE PRIVATE src)
    add_test(NAME gpu_features_selftest COMMAND gpu_features_selftest)
    add_executable(gpu_submission_selftest tests/gpu_submission_selftest.cpp)
    target_link_libraries(gpu_submission_selftest PRIVATE perlin_gpu)
    target_include_directories(gpu_submission_selftest PRIVATE src)
    add_test(NAME gpu_submission_selftest COMMAND gpu_submission_selftest)
    add_test(NAME ui_batch_fallback_selftest COMMAND ui_batch_selftest "${PERLIN_SHADER_PACK}")
    set_tests_properties(ui_batch_fallback_selftest PROPERTIES ENVIRONMENT "PERLIN_NO_GPU_UI=1")
    set_tests_properties(ui_batch_selftest ui_batch_fallback_selftest PROPERTIES SKIP_RETURN_CODE 77)
    add_executable(terrain_gpu_work_selftest tests/terrain_gpu_work_selftest.cpp src/client/systems/gfx/Tessellator.cpp)
    target_include_directories(terrain_gpu_work_selftest BEFORE PRIVATE tests/stubs src "${glm_SOURCE_DIR}")
    target_link_libraries(terrain_gpu_work_selftest PRIVATE perlin_gpu)
    add_test(NAME terrain_gpu_work_selftest COMMAND terrain_gpu_work_selftest)
    set_tests_properties(terrain_gpu_work_selftest PROPERTIES SKIP_RETURN_CODE 77)
    add_executable(gpu_terrain_selftest tests/gpu_terrain_selftest.cpp src/client/systems/gfx/Tessellator.cpp)
    target_include_directories(gpu_terrain_selftest BEFORE PRIVATE tests/stubs src "${glm_SOURCE_DIR}")
    target_link_libraries(gpu_terrain_selftest PRIVATE perlin_gpu)
    add_test(NAME gpu_terrain_selftest COMMAND gpu_terrain_selftest "${PERLIN_SHADER_PACK}")
    set_tests_properties(gpu_terrain_selftest PROPERTIES SKIP_RETURN_CODE 77)
    add_executable(chunk_visibility_selftest tests/chunk_visibility_selftest.cpp
        src/client/systems/gfx/Tessellator.cpp)
    target_include_directories(chunk_visibility_selftest BEFORE PRIVATE tests/stubs src "${glm_SOURCE_DIR}")
    target_compile_features(chunk_visibility_selftest PRIVATE cxx_std_23)
    target_link_libraries(chunk_visibility_selftest PRIVATE perlin_gpu)
    add_test(NAME chunk_visibility_selftest COMMAND chunk_visibility_selftest "${PERLIN_SHADER_PACK}")
    add_executable(perlin_visibilitybench tools/chunk_visibility_bench.cpp
        src/client/systems/gfx/Tessellator.cpp)
    target_include_directories(perlin_visibilitybench BEFORE PRIVATE tests/stubs src "${glm_SOURCE_DIR}")
    target_compile_features(perlin_visibilitybench PRIVATE cxx_std_23)
    target_link_libraries(perlin_visibilitybench PRIVATE perlin_gpu)
    add_executable(section_connectivity_selftest tests/section_connectivity_selftest.cpp)
    target_include_directories(section_connectivity_selftest PRIVATE src)
    target_compile_features(section_connectivity_selftest PRIVATE cxx_std_23)
    add_test(NAME section_connectivity_selftest COMMAND section_connectivity_selftest)
    include(CheckCXXSourceCompiles)
    set(_perlin_saved_flags "${CMAKE_REQUIRED_FLAGS}")
    if(MSVC)
        set(CMAKE_REQUIRED_FLAGS "${CMAKE_REQUIRED_FLAGS} /std:c++latest")
    else()
        set(CMAKE_REQUIRED_FLAGS "${CMAKE_REQUIRED_FLAGS} -std=c++23")
    endif()
    check_cxx_source_compiles("#include <stdfloat>\nint main() { return 0; }" PERLIN_HAVE_STDFLOAT)
    set(CMAKE_REQUIRED_FLAGS "${_perlin_saved_flags}")
    if(PERLIN_SLANGC AND PERLIN_HAVE_STDFLOAT)
        set(_cull_cpu "${CMAKE_CURRENT_BINARY_DIR}/generated/terrain_cull_cpu.cpp")
        add_custom_command(OUTPUT "${_cull_cpu}"
            COMMAND "${PERLIN_SLANGC}" "${CMAKE_CURRENT_SOURCE_DIR}/src/shaders/slang/programs/terrain_cull.slang"
                    -target cpp -entry csMain -stage compute -o "${_cull_cpu}"
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/shaders/slang/programs/terrain_cull.slang"
            COMMENT "Compiling terrain_cull.slang for the cpu" VERBATIM)
        add_executable(terrain_cull_cpu_selftest tests/terrain_cull_cpu_selftest.cpp src/client/systems/gfx/Tessellator.cpp
            "${_cull_cpu}")
        set_source_files_properties("${_cull_cpu}" PROPERTIES HEADER_FILE_ONLY ON)
        target_include_directories(terrain_cull_cpu_selftest BEFORE PRIVATE tests/stubs src "${glm_SOURCE_DIR}"
            "${CMAKE_CURRENT_BINARY_DIR}/generated")
        target_compile_options(terrain_cull_cpu_selftest PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang>:-w>)
        target_link_libraries(terrain_cull_cpu_selftest PRIVATE perlin_gpu)
        add_test(NAME terrain_cull_cpu_selftest COMMAND terrain_cull_cpu_selftest "${PERLIN_SHADER_PACK}")
        set_tests_properties(terrain_cull_cpu_selftest PROPERTIES SKIP_RETURN_CODE 77)
    endif()
    add_executable(render_bench tools/render_bench.cpp tests/gpu_context_stubs.cpp
        src/client/systems/gfx/Tessellator.cpp src/client/systems/gfx/SkyGeometry.cpp src/client/systems/gfx/MaterialDb.cpp
        src/util/JsonValue.cpp src/util/Paths.cpp src/util/Resources.cpp
        src/client/systems/javashaders/PackSource.cpp src/client/systems/javashaders/PackSourceZip.cpp
        src/client/systems/javashaders/Properties.cpp src/client/systems/javashaders/Cond.cpp
        src/client/systems/resources/TextureLoader.cpp src/world/level/block/BlockPalette.cpp src/util/Json.cpp)
    target_include_directories(render_bench PRIVATE "${stb_SOURCE_DIR}")
    target_link_libraries(render_bench PRIVATE glaze::glaze miniz perlin_gpu)
    target_include_directories(render_bench BEFORE PRIVATE tests/stubs src "${glm_SOURCE_DIR}")
    add_executable(mod_gpu_selftest tests/mod_gpu_selftest.cpp)
    target_include_directories(mod_gpu_selftest PRIVATE src ${PERLIN_API_INCLUDE_DIRS})
    target_link_libraries(mod_gpu_selftest PRIVATE perlin_gpu)
    add_test(NAME mod_gpu_selftest COMMAND mod_gpu_selftest)
    add_executable(mod_binding_cache_selftest tests/mod_binding_cache_selftest.cpp)
    target_include_directories(mod_binding_cache_selftest PRIVATE src)
    target_compile_features(mod_binding_cache_selftest PRIVATE cxx_std_23)
    add_test(NAME mod_binding_cache_selftest COMMAND mod_binding_cache_selftest)
    add_executable(mod_gpu_hub_policy_selftest tests/mod_gpu_hub_policy_selftest.cpp)
    target_include_directories(mod_gpu_hub_policy_selftest PRIVATE src ${PERLIN_API_INCLUDE_DIRS})
    target_link_libraries(mod_gpu_hub_policy_selftest PRIVATE perlin_gpu)
    add_test(NAME mod_gpu_hub_policy_selftest COMMAND mod_gpu_hub_policy_selftest)
    set_tests_properties(gpu_level_unload_selftest PROPERTIES SKIP_RETURN_CODE 77)
    add_test(NAME java_to_slang_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/java_to_slang_selftest.py")
    add_executable(block_states_selftest tests/block_states_selftest.cpp src/client/systems/javashaders/BlockStates.cpp)
    target_include_directories(block_states_selftest PRIVATE src)
    add_test(NAME block_states_selftest COMMAND block_states_selftest)
    add_executable(chunk_hash_selftest tests/chunk_hash_selftest.cpp)
    target_include_directories(chunk_hash_selftest PRIVATE src)
    add_test(NAME chunk_hash_selftest COMMAND chunk_hash_selftest)
    add_executable(benchmark_selftest tests/benchmark_selftest.cpp src/client/systems/diagnostics/Benchmark.cpp)
    target_include_directories(benchmark_selftest PRIVATE src)
    add_test(NAME benchmark_selftest COMMAND benchmark_selftest)

    target_link_libraries(gpu_level_unload_selftest PRIVATE Threads::Threads)
    option(PERLIN_BUILD_PACK_BENCH "Build tools/java_pack_bench: times a java shader pack headless" OFF)
    if(PERLIN_BUILD_PACK_BENCH)
        add_executable(java_pack_bench tools/java_pack_bench.cpp src/client/systems/gfx/Tessellator.cpp
            tests/gpu_context_stubs.cpp src/util/JsonValue.cpp src/util/Paths.cpp src/util/Resources.cpp
            src/client/systems/javashaders/PackSource.cpp src/client/systems/javashaders/PackSourceZip.cpp
            src/client/systems/javashaders/Properties.cpp src/client/systems/javashaders/Cond.cpp
            src/client/systems/resources/TextureLoader.cpp src/world/level/block/BlockPalette.cpp src/util/Json.cpp)
        target_include_directories(java_pack_bench PRIVATE "${stb_SOURCE_DIR}")
        target_include_directories(java_pack_bench BEFORE PRIVATE tests/stubs src "${glm_SOURCE_DIR}")
        target_link_libraries(java_pack_bench PRIVATE perlin_gpu glaze::glaze miniz)
    endif()

    add_executable(jshader_check tools/jshader_check.cpp)
    target_include_directories(jshader_check PRIVATE src)
    target_link_libraries(jshader_check PRIVATE perlin_gpu)

    add_executable(theme_font_cache_selftest tests/theme_font_cache_selftest.cpp
        src/client/systems/resources/ThemeFontCache.cpp)
    target_include_directories(theme_font_cache_selftest PRIVATE src)
    target_compile_features(theme_font_cache_selftest PRIVATE cxx_std_23)
    target_link_libraries(theme_font_cache_selftest PRIVATE Threads::Threads)
    add_test(NAME theme_font_cache_selftest COMMAND theme_font_cache_selftest)

    add_executable(ten_font_metrics_selftest tests/ten_font_metrics_selftest.cpp
        src/client/ui/TenFont.cpp src/client/systems/text/McFont.cpp src/client/systems/text/FontProviderTables.cpp src/util/JsonValue.cpp src/util/Resources.cpp src/util/Paths.cpp)
    target_include_directories(ten_font_metrics_selftest PRIVATE src "${stb_SOURCE_DIR}")
    target_compile_features(ten_font_metrics_selftest PRIVATE cxx_std_23)
    add_test(NAME ten_font_metrics_selftest COMMAND ten_font_metrics_selftest)
    set_tests_properties(ten_font_metrics_selftest PROPERTIES SKIP_RETURN_CODE 77)
    add_executable(discord_service_difftest tests/discord_service_difftest.cpp
        src/client/services/discord/DiscordService.cpp src/client/services/discord/DiscordRpc.cpp
        src/util/UrlHandlerRegistration.cpp src/util/Paths.cpp src/util/Json.cpp src/util/JsonValue.cpp)
    target_include_directories(discord_service_difftest PRIVATE src)
    target_compile_features(discord_service_difftest PRIVATE cxx_std_23)
    find_package(Threads REQUIRED)
    target_link_libraries(discord_service_difftest PRIVATE Threads::Threads glaze::glaze)
    add_test(NAME discord_service_difftest COMMAND discord_service_difftest)
    add_executable(benchmark_driver_difftest tests/benchmark_driver_difftest.cpp
        src/client/systems/diagnostics/BenchmarkDriver.cpp src/client/systems/diagnostics/Benchmark.cpp)
    target_include_directories(benchmark_driver_difftest PRIVATE src)
    target_compile_features(benchmark_driver_difftest PRIVATE cxx_std_23)
    add_test(NAME benchmark_driver_difftest COMMAND benchmark_driver_difftest)
    add_executable(movement_sounds_difftest tests/movement_sounds_difftest.cpp
        src/client/systems/audio/MovementSounds.cpp)
    target_include_directories(movement_sounds_difftest PRIVATE src "${glm_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_compile_features(movement_sounds_difftest PRIVATE cxx_std_23)
    add_test(NAME movement_sounds_difftest COMMAND movement_sounds_difftest)
    add_executable(account_service_test tests/account_service_test.cpp
        src/client/services/account/AccountService.cpp src/client/services/account/AccountStore.cpp
        src/util/Json.cpp src/util/JsonValue.cpp)
    target_include_directories(account_service_test PRIVATE src)
    target_compile_features(account_service_test PRIVATE cxx_std_23)
    target_link_libraries(account_service_test PRIVATE Threads::Threads glaze::glaze)
    add_test(NAME account_service_test COMMAND account_service_test)
    add_executable(block_entity_meshes_difftest tests/block_entity_meshes_difftest.cpp
        src/client/systems/entity/BlockEntityMeshes.cpp src/client/systems/text/McFont.cpp src/client/systems/text/FontProviderTables.cpp src/util/JsonValue.cpp src/util/Resources.cpp src/util/Paths.cpp src/client/systems/text/FormatCodes.cpp)
    target_include_directories(block_entity_meshes_difftest PRIVATE src "${stb_SOURCE_DIR}" "${glm_SOURCE_DIR}")
    target_link_libraries(block_entity_meshes_difftest PRIVATE glm::glm)
    target_compile_features(block_entity_meshes_difftest PRIVATE cxx_std_23)
    add_test(NAME block_entity_meshes_difftest COMMAND block_entity_meshes_difftest)
    add_executable(font_cache_selftest tests/font_cache_selftest.cpp src/client/systems/text/McFont.cpp src/client/systems/text/FontProviderTables.cpp src/util/JsonValue.cpp src/util/Resources.cpp src/util/Paths.cpp)
    target_include_directories(font_cache_selftest PRIVATE src "${stb_SOURCE_DIR}")
    target_compile_features(font_cache_selftest PRIVATE cxx_std_23)
    add_test(NAME font_cache_selftest COMMAND font_cache_selftest)
    add_executable(ui_library_selftest tests/ui_library_selftest.cpp src/util/JsonValue.cpp
        src/client/ui/UiExpr.cpp src/client/ui/JsonUi.cpp)
    target_include_directories(ui_library_selftest PRIVATE src)
    target_compile_features(ui_library_selftest PRIVATE cxx_std_23)
    target_link_libraries(ui_library_selftest PRIVATE Threads::Threads)
    add_test(NAME ui_library_selftest COMMAND ui_library_selftest)
    add_executable(ui_layout_selftest tests/ui_layout_selftest.cpp src/client/ui/UiLayout.cpp
        src/client/ui/UiExpr.cpp src/client/ui/JsonUi.cpp src/util/JsonValue.cpp)
    target_include_directories(ui_layout_selftest PRIVATE src)
    target_compile_features(ui_layout_selftest PRIVATE cxx_std_23)
    add_test(NAME ui_layout_selftest COMMAND ui_layout_selftest)
    add_executable(screen_animation_selftest tests/screen_animation_selftest.cpp src/client/systems/model/EffectData.cpp)
    target_include_directories(screen_animation_selftest PRIVATE src)
    target_compile_features(screen_animation_selftest PRIVATE cxx_std_23)
    add_test(NAME screen_animation_selftest COMMAND screen_animation_selftest)
    add_executable(crosshair_selftest tests/crosshair_selftest.cpp src/client/ui/Crosshair.cpp)
    target_include_directories(crosshair_selftest PRIVATE src)
    target_compile_features(crosshair_selftest PRIVATE cxx_std_23)
    add_test(NAME crosshair_selftest COMMAND crosshair_selftest)
    add_executable(block_texture_read_cache_selftest tests/block_texture_read_cache_selftest.cpp)
    target_include_directories(block_texture_read_cache_selftest PRIVATE src)
    target_compile_features(block_texture_read_cache_selftest PRIVATE cxx_std_23)
    add_test(NAME block_texture_read_cache_selftest COMMAND block_texture_read_cache_selftest)
    add_executable(ui_mesh_lifetime_selftest tests/ui_mesh_lifetime_selftest.cpp)
    target_include_directories(ui_mesh_lifetime_selftest PRIVATE src)
    target_compile_features(ui_mesh_lifetime_selftest PRIVATE cxx_std_23)
    add_test(NAME ui_mesh_lifetime_selftest COMMAND ui_mesh_lifetime_selftest)
    add_executable(ddui_state_selftest tests/ddui_state_selftest.cpp src/client/systems/multiplayer/DduiState.cpp src/util/JsonValue.cpp)
    target_include_directories(ddui_state_selftest PRIVATE src)
    target_compile_features(ddui_state_selftest PRIVATE cxx_std_23)
    add_test(NAME ddui_state_selftest COMMAND ddui_state_selftest)
    add_executable(ui_conformance tests/ui_conformance.cpp src/util/JsonValue.cpp src/client/ui/UiExpr.cpp src/client/ui/JsonUi.cpp
        src/client/ui/UiLayout.cpp src/client/systems/text/McFont.cpp src/client/systems/text/FontProviderTables.cpp src/client/ui/TenFont.cpp src/client/ui/SceneEmit.cpp src/client/ui/SceneKit.cpp src/client/ui/Scene.cpp
        src/client/ui/HudData.cpp src/client/systems/text/FormatCodes.cpp src/client/systems/i18n/Lang.cpp
        src/client/systems/i18n/BuiltinEnglish.cpp src/client/systems/resources/ServerPackRegistry.cpp src/util/Resources.cpp src/util/Paths.cpp)
    target_include_directories(ui_conformance PRIVATE src "${stb_SOURCE_DIR}" "${glm_SOURCE_DIR}")
    target_compile_features(ui_conformance PRIVATE cxx_std_23)
    add_test(NAME ui_screen_discovery COMMAND ui_conformance
        "regression:${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/ui_deferred")
    set_tests_properties(ui_screen_discovery PROPERTIES
        PASS_REGULAR_EXPRESSION "screens=2 +built=2 +failed=0 +missing=0")
    add_executable(block_classify_dump
        tests/block_classify_dump.cpp
        src/client/systems/blocks/BlockCollision.cpp
        src/world/level/block/BlockPalette.cpp
        src/util/Json.cpp
        src/util/Resources.cpp
        src/util/Paths.cpp
        src/world/movement/VoxelShapes.cpp
        src/world/movement/PlayerPhysics.cpp
        src/client/systems/resources/ServerBlocks.cpp
        src/client/systems/resources/BlockBoxDefinition.cpp
        src/client/systems/resources/BlockOffsetDefinition.cpp
        src/util/JsonValue.cpp
        src/world/level/Level.cpp
        src/world/level/chunk/ChunkCodec.cpp
        src/world/level/lighting/LightRegistry.cpp
        src/client/systems/blocks/BlockGeometry.cpp)
    target_include_directories(block_classify_dump PRIVATE src "${glm_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_link_libraries(block_classify_dump PRIVATE glaze::glaze Threads::Threads)
    target_compile_features(block_classify_dump PRIVATE cxx_std_23)
    file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/block_classify_empty")
    add_test(NAME block_classify_registry
        COMMAND block_classify_dump "${CMAKE_SOURCE_DIR}/resources/data/blocks/block_states.json" "${CMAKE_SOURCE_DIR}/resources"
                "${CMAKE_BINARY_DIR}/block_classify_empty" "${CMAKE_SOURCE_DIR}/tests/block_classify_registry_golden.txt")
    add_test(NAME block_classify_fallback
        COMMAND block_classify_dump "${CMAKE_SOURCE_DIR}/resources/data/blocks/block_states.json" "${CMAKE_BINARY_DIR}/block_classify_empty"
                "${CMAKE_BINARY_DIR}/block_classify_empty" "${CMAKE_SOURCE_DIR}/tests/block_classify_fallback_golden.txt"
        WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/block_classify_empty")

    add_executable(targeting_selftest tests/targeting_selftest.cpp)
    target_include_directories(targeting_selftest PRIVATE src "${glm_SOURCE_DIR}")
    target_compile_features(targeting_selftest PRIVATE cxx_std_23)
    add_test(NAME targeting_selftest COMMAND targeting_selftest)
    add_executable(hand_anim_selftest tests/hand_anim_selftest.cpp)
    target_include_directories(hand_anim_selftest PRIVATE src)
    target_compile_features(hand_anim_selftest PRIVATE cxx_std_23)
    add_test(NAME hand_anim_selftest COMMAND hand_anim_selftest)
    add_executable(custom_sky_selftest tests/custom_sky_selftest.cpp src/client/systems/renderer/CustomSky.cpp
        src/client/systems/gfx/SkyGeometry.cpp)
    target_include_directories(custom_sky_selftest PRIVATE src "${glm_SOURCE_DIR}")
    target_compile_features(custom_sky_selftest PRIVATE cxx_std_23)
    add_test(NAME custom_sky_selftest COMMAND custom_sky_selftest)
    add_executable(cloud_cull_selftest tests/cloud_cull_selftest.cpp src/client/systems/gfx/SkyGeometry.cpp)
    target_include_directories(cloud_cull_selftest PRIVATE src "${glm_SOURCE_DIR}")
    target_compile_features(cloud_cull_selftest PRIVATE cxx_std_23)
    add_test(NAME cloud_cull_selftest COMMAND cloud_cull_selftest)
    add_executable(texture_scatter_selftest tests/texture_scatter_selftest.cpp)
    target_include_directories(texture_scatter_selftest PRIVATE src)
    target_compile_features(texture_scatter_selftest PRIVATE cxx_std_23)
    add_test(NAME texture_scatter_selftest COMMAND texture_scatter_selftest)
    add_executable(heldbuild_selftest
        tests/heldbuild_selftest.cpp
        src/client/systems/player/HeldBuild.cpp
        src/world/movement/PlayerPhysics.cpp
        src/client/systems/blocks/BlockUse.cpp)
    target_include_directories(heldbuild_selftest PRIVATE src "${glm_SOURCE_DIR}")
    target_compile_features(heldbuild_selftest PRIVATE cxx_std_23)
    add_test(NAME heldbuild_selftest COMMAND heldbuild_selftest)
    add_executable(helddestroy_selftest tests/helddestroy_selftest.cpp)
    target_include_directories(helddestroy_selftest PRIVATE src "${glm_SOURCE_DIR}")
    target_compile_features(helddestroy_selftest PRIVATE cxx_std_23)
    add_test(NAME helddestroy_selftest COMMAND helddestroy_selftest)
    add_executable(bedrock_animation_selftest tests/bedrock_animation_selftest.cpp
        src/client/systems/entity/BedrockAnimation.cpp src/client/systems/attachable/BedrockHandAnimation.cpp src/client/systems/attachable/Geometry.cpp
        src/client/systems/attachable/Animation.cpp src/client/systems/attachable/Molang.cpp src/util/JsonValue.cpp)
    target_include_directories(bedrock_animation_selftest PRIVATE src "${glm_SOURCE_DIR}")
    target_compile_features(bedrock_animation_selftest PRIVATE cxx_std_23)
    add_test(NAME bedrock_animation_selftest COMMAND bedrock_animation_selftest)
    add_executable(entity_animation_selftest tests/entity_animation_selftest.cpp
        src/client/systems/entity/JavaAnimation.cpp src/client/systems/attachable/Geometry.cpp
        src/client/systems/attachable/Animation.cpp src/client/systems/attachable/Molang.cpp src/util/JsonValue.cpp)
    target_include_directories(entity_animation_selftest PRIVATE src "${glm_SOURCE_DIR}")
    target_compile_features(entity_animation_selftest PRIVATE cxx_std_23)
    add_test(NAME entity_animation_selftest COMMAND entity_animation_selftest
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/java_animation_reference.txt"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/java_animation_root_reference.txt"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/java17_animation_reference.txt")
    add_executable(attachable_selftest tests/attachable_selftest.cpp
        src/client/systems/attachable/Molang.cpp src/client/systems/attachable/Animation.cpp src/client/systems/attachable/Geometry.cpp
        src/util/JsonValue.cpp)
    target_include_directories(attachable_selftest PRIVATE src "${glm_SOURCE_DIR}")
    target_compile_features(attachable_selftest PRIVATE cxx_std_23)
    add_test(NAME attachable_selftest COMMAND attachable_selftest)

    add_executable(particle_selftest tests/particle_selftest.cpp src/client/systems/particle/DataParticles.cpp
        src/client/systems/attachable/Molang.cpp src/util/JsonValue.cpp)
    target_include_directories(particle_selftest PRIVATE src "${glm_SOURCE_DIR}")
    target_compile_features(particle_selftest PRIVATE cxx_std_23)
    add_test(NAME particle_selftest COMMAND particle_selftest)

    add_executable(audio_selftest tests/audio_selftest.cpp src/client/systems/audio/AudioEngine.cpp src/client/systems/audio/Decode.cpp
        src/client/systems/audio/SoundSystem.cpp src/client/systems/audio/Subtitles.cpp src/util/JsonValue.cpp
        src/client/systems/i18n/Lang.cpp src/client/systems/resources/ServerPackRegistry.cpp src/client/systems/i18n/BuiltinEnglish.cpp src/util/Resources.cpp src/util/Paths.cpp)
    target_compile_definitions(audio_selftest PRIVATE PERLIN_LANG_FILE="${CMAKE_SOURCE_DIR}/resources/localization/perlin_en_US.lang")
    target_include_directories(audio_selftest PRIVATE src "${glm_SOURCE_DIR}" "${stb_SOURCE_DIR}")
    target_link_libraries(audio_selftest PRIVATE SDL3::SDL3)
    if(PERLIN_UWP)
        target_link_libraries(audio_selftest PRIVATE windowsapp runtimeobject xaudio2)
    endif()
    target_compile_features(audio_selftest PRIVATE cxx_std_23)
    add_test(NAME audio_selftest COMMAND audio_selftest)

    add_executable(uwp_playback_ring_selftest tests/uwp_playback_ring_selftest.cpp)
    target_include_directories(uwp_playback_ring_selftest PRIVATE src)
    target_compile_features(uwp_playback_ring_selftest PRIVATE cxx_std_23)
    add_test(NAME uwp_playback_ring_selftest COMMAND uwp_playback_ring_selftest)

    add_executable(lang_selftest tests/lang_selftest.cpp src/client/systems/i18n/Lang.cpp src/client/systems/resources/ServerPackRegistry.cpp src/client/systems/i18n/BuiltinEnglish.cpp src/util/JsonValue.cpp src/util/Resources.cpp src/util/Paths.cpp)
    target_include_directories(lang_selftest PRIVATE src)
    target_compile_features(lang_selftest PRIVATE cxx_std_23)
    add_test(NAME lang_selftest COMMAND lang_selftest "${CMAKE_SOURCE_DIR}/resources")

    add_executable(connection_messages_selftest tests/connection_messages_selftest.cpp
        src/client/systems/i18n/Lang.cpp src/client/systems/i18n/BuiltinEnglish.cpp
        src/client/systems/resources/ServerPackRegistry.cpp src/util/JsonValue.cpp src/util/Resources.cpp src/util/Paths.cpp)
    target_include_directories(connection_messages_selftest PRIVATE src)
    target_compile_features(connection_messages_selftest PRIVATE cxx_std_23)
    add_test(NAME connection_messages_selftest COMMAND connection_messages_selftest)

    add_executable(material_selftest tests/material_selftest.cpp src/client/systems/gfx/MaterialDb.cpp src/client/systems/entity/Materials.cpp src/util/JsonValue.cpp)
    target_include_directories(material_selftest PRIVATE src)
    target_compile_features(material_selftest PRIVATE cxx_std_23)
    add_test(NAME material_selftest COMMAND material_selftest)
    add_executable(replay_library_test
        tests/replay_library_test.cpp
        src/client/screen/screens/ReplayLibrary.cpp
        src/client/systems/replay/ReplayFormat.cpp
        src/client/systems/replay/ReplayController.cpp
        src/util/JsonValue.cpp
        src/util/Paths.cpp)
    target_include_directories(replay_library_test PRIVATE src "${glm_SOURCE_DIR}" "${concurrentqueue_SOURCE_DIR}")
    target_link_libraries(replay_library_test PRIVATE miniz Threads::Threads)
    target_compile_features(replay_library_test PRIVATE cxx_std_23)
    add_test(NAME replay_library_test COMMAND replay_library_test)
    add_executable(mod_rev4_host_test tests/mod_rev4_host_test.cpp
        src/client/systems/mods/ModInvoke.cpp
        src/client/systems/mods/ModBatchOps.cpp
        src/client/systems/mods/ModGfxOps.cpp
        src/client/systems/mods/ModExtensionOps.cpp)
    target_include_directories(mod_rev4_host_test PRIVATE src ${PERLIN_API_INCLUDE_DIRS} "${perlin_api_SOURCE_DIR}")
    target_compile_features(mod_rev4_host_test PRIVATE cxx_std_23)
    target_link_libraries(mod_rev4_host_test PRIVATE Threads::Threads)
    add_test(NAME mod_rev4_host_test COMMAND mod_rev4_host_test)
    add_executable(local_actor_codec_test tests/local_actor_codec_test.cpp)
    target_include_directories(local_actor_codec_test PRIVATE src)
    target_compile_features(local_actor_codec_test PRIVATE cxx_std_23)
    add_test(NAME local_actor_codec_test COMMAND local_actor_codec_test)
    add_executable(replay_http_codec_test tests/replay_http_codec_test.cpp src/client/systems/replay/ReplayHttpCodec.cpp src/util/JsonValue.cpp)
    target_include_directories(replay_http_codec_test PRIVATE src ${PERLIN_API_INCLUDE_DIRS})
    target_compile_features(replay_http_codec_test PRIVATE cxx_std_23)
    add_test(NAME replay_http_codec_test COMMAND replay_http_codec_test)
    add_executable(replay_selftest
        tests/replay_selftest.cpp
        src/client/systems/replay/ReplayFormat.cpp
        src/client/systems/replay/ReplayController.cpp
        src/util/JsonValue.cpp
        src/util/Paths.cpp)
    target_include_directories(replay_selftest PRIVATE src)
    target_link_libraries(replay_selftest PRIVATE miniz Threads::Threads)
    target_compile_features(replay_selftest PRIVATE cxx_std_23)
    add_test(NAME replay_selftest COMMAND replay_selftest)

    add_executable(ffmpeg_selftest
        tests/ffmpeg_selftest.cpp
        tests/stb_write_impl.cpp
        src/client/systems/replay/AviWriter.cpp
        src/client/systems/replay/Ffmpeg.cpp
        src/client/systems/replay/LibavEncoder.cpp
        src/client/systems/replay/Process.cpp
        src/util/Paths.cpp)
    target_include_directories(ffmpeg_selftest PRIVATE src "${stb_SOURCE_DIR}")
    target_link_libraries(ffmpeg_selftest PRIVATE miniz Threads::Threads)
    target_compile_features(ffmpeg_selftest PRIVATE cxx_std_23)
    if(PERLIN_LIBAV_FOUND AND NOT CMAKE_CROSSCOMPILING AND NOT PERLIN_UWP)
        target_link_libraries(ffmpeg_selftest PRIVATE perlin_ffmpeg_sdk)
        add_test(NAME ffmpeg_embedded_selftest COMMAND ffmpeg_selftest --embedded "${CMAKE_CURRENT_BINARY_DIR}/ffmpeg-embedded-test")
    endif()

    add_executable(timeline_selftest
        tests/timeline_selftest.cpp
        src/client/systems/replay/Timeline.cpp
        src/util/JsonValue.cpp)
    target_include_directories(timeline_selftest PRIVATE src)
    target_compile_features(timeline_selftest PRIVATE cxx_std_23)
    add_test(NAME timeline_selftest COMMAND timeline_selftest)

    set(PERLIN_REPLAY_EDITOR_VIEW_SOURCES
        src/client/ui/ReplayEditorView.cpp src/client/ui/Scene.cpp
        src/client/ui/SceneKit.cpp src/client/systems/text/FormatCodes.cpp)
    add_executable(editor_layout_selftest tests/editor_layout_selftest.cpp ${PERLIN_REPLAY_EDITOR_VIEW_SOURCES})
    target_include_directories(editor_layout_selftest PRIVATE src)
    target_compile_features(editor_layout_selftest PRIVATE cxx_std_23)
    add_test(NAME editor_layout_selftest COMMAND editor_layout_selftest)
    add_executable(replay_editor_workspace_selftest tests/replay_editor_workspace_selftest.cpp
        ${PERLIN_REPLAY_EDITOR_VIEW_SOURCES} src/client/systems/replay/Timeline.cpp src/util/JsonValue.cpp)
    target_include_directories(replay_editor_workspace_selftest PRIVATE src)
    target_compile_features(replay_editor_workspace_selftest PRIVATE cxx_std_23)
    add_test(NAME replay_editor_workspace_selftest COMMAND replay_editor_workspace_selftest)
    add_executable(replay_input_selftest tests/replay_input_selftest.cpp)
    target_include_directories(replay_input_selftest PRIVATE src)
    target_compile_features(replay_input_selftest PRIVATE cxx_std_23)
    add_test(NAME replay_input_selftest COMMAND replay_input_selftest)

    add_executable(replay_tick_clock_selftest tests/replay_tick_clock_selftest.cpp)
    target_include_directories(replay_tick_clock_selftest PRIVATE src)
    target_compile_features(replay_tick_clock_selftest PRIVATE cxx_std_23)
    add_test(NAME replay_tick_clock_selftest COMMAND replay_tick_clock_selftest)
    add_executable(replay_owned_jobs_selftest tests/replay_owned_jobs_selftest.cpp)
    target_include_directories(replay_owned_jobs_selftest PRIVATE src)
    target_compile_features(replay_owned_jobs_selftest PRIVATE cxx_std_23)
    add_test(NAME replay_owned_jobs_selftest COMMAND replay_owned_jobs_selftest)

    add_executable(mod_color_selftest tests/mod_color_selftest.cpp
        src/client/ui/draw/Color.cpp src/client/ui/Scene.cpp src/client/systems/text/FormatCodes.cpp)
    target_include_directories(mod_color_selftest PRIVATE src)
    target_compile_features(mod_color_selftest PRIVATE cxx_std_23)
    add_test(NAME mod_color_selftest COMMAND mod_color_selftest)

    add_executable(replay_media_selftest tests/replay_media_selftest.cpp
        src/client/systems/replay/Timeline.cpp src/util/JsonValue.cpp)
    target_include_directories(replay_media_selftest PRIVATE src)
    target_compile_features(replay_media_selftest PRIVATE cxx_std_23)
    add_test(NAME replay_media_selftest COMMAND replay_media_selftest)

    add_executable(classic_visuals_selftest tests/classic_visuals_selftest.cpp)
    target_include_directories(classic_visuals_selftest PRIVATE src)
    target_compile_features(classic_visuals_selftest PRIVATE cxx_std_23)
    add_test(NAME classic_visuals_selftest COMMAND classic_visuals_selftest)
    add_executable(projectile_motion_selftest tests/projectile_motion_selftest.cpp)
    target_include_directories(projectile_motion_selftest PRIVATE src)
    target_compile_features(projectile_motion_selftest PRIVATE cxx_std_23)
    add_test(NAME projectile_motion_selftest COMMAND projectile_motion_selftest)
    add_executable(custom_item_visual_selftest tests/custom_item_visual_selftest.cpp src/util/JsonValue.cpp)
    target_include_directories(custom_item_visual_selftest PRIVATE src)
    target_compile_features(custom_item_visual_selftest PRIVATE cxx_std_23)
    add_test(NAME custom_item_visual_selftest COMMAND custom_item_visual_selftest)


    add_executable(level_undo_selftest
        tests/level_undo_selftest.cpp
        src/world/level/Level.cpp)
    target_include_directories(level_undo_selftest PRIVATE src)
    target_compile_features(level_undo_selftest PRIVATE cxx_std_23)
    add_test(NAME level_undo_selftest COMMAND level_undo_selftest)

    add_executable(cells16_selftest tests/cells16_selftest.cpp src/world/level/Level.cpp)
    target_include_directories(cells16_selftest PRIVATE src)
    add_test(NAME cells16_selftest COMMAND cells16_selftest)
    add_executable(timeline_editor_selftest
        tests/timeline_editor_selftest.cpp
        src/client/systems/replay/TimelineEditor.cpp
        src/client/systems/replay/Timeline.cpp
        src/util/JsonValue.cpp)
    target_include_directories(timeline_editor_selftest PRIVATE src)
    target_compile_features(timeline_editor_selftest PRIVATE cxx_std_23)
    add_test(NAME timeline_editor_selftest COMMAND timeline_editor_selftest)
    add_executable(export_form_selftest
        tests/export_form_selftest.cpp
        tests/stb_write_impl.cpp
        src/client/systems/replay/ExportForm.cpp
        src/client/systems/replay/ExportConfig.cpp
        src/client/systems/replay/AviWriter.cpp
        src/client/systems/replay/Ffmpeg.cpp
        src/client/systems/replay/LibavEncoder.cpp
        src/client/systems/replay/Process.cpp
        src/client/systems/replay/ReplayFormat.cpp
        src/util/JsonValue.cpp
        src/util/Paths.cpp)
    target_include_directories(export_form_selftest PRIVATE src "${stb_SOURCE_DIR}")
    target_link_libraries(export_form_selftest PRIVATE miniz Threads::Threads)
    target_compile_features(export_form_selftest PRIVATE cxx_std_23)
    add_test(NAME export_form_selftest COMMAND export_form_selftest)
    add_executable(hud_feed_selftest
        tests/hud_feed_selftest.cpp
        src/client/ui/HudFeed.cpp)
    target_include_directories(hud_feed_selftest PRIVATE src "${glm_SOURCE_DIR}" "${concurrentqueue_SOURCE_DIR}")
    target_compile_features(hud_feed_selftest PRIVATE cxx_std_23)
    add_test(NAME hud_feed_selftest COMMAND hud_feed_selftest)
    add_executable(sampler_rename_selftest
        tests/sampler_rename_selftest.cpp
        src/client/systems/javashaders/SamplerRename.cpp
        src/client/systems/javashaders/GlslTokens.cpp)
    target_include_directories(sampler_rename_selftest PRIVATE src)
    target_compile_features(sampler_rename_selftest PRIVATE cxx_std_23)
    add_test(NAME sampler_rename_selftest COMMAND sampler_rename_selftest)
    add_executable(nethernet_signal_selftest
        tests/nethernet_signal_selftest.cpp
        src/network/NetherNetSignal.cpp)
    target_include_directories(nethernet_signal_selftest PRIVATE src)
    target_compile_features(nethernet_signal_selftest PRIVATE cxx_std_23)
    add_test(NAME nethernet_signal_selftest COMMAND nethernet_signal_selftest)
    add_executable(web_signaling_route_selftest tests/web_signaling_route_selftest.cpp)
    target_include_directories(web_signaling_route_selftest PRIVATE src)
    target_compile_features(web_signaling_route_selftest PRIVATE cxx_std_23)
    add_test(NAME web_signaling_route_selftest COMMAND web_signaling_route_selftest)
    find_program(PERLIN_TEST_NODE NAMES node nodejs)
    if(PERLIN_TEST_NODE)
        add_test(NAME web_embedded_js_selftest COMMAND "${PERLIN_TEST_NODE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/web_embedded_js_selftest.mjs")
        add_test(NAME web_nethernet_handshake_selftest COMMAND "${PERLIN_TEST_NODE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/web_nethernet_handshake_selftest.mjs")
        add_test(NAME web_programmer_art_selftest COMMAND "${PERLIN_TEST_NODE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/web_programmer_art_selftest.mjs")
        add_test(NAME web_gpu_startup_selftest COMMAND "${PERLIN_TEST_NODE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/web_gpu_startup_selftest.mjs")
        add_test(NAME web_gpu_queue_selftest COMMAND "${PERLIN_TEST_NODE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/web_gpu_queue_selftest.mjs")
        add_test(NAME web_viewport_recovery_selftest COMMAND "${PERLIN_TEST_NODE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/web_viewport_recovery_selftest.mjs")
        add_test(NAME web_display_density_selftest COMMAND "${PERLIN_TEST_NODE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/web_display_density_selftest.mjs")
    endif()
    add_test(NAME webgpu_skin_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/webgpu_skin_selftest.py")
    add_test(NAME web_signaling_relay_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/web_signaling_relay_selftest.py")
    add_executable(url_handler_selftest
        tests/url_handler_selftest.cpp
        src/util/UrlHandlerRegistration.cpp)
    target_include_directories(url_handler_selftest PRIVATE src)
    target_compile_features(url_handler_selftest PRIVATE cxx_std_23)
    add_test(NAME url_handler_selftest COMMAND url_handler_selftest)
    add_executable(screen_manager_selftest
        tests/screen_manager_selftest.cpp
        src/client/screen/ScreenManager.cpp)
    target_include_directories(screen_manager_selftest PRIVATE src)
    target_compile_features(screen_manager_selftest PRIVATE cxx_std_23)
    add_test(NAME screen_manager_selftest COMMAND screen_manager_selftest)

    add_executable(launch_overrides_selftest
        tests/launch_overrides_selftest.cpp
        src/client/application/LaunchOverrides.cpp
        src/client/systems/bindings/KeyMapping.cpp
        src/client/systems/bindings/Keys.cpp)
    target_include_directories(launch_overrides_selftest PRIVATE src)
    target_compile_features(launch_overrides_selftest PRIVATE cxx_std_23)
    add_test(NAME launch_overrides_selftest COMMAND launch_overrides_selftest)
    add_executable(visual_defaults_selftest
        tests/visual_defaults_selftest.cpp
        src/client/systems/bindings/KeyMapping.cpp
        src/client/systems/bindings/Keys.cpp)
    target_include_directories(visual_defaults_selftest PRIVATE src)
    target_compile_features(visual_defaults_selftest PRIVATE cxx_std_23)
    add_test(NAME visual_defaults_selftest COMMAND visual_defaults_selftest)


    add_test(NAME mod_catalog_resolve_selftest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/mod_catalog_resolve_selftest.py)
    add_test(NAME layering COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_layers.py ${CMAKE_CURRENT_SOURCE_DIR})
    add_test(NAME singleton_ratchet COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_singletons.py ${CMAKE_CURRENT_SOURCE_DIR})
    add_test(NAME libcxx_portability COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_portability.py ${CMAKE_CURRENT_SOURCE_DIR})
    add_test(NAME resource_layout COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_resources.py "${PERLIN_EMBED_SOURCE}")
    add_executable(resources_selftest tests/resources_selftest.cpp src/util/Resources.cpp src/util/Paths.cpp
        src/client/platform/EmbeddedProvider.cpp ${PERLIN_EMBED_SOURCE} ${PERLIN_EMBED_NAMES_SOURCE})
    target_include_directories(resources_selftest PRIVATE src)
    target_compile_features(resources_selftest PRIVATE cxx_std_23)
    add_test(NAME resources_selftest COMMAND resources_selftest "${CMAKE_CURRENT_SOURCE_DIR}/resources")
    if(TARGET Perlin AND NOT CMAKE_CROSSCOMPILING AND NOT APPLE)
        set(PERLIN_BEHAVIOR_SELFTESTS handler_dispatch armor_packets recipe_packets server_ui_packets audio_packets input_reporting movement_protocol movement_effects attribute_replay status_effect_replay ranged_item item_use_packets creative_inventory camera_effects_packets session_codec_context chunk_pipeline title_controller pack_manager server_browser audio_director light_band_cache debug_overlay player_interaction hud_screen hud_screen_preview studio worldview worldview_preview connection_controllers connection_controllers_preview title_ports)
        foreach(selftest IN LISTS PERLIN_BEHAVIOR_SELFTESTS)
            add_test(NAME ${selftest}_selftest COMMAND Perlin --selftest ${selftest})
            set(selftest_env "PERLIN_DATA_DIR=${CMAKE_BINARY_DIR}/selftest_data")
            if(selftest MATCHES "_preview$")
                list(APPEND selftest_env "PERLIN_PREVIEW=1")
            endif()
            if(selftest STREQUAL "connection_controllers_preview")
                list(APPEND selftest_env "PERLIN_PREVIEW_DISCONNECT=b" "PERLIN_PREVIEW_LOADING=1")
            endif()
            set_tests_properties(${selftest}_selftest PROPERTIES PASS_REGULAR_EXPRESSION "${selftest}_test: ok"
                                 ENVIRONMENT "${selftest_env}")
        endforeach()
        add_test(NAME executable_boot_resources COMMAND Perlin --help)
        set_tests_properties(executable_boot_resources PROPERTIES FAIL_REGULAR_EXPRESSION "required resource missing"
            PASS_REGULAR_EXPRESSION "Perlin options")
    endif()

    add_executable(asset_data_test tests/asset_data_test.cpp
        src/client/systems/entity/CapeGeometry.cpp
        src/client/systems/text/FontProviderTables.cpp
        src/client/systems/attachable/Geometry.cpp
        src/util/JsonValue.cpp src/util/Resources.cpp src/util/Paths.cpp
        src/client/platform/EmbeddedProvider.cpp ${PERLIN_EMBED_SOURCE} ${PERLIN_EMBED_NAMES_SOURCE})
    target_include_directories(asset_data_test PRIVATE src "${glm_SOURCE_DIR}")
    target_compile_features(asset_data_test PRIVATE cxx_std_23)
    add_test(NAME asset_data_test COMMAND asset_data_test "${CMAKE_CURRENT_SOURCE_DIR}/resources"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/legacy")
    add_executable(cache_storage_selftest tests/cache_storage_selftest.cpp src/client/systems/storage/CacheStorage.cpp)
    target_include_directories(cache_storage_selftest PRIVATE src)
    target_compile_features(cache_storage_selftest PRIVATE cxx_std_23)
    add_test(NAME cache_storage_selftest COMMAND cache_storage_selftest)
    add_executable(storage_pack_metadata_selftest tests/storage_pack_metadata_selftest.cpp
        src/client/systems/storage/CacheStorage.cpp src/client/systems/storage/StoragePackMetadata.cpp
        src/client/systems/resources/PackInfo.cpp src/client/systems/resources/TextureLoader.cpp
        src/util/JsonValue.cpp src/util/Json.cpp)
    target_include_directories(storage_pack_metadata_selftest PRIVATE src "${stb_SOURCE_DIR}")
    target_link_libraries(storage_pack_metadata_selftest PRIVATE glaze::glaze miniz)
    target_compile_features(storage_pack_metadata_selftest PRIVATE cxx_std_23)
    add_test(NAME storage_pack_metadata_selftest COMMAND storage_pack_metadata_selftest "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/storage")
    add_executable(mod_card_layout_selftest tests/mod_card_layout_selftest.cpp)
    target_include_directories(mod_card_layout_selftest PRIVATE src)
    target_compile_features(mod_card_layout_selftest PRIVATE cxx_std_23)
    add_test(NAME mod_card_layout_selftest COMMAND mod_card_layout_selftest)
    add_executable(entity_visibility_selftest tests/entity_visibility_selftest.cpp)
    target_include_directories(entity_visibility_selftest PRIVATE src)
    target_compile_features(entity_visibility_selftest PRIVATE cxx_std_23)
    add_test(NAME entity_visibility_selftest COMMAND entity_visibility_selftest)
    add_executable(session_policy_selftest
        tests/session_policy_selftest.cpp
        src/network/NetherNetJoin.cpp
        src/client/systems/multiplayer/SessionPolicy.cpp)
    target_link_libraries(session_policy_selftest PRIVATE glaze::glaze)
    target_include_directories(session_policy_selftest PRIVATE src)
    target_compile_features(session_policy_selftest PRIVATE cxx_std_23)
    add_test(NAME session_policy_selftest COMMAND session_policy_selftest)
    add_executable(frame_tracker_selftest
        tests/frame_tracker_selftest.cpp
        src/client/systems/javashaders/FrameTracker.cpp
        src/client/systems/javashaders/Biomes.cpp)
    target_include_directories(frame_tracker_selftest PRIVATE src "${glm_SOURCE_DIR}")
    target_compile_features(frame_tracker_selftest PRIVATE cxx_std_23)
    add_test(NAME frame_tracker_selftest COMMAND frame_tracker_selftest)
    add_executable(pack_sky_mesh_selftest
        tests/pack_sky_mesh_selftest.cpp
        src/client/systems/renderer/gpu/PackSkyMesh.cpp)
    target_include_directories(pack_sky_mesh_selftest PRIVATE src "${glm_SOURCE_DIR}")
    target_compile_features(pack_sky_mesh_selftest PRIVATE cxx_std_23)
    add_test(NAME pack_sky_mesh_selftest COMMAND pack_sky_mesh_selftest)
    add_executable(pack_target_policy_selftest tests/pack_target_policy_selftest.cpp)
    target_include_directories(pack_target_policy_selftest PRIVATE src)
    target_link_libraries(pack_target_policy_selftest PRIVATE conduit::conduit)
    target_compile_features(pack_target_policy_selftest PRIVATE cxx_std_23)
    add_test(NAME pack_target_policy_selftest COMMAND pack_target_policy_selftest)
    add_executable(shader_usage_selftest
        tests/shader_usage_selftest.cpp
        src/client/systems/javashaders/ShaderUsage.cpp)
    target_include_directories(shader_usage_selftest PRIVATE src)
    target_compile_features(shader_usage_selftest PRIVATE cxx_std_23)
    add_test(NAME shader_usage_selftest COMMAND shader_usage_selftest)
    add_executable(pack_convert_selftest
        tests/pack_convert_selftest.cpp
        src/client/systems/renderer/gpu/PackConvert.cpp)
    target_include_directories(pack_convert_selftest PRIVATE src "${glm_SOURCE_DIR}")
    target_compile_features(pack_convert_selftest PRIVATE cxx_std_23)
    add_test(NAME pack_convert_selftest COMMAND pack_convert_selftest)
    add_executable(pack_thin_face_selftest tests/pack_thin_face_selftest.cpp
        src/client/systems/renderer/gpu/PackConvert.cpp)
    target_include_directories(pack_thin_face_selftest PRIVATE src)
    target_compile_features(pack_thin_face_selftest PRIVATE cxx_std_23)
    add_test(NAME pack_thin_face_selftest COMMAND pack_thin_face_selftest)
    add_executable(pack_texture_util_selftest
        tests/pack_texture_util_selftest.cpp
        src/client/systems/javashaders/PackTextureUtil.cpp)
    target_include_directories(pack_texture_util_selftest PRIVATE src)
    target_compile_features(pack_texture_util_selftest PRIVATE cxx_std_23)
    add_test(NAME pack_texture_util_selftest COMMAND pack_texture_util_selftest)
    add_executable(general_performance_selftest tests/general_performance_selftest.cpp
        src/client/systems/renderer/gpu/PostEffects.cpp)
    target_include_directories(general_performance_selftest PRIVATE src)
    target_compile_features(general_performance_selftest PRIVATE cxx_std_23)
    add_test(NAME general_performance_selftest COMMAND general_performance_selftest)
    add_test(NAME renderer_startup_options_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/renderer_startup_options_selftest.py")

    add_executable(post_effects_selftest
        tests/post_effects_selftest.cpp
        src/client/systems/renderer/gpu/PostEffects.cpp)
    target_include_directories(post_effects_selftest PRIVATE src)
    target_compile_features(post_effects_selftest PRIVATE cxx_std_23)
    add_test(NAME post_effects_selftest COMMAND post_effects_selftest)
    add_executable(chunk_selftest
        tests/chunk_selftest.cpp
        src/world/level/chunk/ChunkCodec.cpp)
    target_link_libraries(chunk_selftest PRIVATE perlin_protocol)
    add_test(NAME chunk_selftest COMMAND chunk_selftest)
    add_executable(chunk_ingest_selftest
        tests/chunk_ingest_selftest.cpp
        src/world/level/chunk/ChunkCodec.cpp
        src/world/level/Level.cpp)
    target_include_directories(chunk_ingest_selftest PRIVATE src)
    target_compile_features(chunk_ingest_selftest PRIVATE cxx_std_23)
    target_link_libraries(chunk_ingest_selftest PRIVATE Threads::Threads)
    add_test(NAME chunk_ingest_selftest COMMAND chunk_ingest_selftest)
    add_executable(perlin_chunkbench
        tools/chunk_bench.cpp
        src/world/level/chunk/ChunkCodec.cpp
        src/world/level/Level.cpp)
    target_include_directories(perlin_chunkbench PRIVATE src)
    target_compile_features(perlin_chunkbench PRIVATE cxx_std_23)
    target_link_libraries(perlin_chunkbench PRIVATE Threads::Threads)
    add_test(NAME chunk_bench_correctness COMMAND perlin_chunkbench --verify)
    add_executable(blob_cache_selftest
        tests/blob_cache_selftest.cpp
        src/client/systems/multiplayer/BlobCache.cpp
        src/util/Paths.cpp)
    target_include_directories(blob_cache_selftest PRIVATE src)
    target_compile_features(blob_cache_selftest PRIVATE cxx_std_23)
    add_test(NAME blob_cache_selftest COMMAND blob_cache_selftest)

    add_executable(packet_selftest tests/packet_selftest.cpp ${PERLIN_PROTOCOL_ROUNDTRIP})
    target_link_libraries(packet_selftest PRIVATE perlin_protocol)
    add_test(NAME packet_selftest COMMAND packet_selftest)
    add_executable(wire_selftest tests/wire_selftest.cpp)
    target_include_directories(wire_selftest PRIVATE src)
    target_compile_features(wire_selftest PRIVATE cxx_std_23)
    add_test(NAME wire_selftest COMMAND wire_selftest)
    add_executable(packet_header_selftest tests/packet_header_selftest.cpp)
    target_include_directories(packet_header_selftest PRIVATE src)
    target_compile_features(packet_header_selftest PRIVATE cxx_std_23)
    add_test(NAME packet_header_selftest COMMAND packet_header_selftest)
    add_executable(move_input_selftest tests/move_input_selftest.cpp)
    target_include_directories(move_input_selftest PRIVATE src)
    target_compile_features(move_input_selftest PRIVATE cxx_std_23)
    add_test(NAME move_input_selftest COMMAND move_input_selftest)
    add_executable(inventory_slots_selftest tests/inventory_slots_selftest.cpp)
    target_link_libraries(inventory_slots_selftest PRIVATE perlin_protocol)
    add_test(NAME inventory_slots_selftest COMMAND inventory_slots_selftest)
    add_executable(inventory_transactions_selftest tests/inventory_transactions_selftest.cpp)
    target_link_libraries(inventory_transactions_selftest PRIVATE perlin_protocol)
    add_test(NAME inventory_transactions_selftest COMMAND inventory_transactions_selftest)
    add_executable(item_cooldown_selftest tests/item_cooldown_selftest.cpp src/util/JsonValue.cpp)
    target_include_directories(item_cooldown_selftest PRIVATE src)
    target_compile_features(item_cooldown_selftest PRIVATE cxx_std_23)
    add_test(NAME item_cooldown_selftest COMMAND item_cooldown_selftest)
    add_executable(item_use_wire_selftest tests/item_use_wire_selftest.cpp)
    target_link_libraries(item_use_wire_selftest PRIVATE perlin_protocol)
    add_test(NAME item_use_wire_selftest COMMAND item_use_wire_selftest)
    add_executable(chunk_wire_selftest tests/chunk_wire_selftest.cpp)
    target_link_libraries(chunk_wire_selftest PRIVATE perlin_protocol)
    add_test(NAME chunk_wire_selftest COMMAND chunk_wire_selftest)
    add_executable(title_text_state_selftest tests/title_text_state_selftest.cpp)
    target_include_directories(title_text_state_selftest PRIVATE src)
    target_compile_features(title_text_state_selftest PRIVATE cxx_std_23)
    add_test(NAME title_text_state_selftest COMMAND title_text_state_selftest)
    add_executable(gui_data_selftest tests/gui_data_selftest.cpp)
    target_include_directories(gui_data_selftest PRIVATE src)
    target_compile_features(gui_data_selftest PRIVATE cxx_std_23)
    add_test(NAME gui_data_selftest COMMAND gui_data_selftest)
    add_executable(status_effect_selftest tests/status_effect_selftest.cpp)
    target_include_directories(status_effect_selftest PRIVATE src)
    target_compile_features(status_effect_selftest PRIVATE cxx_std_23)
    add_test(NAME status_effect_selftest COMMAND status_effect_selftest)
    add_executable(movement_speed_effect_selftest tests/movement_speed_effect_selftest.cpp
        src/client/systems/multiplayer/MovementSpeedEffect.cpp
        src/world/movement/PlayerPhysics.cpp)
    target_include_directories(movement_speed_effect_selftest PRIVATE src)
    target_link_libraries(movement_speed_effect_selftest PRIVATE perlin_protocol)
    add_test(NAME movement_speed_effect_selftest COMMAND movement_speed_effect_selftest)
    add_executable(armor_damage_selftest tests/armor_damage_selftest.cpp
        src/client/systems/multiplayer/ItemNbtInfo.cpp)
    target_link_libraries(armor_damage_selftest PRIVATE perlin_protocol)
    add_test(NAME armor_damage_selftest COMMAND armor_damage_selftest)
    add_executable(item_nbt_selftest tests/item_nbt_selftest.cpp
        src/client/systems/multiplayer/ItemNbtInfo.cpp)
    target_link_libraries(item_nbt_selftest PRIVATE perlin_protocol)
    add_test(NAME item_nbt_selftest COMMAND item_nbt_selftest)
    add_executable(book_screen_selftest tests/book_screen_selftest.cpp
        src/network/JavaChat.cpp
        src/client/systems/multiplayer/ItemNbtInfo.cpp src/client/systems/text/FormatCodes.cpp
        src/client/systems/resources/JavaPack.cpp src/util/JsonValue.cpp)
    target_include_directories(book_screen_selftest PRIVATE src)
    target_link_libraries(book_screen_selftest PRIVATE perlin_protocol)
    target_compile_features(book_screen_selftest PRIVATE cxx_std_23)
    add_test(NAME book_screen_selftest COMMAND book_screen_selftest)
    add_test(NAME book_protocol_selftest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/book_protocol_selftest.py)
    add_executable(special_item_model_selftest tests/special_item_model_selftest.cpp
        src/client/systems/sprites/SpecialItemModels.cpp)
    target_include_directories(special_item_model_selftest PRIVATE src "${glm_SOURCE_DIR}")
    target_compile_features(special_item_model_selftest PRIVATE cxx_std_23)
    add_test(NAME special_item_model_selftest COMMAND special_item_model_selftest)

    add_executable(builtin_camera_presets_selftest tests/builtin_camera_presets_selftest.cpp)
    target_include_directories(builtin_camera_presets_selftest PRIVATE src)
    target_compile_features(builtin_camera_presets_selftest PRIVATE cxx_std_23)
    add_test(NAME builtin_camera_presets_selftest COMMAND builtin_camera_presets_selftest)

    add_executable(creative_catalog_order_smoke tests/creative_catalog_order_smoke.cpp)
    target_include_directories(creative_catalog_order_smoke PRIVATE src)
    target_compile_features(creative_catalog_order_smoke PRIVATE cxx_std_23)
    add_test(NAME creative_catalog_order_smoke COMMAND creative_catalog_order_smoke)
    add_executable(creative_catalog_selftest tests/creative_catalog_selftest.cpp)
    target_include_directories(creative_catalog_selftest PRIVATE src)
    target_compile_features(creative_catalog_selftest PRIVATE cxx_std_23)
    add_test(NAME creative_catalog_selftest COMMAND creative_catalog_selftest)
    add_executable(recipe_unlocks_selftest tests/recipe_unlocks_selftest.cpp)
    target_include_directories(recipe_unlocks_selftest PRIVATE src)
    target_compile_features(recipe_unlocks_selftest PRIVATE cxx_std_23)
    add_test(NAME recipe_unlocks_selftest COMMAND recipe_unlocks_selftest)
    add_executable(bridge2193_selftest tests/bridge2193_selftest.cpp)
    target_link_libraries(bridge2193_selftest PRIVATE perlin_protocol)
    add_test(NAME bridge2193_selftest COMMAND bridge2193_selftest)

    add_executable(sound_packets_wire_selftest tests/sound_packets_wire_selftest.cpp)
    target_link_libraries(sound_packets_wire_selftest PRIVATE perlin_protocol)
    add_test(NAME sound_packets_wire_selftest COMMAND sound_packets_wire_selftest)

    add_executable(camera_wire_selftest tests/camera_wire_selftest.cpp)
    target_link_libraries(camera_wire_selftest PRIVATE perlin_protocol)
    add_test(NAME camera_wire_selftest COMMAND camera_wire_selftest)
    add_executable(camera_effects_selftest tests/camera_effects_selftest.cpp
        src/client/systems/camera/CameraEffects.cpp)
    target_include_directories(camera_effects_selftest PRIVATE src "${glm_SOURCE_DIR}")
    target_compile_features(camera_effects_selftest PRIVATE cxx_std_23)
    add_test(NAME camera_effects_selftest COMMAND camera_effects_selftest)
    add_test(NAME protocol_audit_selftest
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/protocol_audit_selftest.py")

    add_executable(touch_input_selftest tests/touch_input_selftest.cpp
        src/client/systems/input/TouchControls.cpp src/client/systems/input/Input.cpp
        src/client/systems/bindings/Keys.cpp src/client/systems/bindings/KeyMapping.cpp)
    target_include_directories(touch_input_selftest PRIVATE src "${concurrentqueue_SOURCE_DIR}")
    target_compile_features(touch_input_selftest PRIVATE cxx_std_23)
    add_test(NAME touch_input_selftest COMMAND touch_input_selftest)
    add_executable(input_selftest
        tests/input_selftest.cpp
        src/client/systems/bindings/Keys.cpp
        src/client/systems/bindings/KeyMapping.cpp
        src/client/systems/renderer/Environment.cpp
        src/client/systems/renderer/Fog.cpp
        src/client/systems/gfx/Lightmap.cpp
        src/client/systems/gfx/SkyGeometry.cpp)
    target_include_directories(input_selftest PRIVATE src "${glm_SOURCE_DIR}")
    add_test(NAME input_selftest COMMAND input_selftest)
    add_executable(bedrock_lighting_selftest tests/bedrock_lighting_selftest.cpp
        src/client/systems/gfx/BedrockLighting.cpp)
    target_include_directories(bedrock_lighting_selftest PRIVATE
        src "${glm_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_compile_features(bedrock_lighting_selftest PRIVATE cxx_std_23)
    add_test(NAME bedrock_lighting_selftest COMMAND bedrock_lighting_selftest)
    add_executable(input_press_selftest
        tests/input_press_selftest.cpp
        src/client/systems/input/Input.cpp
        src/client/systems/input/InputManager.cpp
        src/client/systems/bindings/Keys.cpp
        src/client/systems/bindings/KeyMapping.cpp
        src/client/systems/config/Options.cpp
        src/util/Json.cpp
        src/util/Resources.cpp
        src/util/Paths.cpp)
    target_include_directories(input_press_selftest PRIVATE src "${concurrentqueue_SOURCE_DIR}")
    target_link_libraries(input_press_selftest PRIVATE glaze::glaze Threads::Threads SDL3::SDL3)
    target_compile_features(input_press_selftest PRIVATE cxx_std_23)
    add_test(NAME input_press_selftest COMMAND input_press_selftest)

    add_executable(physics_selftest
        tests/physics_selftest.cpp
        src/world/movement/PlayerPhysics.cpp)
    target_include_directories(physics_selftest PRIVATE src)
    target_compile_features(physics_selftest PRIVATE cxx_std_23)
    add_test(NAME physics_selftest COMMAND physics_selftest)
    add_executable(player_correction_offset_selftest tests/player_correction_offset_selftest.cpp)
    target_include_directories(player_correction_offset_selftest PRIVATE src "${glm_SOURCE_DIR}")
    target_compile_features(player_correction_offset_selftest PRIVATE cxx_std_23)
    add_test(NAME player_correction_offset_selftest COMMAND player_correction_offset_selftest)


    add_executable(bds_numeric_selftest tests/bds_numeric_selftest.cpp)
    target_include_directories(bds_numeric_selftest PRIVATE src)
    target_compile_features(bds_numeric_selftest PRIVATE cxx_std_23)
    add_test(NAME bds_numeric_selftest COMMAND bds_numeric_selftest
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bds_numeric.txt"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bds_sine.bin")

    add_executable(bds_collision_selftest tests/bds_collision_selftest.cpp)
    target_include_directories(bds_collision_selftest PRIVATE src)
    target_compile_features(bds_collision_selftest PRIVATE cxx_std_23)
    add_test(NAME bds_collision_selftest COMMAND bds_collision_selftest
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bds_collision.txt"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bds_step.txt"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bds_broadphase.txt")

    add_executable(bds_vertical_selftest tests/bds_vertical_selftest.cpp)
    target_include_directories(bds_vertical_selftest PRIVATE src)
    target_compile_features(bds_vertical_selftest PRIVATE cxx_std_23)
    add_test(NAME bds_vertical_selftest COMMAND bds_vertical_selftest
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bds_vertical.txt")

    add_executable(bds_water_drag_selftest tests/bds_water_drag_selftest.cpp)
    target_include_directories(bds_water_drag_selftest PRIVATE src)
    target_compile_features(bds_water_drag_selftest PRIVATE cxx_std_23)
    add_test(NAME bds_water_drag_selftest COMMAND bds_water_drag_selftest
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bds_water_drag.txt"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bds_water_acceleration.txt")

    add_executable(bds_movement_effects_selftest tests/bds_movement_effects_selftest.cpp)
    target_include_directories(bds_movement_effects_selftest PRIVATE src)
    target_compile_features(bds_movement_effects_selftest PRIVATE cxx_std_23)
    add_test(NAME bds_movement_effects_selftest COMMAND bds_movement_effects_selftest
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bds_movement_effects.txt")

    add_executable(bds_gliding_selftest tests/bds_gliding_selftest.cpp)
    target_include_directories(bds_gliding_selftest PRIVATE src)
    target_compile_features(bds_gliding_selftest PRIVATE cxx_std_23)
    add_test(NAME bds_gliding_selftest COMMAND bds_gliding_selftest
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bds_rotation.txt"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bds_gliding.txt")

    add_executable(bds_gliding_trace_selftest tests/bds_gliding_trace_selftest.cpp
        src/world/movement/PlayerPhysics.cpp)
    target_include_directories(bds_gliding_trace_selftest PRIVATE src)
    target_compile_features(bds_gliding_trace_selftest PRIVATE cxx_std_23)
    add_test(NAME bds_gliding_trace_selftest COMMAND bds_gliding_trace_selftest
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bds_gliding_sequence.txt")

    add_executable(bds_trig_selftest tests/bds_trig_selftest.cpp)
    target_include_directories(bds_trig_selftest PRIVATE src)
    target_compile_features(bds_trig_selftest PRIVATE cxx_std_23)
    add_test(NAME bds_trig_selftest COMMAND bds_trig_selftest
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bds_trig.txt"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bds_relative_movement.txt")

    add_executable(bds_finalization_selftest tests/bds_finalization_selftest.cpp)
    target_include_directories(bds_finalization_selftest PRIVATE src)
    target_compile_features(bds_finalization_selftest PRIVATE cxx_std_23)
    add_test(NAME bds_finalization_selftest COMMAND bds_finalization_selftest
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bds_finalization.txt")

    add_executable(bds_landing_selftest tests/bds_landing_selftest.cpp)
    target_include_directories(bds_landing_selftest PRIVATE src)
    target_compile_features(bds_landing_selftest PRIVATE cxx_std_23)
    add_test(NAME bds_landing_selftest COMMAND bds_landing_selftest
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bds_landing.txt")

    add_executable(bds_support_selftest tests/bds_support_selftest.cpp)
    target_include_directories(bds_support_selftest PRIVATE src)
    target_compile_features(bds_support_selftest PRIVATE cxx_std_23)
    add_test(NAME bds_support_selftest COMMAND bds_support_selftest
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bds_support.txt")

    add_executable(bds_world_collision_selftest tests/bds_world_collision_selftest.cpp)
    target_include_directories(bds_world_collision_selftest PRIVATE src)
    target_compile_features(bds_world_collision_selftest PRIVATE cxx_std_23)
    add_test(NAME bds_world_collision_selftest COMMAND bds_world_collision_selftest
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bds_unavailable_chunks.txt")

    add_executable(bds_terrain_query_selftest tests/bds_terrain_query_selftest.cpp)
    target_include_directories(bds_terrain_query_selftest PRIVATE src)
    target_compile_features(bds_terrain_query_selftest PRIVATE cxx_std_23)
    add_test(NAME bds_terrain_query_selftest COMMAND bds_terrain_query_selftest
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bds_terrain_query.txt")

    add_executable(bds_block_geometry_selftest tests/bds_block_geometry_selftest.cpp)
    target_include_directories(bds_block_geometry_selftest PRIVATE src)
    target_compile_features(bds_block_geometry_selftest PRIVATE cxx_std_23)
    add_test(NAME bds_block_geometry_selftest COMMAND bds_block_geometry_selftest
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bds_block_geometry.txt")

    add_executable(voxel_shapes_selftest tests/voxel_shapes_selftest.cpp src/world/movement/VoxelShapes.cpp)
    target_include_directories(voxel_shapes_selftest PRIVATE src)
    target_link_libraries(voxel_shapes_selftest PRIVATE perlin_protocol)
    add_test(NAME voxel_shapes_selftest COMMAND voxel_shapes_selftest)

    add_executable(bamboo_shape_selftest tests/bamboo_shape_selftest.cpp)
    target_include_directories(bamboo_shape_selftest PRIVATE src)
    target_compile_features(bamboo_shape_selftest PRIVATE cxx_std_23)
    add_test(NAME bamboo_shape_selftest COMMAND bamboo_shape_selftest)

    add_executable(bds_block_offset_selftest tests/bds_block_offset_selftest.cpp)
    target_include_directories(bds_block_offset_selftest PRIVATE src)
    target_compile_features(bds_block_offset_selftest PRIVATE cxx_std_23)
    add_test(NAME bds_block_offset_selftest COMMAND bds_block_offset_selftest
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bds_block_offset.txt")

    add_executable(block_offset_definition_selftest tests/block_offset_definition_selftest.cpp
        src/client/systems/resources/BlockOffsetDefinition.cpp src/client/systems/resources/ServerBlocks.cpp
        src/util/JsonValue.cpp)
    target_include_directories(block_offset_definition_selftest PRIVATE src)
    target_compile_features(block_offset_definition_selftest PRIVATE cxx_std_23)
    add_test(NAME block_offset_definition_selftest COMMAND block_offset_definition_selftest
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bds_block_offset.txt")

    add_executable(bds_collision_cache_selftest tests/bds_collision_cache_selftest.cpp)
    target_include_directories(bds_collision_cache_selftest PRIVATE src)
    target_compile_features(bds_collision_cache_selftest PRIVATE cxx_std_23)
    add_test(NAME bds_collision_cache_selftest COMMAND bds_collision_cache_selftest
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bds_collision_cache.txt")

    add_executable(bds_cache_difference_selftest tests/bds_cache_difference_selftest.cpp)
    target_include_directories(bds_cache_difference_selftest PRIVATE src)
    target_compile_features(bds_cache_difference_selftest PRIVATE cxx_std_23)
    add_test(NAME bds_cache_difference_selftest COMMAND bds_cache_difference_selftest
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bds_cache_difference.txt")

    add_executable(bds_cache_refresh_selftest tests/bds_cache_refresh_selftest.cpp)
    target_include_directories(bds_cache_refresh_selftest PRIVATE src)
    target_compile_features(bds_cache_refresh_selftest PRIVATE cxx_std_23)
    add_test(NAME bds_cache_refresh_selftest COMMAND bds_cache_refresh_selftest
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bds_cache_refresh.txt")

    add_executable(bds_cache_refresh_records_selftest tests/bds_cache_refresh_records_selftest.cpp)
    target_include_directories(bds_cache_refresh_records_selftest PRIVATE src)
    target_compile_features(bds_cache_refresh_records_selftest PRIVATE cxx_std_23)
    add_test(NAME bds_cache_refresh_records_selftest COMMAND bds_cache_refresh_records_selftest
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bds_cache_refresh_records.txt")

    add_executable(bds_block_slowdown_selftest tests/bds_block_slowdown_selftest.cpp)
    target_include_directories(bds_block_slowdown_selftest PRIVATE src)
    target_compile_features(bds_block_slowdown_selftest PRIVATE cxx_std_23)
    add_test(NAME bds_block_slowdown_selftest COMMAND bds_block_slowdown_selftest
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bds_block_slowdown.txt")

    add_executable(bds_sneak_selftest tests/bds_sneak_selftest.cpp)
    target_include_directories(bds_sneak_selftest PRIVATE src)
    target_compile_features(bds_sneak_selftest PRIVATE cxx_std_23)
    add_test(NAME bds_sneak_selftest COMMAND bds_sneak_selftest
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bds_sneak.txt")

    add_executable(bds_inside_query_selftest tests/bds_inside_query_selftest.cpp)
    target_include_directories(bds_inside_query_selftest PRIVATE src)
    target_compile_features(bds_inside_query_selftest PRIVATE cxx_std_23)
    add_test(NAME bds_inside_query_selftest COMMAND bds_inside_query_selftest
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bds_inside_query.txt")

    add_executable(bds_jump_selftest tests/bds_jump_selftest.cpp)
    target_include_directories(bds_jump_selftest PRIVATE src)
    target_compile_features(bds_jump_selftest PRIVATE cxx_std_23)
    add_test(NAME bds_jump_selftest COMMAND bds_jump_selftest
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bds_jump.txt")

    add_executable(bds_jump_requests_selftest tests/bds_jump_requests_selftest.cpp)
    target_include_directories(bds_jump_requests_selftest PRIVATE src)
    target_compile_features(bds_jump_requests_selftest PRIVATE cxx_std_23)
    add_test(NAME bds_jump_requests_selftest COMMAND bds_jump_requests_selftest
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bds_jump_requests.txt")

    add_executable(bds_jump_predicate_selftest tests/bds_jump_predicate_selftest.cpp)
    target_include_directories(bds_jump_predicate_selftest PRIVATE src)
    target_compile_features(bds_jump_predicate_selftest PRIVATE cxx_std_23)
    add_test(NAME bds_jump_predicate_selftest COMMAND bds_jump_predicate_selftest
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bds_jump_predicate.txt")

    add_executable(bds_honey_selftest tests/bds_honey_selftest.cpp)
    target_include_directories(bds_honey_selftest PRIVATE src)
    target_compile_features(bds_honey_selftest PRIVATE cxx_std_23)
    add_test(NAME bds_honey_selftest COMMAND bds_honey_selftest
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bds_honey.txt")

    add_executable(bds_sprint_trace_selftest tests/bds_sprint_trace_selftest.cpp)
    target_include_directories(bds_sprint_trace_selftest PRIVATE src)
    target_compile_features(bds_sprint_trace_selftest PRIVATE cxx_std_23)
    add_test(NAME bds_sprint_trace_selftest COMMAND bds_sprint_trace_selftest
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bedsim_sprint_jumps.txt")

    add_executable(bds_fluid_state_selftest tests/bds_fluid_state_selftest.cpp)
    target_include_directories(bds_fluid_state_selftest PRIVATE src)
    target_compile_features(bds_fluid_state_selftest PRIVATE cxx_std_23)
    add_test(NAME bds_fluid_state_selftest COMMAND bds_fluid_state_selftest
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bds_fluid_state.txt")

    add_executable(bds_liquid_cells_selftest tests/bds_liquid_cells_selftest.cpp)
    target_include_directories(bds_liquid_cells_selftest PRIVATE src)
    target_compile_features(bds_liquid_cells_selftest PRIVATE cxx_std_23)
    add_test(NAME bds_liquid_cells_selftest COMMAND bds_liquid_cells_selftest
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bds_liquid_cells.txt")

    add_executable(bedsim_trace_selftest
        tests/bedsim_trace_selftest.cpp
        src/world/movement/PlayerPhysics.cpp)
    target_include_directories(bedsim_trace_selftest PRIVATE src)
    target_compile_features(bedsim_trace_selftest PRIVATE cxx_std_23)
    add_test(NAME bedsim_trace_selftest COMMAND bedsim_trace_selftest "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/bedsim_traces.txt")

    add_executable(panorama_selftest tests/panorama_selftest.cpp src/client/ui/TitlePanorama.cpp)
    target_include_directories(panorama_selftest PRIVATE src)
    target_compile_features(panorama_selftest PRIVATE cxx_std_23)
    add_test(NAME panorama_selftest COMMAND panorama_selftest)


    add_executable(trace_diff
        tests/trace_diff.cpp
        src/world/movement/PlayerPhysics.cpp)
    target_include_directories(trace_diff PRIVATE src)
    target_compile_features(trace_diff PRIVATE cxx_std_23)

    add_executable(damage_selftest tests/damage_selftest.cpp)
    target_include_directories(damage_selftest PRIVATE src "${glm_SOURCE_DIR}")
    target_compile_features(damage_selftest PRIVATE cxx_std_23)
    add_test(NAME damage_selftest COMMAND damage_selftest)

    add_executable(models_selftest tests/models_selftest.cpp src/client/systems/blocks/BlockModels.cpp)
    target_include_directories(models_selftest PRIVATE src)
    target_compile_features(models_selftest PRIVATE cxx_std_23)
    add_test(NAME models_selftest COMMAND models_selftest "${CMAKE_CURRENT_SOURCE_DIR}/resources/data/blocks/block_models.bin")

    # Texture-only targets must not pull in world collision/physics translation units.
    # Mesher tests add those dependencies explicitly below.
    set(TEXTURE_TEST_SOURCES
        src/client/systems/blocks/BiomeTints.cpp
        src/client/systems/blocks/BlockGeometry.cpp
        src/client/systems/blocks/BlockLibrary.cpp
        src/client/systems/blocks/BlockModels.cpp
        src/client/systems/blocks/BlockUse.cpp
        src/client/systems/resources/TextureLoader.cpp
        src/client/systems/resources/TexturePack.cpp
        src/client/systems/resources/JavaPack.cpp)
    add_executable(texture_selftest
        tests/texture_selftest.cpp ${TEXTURE_TEST_SOURCES}
        src/client/systems/config/Options.cpp src/client/systems/bindings/KeyMapping.cpp
        src/util/Json.cpp src/util/Paths.cpp
        src/world/level/block/BlockPalette.cpp src/util/Resources.cpp
        src/client/systems/resources/ServerPackRegistry.cpp src/client/systems/resources/ServerBlocks.cpp src/util/JsonValue.cpp)
    target_include_directories(texture_selftest PRIVATE src "${stb_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_link_libraries(texture_selftest PRIVATE glaze::glaze miniz Threads::Threads SDL3::SDL3)
    target_compile_features(texture_selftest PRIVATE cxx_std_23)
    add_test(NAME texture_pack_selftest COMMAND texture_selftest --pack-only)
    if(PERLIN_TEXTURE_TEST_ASSETS)
        add_test(NAME texture_selftest COMMAND texture_selftest "${PERLIN_TEXTURE_TEST_ASSETS}")
    endif()

    find_package(Python3 QUIET COMPONENTS Interpreter)
    add_executable(block_library_dump
        tests/block_library_dump.cpp ${TEXTURE_TEST_SOURCES}
        src/client/systems/config/Options.cpp src/client/systems/bindings/KeyMapping.cpp
        src/util/Json.cpp src/util/Paths.cpp
        src/world/level/block/BlockPalette.cpp src/util/Resources.cpp
        src/client/systems/resources/ServerPackRegistry.cpp src/client/systems/resources/ServerBlocks.cpp src/util/JsonValue.cpp)
    target_include_directories(block_library_dump PRIVATE src "${stb_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_link_libraries(block_library_dump PRIVATE glaze::glaze miniz Threads::Threads SDL3::SDL3)
    target_compile_features(block_library_dump PRIVATE cxx_std_23)
    if(Python3_FOUND)
        add_test(NAME block_library_golden
            COMMAND ${Python3_EXECUTABLE} -I "${CMAKE_SOURCE_DIR}/tests/block_library_golden.py"
                    $<TARGET_FILE:block_library_dump> "${CMAKE_SOURCE_DIR}/tests/block_library_golden.json")
        add_test(NAME liquid_rendering_selftest
            COMMAND ${Python3_EXECUTABLE} -I "${CMAKE_SOURCE_DIR}/tests/block_library_golden.py"
                    $<TARGET_FILE:block_library_dump> --liquids)
    endif()

    # The chunk mesher on its own (tools/mesh_bench.cpp): mesh time, a checksum of the vertices, partial
    # rebuilds against full ones, and the merged faces checked point by point against the unmerged ones.
    function(perlin_add_mesher_test target)
        add_executable(${target}
            ${ARGN} ${TEXTURE_TEST_SOURCES}
            src/client/systems/renderer/chunk/ChunkMesher.cpp src/client/systems/gfx/Tessellator.cpp
            src/client/systems/config/Options.cpp src/client/systems/bindings/KeyMapping.cpp src/client/systems/bindings/Keys.cpp
            src/util/Json.cpp src/util/Paths.cpp
            src/world/level/block/BlockPalette.cpp src/util/Resources.cpp
            src/client/systems/resources/ServerPackRegistry.cpp src/client/systems/resources/ServerBlocks.cpp src/util/JsonValue.cpp
            src/client/systems/blocks/BlockCollision.cpp src/world/movement/VoxelShapes.cpp src/world/movement/PlayerPhysics.cpp
            src/client/systems/resources/BlockBoxDefinition.cpp src/client/systems/resources/BlockOffsetDefinition.cpp
            src/world/level/Level.cpp src/world/level/chunk/ChunkCodec.cpp
            src/world/level/lighting/LightRegistry.cpp src/world/level/lighting/ChunkLighting.cpp
            src/world/level/lighting/LightStore.cpp)
        target_include_directories(${target} PRIVATE src "${stb_SOURCE_DIR}" "${glm_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/generated")
        target_link_libraries(${target} PRIVATE perlin_protocol glaze::glaze miniz Threads::Threads SDL3::SDL3)
        target_compile_features(${target} PRIVATE cxx_std_23)
    endfunction()
    perlin_add_mesher_test(perlin_meshbench tools/mesh_bench.cpp src/client/systems/renderer/chunk/MeshBench.cpp)
    add_test(NAME mesh_exactness COMMAND perlin_meshbench 2 1 WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
    set_tests_properties(mesh_exactness PROPERTIES PASS_REGULAR_EXPRESSION "RESULT mesh=" FAIL_REGULAR_EXPRESSION "FAIL")
    perlin_add_mesher_test(grass_biome_selftest tests/grass_biome_selftest.cpp)
    add_test(NAME grass_biome_selftest COMMAND grass_biome_selftest)
    perlin_add_mesher_test(ground_fire_mesh_selftest tests/ground_fire_mesh_selftest.cpp)
    add_test(NAME ground_fire_mesh_selftest COMMAND ground_fire_mesh_selftest)
    perlin_add_mesher_test(bedrock_terrain_lighting_selftest tests/bedrock_terrain_lighting_selftest.cpp)
    add_test(NAME bedrock_terrain_lighting_selftest COMMAND bedrock_terrain_lighting_selftest)
    if(Python3_FOUND)
        perlin_add_mesher_test(liquid_mesh_selftest tests/liquid_mesh_selftest.cpp)
        add_test(NAME liquid_mesh_selftest
            COMMAND ${Python3_EXECUTABLE} -I "${CMAKE_SOURCE_DIR}/tests/block_library_golden.py"
                    $<TARGET_FILE:liquid_mesh_selftest> --liquids)
    endif()
    set_property(TEST grass_biome_selftest APPEND PROPERTY ENVIRONMENT_MODIFICATION
        "PERLIN_DATA_DIR=set:${CMAKE_CURRENT_BINARY_DIR}/grass_biome_test_data")

    add_executable(javapack_selftest
        tests/javapack_selftest.cpp src/client/systems/resources/JavaPack.cpp src/client/systems/resources/TexturePack.cpp
        src/client/systems/resources/TextureLoader.cpp src/util/Json.cpp)
    target_include_directories(javapack_selftest PRIVATE src "${stb_SOURCE_DIR}")
    target_link_libraries(javapack_selftest PRIVATE glaze::glaze miniz Threads::Threads)
    target_compile_features(javapack_selftest PRIVATE cxx_std_23)
    add_test(NAME javapack_selftest COMMAND javapack_selftest)

    add_executable(java_grass_pack_selftest
        tests/java_grass_pack_selftest.cpp src/client/systems/resources/JavaPack.cpp)
    target_include_directories(java_grass_pack_selftest PRIVATE src)
    target_compile_features(java_grass_pack_selftest PRIVATE cxx_std_23)
    add_test(NAME java_grass_pack_selftest COMMAND java_grass_pack_selftest)

    add_executable(auth_selftest
        tests/auth_selftest.cpp
        src/network/XboxAuth.cpp src/network/XboxRelyingParties.cpp src/network/TokenStore.cpp src/network/AtomicFile.cpp src/network/SecretVault.cpp src/network/vault/DpapiVault.cpp src/network/vault/KeychainVault.cpp src/network/vault/LibsecretVault.cpp src/network/vault/KeystoreVault.cpp src/network/LoginBuilder.cpp src/network/ClientIdentity.cpp src/network/Http.cpp src/network/CaBundle.cpp src/network/PacketCipher.cpp src/network/PacketCipherHandshake.cpp
        src/client/systems/resources/SkinLoader.cpp src/client/systems/resources/TextureLoader.cpp src/util/Json.cpp)
    target_include_directories(auth_selftest PRIVATE src "${stb_SOURCE_DIR}" "${httplib_SOURCE_DIR}")
    target_compile_definitions(auth_selftest PRIVATE CPPHTTPLIB_OPENSSL_SUPPORT OPENSSL_SUPPRESS_DEPRECATED)
    target_link_libraries(auth_selftest PRIVATE glaze::glaze miniz OpenSSL::SSL OpenSSL::Crypto Threads::Threads ${CMAKE_DL_LIBS})
    if(WIN32)
        target_link_libraries(auth_selftest PRIVATE ws2_32 crypt32 winhttp)
    elseif(APPLE)
        target_link_libraries(auth_selftest PRIVATE "-framework Security" "-framework CoreFoundation")
        target_compile_definitions(auth_selftest PRIVATE CPPHTTPLIB_USE_CERTS_FROM_MACOSX_KEYCHAIN)
    endif()
    target_compile_features(auth_selftest PRIVATE cxx_std_23)
    add_test(NAME auth_selftest COMMAND auth_selftest)

    add_executable(token_store_selftest
        tests/token_store_selftest.cpp src/network/TokenStore.cpp src/network/AtomicFile.cpp src/network/SecretVault.cpp src/network/vault/DpapiVault.cpp src/network/vault/KeychainVault.cpp src/network/vault/LibsecretVault.cpp src/network/vault/KeystoreVault.cpp src/util/Json.cpp)
    target_include_directories(token_store_selftest PRIVATE src)
    target_link_libraries(token_store_selftest PRIVATE glaze::glaze OpenSSL::Crypto Threads::Threads ${CMAKE_DL_LIBS})
    if(WIN32)
        target_link_libraries(token_store_selftest PRIVATE crypt32)
    elseif(APPLE)
        target_link_libraries(token_store_selftest PRIVATE "-framework Security" "-framework CoreFoundation")
    endif()
    target_compile_features(token_store_selftest PRIVATE cxx_std_23)
    add_test(NAME token_store_selftest COMMAND token_store_selftest)

    add_executable(pack_download_retry_selftest tests/pack_download_retry_selftest.cpp
        src/client/systems/multiplayer/PackDownloader.cpp)
    target_link_libraries(pack_download_retry_selftest PRIVATE perlin_protocol OpenSSL::Crypto)
    target_compile_features(pack_download_retry_selftest PRIVATE cxx_std_23)
    add_test(NAME pack_download_retry_selftest COMMAND pack_download_retry_selftest)

    add_executable(network_latency_selftest tests/network_latency_selftest.cpp)
    target_include_directories(network_latency_selftest PRIVATE src)
    target_link_libraries(network_latency_selftest PRIVATE Threads::Threads)
    target_compile_features(network_latency_selftest PRIVATE cxx_std_23)
    add_test(NAME network_latency_selftest COMMAND network_latency_selftest)

    add_executable(batch_codec_selftest tests/batch_codec_selftest.cpp
        src/network/BatchCodec.cpp src/network/PacketCipher.cpp)
    target_include_directories(batch_codec_selftest PRIVATE src)
    target_link_libraries(batch_codec_selftest PRIVATE miniz OpenSSL::Crypto Threads::Threads)
    target_compile_features(batch_codec_selftest PRIVATE cxx_std_23)
    add_test(NAME batch_codec_selftest COMMAND batch_codec_selftest)

    add_executable(weather_visuals_selftest tests/weather_visuals_selftest.cpp)
    target_include_directories(weather_visuals_selftest PRIVATE src)
    target_compile_features(weather_visuals_selftest PRIVATE cxx_std_23)
    add_test(NAME weather_visuals_selftest COMMAND weather_visuals_selftest)
    add_test(NAME weather_shader_selftest COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/weather_shader_selftest.py")

    add_executable(client_control_selftest tests/client_control_selftest.cpp
        src/client/services/control/ClientControl.cpp src/client/systems/input/Input.cpp src/client/systems/input/InputManager.cpp
        src/client/systems/bindings/KeyMapping.cpp src/client/systems/bindings/Keys.cpp src/client/systems/config/Options.cpp src/util/Json.cpp src/util/Resources.cpp src/util/Paths.cpp)
    target_include_directories(client_control_selftest PRIVATE src "${httplib_SOURCE_DIR}" "${stb_SOURCE_DIR}"
        "${concurrentqueue_SOURCE_DIR}" "${glm_SOURCE_DIR}")
    target_link_libraries(client_control_selftest PRIVATE glaze::glaze Threads::Threads SDL3::SDL3)
    target_compile_features(client_control_selftest PRIVATE cxx_std_23)
    if(WIN32)
        target_link_libraries(client_control_selftest PRIVATE ws2_32 crypt32)
    endif()
    add_test(NAME client_control_selftest COMMAND client_control_selftest)
    add_executable(programmer_art_selftest tests/programmer_art_selftest.cpp
        src/client/systems/resources/ProgrammerArt.cpp src/util/JsonValue.cpp)
    target_include_directories(programmer_art_selftest PRIVATE src)
    target_compile_features(programmer_art_selftest PRIVATE cxx_std_23)
    target_link_libraries(programmer_art_selftest PRIVATE OpenSSL::Crypto)
    add_test(NAME programmer_art_selftest COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/programmer_art_fixture.py" "$<TARGET_FILE:programmer_art_selftest>")

    add_executable(clientassets_selftest tests/clientassets_selftest.cpp src/client/systems/resources/ClientAssets.cpp src/client/systems/resources/TextureLoader.cpp src/util/Json.cpp)
    target_include_directories(clientassets_selftest PRIVATE src "${stb_SOURCE_DIR}")
    target_link_libraries(clientassets_selftest PRIVATE glaze::glaze miniz)
    target_compile_features(clientassets_selftest PRIVATE cxx_std_23)
    add_test(NAME weather_assets_selftest COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/weather_assets_fixture.py" $<TARGET_FILE:clientassets_selftest>)

    add_executable(shaderpack_selftest tests/shaderpack_selftest.cpp src/client/systems/resources/ShaderPack.cpp src/util/JsonValue.cpp tests/BundledShaderStub.cpp)
    target_include_directories(shaderpack_selftest PRIVATE src)
    target_link_libraries(shaderpack_selftest PRIVATE miniz)
    target_compile_features(shaderpack_selftest PRIVATE cxx_std_23)
    add_test(NAME shaderpack_selftest COMMAND shaderpack_selftest)

    # storage image declarations: the statement-scoped search must agree with one regex over the whole text
    add_executable(glsl_image_decl_selftest tests/glsl_image_decl_selftest.cpp src/client/systems/javashaders/GlslTokens.cpp)
    target_include_directories(glsl_image_decl_selftest PRIVATE src)
    target_compile_features(glsl_image_decl_selftest PRIVATE cxx_std_23)
    add_test(NAME glsl_image_decl_selftest COMMAND glsl_image_decl_selftest)

    add_executable(plugin_lighting_selftest tests/plugin_lighting_selftest.cpp)
    target_include_directories(plugin_lighting_selftest PRIVATE src)
    target_compile_features(plugin_lighting_selftest PRIVATE cxx_std_23)
    add_test(NAME plugin_lighting_selftest COMMAND plugin_lighting_selftest)

    add_executable(light_selftest
        tests/light_selftest.cpp
        src/world/level/lighting/ChunkLighting.cpp
        src/world/level/lighting/LightRegistry.cpp
        src/util/Json.cpp
        src/world/level/Level.cpp
        src/world/level/block/BlockPalette.cpp src/util/Resources.cpp src/util/Paths.cpp)
    target_include_directories(light_selftest PRIVATE src)
    target_link_libraries(light_selftest PRIVATE glaze::glaze Threads::Threads)
    target_compile_features(light_selftest PRIVATE cxx_std_23)
    add_test(NAME light_selftest COMMAND light_selftest)

    # the persistent light store must agree with a fresh ChunkLighting solve on every cell, across random
    # chunk arrival orders, block edits, unloads and reloads
    add_executable(light_store_selftest
        tests/light_store_selftest.cpp
        src/world/level/lighting/LightStore.cpp
        src/world/level/lighting/ChunkLighting.cpp
        src/world/level/lighting/LightRegistry.cpp
        src/util/Json.cpp
        src/world/level/Level.cpp
        src/world/level/block/BlockPalette.cpp src/util/Resources.cpp src/util/Paths.cpp)
    target_include_directories(light_store_selftest PRIVATE src)
    target_link_libraries(light_store_selftest PRIVATE glaze::glaze Threads::Threads)
    target_compile_features(light_store_selftest PRIVATE cxx_std_23)
    add_test(NAME light_store_selftest COMMAND light_store_selftest)

    add_executable(framegen_pacer_selftest tests/framegen_pacer_selftest.cpp src/client/systems/renderer/FrameGenPacer.cpp src/util/GamePerformance.cpp)
    target_include_directories(framegen_pacer_selftest PRIVATE src)
    target_compile_features(framegen_pacer_selftest PRIVATE cxx_std_23)
    target_link_libraries(framegen_pacer_selftest PRIVATE Threads::Threads)
    add_test(NAME framegen_pacer_selftest COMMAND framegen_pacer_selftest)
    add_test(NAME framegen_reprojection_selftest COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/framegen_reprojection_selftest.py")
    add_executable(pack_frame_work_selftest tests/pack_frame_work_selftest.cpp)
    target_include_directories(pack_frame_work_selftest PRIVATE src)
    target_compile_features(pack_frame_work_selftest PRIVATE cxx_std_23)
    add_test(NAME pack_frame_work_selftest COMMAND pack_frame_work_selftest)
    add_executable(legacy_world_selftest tests/legacy_world_selftest.cpp)
    target_include_directories(legacy_world_selftest PRIVATE src)
    target_compile_features(legacy_world_selftest PRIVATE cxx_std_23)
    add_test(NAME legacy_world_selftest COMMAND legacy_world_selftest)


    add_executable(surface_resize_selftest tests/surface_resize_selftest.cpp)
    target_include_directories(surface_resize_selftest PRIVATE src)
    target_compile_features(surface_resize_selftest PRIVATE cxx_std_23)
    add_test(NAME surface_resize_selftest COMMAND surface_resize_selftest)
    add_executable(android_surface_selftest tests/android_surface_selftest.cpp)
    target_include_directories(android_surface_selftest PRIVATE src)
    target_compile_features(android_surface_selftest PRIVATE cxx_std_23)
    add_test(NAME android_surface_selftest COMMAND android_surface_selftest)

    if(PERLIN_WASM3)
        set(PERLIN_MOD_RUNTIME_SOURCE ${PERLIN_API_HOST_WASM3_SOURCES})
    else()
        set(PERLIN_MOD_RUNTIME_SOURCE ${PERLIN_API_HOST_WASMEDGE_SOURCES})
    endif()
    file(GLOB PERLIN_MOD_MANAGER_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/mods/*.cpp")
    add_executable(mod_target_selftest tests/mod_target_selftest.cpp src/util/JsonValue.cpp)
    target_include_directories(mod_target_selftest PRIVATE src)
    target_compile_features(mod_target_selftest PRIVATE cxx_std_23)
    add_test(NAME mod_target_selftest COMMAND mod_target_selftest)
    add_executable(mod_selftest tests/mod_selftest.cpp ${PERLIN_MOD_MANAGER_SOURCES} ${PERLIN_MOD_RUNTIME_SOURCE}
        ${PERLIN_API_HOST_CORE_SOURCES} src/util/JsonValue.cpp)
    target_include_directories(mod_selftest PRIVATE src ${PERLIN_API_INCLUDE_DIRS})
    target_link_libraries(mod_selftest PRIVATE ${PERLIN_WASM_ENGINE} miniz Threads::Threads)
    target_compile_features(mod_selftest PRIVATE cxx_std_23)
    add_executable(mod_scope_test tests/mod_scope_test.cpp ${PERLIN_MOD_MANAGER_SOURCES} ${PERLIN_MOD_RUNTIME_SOURCE}
        ${PERLIN_API_HOST_CORE_SOURCES} src/util/JsonValue.cpp)
    target_include_directories(mod_scope_test PRIVATE src ${PERLIN_API_INCLUDE_DIRS})
    target_link_libraries(mod_scope_test PRIVATE ${PERLIN_WASM_ENGINE} miniz Threads::Threads)
    target_compile_features(mod_scope_test PRIVATE cxx_std_23)
    add_test(NAME mod_scope_test COMMAND mod_scope_test)
    set(PERLIN_TEST_PLUGINS "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/plugins")
    if(PERLIN_WASM3)
        add_test(NAME mod_selftest COMMAND mod_selftest
            "${PERLIN_TEST_PLUGINS}/hello32.wasm" "${PERLIN_TEST_PLUGINS}/loop_32.wasm")
    else()
        add_test(NAME mod_selftest COMMAND mod_selftest
            "${PERLIN_TEST_PLUGINS}/hello64.wasm" "${PERLIN_TEST_PLUGINS}/hello32.wasm"
            "${PERLIN_TEST_PLUGINS}/loop_64.wasm" "${PERLIN_TEST_PLUGINS}/loop_32.wasm")
    endif()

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
