perlin_selftest(utc_time_selftest tests/utc_time_selftest.cpp)

perlin_selftest(scrollbar_selftest tests/scrollbar_selftest.cpp)

add_executable(mod_support_selftest tests/mod_support_selftest.cpp src/client/systems/mods/ModSupport.cpp)
target_include_directories(mod_support_selftest PRIVATE src ${PERLIN_API_INCLUDE_DIRS})
target_compile_features(mod_support_selftest PRIVATE cxx_std_23)
add_test(NAME mod_support_selftest COMMAND mod_support_selftest)

add_executable(actor_lerp_selftest tests/actor_lerp_selftest.cpp ${PERLIN_ENTITY_TRACKER_SOURCES})
target_include_directories(actor_lerp_selftest PRIVATE src "${glm_SOURCE_DIR}")
target_compile_features(actor_lerp_selftest PRIVATE cxx_std_23)
add_test(NAME actor_lerp_selftest COMMAND actor_lerp_selftest)

add_executable(block_palette_selftest tests/block_palette_selftest.cpp
    src/world/level/block/BlockPalette.cpp src/util/Json.cpp)
target_include_directories(block_palette_selftest PRIVATE src)
target_link_libraries(block_palette_selftest PRIVATE glaze::glaze)
target_compile_features(block_palette_selftest PRIVATE cxx_std_23)
add_test(NAME block_palette_selftest COMMAND block_palette_selftest "${CMAKE_CURRENT_SOURCE_DIR}/resources/data/blocks/block_states.json" "${CMAKE_CURRENT_SOURCE_DIR}/resources/data/blocks/block_versions.json")

add_executable(entity_render_selftest tests/entity_render_selftest.cpp
    src/client/systems/particle/ParticleSystem.cpp src/client/systems/particle/JavaParticles.cpp
    src/client/systems/entity/EntityQuery.cpp
    ${PERLIN_ENTITY_TRACKER_SOURCES}
    src/client/systems/entity/BlockEntityView.cpp
    src/client/systems/model/BlockEntities.cpp src/client/systems/attachable/Geometry.cpp
    src/client/systems/attachable/Animation.cpp ${PERLIN_MOLANG_SOURCES} src/util/JsonValue.cpp
    src/world/level/block/BlockPalette.cpp src/util/Json.cpp)
target_include_directories(entity_render_selftest PRIVATE src "${glm_SOURCE_DIR}")
target_link_libraries(entity_render_selftest PRIVATE glaze::glaze)
target_compile_features(entity_render_selftest PRIVATE cxx_std_23)
add_test(NAME entity_render_selftest COMMAND entity_render_selftest)

add_executable(molang_query_selftest tests/molang_query_selftest.cpp
    src/client/systems/entity/EntityQuery.cpp
    ${PERLIN_ENTITY_TRACKER_SOURCES}
    src/client/systems/entity/BlockEntityView.cpp
    src/client/systems/model/BlockEntities.cpp src/client/systems/attachable/Geometry.cpp
    src/client/systems/attachable/Animation.cpp ${PERLIN_MOLANG_SOURCES} src/util/JsonValue.cpp
    src/world/level/block/BlockPalette.cpp src/util/Json.cpp)
target_include_directories(molang_query_selftest PRIVATE src "${glm_SOURCE_DIR}")
target_link_libraries(molang_query_selftest PRIVATE glaze::glaze)
target_compile_features(molang_query_selftest PRIVATE cxx_std_23)
add_test(NAME molang_query_selftest COMMAND molang_query_selftest)

perlin_selftest(player_fov_selftest tests/player_fov_selftest.cpp src/client/systems/player/PlayerFov.cpp)

perlin_selftest(java_world_parity_selftest tests/java_world_parity_selftest.cpp)

perlin_selftest(panorama_blur_selftest tests/panorama_blur_selftest.cpp src/client/ui/TitlePanorama.cpp)

add_executable(format_codes_selftest
    tests/format_codes_selftest.cpp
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
    src/client/systems/text/FormatCodes.cpp
    src/client/ui/HudData.cpp
    src/client/systems/model/EffectData.cpp
    src/client/systems/i18n/Lang.cpp
    src/client/systems/resources/ServerPackRegistry.cpp
    src/client/systems/i18n/BuiltinEnglish.cpp
    src/util/Resources.cpp src/util/Paths.cpp)
target_include_directories(format_codes_selftest PRIVATE src "${stb_SOURCE_DIR}")
target_compile_features(format_codes_selftest PRIVATE cxx_std_23)
add_test(NAME format_codes_selftest COMMAND format_codes_selftest)

add_executable(form_entrance_selftest
    tests/form_entrance_selftest.cpp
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
    src/client/systems/text/FormatCodes.cpp
    src/client/ui/HudData.cpp
    src/client/systems/model/EffectData.cpp
    src/client/systems/i18n/Lang.cpp
    src/client/systems/resources/ServerPackRegistry.cpp
    src/client/systems/i18n/BuiltinEnglish.cpp
    src/util/Resources.cpp src/util/Paths.cpp)
