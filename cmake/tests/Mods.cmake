if(PERLIN_WASM3)
    set(PERLIN_MOD_RUNTIME_SOURCE ${PERLIN_API_HOST_WASM3_SOURCES})
else()
    set(PERLIN_MOD_RUNTIME_SOURCE ${PERLIN_API_HOST_WASMEDGE_SOURCES})
endif()
file(GLOB PERLIN_MOD_MANAGER_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/client/systems/mods/*.cpp")

perlin_selftest(mod_target_selftest tests/mod_target_selftest.cpp src/util/JsonValue.cpp)

add_executable(mod_selftest
    tests/mod_selftest.cpp
    ${PERLIN_MOD_MANAGER_SOURCES}
    ${PERLIN_MOD_RUNTIME_SOURCE}
    ${PERLIN_API_HOST_CORE_SOURCES} src/util/JsonValue.cpp)
target_include_directories(mod_selftest PRIVATE src ${PERLIN_API_INCLUDE_DIRS})
target_link_libraries(mod_selftest PRIVATE ${PERLIN_WASM_ENGINE} miniz Threads::Threads)
target_compile_features(mod_selftest PRIVATE cxx_std_23)

add_executable(mod_scope_test
    tests/mod_scope_test.cpp
    ${PERLIN_MOD_MANAGER_SOURCES}
    ${PERLIN_MOD_RUNTIME_SOURCE}
    ${PERLIN_API_HOST_CORE_SOURCES} src/util/JsonValue.cpp)
target_include_directories(mod_scope_test PRIVATE src ${PERLIN_API_INCLUDE_DIRS})
target_link_libraries(mod_scope_test PRIVATE ${PERLIN_WASM_ENGINE} miniz Threads::Threads)
target_compile_features(mod_scope_test PRIVATE cxx_std_23)
add_test(NAME mod_scope_test COMMAND mod_scope_test)
set(PERLIN_TEST_PLUGINS "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/plugins")
if(PERLIN_WASM3)
    add_test(NAME mod_selftest COMMAND mod_selftest
        "${PERLIN_TEST_PLUGINS}/hello32.wasm" "${PERLIN_TEST_PLUGINS}/loop_32.wasm")
else()
    add_test(NAME mod_selftest COMMAND mod_selftest
        "${PERLIN_TEST_PLUGINS}/hello64.wasm" "${PERLIN_TEST_PLUGINS}/hello32.wasm"
        "${PERLIN_TEST_PLUGINS}/loop_64.wasm" "${PERLIN_TEST_PLUGINS}/loop_32.wasm")
endif()
