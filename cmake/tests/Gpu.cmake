# Tests that need a graphics device. They are skipped without one.
include(CheckCXXSourceCompiles)
set(_perlin_saved_flags "${CMAKE_REQUIRED_FLAGS}")
if(MSVC)
    set(CMAKE_REQUIRED_FLAGS "${CMAKE_REQUIRED_FLAGS} /std:c++latest")
else()
    set(CMAKE_REQUIRED_FLAGS "${CMAKE_REQUIRED_FLAGS} -std=c++23")
endif()
check_cxx_source_compiles("#include <stdfloat>\nint main() { return 0; }" PERLIN_HAVE_STDFLOAT)
set(CMAKE_REQUIRED_FLAGS "${_perlin_saved_flags}")
set(PERLIN_GPU_TEST_SOURCES)
if(PERLIN_SLANGC AND PERLIN_HAVE_STDFLOAT)
    set(_cull_cpu "${CMAKE_CURRENT_BINARY_DIR}/generated/terrain_cull_cpu.cpp")
    add_custom_command(OUTPUT "${_cull_cpu}"
        COMMAND "${PERLIN_SLANGC}" "${CMAKE_CURRENT_SOURCE_DIR}/src/shaders/slang/programs/terrain_cull.slang"
                -DPERLIN_CULL_CPU -target cpp -entry csMain -stage compute -o "${_cull_cpu}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/shaders/slang/programs/terrain_cull.slang"
        COMMENT "Compiling terrain_cull.slang for the cpu" VERBATIM)
    set_source_files_properties("${_cull_cpu}" PROPERTIES HEADER_FILE_ONLY ON)
    set_source_files_properties(tests/gpu/terrain_cull_cpu_selftest.cpp PROPERTIES
        COMPILE_OPTIONS "$<$<CXX_COMPILER_ID:GNU,Clang>:-w>"
        OBJECT_DEPENDS "${_cull_cpu}")
    list(APPEND PERLIN_GPU_TEST_SOURCES tests/gpu/terrain_cull_cpu_selftest.cpp "${_cull_cpu}")
    cmake_path(GET PERLIN_SLANGC PARENT_PATH _slang_root)
    cmake_path(GET _slang_root PARENT_PATH _slang_root)
    set(_faces_cpu "${CMAKE_CURRENT_BINARY_DIR}/generated/terrain_faces_cpu.cpp")
    add_custom_command(OUTPUT "${_faces_cpu}"
        COMMAND "${PERLIN_SLANGC}" "${CMAKE_CURRENT_SOURCE_DIR}/src/shaders/slang/programs/terrain_faces.slang"
                -DPERLIN_CULL_CPU -target cpp -entry csMain -stage compute -o "${_faces_cpu}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/shaders/slang/programs/terrain_faces.slang"
        COMMENT "Compiling terrain_faces.slang for the cpu" VERBATIM)
    set_source_files_properties("${_faces_cpu}" PROPERTIES HEADER_FILE_ONLY ON)
    set_source_files_properties(tests/gpu/terrain_faces_cpu_selftest.cpp PROPERTIES
        COMPILE_OPTIONS "$<$<CXX_COMPILER_ID:GNU,Clang>:-w>"
        INCLUDE_DIRECTORIES "${_slang_root}/include"
        OBJECT_DEPENDS "${_faces_cpu}")
    list(APPEND PERLIN_GPU_TEST_SOURCES tests/gpu/terrain_faces_cpu_selftest.cpp "${_faces_cpu}")
    set(_vv_cpu "${CMAKE_CURRENT_BINARY_DIR}/generated/vv_fast_paths_cpu.cpp")
    file(GLOB _vv_shared CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/shaders/slang/*.slang")
    add_custom_command(OUTPUT "${_vv_cpu}"
        COMMAND "${PERLIN_SLANGC}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/gpu/vv_fast_paths.slang"
                -I "${CMAKE_CURRENT_SOURCE_DIR}/src/shaders/slang"
                -target cpp -entry csMain -stage compute -o "${_vv_cpu}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/gpu/vv_fast_paths.slang" ${_vv_shared}
        COMMENT "Compiling the Vibrant Visuals lighting for the cpu" VERBATIM)
    set_source_files_properties("${_vv_cpu}" PROPERTIES HEADER_FILE_ONLY ON)
    set_source_files_properties(tests/gpu/vv_fast_paths_cpu_selftest.cpp PROPERTIES
        COMPILE_OPTIONS "$<$<CXX_COMPILER_ID:GNU,Clang>:-w;-ffp-contract=off>"
        INCLUDE_DIRECTORIES "${_slang_root}/include"
        OBJECT_DEPENDS "${_vv_cpu}")
    list(APPEND PERLIN_GPU_TEST_SOURCES tests/gpu/vv_fast_paths_cpu_selftest.cpp "${_vv_cpu}")
endif()
perlin_test_program(perlin_gpu_tests SOURCES
    tests/gpu/gpu_features_selftest.cpp
    tests/gpu/gpu_submission_selftest.cpp
    tests/gpu/gpu_terrain_selftest.cpp
    tests/gpu/terrain_gpu_work_selftest.cpp
    tests/gpu/terrain_prepass_gpu_selftest.cpp
    tests/gpu/terrain_packed_gpu_selftest.cpp
    tests/gpu/chunk_visibility_selftest.cpp
    tests/gpu/mod_gpu_selftest.cpp
    tests/gpu/mod_gpu_hub_policy_selftest.cpp
    tests/gpu/java_tessellation_selftest.cpp
    tests/gpu/java_geometry_selftest.cpp
    ${PERLIN_GPU_TEST_SOURCES})
target_include_directories(perlin_gpu_tests PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(PERLIN_SHADER_TEST_DEFINITIONS PERLIN_TESS_TEST_NATIVE=1)
if(PERLIN_RUNTIME_DXC_FILES)
    list(APPEND PERLIN_SHADER_TEST_DEFINITIONS PERLIN_TEST_RUNTIME_DXC=1)
endif()
set_source_files_properties(tests/gpu/java_tessellation_selftest.cpp tests/gpu/java_geometry_selftest.cpp PROPERTIES
    COMPILE_DEFINITIONS "${PERLIN_SHADER_TEST_DEFINITIONS}")

# These replace the shader pack with their own.
perlin_test_program(perlin_gpu_context_tests SOURCES
    tests/gpu/gpu_context_test.cpp
    tests/gpu/gpu_context_stubs.cpp
    tests/gpu/ui_batch_selftest.cpp)
perlin_discover_tests(perlin_gpu_context_tests FILTER "UiBatch.*" PREFIX "cpu/" ENVIRONMENT "PERLIN_NO_GPU_UI=1")

foreach(program IN ITEMS perlin_gpu_tests perlin_gpu_context_tests)
    target_compile_definitions(${program} PRIVATE PERLIN_SHADER_PACK="${PERLIN_SHADER_PACK}")
    add_dependencies(${program} perlin_shader_pack)
    if(PERLIN_RUNTIME_DXC_FILES)
        add_custom_command(TARGET ${program} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PERLIN_RUNTIME_DXC_FILES} "$<TARGET_FILE_DIR:${program}>"
            VERBATIM)
    endif()
endforeach()

option(PERLIN_REQUIRE_INDEXED_ATLAS_TEST "Require native indexed-atlas pixel regression hardware" OFF)
if(PERLIN_REQUIRE_INDEXED_ATLAS_TEST)
    if(NOT PERLIN_BUILD_INDEXED_ATLAS OR (NOT CONDUIT_VULKAN AND NOT CONDUIT_D3D12))
        message(FATAL_ERROR "Indexed atlas regression requires native Vulkan or DX12 variants")
    endif()
    target_compile_definitions(perlin_gpu_context_tests PRIVATE PERLIN_REQUIRE_INDEXED_ATLAS_TEST=1)
endif()
foreach(_api VULKAN D3D12)
    if(CONDUIT_${_api} AND PERLIN_BUILD_INDEXED_ATLAS)
        string(TOLOWER ${_api} _id)
        perlin_discover_tests(perlin_gpu_context_tests FILTER "IndexedAtlasPixels.*" PREFIX "${_id}/"
            ENVIRONMENT "PERLIN_TEST_GPU=${_id}" TIMEOUT 180)
    endif()
endforeach()

add_executable(perlin_visibilitybench tools/chunk_visibility_bench.cpp)
target_link_libraries(perlin_visibilitybench PRIVATE perlin_client)
add_executable(jshader_check tools/jshader_check.cpp)
target_link_libraries(jshader_check PRIVATE perlin_client)
add_executable(render_bench tools/render_bench.cpp tests/gpu/gpu_context_stubs.cpp)
target_link_libraries(render_bench PRIVATE perlin_client)
if(APPLE AND NOT CMAKE_CROSSCOMPILING)
    add_test(NAME metal_skinning_smoke COMMAND render_bench "${PERLIN_SHADER_PACK}" 2 30 0 metal -1 320 180)
    set_tests_properties(metal_skinning_smoke PROPERTIES ENVIRONMENT "PERLIN_SCENE_TEST_ENTITIES=256"
        PASS_REGULAR_EXPRESSION "total compute [1-9]" SKIP_REGULAR_EXPRESSION "no device|minimal-tier")
endif()
option(PERLIN_BUILD_PACK_BENCH "Build tools/java_pack_bench: times a java shader pack headless" OFF)
if(PERLIN_BUILD_PACK_BENCH)
    add_executable(java_pack_bench tools/java_pack_bench.cpp tests/gpu/gpu_context_stubs.cpp)
    target_link_libraries(java_pack_bench PRIVATE perlin_client)
endif()
