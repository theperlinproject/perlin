add_executable(replay_library_test
    tests/replay_library_test.cpp
    src/client/screen/screens/title/ReplayLibrary.cpp
    src/client/systems/replay/ReplayFormat.cpp
    src/client/systems/replay/ReplayController.cpp
    src/util/JsonValue.cpp
    src/util/Paths.cpp)
target_include_directories(replay_library_test PRIVATE src "${glm_SOURCE_DIR}" "${concurrentqueue_SOURCE_DIR}")
target_link_libraries(replay_library_test PRIVATE miniz Threads::Threads)
target_compile_features(replay_library_test PRIVATE cxx_std_23)
add_test(NAME replay_library_test COMMAND replay_library_test)

add_executable(mod_rev4_host_test tests/mod_rev4_host_test.cpp
    src/client/systems/mods/ModInvoke.cpp
    src/client/systems/mods/ModBatchOps.cpp
    src/client/systems/mods/ModGfxOps.cpp
    src/client/systems/mods/ModExtensionOps.cpp)
target_include_directories(mod_rev4_host_test PRIVATE src ${PERLIN_API_INCLUDE_DIRS} "${perlin_api_SOURCE_DIR}")
target_compile_features(mod_rev4_host_test PRIVATE cxx_std_23)
target_link_libraries(mod_rev4_host_test PRIVATE Threads::Threads)
add_test(NAME mod_rev4_host_test COMMAND mod_rev4_host_test)

add_executable(local_actor_codec_test tests/local_actor_codec_test.cpp)
target_include_directories(local_actor_codec_test PRIVATE src)
target_compile_features(local_actor_codec_test PRIVATE cxx_std_23)
add_test(NAME local_actor_codec_test COMMAND local_actor_codec_test)

add_executable(replay_http_codec_test
    tests/replay_http_codec_test.cpp
    src/client/systems/replay/ReplayHttpCodec.cpp
    src/util/JsonValue.cpp)
target_include_directories(replay_http_codec_test PRIVATE src ${PERLIN_API_INCLUDE_DIRS})
target_compile_features(replay_http_codec_test PRIVATE cxx_std_23)
add_test(NAME replay_http_codec_test COMMAND replay_http_codec_test)

add_executable(replay_selftest
    tests/replay_selftest.cpp
    src/client/systems/replay/ReplayFormat.cpp
    src/client/systems/replay/ReplayController.cpp
    src/util/JsonValue.cpp
    src/util/Paths.cpp)
target_include_directories(replay_selftest PRIVATE src)
target_link_libraries(replay_selftest PRIVATE miniz Threads::Threads)
target_compile_features(replay_selftest PRIVATE cxx_std_23)
add_test(NAME replay_selftest COMMAND replay_selftest)

add_executable(ffmpeg_selftest
    tests/ffmpeg_selftest.cpp
    tests/stb_write_impl.cpp
    src/client/systems/replay/AviWriter.cpp
    src/client/systems/replay/Ffmpeg.cpp
    src/client/systems/replay/LibavEncoder.cpp
    src/client/systems/replay/Process.cpp
    src/util/Paths.cpp)
target_include_directories(ffmpeg_selftest PRIVATE src "${stb_SOURCE_DIR}")
target_link_libraries(ffmpeg_selftest PRIVATE miniz Threads::Threads)
target_compile_features(ffmpeg_selftest PRIVATE cxx_std_23)
if(PERLIN_LIBAV_FOUND AND NOT CMAKE_CROSSCOMPILING AND NOT PERLIN_UWP)
    target_link_libraries(ffmpeg_selftest PRIVATE perlin_ffmpeg_sdk)
    add_test(NAME ffmpeg_embedded_selftest COMMAND ffmpeg_selftest --embedded "${CMAKE_CURRENT_BINARY_DIR}/ffmpeg-embedded-test")
endif()

perlin_selftest(timeline_selftest
    tests/timeline_selftest.cpp
    src/client/systems/replay/Timeline.cpp
    src/util/JsonValue.cpp)

