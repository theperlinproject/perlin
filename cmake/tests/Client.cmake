add_executable(theme_font_cache_selftest tests/theme_font_cache_selftest.cpp
    src/client/systems/resources/ThemeFontCache.cpp)
target_include_directories(theme_font_cache_selftest PRIVATE src)
target_compile_features(theme_font_cache_selftest PRIVATE cxx_std_23)
target_link_libraries(theme_font_cache_selftest PRIVATE Threads::Threads)
add_test(NAME theme_font_cache_selftest COMMAND theme_font_cache_selftest)

add_executable(ten_font_metrics_selftest tests/ten_font_metrics_selftest.cpp
    src/client/ui/TenFont.cpp
    src/client/systems/text/McFont.cpp
    src/client/systems/text/FontProviderTables.cpp
    src/util/JsonValue.cpp
    src/util/Resources.cpp
    src/util/Paths.cpp)
target_include_directories(ten_font_metrics_selftest PRIVATE src "${stb_SOURCE_DIR}")
target_compile_features(ten_font_metrics_selftest PRIVATE cxx_std_23)
add_test(NAME ten_font_metrics_selftest COMMAND ten_font_metrics_selftest)
set_tests_properties(ten_font_metrics_selftest PROPERTIES SKIP_RETURN_CODE 77)

add_executable(discord_service_difftest tests/discord_service_difftest.cpp
    src/client/services/discord/DiscordService.cpp src/client/services/discord/DiscordRpc.cpp
    src/util/UrlHandlerRegistration.cpp src/util/Paths.cpp src/util/Json.cpp src/util/JsonValue.cpp)
target_include_directories(discord_service_difftest PRIVATE src)
target_compile_features(discord_service_difftest PRIVATE cxx_std_23)
find_package(Threads REQUIRED)
target_link_libraries(discord_service_difftest PRIVATE Threads::Threads glaze::glaze)
add_test(NAME discord_service_difftest COMMAND discord_service_difftest)

add_executable(benchmark_driver_difftest tests/benchmark_driver_difftest.cpp
    src/client/systems/diagnostics/BenchmarkDriver.cpp src/client/systems/diagnostics/Benchmark.cpp)
target_include_directories(benchmark_driver_difftest PRIVATE src)
target_compile_features(benchmark_driver_difftest PRIVATE cxx_std_23)
add_test(NAME benchmark_driver_difftest COMMAND benchmark_driver_difftest)

add_executable(movement_sounds_difftest tests/movement_sounds_difftest.cpp
    src/client/systems/audio/MovementSounds.cpp)
