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
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/actor/EntityMotion.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/actor/system/java/BoatRowingSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/actor/system/shared/DroppedItemSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/actor/system/bedrock/FallingSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/actor/system/bedrock/ProjectileSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/actor/system/shared/FallingMotion.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/actor/system/java/FallingSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/actor/system/java/VehicleDriftSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/actor/system/java/ProjectileSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/actor/system/shared/ProjectileFlight.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/actor/system/shared/InterpolationSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/actor/system/shared/SquishSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/actor/system/shared/StartTickSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/actor/ProjectileMotion.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/actor/RayBox.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/LocalPlayer.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/Riding.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/DrivenVehicle.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/VehiclePose.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/vehicle/Buoyancy.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/vehicle/BoatPaddleSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/vehicle/BoatFrictionSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/vehicle/BoatControlSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/vehicle/BoatMoveSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/vehicle/BoatGravitySystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/vehicle/BoatBuoyancySystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/vehicle/HorseJumpChargeSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/vehicle/HorseTurnSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/vehicle/HorseTravelInputSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/vehicle/HorseJumpActionSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/vehicle/HorseBuoyancySystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/PlayerCorrections.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/correction/AttributeCorrection.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/correction/EffectCorrection.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/correction/MovementFlagCorrection.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/correction/PositionCorrection.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/correction/Replay.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/correction/UpcomingUpdates.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/JavaMovement.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/java/HorseJumpSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/java/BoatSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/java/GlideSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/java/RestSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/java/SeatSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/java/SprintSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/java/PistonPush1201System.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/java/LidPush.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/java/MovementTick.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/session/World.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/java/AccelerationSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/java/BlockContactSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/java/BlockEscapeSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/java/CollisionSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/java/DragSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/java/FluidExitSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/java/GlideTravelSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/java/GravitySystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/java/JumpSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/java/LadderSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/java/LandingSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/java/LavaSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/java/MoveInputSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/java/PoseSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/java/StrideSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/java/WalkDistanceSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/java/WaterSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/BedrockMovement.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/decision/CameraSteeringSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/travel/AccelerationSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/travel/AirDragSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/travel/BlockSlowdownSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/travel/BubbleColumnSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/travel/ClimbingSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/travel/CollisionSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/travel/FlightTravelSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/travel/FluidContactSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/travel/FluidDragSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/travel/FootingSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/travel/GlideTravelSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/travel/GravitySystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/travel/HoneySystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/travel/InsideBlockSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/travel/JumpSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/travel/JumpTriggerSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/travel/LandingSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/travel/LevitationSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/travel/LiquidCurrentSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/travel/LiquidExitSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/decision/MoveInputSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/travel/MoveRequestSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/travel/MoveSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/travel/PoseSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/travel/ScaffoldingSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/travel/SneakEdgeSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/decision/SneakSpeedSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/travel/SpinAttackSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/travel/StepUpSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/travel/StickySurfaceSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/travel/SwimSteeringSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/travel/TravelIntentSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/travel/TravelStartSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/decision/WaterContactSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/travel/FreezingSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/decision/HeadInWaterSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/decision/ItemUseSlowdownSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/decision/LookHeightSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/decision/OpenAboveSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/decision/SprintIntentSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/player/system/bedrock/decision/SwimIntentSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/shared/packets/Dispatch.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/shared/PlayState.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/shared/packets/Player.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/shared/packets/Entities.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/shared/packets/World.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/shared/packets/Interface.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/Session.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/ProtocolRules.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/1.8.9/Session.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/1.8.9/Play.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/1.12.2/Session.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/1.12.2/Play.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/world/movement/java/InteractionRules.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/world/movement/java/1.20.1/Physics.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/world/movement/java/1.20.1/Pistons.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/network/java/1.20.1/Java1201.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/util/java/1.20.1/Java1201Traits.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/1.20.1/Session.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/1.20.1/JavaSession1201.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/1.20.1/JavaSession1201Play.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/1.20.1/JavaSession1201Send.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/1.20.1/JavaSession1201World.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/shared/InventoryActions.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/shared/PlayerActions.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/java/shared/WorldActions.cpp"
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
    # The mod dispatch and packet tables have more COFF sections than a regular object can hold.
    target_compile_options(Perlin PRIVATE /bigobj /W4 /permissive- /EHsc /Zc:__cplusplus)
    if(PERLIN_CLANG_CL_BUILD)
        target_compile_options(Perlin PRIVATE -Wno-unused-parameter -Wno-microsoft-cast -Wno-microsoft-enum-value
                               -Wno-language-extension-token -Wno-c++98-compat -Wno-pragma-pack)
    endif()
    if(NOT PERLIN_WINDOWS_FAST)
        target_compile_options(Perlin PRIVATE /Z7)
        target_link_options(Perlin PRIVATE /DEBUG /OPT:REF /OPT:ICF)
    endif()
    string(REGEX REPLACE "[/-]RTC1" "" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
    set_property(TARGET Perlin PROPERTY MSVC_RUNTIME_CHECKS "")
    if(NOT PERLIN_WINDOWS_FAST)
        file(GLOB_RECURSE PERLIN_HOT_SOURCES
            "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/renderer/chunk/*.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/multiplayer/*.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/network/*.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/world/*.cpp")
        # Keep the source-specific floating-point rules above when optimizing hot
        # Windows files. Replacing this property removed /fp:strict from physics.
        set_property(SOURCE ${PERLIN_HOT_SOURCES} APPEND PROPERTY COMPILE_OPTIONS /O2 /Ob2)
    endif()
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
    elseif(APPLE AND NOT PERLIN_IOS)
        target_link_options(Perlin PRIVATE "$<$<CONFIG:Release>:-Wl,-dead_strip>")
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
if(EMSCRIPTEN OR PERLIN_ANDROID_WITHOUT_LTO OR PERLIN_IOS)
    set(PERLIN_IPO OFF)
else()
    check_ipo_supported(RESULT PERLIN_IPO OUTPUT PERLIN_IPO_LOG)
endif()
if(PERLIN_IPO AND PERLIN_LTO)
    set_property(TARGET Perlin PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
    include("${CMAKE_CURRENT_LIST_DIR}/PerlinGnuLto.cmake")
    perlin_configure_gnu_lto(Perlin)
    set(PERLIN_THINLTO_CACHE_DIR "" CACHE PATH "Reuse the machine code of unchanged files between links (Clang only)")
    if(PERLIN_THINLTO_CACHE_DIR AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        file(TO_CMAKE_PATH "${PERLIN_THINLTO_CACHE_DIR}" PERLIN_THINLTO_CACHE_DIR)
        if(PERLIN_CLANG_CL_BUILD)
            target_link_options(Perlin PRIVATE "/lldltocache:${PERLIN_THINLTO_CACHE_DIR}"
                "/lldltocachepolicy:prune_interval=0s:cache_size_bytes=1500m")
        elseif(APPLE)
            target_link_options(Perlin PRIVATE "LINKER:-cache_path_lto,${PERLIN_THINLTO_CACHE_DIR}"
                "LINKER:-max_relative_cache_size_lto,1")
        else()
            target_link_options(Perlin PRIVATE "LINKER:--thinlto-cache-dir=${PERLIN_THINLTO_CACHE_DIR}")
        endif()
    endif()
    if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        set_property(SOURCE ${PERLIN_ENTITY_RENDERER_SOURCES} APPEND PROPERTY COMPILE_OPTIONS -fno-lto)
    elseif(MSVC)
        set_property(SOURCE ${PERLIN_ENTITY_RENDERER_SOURCES} APPEND PROPERTY COMPILE_OPTIONS /GL-)
    endif()
endif()
