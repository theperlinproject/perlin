add_executable(models_selftest tests/models_selftest.cpp src/client/systems/blocks/BlockModels.cpp)
target_include_directories(models_selftest PRIVATE src)
target_compile_features(models_selftest PRIVATE cxx_std_23)
add_test(NAME models_selftest COMMAND models_selftest "${CMAKE_CURRENT_SOURCE_DIR}/resources/data/blocks/block_models.bin")

# Texture-only targets must not pull in world collision/physics translation units.
# Mesher tests add those dependencies explicitly below.
set(TEXTURE_TEST_SOURCES
    src/client/systems/blocks/BiomeTints.cpp
    src/client/systems/blocks/BlockGeometry.cpp
    ${PERLIN_BLOCK_LIBRARY_SOURCES}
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
    src/client/systems/resources/ServerPackRegistry.cpp
    src/client/systems/resources/ServerBlocks.cpp
    src/util/JsonValue.cpp)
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
    src/client/systems/resources/ServerPackRegistry.cpp
    src/client/systems/resources/ServerBlocks.cpp
    src/util/JsonValue.cpp)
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
        ${PERLIN_CHUNK_MESHER_SOURCES} src/client/systems/gfx/Tessellator.cpp
        src/client/systems/config/Options.cpp
        src/client/systems/bindings/KeyMapping.cpp
        src/client/systems/bindings/Keys.cpp
        src/util/Json.cpp src/util/Paths.cpp
        src/world/level/block/BlockPalette.cpp src/util/Resources.cpp
        src/client/systems/resources/ServerPackRegistry.cpp
        src/client/systems/resources/ServerBlocks.cpp
        src/util/JsonValue.cpp
        ${PERLIN_BLOCK_COLLISION_SOURCES} src/world/movement/VoxelShapes.cpp ${PERLIN_PHYSICS_SOURCES}
        src/client/systems/resources/BlockBoxDefinition.cpp
        src/client/systems/resources/BlockOffsetDefinition.cpp
        ${PERLIN_LEVEL_SOURCES} src/world/level/chunk/ChunkCodec.cpp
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
    tests/javapack_selftest.cpp
    src/client/systems/resources/JavaPack.cpp
    src/client/systems/resources/TexturePack.cpp
    src/client/systems/resources/TextureLoader.cpp src/util/Json.cpp)
target_include_directories(javapack_selftest PRIVATE src "${stb_SOURCE_DIR}")
target_link_libraries(javapack_selftest PRIVATE glaze::glaze miniz Threads::Threads)
target_compile_features(javapack_selftest PRIVATE cxx_std_23)
add_test(NAME javapack_selftest COMMAND javapack_selftest)

perlin_selftest(java_grass_pack_selftest
    tests/java_grass_pack_selftest.cpp src/client/systems/resources/JavaPack.cpp)
