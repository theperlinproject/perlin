perlin_test_program(perlin_java_tests STRICT_MATH SOURCES
    tests/java/beta_protocol_selftest.cpp
    tests/java/1.8.9/java189_world_transition_selftest.cpp
    tests/java/1.8.9/java189_wire_selftest.cpp
    tests/java/1.12.2/java1122_wire_selftest.cpp
    tests/java/1.12.2/java1122_session_selftest.cpp
    tests/java/1.8.9/java189_protocol_selftest.cpp
    tests/java/1.8.9/java189_events_selftest.cpp
    tests/java/1.8.9/java189_inventory_selftest.cpp
    tests/java/1.8.9/java189_controller_selftest.cpp
    tests/java/1.8.9/java189_screens_selftest.cpp
    tests/java/1.8.9/java189_teams_selftest.cpp
    tests/java/1.8.9/java189_gui_backdrop_selftest.cpp
    tests/java/1.20.1/java1201_selftest.cpp
    tests/java/title_protocol_picker_selftest.cpp
    tests/java/java_session_cache_selftest.cpp
    tests/java/java_version_session_selftest.cpp
    tests/java/java_column_batch_selftest.cpp
    tests/java/java_parallel_snapshot_selftest.cpp
    tests/java/java_world_parity_selftest.cpp
    tests/java/java_sampler_params_selftest.cpp)

# These replace the network with their own answers.
perlin_test_program(perlin_java_login_tests SOURCES tests/java/1.8.9/java189_oauth_selftest.cpp)
perlin_test_program(perlin_player_head_tests SOURCES tests/java/player_head_profile_selftest.cpp)

add_test(NAME java_session_sources_selftest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/java/java_session_sources_selftest.py)
