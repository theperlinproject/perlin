perlin_test_program(perlin_renderer_tests SOURCES
    tests/renderer/particle_billboard_selftest.cpp
    tests/renderer/BetaLightingTest.cpp
    tests/renderer/beta_textures_selftest.cpp
    tests/renderer/beta_corner_selftest.cpp
    tests/renderer/streaming_memory_selftest.cpp
    tests/renderer/spectator_visibility_selftest.cpp
    tests/renderer/render_capture_policy_selftest.cpp
    tests/renderer/render_prepare_selftest.cpp
    tests/renderer/render_workers_selftest.cpp
    tests/renderer/render_hotpath_selftest.cpp
    tests/renderer/renderer_cost_selftest.cpp
    tests/renderer/renderer_round7_selftest.cpp
    tests/renderer/renderer_round8_selftest.cpp
    tests/renderer/renderer_round9_selftest.cpp
    tests/renderer/renderer_round10_selftest.cpp
    tests/renderer/renderer_round11_selftest.cpp
    tests/renderer/renderer_round12_selftest.cpp
    tests/renderer/fps_v4_selftest.cpp
    tests/renderer/fps_v5_selftest.cpp
    tests/renderer/fps_v6_selftest.cpp
    tests/renderer/fps_v7_selftest.cpp
    tests/renderer/fps_v8_selftest.cpp
    tests/renderer/fps_v11_selftest.cpp
    tests/renderer/fps_v13_selftest.cpp
    tests/renderer/fps_v14_selftest.cpp
    tests/renderer/frustum_header_selftest.cpp
    tests/renderer/terrain_lossless_selftest.cpp
    tests/renderer/terrain_upload_fastpath_selftest.cpp
    tests/renderer/terrain_work_selftest.cpp
    tests/renderer/terrain_bucket_bounds_selftest.cpp
    tests/renderer/near_stream_plan_selftest.cpp
    tests/renderer/record_order_selftest.cpp
    tests/renderer/streaming_pacer_selftest.cpp
    tests/renderer/streaming_work_selftest.cpp
    tests/renderer/cull_work_policy_selftest.cpp
    tests/renderer/indexed_atlas_selftest.cpp
    tests/renderer/translucent_sort_selftest.cpp
    tests/renderer/atlas_dirty_rect_selftest.cpp
    tests/renderer/atlas_grid_selftest.cpp
    tests/renderer/menu_blur_selftest.cpp
    tests/renderer/cpu_terrain_indices_selftest.cpp
    tests/renderer/distant_terrain_order_selftest.cpp
    tests/renderer/occlusion_stability_selftest.cpp
    tests/renderer/mesh_job_lease_selftest.cpp
    tests/renderer/metal_presentation_selftest.cpp
    tests/renderer/framegen_pacer_selftest.cpp
    tests/renderer/frame_tracker_selftest.cpp
    tests/renderer/fog_transition_selftest.cpp
    tests/renderer/post_effects_selftest.cpp
    tests/renderer/general_performance_selftest.cpp
    tests/renderer/gpu_work_selftest.cpp
    tests/renderer/custom_sky_selftest.cpp
    tests/renderer/cloud_cull_selftest.cpp
    tests/renderer/texture_scatter_selftest.cpp
    tests/renderer/texture_states_selftest.cpp
    tests/renderer/winter_rendering_selftest.cpp
    tests/renderer/shader_usage_selftest.cpp
    tests/renderer/sampler_rename_selftest.cpp
    tests/renderer/glsl_image_decl_selftest.cpp
    tests/renderer/glsl_search_selftest.cpp
    tests/renderer/custom_uniforms_selftest.cpp
    tests/renderer/java_program_cache_selftest.cpp
    tests/renderer/java_shader_capability_selftest.cpp
    tests/renderer/java_full_outputs_selftest.cpp
    tests/renderer/builtin_shader_settings_selftest.cpp
    tests/renderer/block_states_selftest.cpp
    tests/renderer/ray_materials_selftest.cpp
    tests/renderer/software_ray_volume_selftest.cpp
    tests/renderer/iris_pass_policy_selftest.cpp
    tests/renderer/pack_hand_selftest.cpp
    tests/renderer/pack_shadow_policy_selftest.cpp
    tests/renderer/shadow_refresh_selftest.cpp
    tests/renderer/pack_target_policy_selftest.cpp
    tests/renderer/pack_mip_validity_selftest.cpp
    tests/renderer/pack_convert_selftest.cpp
    tests/renderer/pack_sky_mesh_selftest.cpp
    tests/renderer/pack_thin_face_selftest.cpp
    tests/renderer/pack_texture_util_selftest.cpp
    tests/renderer/pack_path_selftest.cpp
    tests/renderer/pack_frame_work_selftest.cpp
    tests/renderer/pack_stability_selftest.cpp
    tests/renderer/pack_geometry_probe_selftest.cpp
    tests/renderer/pack_visibility_selftest.cpp
    tests/renderer/pack_terrain_color_selftest.cpp
    tests/renderer/mod_presentation_selftest.cpp
    tests/renderer/mod_binding_cache_selftest.cpp)
