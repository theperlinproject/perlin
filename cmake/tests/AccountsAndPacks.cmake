add_executable(auth_selftest
    tests/auth_selftest.cpp
    tests/auth/AccountFixture.cpp tests/auth/AccountLifecycle.cpp
    ${PERLIN_XBOX_AUTH_SOURCES}
    src/network/XboxRelyingParties.cpp
    src/network/TokenStore.cpp
    src/network/AtomicFile.cpp
    src/network/SecretVault.cpp
    src/network/vault/DpapiVault.cpp
    src/network/vault/KeychainVault.cpp
    src/network/vault/LibsecretVault.cpp
    src/network/vault/KeystoreVault.cpp
    src/network/bedrock/LoginBuilder.cpp
    src/network/bedrock/ClientIdentity.cpp
    src/network/Http.cpp
    src/network/CaBundle.cpp
    src/network/bedrock/PacketCipher.cpp
    src/network/bedrock/PacketCipherHandshake.cpp
    src/client/systems/resources/SkinLoader.cpp
    src/client/systems/resources/TextureLoader.cpp
    src/util/Json.cpp)
target_include_directories(auth_selftest PRIVATE src "${stb_SOURCE_DIR}" "${httplib_SOURCE_DIR}")
target_compile_definitions(auth_selftest PRIVATE CPPHTTPLIB_OPENSSL_SUPPORT OPENSSL_SUPPRESS_DEPRECATED)
target_link_libraries(auth_selftest PRIVATE glaze::glaze miniz OpenSSL::SSL OpenSSL::Crypto Threads::Threads ${CMAKE_DL_LIBS})
if(WIN32)
    target_link_libraries(auth_selftest PRIVATE ws2_32 crypt32 winhttp)
elseif(APPLE)
    target_link_libraries(auth_selftest PRIVATE "-framework Security" "-framework CoreFoundation")
    target_compile_definitions(auth_selftest PRIVATE CPPHTTPLIB_USE_CERTS_FROM_MACOSX_KEYCHAIN)
endif()
target_compile_features(auth_selftest PRIVATE cxx_std_23)
add_test(NAME auth_selftest COMMAND auth_selftest)

add_executable(token_store_selftest
    tests/token_store_selftest.cpp
    src/network/TokenStore.cpp
    src/network/AtomicFile.cpp
    src/network/SecretVault.cpp
    src/network/vault/DpapiVault.cpp
    src/network/vault/KeychainVault.cpp
    src/network/vault/LibsecretVault.cpp
    src/network/vault/KeystoreVault.cpp
    src/util/Json.cpp)
target_include_directories(token_store_selftest PRIVATE src)
target_link_libraries(token_store_selftest PRIVATE glaze::glaze OpenSSL::Crypto Threads::Threads ${CMAKE_DL_LIBS})
if(WIN32)
    target_link_libraries(token_store_selftest PRIVATE crypt32)
elseif(APPLE)
    target_link_libraries(token_store_selftest PRIVATE "-framework Security" "-framework CoreFoundation")
endif()
target_compile_features(token_store_selftest PRIVATE cxx_std_23)
add_test(NAME token_store_selftest COMMAND token_store_selftest)

add_executable(pack_download_retry_selftest tests/pack_download_retry_selftest.cpp
    src/client/systems/multiplayer/PackDownloader.cpp)
target_link_libraries(pack_download_retry_selftest PRIVATE perlin_protocol OpenSSL::Crypto)
target_compile_features(pack_download_retry_selftest PRIVATE cxx_std_23)
add_test(NAME pack_download_retry_selftest COMMAND pack_download_retry_selftest)

add_executable(network_latency_selftest tests/network_latency_selftest.cpp
    src/client/systems/multiplayer/session/NetworkStats.cpp)
target_include_directories(network_latency_selftest PRIVATE src)
target_link_libraries(network_latency_selftest PRIVATE Threads::Threads)
target_compile_features(network_latency_selftest PRIVATE cxx_std_23)
add_test(NAME network_latency_selftest COMMAND network_latency_selftest)

add_executable(batch_codec_selftest tests/batch_codec_selftest.cpp
    src/network/bedrock/BatchCodec.cpp src/network/bedrock/PacketCipher.cpp)
target_include_directories(batch_codec_selftest PRIVATE src)
target_link_libraries(batch_codec_selftest PRIVATE miniz OpenSSL::Crypto Threads::Threads)
target_compile_features(batch_codec_selftest PRIVATE cxx_std_23)
add_test(NAME batch_codec_selftest COMMAND batch_codec_selftest)