target_include_directories(form_entrance_selftest PRIVATE src "${stb_SOURCE_DIR}")
target_compile_features(form_entrance_selftest PRIVATE cxx_std_23)
add_test(NAME form_entrance_selftest COMMAND form_entrance_selftest)

perlin_selftest(form_interaction_selftest tests/form_interaction_selftest.cpp src/util/JsonValue.cpp)

add_executable(block_box_definition_selftest tests/block_box_definition_selftest.cpp
    src/client/systems/resources/BlockBoxDefinition.cpp src/util/JsonValue.cpp)
target_include_directories(block_box_definition_selftest PRIVATE src "${glm_SOURCE_DIR}")
target_compile_features(block_box_definition_selftest PRIVATE cxx_std_23)
add_test(NAME block_box_definition_selftest COMMAND block_box_definition_selftest)

add_executable(hud_dump
    tests/hud_dump.cpp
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
    src/client/systems/text/FormatCodes.cpp
    src/client/ui/HudData.cpp
    src/client/ui/HudRenderers.cpp
    src/client/systems/model/EffectData.cpp
    src/client/systems/i18n/Lang.cpp
    src/client/systems/resources/ServerPackRegistry.cpp
    src/client/systems/i18n/BuiltinEnglish.cpp
    src/util/Resources.cpp
    src/util/Paths.cpp)
target_include_directories(hud_dump PRIVATE src "${stb_SOURCE_DIR}")
target_compile_features(hud_dump PRIVATE cxx_std_23)
add_test(NAME hud_boss_bindings COMMAND hud_dump --boss-selftest)
add_test(NAME hud_backdrop_rendering COMMAND hud_dump --backdrop-selftest)

perlin_selftest(hud_text_background_selftest tests/hud_text_background_selftest.cpp
    src/client/ui/HudData.cpp src/util/JsonValue.cpp src/client/systems/i18n/Lang.cpp
    src/client/systems/i18n/BuiltinEnglish.cpp src/client/systems/resources/ServerPackRegistry.cpp
    src/util/Resources.cpp src/util/Paths.cpp)

add_executable(screen_dump
    tests/screen_dump.cpp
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
    src/client/systems/text/FormatCodes.cpp
    src/client/ui/HudData.cpp
    src/client/systems/model/EffectData.cpp
    src/client/systems/i18n/Lang.cpp
    src/client/systems/resources/ServerPackRegistry.cpp
    src/client/systems/i18n/BuiltinEnglish.cpp
    src/util/Resources.cpp
    src/util/Paths.cpp)
target_include_directories(screen_dump PRIVATE src "${stb_SOURCE_DIR}")
target_compile_features(screen_dump PRIVATE cxx_std_23)
foreach(size small normal large extra_large)
    add_test(NAME ui_font_${size} COMMAND screen_dump "font_sizes.${size}_screen" 320 240
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/ui_font_sizes")
    set_tests_properties(ui_font_${size} PROPERTIES ENVIRONMENT "SCREEN_TREE=1")
endforeach()
set_tests_properties(ui_font_small PROPERTIES PASS_REGULAR_EXPRESSION "sample .*13.0x4.5")
set_tests_properties(ui_font_normal PROPERTIES PASS_REGULAR_EXPRESSION "sample .*25.0x9.0")
set_tests_properties(ui_font_large PROPERTIES PASS_REGULAR_EXPRESSION "sample .*49.0x18.0")
set_tests_properties(ui_font_extra_large PROPERTIES PASS_REGULAR_EXPRESSION "sample .*97.0x36.0")
add_test(NAME ui_repeated_routes COMMAND screen_dump routes.routing_screen 320 240
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/ui_routes")
set_tests_properties(ui_repeated_routes PROPERTIES ENVIRONMENT "SCREEN_TREE=1;SCREEN_VARS={\"#title_text\":\"middle\"}"
    PASS_REGULAR_EXPRESSION "text=EXPECTED_MIDDLE_ROUTE"
    FAIL_REGULAR_EXPRESSION "text=WRONG_FIRST_ROUTE;text=WRONG_LAST_ROUTE")
add_test(NAME ui_stack_vertical COMMAND screen_dump stack_regression.vertical_screen 320 240
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/ui_stack")
set_tests_properties(ui_stack_vertical PROPERTIES ENVIRONMENT "SCREEN_TREE=1"
    PASS_REGULAR_EXPRESSION "content.*320[.]0x221[.]0")
add_test(NAME ui_stack_horizontal COMMAND screen_dump stack_regression.horizontal_screen 320 240
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/ui_stack")
set_tests_properties(ui_stack_horizontal PROPERTIES ENVIRONMENT "SCREEN_TREE=1"
    PASS_REGULAR_EXPRESSION "content.*301[.]0x240[.]0")
add_test(NAME ui_deferred_text COMMAND screen_dump regression.deferred_screen 320 240
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/ui_deferred")
set_tests_properties(ui_deferred_text PROPERTIES ENVIRONMENT "SCREEN_TREE=1"
    PASS_REGULAR_EXPRESSION "text=deferred-label-correct")
