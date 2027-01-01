perlin_test_program(perlin_interface_tests SOURCES
    tests/interface/ui_label_selftest.cpp
    tests/interface/window_paint_selftest.cpp
    tests/interface/ui_library_selftest.cpp
    tests/interface/ui_bounds_selftest.cpp
    tests/interface/ui_factory_cache_selftest.cpp
    tests/interface/ui_mesh_lifetime_selftest.cpp
    tests/interface/ui_fractional_text_selftest.cpp
    tests/interface/chat_mention_selftest.cpp
    tests/interface/format_codes_selftest.cpp
    tests/interface/form_entrance_selftest.cpp
    tests/interface/form_interaction_selftest.cpp
    tests/interface/json_chest_parity_selftest.cpp
    tests/interface/world_volume_test.cpp
    tests/interface/hud_text_background_selftest.cpp
    tests/interface/hud_feed_selftest.cpp
    tests/interface/hud_signature_selftest.cpp
    tests/interface/profile_images_selftest.cpp
    tests/interface/beta_bars_test.cpp
    tests/interface/hud_transform_selftest.cpp
    tests/interface/hud_overlays_selftest.cpp
    tests/interface/scrollbar_selftest.cpp
    tests/interface/font_cache_selftest.cpp
    tests/interface/ten_font_metrics_selftest.cpp
    tests/interface/glyph_page_shadow_selftest.cpp
    tests/interface/screen_animation_selftest.cpp
    tests/interface/crosshair_selftest.cpp
    tests/interface/lang_selftest.cpp
    tests/interface/connection_messages_selftest.cpp
    tests/interface/account_panel_selftest.cpp
    tests/interface/wardrobe_panel_selftest.cpp
    tests/interface/settings_panel_selftest.cpp
    tests/interface/screen_manager_selftest.cpp
    tests/interface/mod_card_layout_selftest.cpp
    tests/interface/mod_menu_scene_selftest.cpp
    tests/interface/mod_color_selftest.cpp
    tests/interface/panorama_selftest.cpp
    tests/interface/panorama_blur_selftest.cpp
    tests/interface/material_selftest.cpp
    tests/interface/input_press_selftest.cpp
    tests/interface/profiles_test.cpp
    tests/interface/notification_selftest.cpp
    tests/interface/menus_test.cpp
    tests/interface/report_form_test.cpp
    tests/interface/my_reports_test.cpp)

# These replace the fonts, or the network, with their own.
perlin_test_program(perlin_ui_layout_tests SOURCES tests/interface/ui_layout_selftest.cpp)
perlin_test_program(perlin_ui_canvas_tests SOURCES tests/interface/ui_canvas_selftest.cpp)
perlin_test_program(perlin_theme_font_tests SOURCES tests/interface/theme_font_cache_selftest.cpp)

foreach(tool IN ITEMS hud_dump screen_dump ui_conformance)
    add_executable(${tool} tests/interface/${tool}.cpp)
    target_link_libraries(${tool} PRIVATE perlin_client)
endforeach()
add_test(NAME hud_boss_bindings COMMAND hud_dump --boss-selftest)
add_test(NAME hud_backdrop_rendering COMMAND hud_dump --backdrop-selftest)
foreach(size small normal large extra_large)
    add_test(NAME ui_font_${size} COMMAND screen_dump "font_sizes.${size}_screen" 320 240
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/interface/data/ui_font_sizes")
    set_tests_properties(ui_font_${size} PROPERTIES ENVIRONMENT "SCREEN_TREE=1")
endforeach()
set_tests_properties(ui_font_small PROPERTIES PASS_REGULAR_EXPRESSION "sample .*12.0x5.0")
set_tests_properties(ui_font_normal PROPERTIES PASS_REGULAR_EXPRESSION "sample .*24.0x10.0")
set_tests_properties(ui_font_large PROPERTIES PASS_REGULAR_EXPRESSION "sample .*48.0x20.0")
set_tests_properties(ui_font_extra_large PROPERTIES PASS_REGULAR_EXPRESSION "sample .*96.0x40.0")
add_test(NAME ui_repeated_routes COMMAND screen_dump routes.routing_screen 320 240
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/interface/data/ui_routes")
set_tests_properties(ui_repeated_routes PROPERTIES ENVIRONMENT "SCREEN_TREE=1;SCREEN_VARS={\"#title_text\":\"middle\"}"
    PASS_REGULAR_EXPRESSION "text=EXPECTED_MIDDLE_ROUTE"
    FAIL_REGULAR_EXPRESSION "text=WRONG_FIRST_ROUTE;text=WRONG_LAST_ROUTE")
add_test(NAME ui_stack_vertical COMMAND screen_dump stack_regression.vertical_screen 320 240
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/interface/data/ui_stack")
set_tests_properties(ui_stack_vertical PROPERTIES ENVIRONMENT "SCREEN_TREE=1"
    PASS_REGULAR_EXPRESSION "content.*320[.]0x221[.]0")
add_test(NAME ui_stack_horizontal COMMAND screen_dump stack_regression.horizontal_screen 320 240
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/interface/data/ui_stack")
set_tests_properties(ui_stack_horizontal PROPERTIES ENVIRONMENT "SCREEN_TREE=1"
    PASS_REGULAR_EXPRESSION "content.*301[.]0x240[.]0")
add_test(NAME ui_deferred_text COMMAND screen_dump regression.deferred_screen 320 240
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/interface/data/ui_deferred")
set_tests_properties(ui_deferred_text PROPERTIES ENVIRONMENT "SCREEN_TREE=1"
    PASS_REGULAR_EXPRESSION "text=deferred-label-correct")

add_test(NAME ui_screen_discovery COMMAND ui_conformance
    "regression:${CMAKE_CURRENT_SOURCE_DIR}/tests/interface/data/ui_deferred")
set_tests_properties(ui_screen_discovery PROPERTIES
    PASS_REGULAR_EXPRESSION "screens=2 +built=2 +failed=0 +missing=0")
