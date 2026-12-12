add_executable(chunk_selftest
    tests/chunk_selftest.cpp
    src/world/level/chunk/ChunkCodec.cpp)
target_link_libraries(chunk_selftest PRIVATE perlin_protocol)
add_test(NAME chunk_selftest COMMAND chunk_selftest)

add_executable(chunk_ingest_selftest
    tests/chunk_ingest_selftest.cpp
    src/world/level/chunk/ChunkCodec.cpp
    ${PERLIN_LEVEL_SOURCES})
target_include_directories(chunk_ingest_selftest PRIVATE src)
target_compile_features(chunk_ingest_selftest PRIVATE cxx_std_23)
target_link_libraries(chunk_ingest_selftest PRIVATE Threads::Threads)
add_test(NAME chunk_ingest_selftest COMMAND chunk_ingest_selftest)

add_executable(perlin_chunkbench
    tools/chunk_bench.cpp
    src/world/level/chunk/ChunkCodec.cpp
    ${PERLIN_LEVEL_SOURCES})
target_include_directories(perlin_chunkbench PRIVATE src)
target_compile_features(perlin_chunkbench PRIVATE cxx_std_23)
target_link_libraries(perlin_chunkbench PRIVATE Threads::Threads)
add_test(NAME chunk_bench_correctness COMMAND perlin_chunkbench --verify)

perlin_selftest(blob_cache_selftest
    tests/blob_cache_selftest.cpp
    src/client/systems/multiplayer/BlobCache.cpp
    src/util/Paths.cpp)

add_executable(packet_selftest tests/packet_selftest.cpp ${PERLIN_PROTOCOL_ROUNDTRIP})
target_link_libraries(packet_selftest PRIVATE perlin_protocol)
add_test(NAME packet_selftest COMMAND packet_selftest)

perlin_selftest(wire_selftest tests/wire_selftest.cpp)

perlin_selftest(packet_header_selftest tests/packet_header_selftest.cpp)

perlin_selftest(move_input_selftest tests/move_input_selftest.cpp)

add_executable(inventory_slots_selftest tests/inventory_slots_selftest.cpp)
target_link_libraries(inventory_slots_selftest PRIVATE perlin_protocol)
add_test(NAME inventory_slots_selftest COMMAND inventory_slots_selftest)

add_executable(inventory_transactions_selftest tests/inventory_transactions_selftest.cpp)
target_link_libraries(inventory_transactions_selftest PRIVATE perlin_protocol)
add_test(NAME inventory_transactions_selftest COMMAND inventory_transactions_selftest)

perlin_selftest(item_cooldown_selftest tests/item_cooldown_selftest.cpp src/util/JsonValue.cpp)

add_executable(item_use_wire_selftest tests/item_use_wire_selftest.cpp)
target_link_libraries(item_use_wire_selftest PRIVATE perlin_protocol)
add_test(NAME item_use_wire_selftest COMMAND item_use_wire_selftest)

add_executable(chunk_wire_selftest tests/chunk_wire_selftest.cpp)
target_link_libraries(chunk_wire_selftest PRIVATE perlin_protocol)
add_test(NAME chunk_wire_selftest COMMAND chunk_wire_selftest)

perlin_selftest(title_text_state_selftest tests/title_text_state_selftest.cpp)

perlin_selftest(gui_data_selftest tests/gui_data_selftest.cpp)

perlin_selftest(status_effect_selftest tests/status_effect_selftest.cpp)

add_executable(movement_speed_effect_selftest tests/movement_speed_effect_selftest.cpp
    src/client/systems/multiplayer/MovementSpeedEffect.cpp
    ${PERLIN_PHYSICS_SOURCES})
target_include_directories(movement_speed_effect_selftest PRIVATE src)
target_link_libraries(movement_speed_effect_selftest PRIVATE perlin_protocol)
add_test(NAME movement_speed_effect_selftest COMMAND movement_speed_effect_selftest)

add_executable(armor_damage_selftest tests/armor_damage_selftest.cpp
    src/client/systems/multiplayer/ItemNbtInfo.cpp)
target_link_libraries(armor_damage_selftest PRIVATE perlin_protocol)
add_test(NAME armor_damage_selftest COMMAND armor_damage_selftest)

add_executable(item_nbt_selftest tests/item_nbt_selftest.cpp
    src/client/systems/multiplayer/ItemNbtInfo.cpp)
target_link_libraries(item_nbt_selftest PRIVATE perlin_protocol)
add_test(NAME item_nbt_selftest COMMAND item_nbt_selftest)

add_executable(book_screen_selftest tests/book_screen_selftest.cpp
    src/network/java/JavaChat.cpp
    src/client/systems/multiplayer/ItemNbtInfo.cpp src/client/systems/text/FormatCodes.cpp
    src/client/systems/resources/JavaPack.cpp src/util/JsonValue.cpp)
