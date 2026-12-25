include_guard(GLOBAL)

set(PERLIN_API_SOURCE_DIR "" CACHE PATH "Local perlin-api checkout to build against instead of fetching it")
# The client serves revision 10. Later commits of perlin-api add operations that it does not have.
set(_perlin_sdk_revision "a68397425860443a0fd952d5a73820e948a82b5e")
set(PERLIN_API_TAG "${_perlin_sdk_revision}" CACHE STRING "perlin-api revision fetched when PERLIN_API_SOURCE_DIR is empty")

if(PERLIN_API_SOURCE_DIR)
    get_filename_component(perlin_api_SOURCE_DIR "${PERLIN_API_SOURCE_DIR}" ABSOLUTE)
else()
    include(FetchContent)

    if(PERLIN_API_TAG STREQUAL _perlin_sdk_revision)
        FetchContent_Declare(perlin_api
            URL "https://codeload.github.com/theperlinproject/perlin-api/tar.gz/${PERLIN_API_TAG}"
            URL_HASH SHA256=53087764e3643aa682f0e9113e6000513c3756d40a2614fe71024b1c17cdf921
            SOURCE_SUBDIR no-cmake-project)
    else()
        FetchContent_Declare(perlin_api
            GIT_REPOSITORY https://github.com/theperlinproject/perlin-api.git
            GIT_TAG ${PERLIN_API_TAG}
            GIT_SHALLOW TRUE
            SOURCE_SUBDIR no-cmake-project)
    endif()
    FetchContent_MakeAvailable(perlin_api)
    if(PERLIN_API_TAG STREQUAL "main")
        message(WARNING "perlin-api is tracking the moving 'main' branch; set PERLIN_API_TAG to a tag or commit for reproducible builds")
    endif()
endif()
message(STATUS "perlin-api: ${perlin_api_SOURCE_DIR}")
include("${perlin_api_SOURCE_DIR}/cmake/PerlinApi.cmake")

include("${CMAKE_CURRENT_LIST_DIR}/PerlinApiContract.cmake")
perlin_check_api_contract("${PERLIN_API_DIR}")