target_include_directories(movement_sounds_difftest PRIVATE src "${glm_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_compile_features(movement_sounds_difftest PRIVATE cxx_std_23)
add_test(NAME movement_sounds_difftest COMMAND movement_sounds_difftest)

add_executable(account_service_test tests/account_service_test.cpp
    src/client/services/account/AccountService.cpp src/client/services/account/AccountStore.cpp
    src/util/Json.cpp src/util/JsonValue.cpp)
target_include_directories(account_service_test PRIVATE src)
target_compile_features(account_service_test PRIVATE cxx_std_23)
target_link_libraries(account_service_test PRIVATE Threads::Threads glaze::glaze)
add_test(NAME account_service_test COMMAND account_service_test)

add_executable(block_entity_meshes_difftest tests/block_entity_meshes_difftest.cpp
    src/client/systems/entity/BlockEntityMeshes.cpp
    src/client/systems/text/McFont.cpp
    src/client/systems/text/FontProviderTables.cpp
    src/util/JsonValue.cpp
    src/util/Resources.cpp
    src/util/Paths.cpp
    src/client/systems/text/FormatCodes.cpp)
target_include_directories(block_entity_meshes_difftest PRIVATE src "${stb_SOURCE_DIR}" "${glm_SOURCE_DIR}")
target_link_libraries(block_entity_meshes_difftest PRIVATE glm::glm)
target_compile_features(block_entity_meshes_difftest PRIVATE cxx_std_23)
add_test(NAME block_entity_meshes_difftest COMMAND block_entity_meshes_difftest)

add_executable(font_cache_selftest
    tests/font_cache_selftest.cpp
    src/client/systems/text/McFont.cpp
    src/client/systems/text/FontProviderTables.cpp
    src/util/JsonValue.cpp
    src/util/Resources.cpp
    src/util/Paths.cpp)
target_include_directories(font_cache_selftest PRIVATE src "${stb_SOURCE_DIR}")
target_compile_features(font_cache_selftest PRIVATE cxx_std_23)
add_test(NAME font_cache_selftest COMMAND font_cache_selftest)

add_executable(ui_library_selftest tests/ui_library_selftest.cpp src/util/JsonValue.cpp
    src/client/ui/UiExpr.cpp ${PERLIN_JSON_UI_SOURCES})
target_include_directories(ui_library_selftest PRIVATE src)
target_compile_features(ui_library_selftest PRIVATE cxx_std_23)
target_link_libraries(ui_library_selftest PRIVATE Threads::Threads)
add_test(NAME ui_library_selftest COMMAND ui_library_selftest)

perlin_selftest(ui_layout_selftest tests/ui_layout_selftest.cpp ${PERLIN_UI_LAYOUT_SOURCES}
    src/client/ui/UiExpr.cpp ${PERLIN_JSON_UI_SOURCES} src/util/JsonValue.cpp)

perlin_selftest(screen_animation_selftest
    tests/screen_animation_selftest.cpp
    src/client/systems/model/EffectData.cpp)

perlin_selftest(crosshair_selftest tests/crosshair_selftest.cpp
    src/client/ui/Crosshair.cpp)

perlin_selftest(block_texture_read_cache_selftest tests/block_texture_read_cache_selftest.cpp)

perlin_selftest(ui_mesh_lifetime_selftest tests/ui_mesh_lifetime_selftest.cpp)

perlin_selftest(ddui_state_selftest
    tests/ddui_state_selftest.cpp
    src/client/systems/multiplayer/DduiState.cpp
    src/util/JsonValue.cpp)

add_executable(ui_conformance
    tests/ui_conformance.cpp
    src/util/JsonValue.cpp
    src/client/ui/UiExpr.cpp
    ${PERLIN_JSON_UI_SOURCES}
    ${PERLIN_UI_LAYOUT_SOURCES}
    src/client/systems/text/McFont.cpp
    src/client/systems/text/FontProviderTables.cpp
    src/client/ui/TenFont.cpp
    src/client/ui/SceneEmit.cpp
    src/client/ui/SceneKit.cpp
    src/client/ui/Scene.cpp
    src/client/ui/HudData.cpp src/client/systems/text/FormatCodes.cpp src/client/systems/i18n/Lang.cpp
    src/client/systems/i18n/BuiltinEnglish.cpp
    src/client/systems/resources/ServerPackRegistry.cpp
    src/util/Resources.cpp
    src/util/Paths.cpp)
target_include_directories(ui_conformance PRIVATE src "${stb_SOURCE_DIR}" "${glm_SOURCE_DIR}")
target_compile_features(ui_conformance PRIVATE cxx_std_23)
add_test(NAME ui_screen_discovery COMMAND ui_conformance
    "regression:${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/ui_deferred")
set_tests_properties(ui_screen_discovery PROPERTIES
    PASS_REGULAR_EXPRESSION "screens=2 +built=2 +failed=0 +missing=0")

add_executable(block_classify_dump
    tests/block_classify_dump.cpp
    ${PERLIN_BLOCK_COLLISION_SOURCES}
    src/world/level/block/BlockPalette.cpp
    src/util/Json.cpp
    src/util/Resources.cpp
    src/util/Paths.cpp
    src/world/movement/VoxelShapes.cpp
    ${PERLIN_PHYSICS_SOURCES}
    src/client/systems/resources/ServerBlocks.cpp
    src/client/systems/resources/BlockBoxDefinition.cpp
    src/client/systems/resources/BlockOffsetDefinition.cpp
    src/util/JsonValue.cpp
    ${PERLIN_LEVEL_SOURCES}
    src/world/level/chunk/ChunkCodec.cpp
    src/world/level/lighting/LightRegistry.cpp
    src/client/systems/blocks/BlockGeometry.cpp)
target_include_directories(block_classify_dump PRIVATE src "${glm_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_link_libraries(block_classify_dump PRIVATE glaze::glaze Threads::Threads)
target_compile_features(block_classify_dump PRIVATE cxx_std_23)
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/block_classify_empty")
add_test(NAME block_classify_registry
    COMMAND block_classify_dump "${CMAKE_SOURCE_DIR}/resources/data/blocks/block_states.json" "${CMAKE_SOURCE_DIR}/resources"
            "${CMAKE_BINARY_DIR}/block_classify_empty" "${CMAKE_SOURCE_DIR}/tests/block_classify_registry_golden.txt")
add_test(NAME block_classify_fallback
    COMMAND block_classify_dump "${CMAKE_SOURCE_DIR}/resources/data/blocks/block_states.json" "${CMAKE_BINARY_DIR}/block_classify_empty"
            "${CMAKE_BINARY_DIR}/block_classify_empty" "${CMAKE_SOURCE_DIR}/tests/block_classify_fallback_golden.txt"
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/block_classify_empty")

add_executable(targeting_selftest tests/targeting_selftest.cpp src/client/systems/model/RayBox.cpp)
target_include_directories(targeting_selftest PRIVATE src "${glm_SOURCE_DIR}")
target_compile_features(targeting_selftest PRIVATE cxx_std_23)
add_test(NAME targeting_selftest COMMAND targeting_selftest)

perlin_selftest(hand_anim_selftest tests/hand_anim_selftest.cpp)

add_executable(custom_sky_selftest tests/custom_sky_selftest.cpp src/client/systems/renderer/CustomSky.cpp
    src/client/systems/gfx/SkyGeometry.cpp)
target_include_directories(custom_sky_selftest PRIVATE src "${glm_SOURCE_DIR}")
target_compile_features(custom_sky_selftest PRIVATE cxx_std_23)
add_test(NAME custom_sky_selftest COMMAND custom_sky_selftest)

add_executable(cloud_cull_selftest tests/cloud_cull_selftest.cpp src/client/systems/gfx/SkyGeometry.cpp)
target_include_directories(cloud_cull_selftest PRIVATE src "${glm_SOURCE_DIR}")
target_compile_features(cloud_cull_selftest PRIVATE cxx_std_23)
add_test(NAME cloud_cull_selftest COMMAND cloud_cull_selftest)

perlin_selftest(texture_scatter_selftest tests/texture_scatter_selftest.cpp)

add_executable(heldbuild_selftest
    tests/heldbuild_selftest.cpp
    src/client/systems/player/HeldBuild.cpp
    ${PERLIN_PHYSICS_SOURCES}
    src/client/systems/blocks/BlockUse.cpp)
target_include_directories(heldbuild_selftest PRIVATE src "${glm_SOURCE_DIR}")
target_compile_features(heldbuild_selftest PRIVATE cxx_std_23)
add_test(NAME heldbuild_selftest COMMAND heldbuild_selftest)

add_executable(helddestroy_selftest tests/helddestroy_selftest.cpp)
target_include_directories(helddestroy_selftest PRIVATE src "${glm_SOURCE_DIR}")
target_compile_features(helddestroy_selftest PRIVATE cxx_std_23)
add_test(NAME helddestroy_selftest COMMAND helddestroy_selftest)

add_executable(bedrock_animation_selftest tests/bedrock_animation_selftest.cpp
    src/client/systems/entity/BedrockAnimation.cpp
    src/client/systems/attachable/BedrockHandAnimation.cpp
    src/client/systems/attachable/Geometry.cpp
    src/client/systems/attachable/Animation.cpp ${PERLIN_MOLANG_SOURCES} src/util/JsonValue.cpp)
target_include_directories(bedrock_animation_selftest PRIVATE src "${glm_SOURCE_DIR}")
target_compile_features(bedrock_animation_selftest PRIVATE cxx_std_23)
add_test(NAME bedrock_animation_selftest COMMAND bedrock_animation_selftest)

add_executable(entity_animation_selftest tests/entity_animation_selftest.cpp
    src/client/systems/entity/JavaAnimation.cpp src/client/systems/attachable/Geometry.cpp
    src/client/systems/attachable/Animation.cpp ${PERLIN_MOLANG_SOURCES} src/util/JsonValue.cpp)
target_include_directories(entity_animation_selftest PRIVATE src "${glm_SOURCE_DIR}")
target_compile_features(entity_animation_selftest PRIVATE cxx_std_23)
add_test(NAME entity_animation_selftest COMMAND entity_animation_selftest
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/java_animation_reference.txt"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/java_animation_root_reference.txt"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/java17_animation_reference.txt")

add_executable(attachable_selftest tests/attachable_selftest.cpp
    ${PERLIN_MOLANG_SOURCES}
    src/client/systems/attachable/Animation.cpp
    src/client/systems/attachable/Geometry.cpp
    src/util/JsonValue.cpp)
target_include_directories(attachable_selftest PRIVATE src "${glm_SOURCE_DIR}")
target_compile_features(attachable_selftest PRIVATE cxx_std_23)
add_test(NAME attachable_selftest COMMAND attachable_selftest)

add_executable(particle_selftest tests/particle_selftest.cpp src/client/systems/particle/DataParticles.cpp
    ${PERLIN_MOLANG_SOURCES} src/util/JsonValue.cpp)
target_include_directories(particle_selftest PRIVATE src "${glm_SOURCE_DIR}")
target_compile_features(particle_selftest PRIVATE cxx_std_23)
add_test(NAME particle_selftest COMMAND particle_selftest)

add_executable(audio_selftest
    tests/audio_selftest.cpp
    src/client/systems/audio/AudioEngine.cpp
    src/client/systems/audio/Decode.cpp
    src/client/systems/audio/SoundSystem.cpp src/client/systems/audio/Subtitles.cpp src/util/JsonValue.cpp
    src/client/systems/i18n/Lang.cpp
    src/client/systems/resources/ServerPackRegistry.cpp
    src/client/systems/i18n/BuiltinEnglish.cpp
    src/util/Resources.cpp
    src/util/Paths.cpp)
target_compile_definitions(audio_selftest PRIVATE PERLIN_LANG_FILE="${CMAKE_SOURCE_DIR}/resources/localization/perlin_en_US.lang")
target_include_directories(audio_selftest PRIVATE src "${glm_SOURCE_DIR}" "${stb_SOURCE_DIR}")
target_link_libraries(audio_selftest PRIVATE SDL3::SDL3)
if(PERLIN_UWP)
    target_link_libraries(audio_selftest PRIVATE windowsapp runtimeobject xaudio2)
endif()
target_compile_features(audio_selftest PRIVATE cxx_std_23)
add_test(NAME audio_selftest COMMAND audio_selftest)

perlin_selftest(uwp_playback_ring_selftest tests/uwp_playback_ring_selftest.cpp)

add_executable(lang_selftest
    tests/lang_selftest.cpp
    src/client/systems/i18n/Lang.cpp
    src/client/systems/resources/ServerPackRegistry.cpp
    src/client/systems/i18n/BuiltinEnglish.cpp
    src/util/JsonValue.cpp
    src/util/Resources.cpp
    src/util/Paths.cpp)
target_include_directories(lang_selftest PRIVATE src)
target_compile_features(lang_selftest PRIVATE cxx_std_23)
add_test(NAME lang_selftest COMMAND lang_selftest "${CMAKE_SOURCE_DIR}/resources")

perlin_selftest(connection_messages_selftest tests/connection_messages_selftest.cpp
    src/client/systems/i18n/Lang.cpp src/client/systems/i18n/BuiltinEnglish.cpp
    src/client/systems/resources/ServerPackRegistry.cpp
    src/util/JsonValue.cpp
    src/util/Resources.cpp
    src/util/Paths.cpp)

perlin_selftest(material_selftest
    tests/material_selftest.cpp
    src/client/systems/gfx/MaterialDb.cpp
    src/client/systems/entity/Materials.cpp
    src/util/JsonValue.cpp)
