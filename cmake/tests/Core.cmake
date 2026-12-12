add_executable(skin_lifetime_selftest tests/skin_lifetime_selftest.cpp ${PERLIN_ENTITY_TRACKER_SOURCES})
target_include_directories(skin_lifetime_selftest PRIVATE src "${glm_SOURCE_DIR}")
target_compile_features(skin_lifetime_selftest PRIVATE cxx_std_23)
add_test(NAME skin_lifetime_selftest COMMAND skin_lifetime_selftest)

perlin_selftest(entity_geometry_policy_selftest tests/entity_geometry_policy_selftest.cpp)

add_executable(render_capture_policy_selftest tests/render_capture_policy_selftest.cpp)
target_include_directories(render_capture_policy_selftest PRIVATE src)
target_link_libraries(render_capture_policy_selftest PRIVATE conduit::conduit)
target_compile_features(render_capture_policy_selftest PRIVATE cxx_std_23)
add_test(NAME render_capture_policy_selftest COMMAND render_capture_policy_selftest)

perlin_selftest(ui_label_selftest tests/ui_label_selftest.cpp)

perlin_selftest(strings_selftest tests/strings_selftest.cpp)

perlin_selftest(android_performance_selftest tests/android_performance_selftest.cpp
    src/util/AndroidPerformance.cpp src/client/systems/config/AndroidVideoDefaults.cpp
    src/client/systems/bindings/KeyMapping.cpp src/client/systems/bindings/Keys.cpp)