set(PERLIN_REPLAY_EDITOR_VIEW_SOURCES
    src/client/ui/ReplayEditorView.cpp src/client/ui/Scene.cpp
    src/client/ui/SceneKit.cpp src/client/systems/text/FormatCodes.cpp)

perlin_selftest(editor_layout_selftest tests/editor_layout_selftest.cpp ${PERLIN_REPLAY_EDITOR_VIEW_SOURCES})

perlin_selftest(replay_editor_workspace_selftest tests/replay_editor_workspace_selftest.cpp
    ${PERLIN_REPLAY_EDITOR_VIEW_SOURCES} src/client/systems/replay/Timeline.cpp src/util/JsonValue.cpp)

perlin_selftest(replay_input_selftest tests/replay_input_selftest.cpp)

perlin_selftest(replay_tick_clock_selftest tests/replay_tick_clock_selftest.cpp)

perlin_selftest(replay_owned_jobs_selftest tests/replay_owned_jobs_selftest.cpp)

perlin_selftest(mod_color_selftest tests/mod_color_selftest.cpp
    src/client/ui/draw/Color.cpp src/client/ui/Scene.cpp src/client/systems/text/FormatCodes.cpp)

perlin_selftest(replay_media_selftest tests/replay_media_selftest.cpp
    src/client/systems/replay/Timeline.cpp src/util/JsonValue.cpp)

perlin_selftest(classic_visuals_selftest tests/classic_visuals_selftest.cpp)

perlin_selftest(projectile_motion_selftest tests/projectile_motion_selftest.cpp
    ${PERLIN_PROJECTILE_MOTION_SOURCES})
target_include_directories(projectile_motion_selftest PRIVATE "${glm_SOURCE_DIR}")

perlin_selftest(custom_item_visual_selftest tests/custom_item_visual_selftest.cpp src/util/JsonValue.cpp)

perlin_selftest(level_undo_selftest
    tests/level_undo_selftest.cpp
    ${PERLIN_LEVEL_SOURCES})

add_executable(cells16_selftest tests/cells16_selftest.cpp ${PERLIN_LEVEL_SOURCES})
target_include_directories(cells16_selftest PRIVATE src)
add_test(NAME cells16_selftest COMMAND cells16_selftest)

perlin_selftest(timeline_editor_selftest
    tests/timeline_editor_selftest.cpp
    src/client/systems/replay/TimelineEditor.cpp
    src/client/systems/replay/Timeline.cpp
    src/util/JsonValue.cpp)

add_executable(export_form_selftest
    tests/export_form_selftest.cpp
    tests/stb_write_impl.cpp
    src/client/systems/replay/ExportForm.cpp
    src/client/systems/replay/ExportConfig.cpp
    src/client/systems/replay/AviWriter.cpp
    src/client/systems/replay/Ffmpeg.cpp
    src/client/systems/replay/LibavEncoder.cpp
    src/client/systems/replay/Process.cpp
    src/client/systems/replay/ReplayFormat.cpp
    src/util/JsonValue.cpp
    src/util/Paths.cpp)
target_include_directories(export_form_selftest PRIVATE src "${stb_SOURCE_DIR}")
target_link_libraries(export_form_selftest PRIVATE miniz Threads::Threads)
target_compile_features(export_form_selftest PRIVATE cxx_std_23)
add_test(NAME export_form_selftest COMMAND export_form_selftest)

add_executable(hud_feed_selftest
    tests/hud_feed_selftest.cpp
    src/client/ui/HudFeed.cpp)
target_include_directories(hud_feed_selftest PRIVATE src "${glm_SOURCE_DIR}" "${concurrentqueue_SOURCE_DIR}")
target_compile_features(hud_feed_selftest PRIVATE cxx_std_23)
add_test(NAME hud_feed_selftest COMMAND hud_feed_selftest)

perlin_selftest(sampler_rename_selftest
    tests/sampler_rename_selftest.cpp
    src/client/systems/javashaders/SamplerRename.cpp
    src/client/systems/javashaders/GlslTokens.cpp)
