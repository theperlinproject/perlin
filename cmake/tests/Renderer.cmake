add_executable(gpu_level_unload_selftest tests/gpu_context_test.cpp tests/gpu_context_stubs.cpp
    src/client/ui/Crosshair.cpp
    src/client/systems/gfx/Tessellator.cpp
    src/client/systems/gfx/SkyGeometry.cpp
    src/client/systems/gfx/MaterialDb.cpp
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
    src/client/ui/Crosshair.cpp
    src/client/systems/gfx/Tessellator.cpp
    src/client/systems/gfx/SkyGeometry.cpp
    src/client/systems/gfx/MaterialDb.cpp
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

perlin_selftest(near_stream_plan_selftest tests/near_stream_plan_selftest.cpp)

perlin_selftest(streaming_pacer_selftest tests/streaming_pacer_selftest.cpp)

perlin_selftest(device_tuner_selftest tests/device_tuner_selftest.cpp)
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

perlin_selftest(renderer_round10_selftest tests/renderer_round10_selftest.cpp)

perlin_selftest(renderer_round11_selftest tests/renderer_round11_selftest.cpp)

perlin_selftest(renderer_round12_selftest tests/renderer_round12_selftest.cpp)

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

add_executable(gpu_features_selftest
    tests/gpu_features_selftest.cpp
    src/client/systems/renderer/gpu/GpuFeatures.cpp)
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

add_executable(terrain_gpu_work_selftest
    tests/terrain_gpu_work_selftest.cpp
    src/client/systems/gfx/Tessellator.cpp)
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

perlin_selftest(section_connectivity_selftest tests/section_connectivity_selftest.cpp)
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
    add_executable(terrain_cull_cpu_selftest
        tests/terrain_cull_cpu_selftest.cpp
        src/client/systems/gfx/Tessellator.cpp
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
    src/client/ui/Crosshair.cpp
    src/client/systems/gfx/Tessellator.cpp
    src/client/systems/gfx/SkyGeometry.cpp
    src/client/systems/gfx/MaterialDb.cpp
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

perlin_selftest(mod_binding_cache_selftest tests/mod_binding_cache_selftest.cpp)

add_executable(mod_gpu_hub_policy_selftest tests/mod_gpu_hub_policy_selftest.cpp)
target_include_directories(mod_gpu_hub_policy_selftest PRIVATE src ${PERLIN_API_INCLUDE_DIRS})
target_link_libraries(mod_gpu_hub_policy_selftest PRIVATE perlin_gpu)
add_test(NAME mod_gpu_hub_policy_selftest COMMAND mod_gpu_hub_policy_selftest)
set_tests_properties(gpu_level_unload_selftest PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME java_to_slang_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/java_to_slang_selftest.py")

add_executable(block_states_selftest
    tests/block_states_selftest.cpp
    src/client/systems/javashaders/BlockStates.cpp)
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
        tests/gpu_context_stubs.cpp
        src/client/ui/Crosshair.cpp src/util/JsonValue.cpp src/util/Paths.cpp src/util/Resources.cpp
        src/client/systems/javashaders/PackSource.cpp src/client/systems/javashaders/PackSourceZip.cpp
        src/client/systems/javashaders/Properties.cpp src/client/systems/javashaders/Cond.cpp
        src/client/systems/resources/TextureLoader.cpp
        src/world/level/block/BlockPalette.cpp
        src/util/Json.cpp)
    target_include_directories(java_pack_bench PRIVATE "${stb_SOURCE_DIR}")
    target_include_directories(java_pack_bench BEFORE PRIVATE tests/stubs src "${glm_SOURCE_DIR}")
    target_link_libraries(java_pack_bench PRIVATE perlin_gpu glaze::glaze miniz)
endif()

add_executable(jshader_check tools/jshader_check.cpp)
target_include_directories(jshader_check PRIVATE src)
target_link_libraries(jshader_check PRIVATE perlin_gpu)