add_executable(android_arm32_selftest tests/android_arm32_selftest.cpp)
target_include_directories(android_arm32_selftest PRIVATE src)
target_compile_features(android_arm32_selftest PRIVATE cxx_std_23)
target_link_libraries(android_arm32_selftest PRIVATE Threads::Threads)
add_test(NAME android_arm32_selftest COMMAND android_arm32_selftest)
add_test(NAME android_abi_selftest COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/android_abi_selftest.py")
add_test(NAME android_signing_selftest COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/android_signing_selftest.py")
add_test(NAME gradle_wrapper_selftest COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/gradle_wrapper_selftest.py")
add_test(NAME api_contract_selftest COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/api_contract_selftest.py" --sdk "${PERLIN_API_DIR}")

add_executable(render_workers_selftest tests/render_workers_selftest.cpp)
target_include_directories(render_workers_selftest PRIVATE src)
target_compile_features(render_workers_selftest PRIVATE cxx_std_23)
target_link_libraries(render_workers_selftest PRIVATE Threads::Threads)
add_test(NAME render_workers_selftest COMMAND render_workers_selftest)

add_executable(render_memory_selftest
    tests/render_memory_selftest.cpp
    src/client/systems/gfx/Tessellator.cpp)
target_include_directories(render_memory_selftest PRIVATE tests/render_memory_stubs src)
target_compile_features(render_memory_selftest PRIVATE cxx_std_23)
target_link_libraries(render_memory_selftest PRIVATE Threads::Threads)
add_test(NAME render_memory_selftest COMMAND render_memory_selftest)

perlin_selftest(terrain_lossless_selftest tests/terrain_lossless_selftest.cpp)

perlin_selftest(render_hotpath_selftest tests/render_hotpath_selftest.cpp)

add_executable(frustum_header_selftest tests/frustum_header_selftest.cpp)
target_include_directories(frustum_header_selftest PRIVATE src "${glm_SOURCE_DIR}")
target_compile_features(frustum_header_selftest PRIVATE cxx_std_23)
if(NOT WIN32)
    target_compile_definitions(frustum_header_selftest PRIVATE "near=" "far=" "small=char")
endif()
add_test(NAME frustum_header_selftest COMMAND frustum_header_selftest)
add_test(NAME win32_identifiers_selftest COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/win32_identifiers_selftest.py)

add_executable(chat_mention_selftest tests/chat_mention_selftest.cpp
    src/client/ui/ChatLog.cpp src/client/ui/TextEdit.cpp src/client/ui/UiExpr.cpp
    src/client/systems/text/McFont.cpp src/client/systems/text/FontProviderTables.cpp
    src/client/systems/text/FormatCodes.cpp
    src/util/JsonValue.cpp
    src/util/Resources.cpp
    src/util/Paths.cpp)
target_include_directories(chat_mention_selftest PRIVATE src "${concurrentqueue_SOURCE_DIR}")
target_compile_features(chat_mention_selftest PRIVATE cxx_std_23)
target_compile_definitions(chat_mention_selftest PRIVATE PERLIN_UI_VISUAL_BITMAP_ONLY)
if(ANDROID)
    target_link_libraries(chat_mention_selftest PRIVATE SDL3::SDL3)
endif()
add_test(NAME chat_mention_selftest COMMAND chat_mention_selftest)

add_executable(fps_v6_selftest tests/fps_v6_selftest.cpp
    ${PERLIN_ENTITY_TRACKER_SOURCES} src/client/systems/renderer/DynamicLights.cpp)
target_include_directories(fps_v6_selftest PRIVATE src "${glm_SOURCE_DIR}")
target_compile_features(fps_v6_selftest PRIVATE cxx_std_23)
target_link_libraries(fps_v6_selftest PRIVATE Threads::Threads)
add_test(NAME fps_v6_selftest COMMAND fps_v6_selftest)

add_executable(fps_v7_selftest tests/fps_v7_selftest.cpp
    ${PERLIN_LEVEL_SOURCES} src/client/systems/renderer/DynamicLights.cpp)
target_include_directories(fps_v7_selftest PRIVATE src "${glm_SOURCE_DIR}")
target_compile_features(fps_v7_selftest PRIVATE cxx_std_23)
target_link_libraries(fps_v7_selftest PRIVATE Threads::Threads)
add_test(NAME fps_v7_selftest COMMAND fps_v7_selftest)

add_executable(fps_v3_selftest tests/fps_v3_selftest.cpp)
target_include_directories(fps_v3_selftest PRIVATE tests/fps_v3_stubs src)
target_compile_features(fps_v3_selftest PRIVATE cxx_std_23)
add_test(NAME fps_v3_selftest COMMAND fps_v3_selftest)

add_executable(render_prepare_selftest tests/render_prepare_selftest.cpp)
target_include_directories(render_prepare_selftest PRIVATE src)
target_link_libraries(render_prepare_selftest PRIVATE conduit::conduit)
target_compile_features(render_prepare_selftest PRIVATE cxx_std_23)
add_test(NAME render_prepare_selftest COMMAND render_prepare_selftest)
add_test(NAME terrain_history_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/terrain_history_selftest.py")
add_test(NAME terrain_coarse_reuse_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/terrain_coarse_reuse_selftest.py")
add_test(NAME taa_history_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/taa_history_selftest.py")

perlin_selftest(fps_v4_selftest tests/fps_v4_selftest.cpp)

perlin_selftest(profile_settings_selftest tests/profile_settings_selftest.cpp)

perlin_selftest(fps_v13_selftest tests/fps_v13_selftest.cpp ${PERLIN_MOLANG_SOURCES})

add_executable(fps_v14_selftest tests/fps_v14_selftest.cpp ${PERLIN_MOLANG_SOURCES})
target_include_directories(fps_v14_selftest PRIVATE src)
target_link_libraries(fps_v14_selftest PRIVATE conduit::conduit)
target_compile_features(fps_v14_selftest PRIVATE cxx_std_23)
add_test(NAME fps_v14_selftest COMMAND fps_v14_selftest)

perlin_selftest(skin_palette_selftest tests/skin_palette_selftest.cpp)

perlin_selftest(skin_history_selftest tests/skin_history_selftest.cpp)

perlin_selftest(java_grass_selftest tests/java_grass_selftest.cpp)

perlin_selftest(uwp_input_policy_selftest tests/uwp_input_policy_selftest.cpp)

perlin_selftest(display_metrics_selftest tests/display_metrics_selftest.cpp)

perlin_selftest(fullscreen_resolution_selftest tests/fullscreen_resolution_selftest.cpp
    src/client/systems/bindings/KeyMapping.cpp src/client/systems/bindings/Keys.cpp)

perlin_selftest(settings_diagnostics_selftest tests/settings_diagnostics_selftest.cpp)

perlin_selftest(sound_pack_quality_selftest tests/sound_pack_quality_selftest.cpp src/util/JsonValue.cpp)

add_executable(mobile_import_selftest tests/mobile_import_selftest.cpp
    src/client/platform/sdl/MobileImport.cpp src/util/Paths.cpp)
target_include_directories(mobile_import_selftest PRIVATE src)
target_compile_features(mobile_import_selftest PRIVATE cxx_std_23)
target_link_libraries(mobile_import_selftest PRIVATE SDL3::SDL3)
add_test(NAME mobile_import_selftest COMMAND mobile_import_selftest)
add_test(NAME mobile_platform_selftest COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/mobile_platform_selftest.py")
add_test(NAME android_storage_migration_selftest COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/android_storage_migration_selftest.py")
set_tests_properties(android_storage_migration_selftest PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME uwp_pointer_selftest COMMAND ${CMAKE_COMMAND}
    -DPERLIN_SOURCE=${CMAKE_CURRENT_SOURCE_DIR} -DTEST_BINARY=${CMAKE_CURRENT_BINARY_DIR}/uwp-pointer-test
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/uwp_pointer_selftest.cmake)
add_test(NAME uwp_sdl_standard_selftest COMMAND ${CMAKE_COMMAND}
    -DPERLIN_SOURCE=${CMAKE_CURRENT_SOURCE_DIR} -DTEST_BINARY=${CMAKE_CURRENT_BINARY_DIR}/uwp-sdl-test
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/uwp_sdl_standard_selftest.cmake)

add_executable(fps_v11_selftest tests/fps_v11_selftest.cpp ${PERLIN_LEVEL_SOURCES})
target_include_directories(fps_v11_selftest PRIVATE src)
target_compile_features(fps_v11_selftest PRIVATE cxx_std_23)
target_link_libraries(fps_v11_selftest PRIVATE Threads::Threads)
add_test(NAME fps_v11_selftest COMMAND fps_v11_selftest)

add_executable(fps_v8_selftest tests/fps_v8_selftest.cpp)
target_compile_features(fps_v8_selftest PRIVATE cxx_std_23)
add_test(NAME fps_v8_selftest COMMAND fps_v8_selftest)

perlin_selftest(fps_v5_selftest tests/fps_v5_selftest.cpp)

add_executable(game_performance_selftest tests/game_performance_selftest.cpp src/util/GamePerformance.cpp)
target_include_directories(game_performance_selftest PRIVATE src)
target_compile_features(game_performance_selftest PRIVATE cxx_std_23)
target_link_libraries(game_performance_selftest PRIVATE Threads::Threads)
add_test(NAME game_performance_selftest COMMAND game_performance_selftest)
add_test(NAME game_performance_off_selftest COMMAND game_performance_selftest)
set_tests_properties(game_performance_off_selftest PROPERTIES ENVIRONMENT "PERLIN_GAME_PERFORMANCE=off")

perlin_selftest(util_selftest tests/util_selftest.cpp src/util/JsonValue.cpp)

add_executable(task_group_selftest tests/task_group_selftest.cpp)
target_include_directories(task_group_selftest PRIVATE src)
target_compile_features(task_group_selftest PRIVATE cxx_std_23)
target_link_libraries(task_group_selftest PRIVATE Threads::Threads)
add_test(NAME task_group_selftest COMMAND task_group_selftest)

add_executable(threading_selftest tests/threading_selftest.cpp)
target_include_directories(threading_selftest PRIVATE src)
target_compile_features(threading_selftest PRIVATE cxx_std_23)
target_link_libraries(threading_selftest PRIVATE Threads::Threads)
add_test(NAME threading_selftest COMMAND threading_selftest)

add_executable(java_program_cache_selftest tests/java_program_cache_selftest.cpp
    src/client/systems/renderer/gpu/JavaProgramCache.cpp)
target_include_directories(java_program_cache_selftest PRIVATE src "${glm_SOURCE_DIR}")
target_compile_features(java_program_cache_selftest PRIVATE cxx_std_23)
add_test(NAME java_program_cache_selftest COMMAND java_program_cache_selftest)

add_executable(websocket_selftest
    tests/websocket_selftest.cpp
    src/util/WebSocket.cpp
    src/util/ModSocket.cpp)
target_include_directories(websocket_selftest PRIVATE src)
target_compile_features(websocket_selftest PRIVATE cxx_std_23)
target_link_libraries(websocket_selftest PRIVATE Threads::Threads)
if(WIN32)
    target_link_libraries(websocket_selftest PRIVATE ws2_32)
endif()
add_test(NAME websocket_selftest COMMAND websocket_selftest)
set_tests_properties(websocket_selftest PROPERTIES TIMEOUT 120)

perlin_selftest(level_dat_utf8_selftest tests/level_dat_utf8_selftest.cpp src/util/NbtLE.cpp)
