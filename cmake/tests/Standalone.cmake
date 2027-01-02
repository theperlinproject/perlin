enable_testing()
find_package(Threads REQUIRED)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(PERLIN_CONDUIT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../conduit-main" CACHE PATH "Local Conduit checkout")
# Only build the two CPU-only Conduit sources used for adapter and profile tests.
if(NOT EXISTS "${PERLIN_CONDUIT_DIR}/src/render_profile.cpp")
    FetchContent_Declare(perlin_core_conduit
        GIT_REPOSITORY https://github.com/theperlinproject/conduit.git
        GIT_TAG 3bb9cc884a7e15a4e99f017dc6e87f8f8b42eb8a
        SOURCE_SUBDIR headers_only)
    FetchContent_MakeAvailable(perlin_core_conduit)
    set(PERLIN_CONDUIT_DIR "${perlin_core_conduit_SOURCE_DIR}")
endif()
FetchContent_Declare(glm GIT_REPOSITORY https://github.com/g-truc/glm.git
    GIT_TAG 1.0.1 GIT_SHALLOW TRUE SOURCE_SUBDIR headers_only)
FetchContent_Declare(perlin_molang GIT_REPOSITORY https://github.com/theperlinproject/molang.git
    GIT_TAG main GIT_SHALLOW TRUE SOURCE_SUBDIR headers_only)
FetchContent_MakeAvailable(glm perlin_molang)
include_directories(src "${CMAKE_CURRENT_BINARY_DIR}/generated" "${glm_SOURCE_DIR}"
    "${perlin_molang_SOURCE_DIR}/include" "${PERLIN_CONDUIT_DIR}/include")
include(cmake/SineTable.cmake)
if(MSVC)
    add_compile_options(/fp:strict /bigobj /Gy)
    add_link_options(/OPT:REF)
else()
    add_compile_options(-ffp-contract=off -ffunction-sections -fdata-sections)
    if(APPLE)
        add_link_options(-Wl,-dead_strip)
    else()
        add_link_options(-Wl,--gc-sections)
    endif()
endif()

file(GLOB_RECURSE PERLIN_MOVEMENT_SYSTEM_SOURCES CONFIGURE_DEPENDS
    src/client/systems/actor/system/*.cpp src/client/systems/player/system/*.cpp)
add_library(perlin_standalone STATIC ${PERLIN_MOVEMENT_SYSTEM_SOURCES}
    "${PERLIN_CONDUIT_DIR}/src/core.cpp"
    "${PERLIN_CONDUIT_DIR}/src/render_profile.cpp"
    src/client/systems/actor/Emote.cpp
    src/client/systems/javashaders/FrameTracker.cpp
    src/client/systems/javashaders/Biomes.cpp
    src/client/systems/bindings/Keys.cpp
    src/client/systems/bindings/KeyMapping.cpp
    src/client/systems/diagnostics/Benchmark.cpp
    src/client/systems/diagnostics/BenchmarkDriver.cpp
    src/client/systems/gfx/Lightmap.cpp
    src/client/systems/gfx/SkyGeometry.cpp
    src/client/systems/actor/EntityMotion.cpp
    src/client/systems/actor/EntityTracker.cpp
    src/client/systems/actor/ProjectileMotion.cpp
    src/client/systems/actor/RayBox.cpp
    src/client/systems/multiplayer/session/VersionRules.cpp
    src/client/systems/player/DrivenVehicle.cpp
    src/client/systems/player/VehiclePose.cpp
    src/client/systems/renderer/Environment.cpp
    src/client/systems/renderer/Fog.cpp
    src/client/systems/renderer/gpu/device/GpuFeatures.cpp
    src/client/systems/renderer/gpu/device/SafeMode.cpp
    src/client/screen/ScreenManager.cpp
    src/util/GamePerformance.cpp
    src/util/Paths.cpp
    src/util/SystemInfo.cpp
    src/util/java/1.20.1/Java1201Traits.cpp
    src/world/movement/PlayerCollision.cpp
    src/world/movement/PlayerPhysics.cpp
    src/world/movement/java/1.20.1/Physics.cpp
    src/world/movement/java/1.20.1/Pistons.cpp)
target_compile_features(perlin_standalone PUBLIC cxx_std_23)
target_link_libraries(perlin_standalone PUBLIC EnTT::EnTT Threads::Threads)

set(PERLIN_TEST_LIBRARY perlin_standalone)
include(cmake/TestProgram.cmake)

file(GLOB PERLIN_STANDALONE_TESTS CONFIGURE_DEPENDS tests/movement/bedrock/*_selftest.cpp)
set(bedrock game_mode scoreboard_ranking status_effect subchunk_queue)
set(core device_tuner input scene_test)
set(entity actor_lerp actor_lifecycle damage entity_visibility parallel_snapshot projectile_motion
    skin_lifetime)
set(gpu gpu_features)
set(interface notification screen_manager)
set(mods mod_timing packet_capture)
set(movement bamboo_shape bedsim_trace block_breaking crawling flight gliding item_use java_movement physics
    player_correction_offset player_tick sneaking sprinting swimming vehicle_prediction version_rules)
set(renderer spectator_visibility streaming_memory beta_corner fog_transition frame_tracker atlas_grid cull_work_policy fps_v4 mesh_job_lease occlusion_stability pack_frame_work pack_hand
    pack_mip_validity pack_shadow_policy pack_stability pack_target_policy pack_terrain_color pack_visibility
    render_workers renderer_round11 renderer_round8 renderer_round9 streaming_pacer)
set(world world_icon)
foreach(area IN ITEMS bedrock core entity gpu interface mods movement renderer world)
    foreach(name IN LISTS ${area})
        list(APPEND PERLIN_STANDALONE_TESTS tests/${area}/${name}_selftest.cpp)
    endforeach()
endforeach()
perlin_test_executable(perlin_standalone_tests STRICT_MATH SOURCES ${PERLIN_STANDALONE_TESTS}
    tests/client/game_signals_selftest.cpp tests/renderer/BetaLightingTest.cpp
    tests/movement/physics/TestWorld.cpp tests/movement/physics/FluidAndFlight.cpp tests/movement/physics/WorldMovement.cpp)
target_compile_definitions(perlin_standalone_tests PRIVATE PERLIN_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
perlin_discover_tests(perlin_standalone_tests)

find_package(OpenSSL QUIET)
if(TARGET OpenSSL::Crypto)
    target_sources(perlin_standalone PRIVATE src/client/systems/multiplayer/DeviceProfile.cpp
        src/util/DeviceOs.cpp)
    target_link_libraries(perlin_standalone PUBLIC OpenSSL::Crypto)
    target_sources(perlin_standalone_tests PRIVATE tests/core/device_profile_selftest.cpp)
endif()
