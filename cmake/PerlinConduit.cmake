include_guard(GLOBAL)

if(NOT TARGET conduit::conduit)
    # Conduit is a separate upstream project, including its native UWP backend.
    # Prefer the matching source archive if the three trees were unpacked together.
    set(_local_default "")
    if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/../../conduit-main/CMakeLists.txt")
        get_filename_component(_local_default "${CMAKE_CURRENT_LIST_DIR}/../../conduit-main" ABSOLUTE)
    endif()
    set(PERLIN_CONDUIT_DIR "${_local_default}" CACHE PATH "Optional separate local Conduit checkout")
    unset(_local_default)
    set(_perlin_conduit_revision "9e93195074579fd6ccd52b1936299f394dc4e4d6")
    # An older build folder keeps the commit that was pinned then. Follow the pin unless another tag was chosen.
    if(PERLIN_CONDUIT_TAG STREQUAL PERLIN_CONDUIT_PINNED
            OR PERLIN_CONDUIT_TAG STREQUAL "b1a9baf232691263d12b4e3ec6fb2e987be7c264")
        unset(PERLIN_CONDUIT_TAG CACHE)
    endif()
    set(PERLIN_CONDUIT_PINNED "${_perlin_conduit_revision}" CACHE INTERNAL "The Conduit commit that Perlin pins")
    set(PERLIN_CONDUIT_TAG "${_perlin_conduit_revision}" CACHE STRING "Conduit Git commit, branch or tag")
    set(CONDUIT_BUILD_TESTS OFF CACHE BOOL "Build Conduit tests")
    set(CONDUIT_INSTALL OFF CACHE BOOL "Generate Conduit install target")
    if(PERLIN_CONDUIT_DIR)
        add_subdirectory("${PERLIN_CONDUIT_DIR}" "${CMAKE_BINARY_DIR}/_deps/conduit-build")
    else()
        include(FetchContent)
        set(_perlin_conduit_repository "https://github.com/theperlinproject/conduit.git")
        if(PERLIN_CONDUIT_TAG STREQUAL _perlin_conduit_revision)
            # A fresh clone can fetch the pinned commit from the source branch of the Conduit PR.
            set(_perlin_conduit_repository "https://github.com/NaySurGithub/conduit.git")
        endif()
        FetchContent_Declare(conduit
            GIT_REPOSITORY "${_perlin_conduit_repository}"
            GIT_TAG "${PERLIN_CONDUIT_TAG}")
        FetchContent_MakeAvailable(conduit)
        unset(_perlin_conduit_repository)
    endif()
    unset(_perlin_conduit_revision)
endif()

if(PERLIN_UWP)
    get_target_property(_perlin_conduit_features conduit::conduit INTERFACE_COMPILE_DEFINITIONS)
    if(NOT "CONDUIT_HAS_UWP=1" IN_LIST _perlin_conduit_features)
        message(FATAL_ERROR "Xbox requires Conduit with native WindowsStore support. Update the separate Conduit repository or select its UWP-capable commit with PERLIN_CONDUIT_TAG/PERLIN_CONDUIT_DIR.")
    endif()
    unset(_perlin_conduit_features)
endif()