perlin_selftest(weather_visuals_selftest tests/weather_visuals_selftest.cpp)
add_test(NAME weather_shader_selftest COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/weather_shader_selftest.py")

add_executable(client_control_selftest tests/client_control_selftest.cpp
    src/client/services/control/ClientControl.cpp
    src/client/systems/input/Input.cpp
    src/client/systems/input/InputManager.cpp
    src/client/systems/bindings/KeyMapping.cpp
    src/client/systems/bindings/Keys.cpp
    src/client/systems/config/Options.cpp
    src/util/Json.cpp
    src/util/Resources.cpp
    src/util/Paths.cpp)
target_include_directories(client_control_selftest PRIVATE src "${httplib_SOURCE_DIR}" "${stb_SOURCE_DIR}"
    "${concurrentqueue_SOURCE_DIR}" "${glm_SOURCE_DIR}")
target_link_libraries(client_control_selftest PRIVATE glaze::glaze Threads::Threads SDL3::SDL3)
target_compile_features(client_control_selftest PRIVATE cxx_std_23)
if(WIN32)
    target_link_libraries(client_control_selftest PRIVATE ws2_32 crypt32)
endif()
add_test(NAME client_control_selftest COMMAND client_control_selftest)

add_executable(programmer_art_selftest tests/programmer_art_selftest.cpp
    src/client/systems/resources/ProgrammerArt.cpp src/util/JsonValue.cpp)
target_include_directories(programmer_art_selftest PRIVATE src)
target_compile_features(programmer_art_selftest PRIVATE cxx_std_23)
target_link_libraries(programmer_art_selftest PRIVATE OpenSSL::Crypto)
add_test(NAME programmer_art_selftest COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/programmer_art_fixture.py" "$<TARGET_FILE:programmer_art_selftest>")

add_executable(clientassets_selftest
    tests/clientassets_selftest.cpp
    src/client/systems/resources/ClientAssets.cpp
    src/client/systems/resources/TextureLoader.cpp
    src/util/Json.cpp)
target_include_directories(clientassets_selftest PRIVATE src "${stb_SOURCE_DIR}")
target_link_libraries(clientassets_selftest PRIVATE glaze::glaze miniz)
target_compile_features(clientassets_selftest PRIVATE cxx_std_23)
add_test(NAME weather_assets_selftest COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/weather_assets_fixture.py" $<TARGET_FILE:clientassets_selftest>)

add_executable(shaderpack_selftest
    tests/shaderpack_selftest.cpp
    src/client/systems/resources/ShaderPack.cpp
    src/util/JsonValue.cpp
    tests/BundledShaderStub.cpp)
target_include_directories(shaderpack_selftest PRIVATE src)
target_link_libraries(shaderpack_selftest PRIVATE miniz)
target_compile_features(shaderpack_selftest PRIVATE cxx_std_23)
add_test(NAME shaderpack_selftest COMMAND shaderpack_selftest)

# storage image declarations: the statement-scoped search must agree with one regex over the whole text

perlin_selftest(glsl_image_decl_selftest
    tests/glsl_image_decl_selftest.cpp
    src/client/systems/javashaders/GlslTokens.cpp)

perlin_selftest(plugin_lighting_selftest tests/plugin_lighting_selftest.cpp)

add_executable(light_selftest
    tests/light_selftest.cpp
    src/world/level/lighting/ChunkLighting.cpp
    src/world/level/lighting/LightRegistry.cpp
    src/util/Json.cpp
    ${PERLIN_LEVEL_SOURCES}
    src/world/level/block/BlockPalette.cpp src/util/Resources.cpp src/util/Paths.cpp)
target_include_directories(light_selftest PRIVATE src)
target_link_libraries(light_selftest PRIVATE glaze::glaze Threads::Threads)
target_compile_features(light_selftest PRIVATE cxx_std_23)
add_test(NAME light_selftest COMMAND light_selftest)

# the persistent light store must agree with a fresh ChunkLighting solve on every cell, across random
# chunk arrival orders, block edits, unloads and reloads

add_executable(light_store_selftest
    tests/light_store_selftest.cpp
    src/world/level/lighting/LightStore.cpp
    src/world/level/lighting/ChunkLighting.cpp
    src/world/level/lighting/LightRegistry.cpp
    src/util/Json.cpp
    ${PERLIN_LEVEL_SOURCES}
    src/world/level/block/BlockPalette.cpp src/util/Resources.cpp src/util/Paths.cpp)
target_include_directories(light_store_selftest PRIVATE src)
target_link_libraries(light_store_selftest PRIVATE glaze::glaze Threads::Threads)
target_compile_features(light_store_selftest PRIVATE cxx_std_23)
add_test(NAME light_store_selftest COMMAND light_store_selftest)

add_executable(framegen_pacer_selftest
    tests/framegen_pacer_selftest.cpp
    src/client/systems/renderer/FrameGenPacer.cpp
    src/util/GamePerformance.cpp)
target_include_directories(framegen_pacer_selftest PRIVATE src)
target_compile_features(framegen_pacer_selftest PRIVATE cxx_std_23)
target_link_libraries(framegen_pacer_selftest PRIVATE Threads::Threads)
add_test(NAME framegen_pacer_selftest COMMAND framegen_pacer_selftest)
add_test(NAME framegen_reprojection_selftest COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/framegen_reprojection_selftest.py")

perlin_selftest(pack_frame_work_selftest tests/pack_frame_work_selftest.cpp)

perlin_selftest(legacy_world_selftest tests/legacy_world_selftest.cpp)

perlin_selftest(surface_resize_selftest tests/surface_resize_selftest.cpp)

perlin_selftest(android_surface_selftest tests/android_surface_selftest.cpp)
