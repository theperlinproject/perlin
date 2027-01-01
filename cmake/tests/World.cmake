perlin_test_program(perlin_world_tests SOURCES
    tests/world/block_palette_selftest.cpp
    tests/world/block_box_definition_selftest.cpp
    tests/world/block_definitions_selftest.cpp
    tests/world/item_definitions_selftest.cpp
    tests/world/chunk_selftest.cpp
    tests/world/chunk_ingest_selftest.cpp
    tests/world/chunk_hash_selftest.cpp
    tests/world/chunk_ring_scan_selftest.cpp
    tests/world/chunk_system_selftest.cpp
    tests/world/section_connectivity_selftest.cpp
    tests/world/level_undo_selftest.cpp
    tests/world/cells16_selftest.cpp
    tests/world/light_selftest.cpp
    tests/world/light_registry_selftest.cpp
    tests/world/light_store_selftest.cpp
    tests/world/models_selftest.cpp
    tests/world/texture_selftest.cpp
    tests/world/texture_animation_selftest.cpp
    tests/world/javapack_selftest.cpp
    tests/world/java_grass_selftest.cpp
    tests/world/java_grass_pack_selftest.cpp
    tests/world/grass_biome_selftest.cpp
    tests/world/ground_fire_mesh_selftest.cpp
    tests/world/scaffolding_mesh_selftest.cpp
    tests/world/bedrock_terrain_lighting_selftest.cpp
    tests/world/liquid_face_clip_selftest.cpp
    tests/world/liquid_surface_selftest.cpp
    tests/world/grass_side_base_selftest.cpp
    tests/world/block_texture_read_cache_selftest.cpp
    tests/world/block_texture_resample_selftest.cpp
    tests/world/plugin_lighting_selftest.cpp
    tests/world/world_icon_selftest.cpp
    tests/world/weather_visuals_selftest.cpp
    tests/world/bedrock_lighting_selftest.cpp
    tests/world/block_picture_test.cpp
    LIBRARIES perlin_render_chunk)

foreach(tool IN ITEMS block_classify_dump block_library_dump)
    add_executable(${tool} tests/world/${tool}.cpp)
    target_link_libraries(${tool} PRIVATE perlin_client)
endforeach()
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/block_classify_empty")
add_test(NAME block_classify_registry
    COMMAND block_classify_dump "${CMAKE_SOURCE_DIR}/resources/data/blocks/block_states.json" "${CMAKE_SOURCE_DIR}/resources"
            "${CMAKE_BINARY_DIR}/block_classify_empty" "${CMAKE_SOURCE_DIR}/tests/world/block_classify_registry_golden.txt")
add_test(NAME block_classify_fallback
    COMMAND block_classify_dump "${CMAKE_SOURCE_DIR}/resources/data/blocks/block_states.json" "${CMAKE_BINARY_DIR}/block_classify_empty"
            "${CMAKE_BINARY_DIR}/block_classify_empty" "${CMAKE_SOURCE_DIR}/tests/world/block_classify_fallback_golden.txt"
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/block_classify_empty")
add_test(NAME block_library_golden
    COMMAND ${Python3_EXECUTABLE} -I "${CMAKE_SOURCE_DIR}/tests/world/block_library_golden.py"
            $<TARGET_FILE:block_library_dump> "${CMAKE_SOURCE_DIR}/tests/world/block_library_golden.json")
add_test(NAME liquid_rendering_selftest
    COMMAND ${Python3_EXECUTABLE} -I "${CMAKE_SOURCE_DIR}/tests/world/block_library_golden.py"
            $<TARGET_FILE:block_library_dump> --liquids)

add_executable(perlin_chunkbench tools/chunk_bench.cpp)
target_link_libraries(perlin_chunkbench PRIVATE perlin_client)
add_test(NAME chunk_bench_correctness COMMAND perlin_chunkbench --verify)

# The chunk mesher on its own (tools/mesh_bench.cpp): mesh time, a checksum of the vertices, partial
# rebuilds against full ones, and the merged faces checked point by point against the unmerged ones.
add_executable(perlin_meshbench tools/mesh_bench.cpp)
target_link_libraries(perlin_meshbench PRIVATE perlin_client)
add_test(NAME mesh_exactness COMMAND perlin_meshbench 2 1 WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
set_tests_properties(mesh_exactness PROPERTIES PASS_REGULAR_EXPRESSION "RESULT mesh=" FAIL_REGULAR_EXPRESSION "FAIL")

add_test(NAME weather_shader_selftest COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/world/weather_shader_selftest.py")
