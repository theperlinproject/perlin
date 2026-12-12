add_library(java1201_test_traits OBJECT src/network/java/1.20.1/Java1201Traits.cpp)
target_include_directories(java1201_test_traits PRIVATE src)
target_compile_features(java1201_test_traits PRIVATE cxx_std_23)

perlin_selftest(java189_world_transition_selftest tests/java/1.8.9/java189_world_transition_selftest.cpp)

perlin_selftest(java189_wire_selftest tests/java/1.8.9/java189_wire_selftest.cpp
    src/network/java/JavaWire.cpp)

perlin_selftest(java1122_wire_selftest tests/java/1.12.2/java1122_wire_selftest.cpp
    src/network/java/JavaWire.cpp)

add_library(java_inventory_test_support STATIC
    src/network/java/JavaChat.cpp
    src/network/java/JavaCreative.cpp
    src/network/java/JavaTarget.cpp
    src/util/JsonValue.cpp
    src/network/java/JavaInventory.cpp
    src/network/java/JavaInventoryClicks.cpp)
target_include_directories(java_inventory_test_support PRIVATE src)
target_compile_features(java_inventory_test_support PRIVATE cxx_std_23)

perlin_selftest(java1122_session_selftest
    tests/java/1.12.2/java1122_session_selftest.cpp
    src/util/JsonValue.cpp)
target_link_libraries(java1122_session_selftest PRIVATE java_inventory_test_support)

add_executable(java189_protocol_selftest
    tests/java/1.8.9/java189_protocol_selftest.cpp
    src/network/java/JavaProtocol.cpp
    src/network/java/JavaTarget.cpp)
target_include_directories(java189_protocol_selftest PRIVATE src)
target_compile_features(java189_protocol_selftest PRIVATE cxx_std_23)
target_link_libraries(java189_protocol_selftest PRIVATE miniz OpenSSL::Crypto)
add_test(NAME java189_protocol_selftest COMMAND java189_protocol_selftest)

add_executable(java189_events_selftest tests/java/1.8.9/java189_events_selftest.cpp
    src/util/JsonValue.cpp src/client/systems/model/BlockEntities.cpp
    src/network/java/JavaChat.cpp)
target_include_directories(java189_events_selftest PRIVATE src)
target_compile_features(java189_events_selftest PRIVATE cxx_std_23)
target_link_libraries(java189_events_selftest PRIVATE Threads::Threads)
add_test(NAME java189_events_selftest COMMAND java189_events_selftest)

add_executable(java189_play_selftest tests/java/1.8.9/java189_play_selftest.cpp
    src/util/JsonValue.cpp src/client/systems/model/BlockEntities.cpp ${PERLIN_PHYSICS_SOURCES})