if(NOT WIN32)
    set_source_files_properties(tests/renderer/frustum_header_selftest.cpp PROPERTIES
        COMPILE_DEFINITIONS "near=;far=;small=char")
endif()

# These replace the block library or the shader pack with their own.
perlin_test_program(perlin_shader_pack_tests SOURCES tests/renderer/shaderpack_selftest.cpp tests/renderer/BundledShaderStub.cpp)
add_executable(perlin_render_memory_tests tests/renderer/render_memory_selftest.cpp src/client/systems/gfx/Tessellator.cpp
    $<TARGET_OBJECTS:perlin_test_main>)
target_include_directories(perlin_render_memory_tests PRIVATE tests/renderer/render_memory_stubs src "${glm_SOURCE_DIR}")
target_link_libraries(perlin_render_memory_tests PRIVATE jsonui::jsonui molang::molang GTest::gmock Threads::Threads)
perlin_discover_tests(perlin_render_memory_tests)
add_executable(perlin_uniform_store_tests tests/renderer/fps_v3_selftest.cpp $<TARGET_OBJECTS:perlin_test_main>)
target_include_directories(perlin_uniform_store_tests PRIVATE tests/renderer/fps_v3_stubs src "${glm_SOURCE_DIR}")
target_link_libraries(perlin_uniform_store_tests PRIVATE jsonui::jsonui molang::molang GTest::gmock Threads::Threads)
perlin_discover_tests(perlin_uniform_store_tests)

add_test(NAME world_clear_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/renderer/world_clear_selftest.py")
add_test(NAME gpu_followup_math_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/renderer/gpu_followup_math_selftest.py")
add_test(NAME hiz_batch_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/renderer/hiz_batch_selftest.py")
add_test(NAME shader_filter_math_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/renderer/shader_filter_math_selftest.py")
add_test(NAME shader_fast_paths_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/renderer/shader_fast_paths_selftest.py")
add_test(NAME screen_tint_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/renderer/screen_tint_selftest.py")
add_test(NAME performance_gate_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/renderer/performance_gate_selftest.py")
add_test(NAME java_to_slang_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/renderer/java_to_slang_selftest.py")
add_test(NAME terrain_atlas_sampling_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/renderer/terrain_atlas_sampling_selftest.py")
add_test(NAME software_ray_traversal_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/renderer/software_ray_traversal_selftest.py")
add_test(NAME cloud_transport_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/renderer/cloud_transport_selftest.py")
add_test(NAME graphics_backends COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/renderer/graphics_backends.cmake")
add_test(NAME framegen_reprojection_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/renderer/framegen_reprojection_selftest.py")
add_test(NAME terrain_history_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/renderer/terrain_history_selftest.py")
add_test(NAME terrain_single_run_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/renderer/terrain_single_run_selftest.py")
add_test(NAME terrain_coarse_reuse_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/renderer/terrain_coarse_reuse_selftest.py")
add_test(NAME taa_history_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/renderer/taa_history_selftest.py")
add_test(NAME webgpu_skin_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/renderer/webgpu_skin_selftest.py")
add_test(NAME renderer_startup_options_selftest COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/renderer/renderer_startup_options_selftest.py")
