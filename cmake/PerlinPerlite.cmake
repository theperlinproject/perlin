include_guard(GLOBAL)

set(PERLITE_SOURCE_DIR "" CACHE PATH "Local Perlite checkout to embed instead of fetching it")
set(PERLITE_TAG "main" CACHE STRING "Perlite revision fetched when PERLITE_SOURCE_DIR is empty")

set(PERLITE_EMBED ON CACHE BOOL "" FORCE)
set(PERLITE_BUILD_EXE OFF CACHE BOOL "" FORCE)
set(PERLITE_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(PERLITE_BUILD_TESTS OFF CACHE BOOL "" FORCE)
if(EMSCRIPTEN)
    set(PERLITE_NETHERNET OFF CACHE BOOL "" FORCE)
    set(PERLITE_LEVELDB OFF CACHE BOOL "" FORCE)
endif()

# When both source archives are extracted side by side, build the updated server directly.
if(NOT PERLITE_SOURCE_DIR AND EXISTS "${CMAKE_CURRENT_LIST_DIR}/../../perlite-main/include/perlite/perlite.h")
    set(PERLITE_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/../../perlite-main")
endif()
if(PERLITE_SOURCE_DIR)
    get_filename_component(_perlite_dir "${PERLITE_SOURCE_DIR}" ABSOLUTE)
    set(_perlite_source "${_perlite_dir}")
    add_subdirectory("${_perlite_dir}" "${CMAKE_BINARY_DIR}/_deps/perlite-build")
else()
    include(FetchContent)
    FetchContent_Declare(perlite
        GIT_REPOSITORY https://github.com/theperlinproject/perlite.git
        GIT_TAG ${PERLITE_TAG}
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(perlite)
    set(_perlite_source "${perlite_SOURCE_DIR}")
    if(PERLITE_TAG STREQUAL "main")
        message(WARNING "Perlite is tracking the moving 'main' branch; set PERLITE_TAG to a tag or commit for reproducible builds")
    endif()
endif()

unset(_native_contract)
if(EXISTS "${_perlite_source}/include/perlite/perlite.h")
    file(STRINGS "${_perlite_source}/include/perlite/perlite.h" _native_contract REGEX "^#define PERLITE_NATIVE_GAMEPLAY_AND_HOST_PLUGINS 1$")
endif()
if(NOT _native_contract)
    message(FATAL_ERROR "Perlin requires the updated BDS-independent Perlite with host-plugin support. Set PERLITE_SOURCE_DIR to its checkout or update PERLITE_TAG.")
endif()

file(STRINGS "${_perlite_source}/include/perlite/perlite.h" _pause_contract
     REGEX "^#define PERLITE_HAS_EMBEDDED_PAUSE 1$")
if(NOT _pause_contract)
    message(FATAL_ERROR "Perlin requires Perlite's embedded pause API. Update Perlite or set PERLITE_SOURCE_DIR to the updated checkout.")
endif()

# Keep Bedrock-format world storage on Xbox. Only LevelDB needs the
# compatibility include; do not weaken WINAPI_FAMILY_APP or edit CPM files.
if(PERLIN_UWP AND TARGET leveldb)
    target_compile_options(leveldb PRIVATE
        "$<$<COMPILE_LANGUAGE:CXX>:/FI${CMAKE_CURRENT_LIST_DIR}/../packaging/xbox/LevelDbAppFileApi.hpp>")
    target_link_libraries(leveldb windowsapp)
endif()

# ServerIdentity persists the NetherNet identity using the desktop CreateFileW
# spelling. Compile just this source against the AppContainer-safe adapter.
if(PERLIN_UWP AND TARGET perlite_objects)
    set(_identity "${_perlite_source}/src/network/nethernet/ServerIdentity.cpp")
    if(EXISTS "${_identity}")
        set_property(SOURCE "${_identity}" TARGET_DIRECTORY perlite_objects APPEND PROPERTY
            COMPILE_OPTIONS "/FI${CMAKE_CURRENT_LIST_DIR}/../packaging/xbox/PerliteAppFileApi.hpp")
    endif()
endif()

# Perlite requires its exact login protocol, including when rebuilding after a
# dependency update in an existing build directory.
set(_perlite_session "${_perlite_source}/src/network/session/SessionInternal.hpp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_perlite_session}")
file(STRINGS "${_perlite_session}" _perlite_protocol_line REGEX "kProtocol[ 	]*=[ 	]*[0-9]+")
file(STRINGS "${_perlite_session}" _perlite_version_line REGEX "kGameVersion[ 	]*=[ 	]*\"[0-9.]+\"")
string(REGEX MATCH "=[ 	]*([0-9]+)" _perlite_protocol_match "${_perlite_protocol_line}")
set(_perlite_protocol "${CMAKE_MATCH_1}")
string(REGEX MATCH "\"([0-9.]+)\"" _perlite_version_match "${_perlite_version_line}")
set(_perlite_version "${CMAKE_MATCH_1}")
if(NOT _perlite_protocol OR NOT _perlite_version)
    message(FATAL_ERROR "Could not read the embedded Perlite protocol and version from ${_perlite_session}")
endif()

set(_supported_protocols "${PERLIN_PROTOCOL_VERSION}")
foreach(_legacy IN LISTS PERLIN_PROTOCOL_LEGACY)
    string(REGEX MATCH "^[0-9]+" _legacy_protocol "${_legacy}")
    list(APPEND _supported_protocols "${_legacy_protocol}")
endforeach()
if(NOT _perlite_protocol IN_LIST _supported_protocols)
    message(FATAL_ERROR "Perlin has no codec for embedded Perlite protocol ${_perlite_protocol} (${_perlite_version})")
endif()

message(STATUS "Perlite speaks protocol ${_perlite_protocol} (${_perlite_version})")
set_property(SOURCE "${CMAKE_CURRENT_LIST_DIR}/../src/client/features/singleplayer/EmbeddedServer.cpp"
    APPEND PROPERTY COMPILE_DEFINITIONS
    "PERLIN_PERLITE_PROTOCOL=${_perlite_protocol}" "PERLIN_PERLITE_VERSION=\"${_perlite_version}\"")