target_include_directories(java189_play_selftest PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_compile_features(java189_play_selftest PRIVATE cxx_std_23)
target_link_libraries(java189_play_selftest PRIVATE Threads::Threads)
add_test(NAME java189_play_selftest COMMAND java189_play_selftest)

perlin_selftest(java189_mining_selftest tests/java/1.8.9/java189_mining_selftest.cpp)

add_executable(java189_world_selftest tests/java/1.8.9/java189_world_selftest.cpp ${PERLIN_PHYSICS_SOURCES})
target_include_directories(java189_world_selftest PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_compile_features(java189_world_selftest PRIVATE cxx_std_23)
add_test(NAME java189_world_selftest COMMAND java189_world_selftest)

add_library(java1201_test_motion OBJECT
    src/world/movement/java/1.20.1/Physics.cpp
    src/world/movement/java/1.20.1/Pistons.cpp)
target_include_directories(java1201_test_motion PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_compile_features(java1201_test_motion PRIVATE cxx_std_23)

add_executable(java189_movement_selftest
    tests/java/1.8.9/java189_movement_selftest.cpp
    ${PERLIN_PHYSICS_SOURCES}
    $<TARGET_OBJECTS:java1201_test_motion>)
target_include_directories(java189_movement_selftest PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_compile_features(java189_movement_selftest PRIVATE cxx_std_23)
add_test(NAME java189_movement_selftest COMMAND java189_movement_selftest)

add_executable(java189_parity_selftest tests/java/1.8.9/java189_parity_selftest.cpp
    ${PERLIN_PHYSICS_SOURCES} ${PERLIN_LEVEL_SOURCES} src/util/JsonValue.cpp)
target_include_directories(java189_parity_selftest PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_compile_features(java189_parity_selftest PRIVATE cxx_std_23)
target_link_libraries(java189_parity_selftest PRIVATE Threads::Threads)
add_test(NAME java189_parity_selftest COMMAND java189_parity_selftest)

add_executable(java1122_physics_selftest
    tests/java/1.12.2/java1122_physics_selftest.cpp
    ${PERLIN_PHYSICS_SOURCES})
target_include_directories(java1122_physics_selftest PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_compile_features(java1122_physics_selftest PRIVATE cxx_std_23)
add_test(NAME java1122_physics_selftest COMMAND java1122_physics_selftest)

add_executable(java1122_boat_selftest
    tests/java/1.12.2/java1122_boat_selftest.cpp
    ${PERLIN_PHYSICS_SOURCES})
target_include_directories(java1122_boat_selftest PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_compile_features(java1122_boat_selftest PRIVATE cxx_std_23)
add_test(NAME java1122_boat_selftest COMMAND java1122_boat_selftest)
foreach(java_physics_test java1122_boat_selftest java1122_physics_selftest java189_world_selftest java189_movement_selftest java189_parity_selftest java189_play_selftest)
    if(MSVC)
        target_compile_options(${java_physics_test} PRIVATE /fp:strict)
    else()
        target_compile_options(${java_physics_test} PRIVATE -fno-fast-math -ffp-contract=off)
    endif()
endforeach()

add_executable(java189_oauth_selftest tests/java/1.8.9/java189_oauth_selftest.cpp
    src/client/services/account/JavaLogin.cpp src/util/JsonValue.cpp)
target_include_directories(java189_oauth_selftest PRIVATE src)
target_compile_features(java189_oauth_selftest PRIVATE cxx_std_23)
target_link_libraries(java189_oauth_selftest PRIVATE Threads::Threads)
add_test(NAME java189_oauth_selftest COMMAND java189_oauth_selftest)

perlin_selftest(java189_inventory_selftest
    tests/java/1.8.9/java189_inventory_selftest.cpp
    src/util/JsonValue.cpp)
target_link_libraries(java189_inventory_selftest PRIVATE java_inventory_test_support)
add_test(NAME java_session_sources_selftest COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/java_session_sources_selftest.py)

perlin_selftest(java189_controller_selftest
    tests/java/1.8.9/java189_controller_selftest.cpp
    src/util/JsonValue.cpp)
target_link_libraries(java189_controller_selftest PRIVATE java_inventory_test_support)

perlin_selftest(java189_screens_selftest tests/java/1.8.9/java189_screens_selftest.cpp)
target_link_libraries(java189_screens_selftest PRIVATE java_inventory_test_support)

add_executable(java189_teams_selftest
    tests/java/1.8.9/java189_teams_selftest.cpp
    src/network/java/JavaProtocol.cpp)
target_include_directories(java189_teams_selftest PRIVATE src)
target_compile_features(java189_teams_selftest PRIVATE cxx_std_23)
target_link_libraries(java189_teams_selftest PRIVATE miniz OpenSSL::Crypto)
add_test(NAME java189_teams_selftest COMMAND java189_teams_selftest)

perlin_selftest(title_protocol_picker_selftest tests/title_protocol_picker_selftest.cpp
    src/client/ui/SceneKit.cpp src/client/ui/Scene.cpp src/client/systems/text/FormatCodes.cpp
    src/client/ui/TitleProtocolPicker.cpp src/network/java/JavaTarget.cpp)

perlin_selftest(java189_gui_backdrop_selftest tests/java/1.8.9/java189_gui_backdrop_selftest.cpp
    src/client/ui/SceneKit.cpp src/client/ui/Scene.cpp src/client/systems/text/FormatCodes.cpp)

add_executable(java1201_selftest tests/java/1.20.1/java1201_selftest.cpp
    src/client/ui/JavaAdvancements.cpp src/client/ui/SceneKit.cpp
    src/client/ui/Scene.cpp src/client/systems/text/FormatCodes.cpp
    src/network/java/JavaCreative.cpp
    src/network/java/JavaChat.cpp
    src/network/java/JavaInventory.cpp src/network/java/JavaInventoryClicks.cpp src/util/JsonValue.cpp
    src/network/java/1.20.1/Java1201Chat.cpp src/network/java/1.20.1/Java1201Pack.cpp
    src/network/java/1.20.1/Java1201Play.cpp src/network/java/1.20.1/Java1201Recipes.cpp
    src/network/java/1.20.1/Java1201.cpp src/network/java/JavaTarget.cpp src/network/java/JavaProtocol.cpp
    src/network/java/JavaConnection.cpp src/network/java/JavaWire.cpp src/util/ModSocket.cpp src/util/WebSocket.cpp)
target_include_directories(java1201_selftest PRIVATE src)
target_compile_features(java1201_selftest PRIVATE cxx_std_23)
target_link_libraries(java1201_selftest PRIVATE miniz OpenSSL::Crypto Threads::Threads)
if(WIN32)
    target_link_libraries(java1201_selftest PRIVATE ws2_32)
endif()
add_test(NAME java1201_selftest COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/java/1.20.1/java1201_connection_fixture.py" "$<TARGET_FILE:java1201_selftest>")
set_tests_properties(java1201_selftest PROPERTIES TIMEOUT 30)

add_library(java_session_test_objects OBJECT
    src/network/java/JavaChat.cpp
    src/client/systems/multiplayer/java/Session.cpp
    src/client/systems/multiplayer/java/1.8.9/Session.cpp
    src/client/systems/multiplayer/java/1.12.2/Session.cpp
    src/client/systems/multiplayer/java/1.20.1/Session.cpp
    src/network/java/1.20.1/Java1201.cpp src/network/java/1.20.1/Java1201Play.cpp src/network/java/1.20.1/Java1201Recipes.cpp
    src/network/java/JavaInventory.cpp src/network/java/JavaInventoryClicks.cpp
    src/network/java/JavaTarget.cpp src/network/java/JavaWire.cpp src/util/JsonValue.cpp)
target_include_directories(java_session_test_objects PRIVATE src)
target_compile_features(java_session_test_objects PRIVATE cxx_std_23)
target_link_libraries(java_session_test_objects PRIVATE miniz OpenSSL::Crypto Threads::Threads)

add_executable(java_version_session_selftest tests/java_version_session_selftest.cpp
    $<TARGET_OBJECTS:java_session_test_objects>
    src/network/java/JavaProtocol.cpp
    src/network/java/JavaConnection.cpp
    src/util/ModSocket.cpp
    src/util/WebSocket.cpp)
target_include_directories(java_version_session_selftest PRIVATE src)
target_compile_features(java_version_session_selftest PRIVATE cxx_std_23)
target_link_libraries(java_version_session_selftest PRIVATE miniz OpenSSL::Crypto Threads::Threads)
if(WIN32)
    target_link_libraries(java_version_session_selftest PRIVATE ws2_32)
endif()
add_test(NAME java_version_session_selftest COMMAND java_version_session_selftest)

add_executable(java189_connection_selftest tests/java/1.8.9/java189_connection_selftest.cpp
    $<TARGET_OBJECTS:java_session_test_objects>
    src/network/java/JavaProtocol.cpp
    src/network/java/JavaConnection.cpp
    src/util/ModSocket.cpp
    src/util/WebSocket.cpp)
target_include_directories(java189_connection_selftest PRIVATE src)
target_compile_features(java189_connection_selftest PRIVATE cxx_std_23)
target_link_libraries(java189_connection_selftest PRIVATE miniz OpenSSL::Crypto Threads::Threads)
if(WIN32)
    target_link_libraries(java189_connection_selftest PRIVATE ws2_32)
endif()
add_test(NAME java189_connection_selftest COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/java189_connection_fixture.py" "$<TARGET_FILE:java189_connection_selftest>")
set_tests_properties(java189_connection_selftest PROPERTIES TIMEOUT 30)

add_executable(java1122_connection_selftest tests/java/1.12.2/java1122_connection_selftest.cpp
    $<TARGET_OBJECTS:java_session_test_objects>
    src/network/java/JavaProtocol.cpp
    src/network/java/JavaConnection.cpp
    src/util/ModSocket.cpp
    src/util/WebSocket.cpp)
target_include_directories(java1122_connection_selftest PRIVATE src)
target_compile_features(java1122_connection_selftest PRIVATE cxx_std_23)
target_link_libraries(java1122_connection_selftest PRIVATE miniz OpenSSL::Crypto Threads::Threads)
if(WIN32)
    target_link_libraries(java1122_connection_selftest PRIVATE ws2_32)
endif()
add_test(NAME java1122_connection_selftest COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/java1122_connection_fixture.py" "$<TARGET_FILE:java1122_connection_selftest>")
set_tests_properties(java1122_connection_selftest PROPERTIES TIMEOUT 30)

foreach(java_test IN ITEMS java1122_session_selftest java189_movement_selftest
        java189_inventory_selftest java189_controller_selftest java189_screens_selftest
        java1201_selftest java_version_session_selftest java189_connection_selftest java1122_connection_selftest)
    target_sources(${java_test} PRIVATE $<TARGET_OBJECTS:java1201_test_traits>)
endforeach()
