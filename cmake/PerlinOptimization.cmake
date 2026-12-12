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
        "${CMAKE_CURRENT_SOURCE_DIR}/src/world/movement/PlayerCollision.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/world/movement/VehiclePhysics.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/model/EntityMotion.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/model/ProjectileMotion.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/model/RayBox.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/LocalPlayer.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/PlayerCorrections.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/JavaMovement.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/BedrockMovement.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/shared/JavaSession.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/shared/packets/Dispatch.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/shared/PlayState.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/shared/PlayerSettings.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/shared/packets/Player.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/shared/packets/Entities.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/shared/packets/World.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/shared/packets/Interface.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/Session.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/1.8.9/Session.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/1.12.2/Session.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/1.12.2/Play.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/world/movement/java/1.20.1/Physics.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/world/movement/java/1.20.1/Pistons.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/network/java/1.20.1/Java1201.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/network/java/1.20.1/Java1201Traits.cpp"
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
        set_property(SOURCE ${PERLIN_ENTITY_RENDERER_SOURCES} APPEND PROPERTY COMPILE_OPTIONS -fno-lto)
    elseif(MSVC)
        set_property(SOURCE ${PERLIN_ENTITY_RENDERER_SOURCES} APPEND PROPERTY COMPILE_OPTIONS /GL-)
    endif()
endif()