target_include_directories(book_screen_selftest PRIVATE src)
target_link_libraries(book_screen_selftest PRIVATE perlin_protocol)
target_compile_features(book_screen_selftest PRIVATE cxx_std_23)
add_test(NAME book_screen_selftest COMMAND book_screen_selftest)
add_test(NAME book_protocol_selftest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/book_protocol_selftest.py)

add_executable(special_item_model_selftest tests/special_item_model_selftest.cpp
    src/client/systems/sprites/SpecialItemModels.cpp)
target_include_directories(special_item_model_selftest PRIVATE src "${glm_SOURCE_DIR}")
target_compile_features(special_item_model_selftest PRIVATE cxx_std_23)
add_test(NAME special_item_model_selftest COMMAND special_item_model_selftest)

perlin_selftest(builtin_camera_presets_selftest tests/builtin_camera_presets_selftest.cpp)

add_executable(creative_catalog_order_smoke tests/creative_catalog_order_smoke.cpp)
target_include_directories(creative_catalog_order_smoke PRIVATE src)
target_compile_features(creative_catalog_order_smoke PRIVATE cxx_std_23)
add_test(NAME creative_catalog_order_smoke COMMAND creative_catalog_order_smoke)

perlin_selftest(creative_catalog_selftest tests/creative_catalog_selftest.cpp)

perlin_selftest(recipe_unlocks_selftest tests/recipe_unlocks_selftest.cpp)

add_executable(bridge2193_selftest tests/bridge2193_selftest.cpp)
target_link_libraries(bridge2193_selftest PRIVATE perlin_protocol)
add_test(NAME bridge2193_selftest COMMAND bridge2193_selftest)

add_executable(sound_packets_wire_selftest tests/sound_packets_wire_selftest.cpp)
target_link_libraries(sound_packets_wire_selftest PRIVATE perlin_protocol)
add_test(NAME sound_packets_wire_selftest COMMAND sound_packets_wire_selftest)

add_executable(camera_wire_selftest tests/camera_wire_selftest.cpp)
target_link_libraries(camera_wire_selftest PRIVATE perlin_protocol)
add_test(NAME camera_wire_selftest COMMAND camera_wire_selftest)

add_executable(camera_effects_selftest tests/camera_effects_selftest.cpp
    src/client/systems/camera/CameraEffects.cpp)
target_include_directories(camera_effects_selftest PRIVATE src "${glm_SOURCE_DIR}")
target_compile_features(camera_effects_selftest PRIVATE cxx_std_23)
add_test(NAME camera_effects_selftest COMMAND camera_effects_selftest)
add_test(NAME protocol_audit_selftest
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/protocol_audit_selftest.py")
add_test(NAME bedrock_update_selftest
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/bedrock_update_selftest.py")

add_executable(touch_input_selftest tests/touch_input_selftest.cpp
    src/client/systems/input/TouchControls.cpp src/client/systems/input/Input.cpp
    src/client/systems/bindings/Keys.cpp src/client/systems/bindings/KeyMapping.cpp)
target_include_directories(touch_input_selftest PRIVATE src "${concurrentqueue_SOURCE_DIR}")
target_compile_features(touch_input_selftest PRIVATE cxx_std_23)
add_test(NAME touch_input_selftest COMMAND touch_input_selftest)

add_executable(input_selftest
    tests/input_selftest.cpp
    src/client/systems/bindings/Keys.cpp
    src/client/systems/bindings/KeyMapping.cpp
    src/client/systems/renderer/Environment.cpp
    src/client/systems/renderer/Fog.cpp
    src/client/systems/gfx/Lightmap.cpp
    src/client/systems/gfx/SkyGeometry.cpp)
target_include_directories(input_selftest PRIVATE src "${glm_SOURCE_DIR}")
add_test(NAME input_selftest COMMAND input_selftest)

add_executable(bedrock_lighting_selftest tests/bedrock_lighting_selftest.cpp
    src/client/systems/gfx/BedrockLighting.cpp)
target_include_directories(bedrock_lighting_selftest PRIVATE
    src "${glm_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_compile_features(bedrock_lighting_selftest PRIVATE cxx_std_23)
add_test(NAME bedrock_lighting_selftest COMMAND bedrock_lighting_selftest)

add_executable(input_press_selftest
    tests/input_press_selftest.cpp
    src/client/systems/input/Input.cpp
    src/client/systems/input/InputManager.cpp
    src/client/systems/bindings/Keys.cpp
    src/client/systems/bindings/KeyMapping.cpp
    src/client/systems/config/Options.cpp
    src/util/Json.cpp
    src/util/Resources.cpp
    src/util/Paths.cpp)
target_include_directories(input_press_selftest PRIVATE src "${concurrentqueue_SOURCE_DIR}")
target_link_libraries(input_press_selftest PRIVATE glaze::glaze Threads::Threads SDL3::SDL3)
target_compile_features(input_press_selftest PRIVATE cxx_std_23)
add_test(NAME input_press_selftest COMMAND input_press_selftest)
