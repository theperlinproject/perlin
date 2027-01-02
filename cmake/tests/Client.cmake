# Tests of the application itself: the session, the screens and the frame loop.
set(PERLIN_CLIENT_TEST_RESOURCES)
if(MSVC)
    # Windows keeps the embedded files in a resource script, which a library cannot carry.
    set(PERLIN_CLIENT_TEST_RESOURCES ${PERLIN_EMBED_SOURCE})
endif()
perlin_test_program(perlin_client_tests SOURCES
    tests/client/game_signals_selftest.cpp
    tests/client/ArmSwingTest.cpp
    tests/client/ArmorPacketsTest.cpp
    tests/client/ArmorTrimTest.cpp
    tests/client/AttributeReplayTest.cpp
    tests/client/AudioDirectorTest.cpp
    tests/client/AudioPacketsTest.cpp
    tests/client/BeaconShapeTest.cpp
    tests/client/BeaconWindowTest.cpp
    tests/client/CameraEffectsPacketsTest.cpp
    tests/client/ChunkPipelineTest.cpp
    tests/client/ConnectionControllersTest.cpp
    tests/client/ContainerScreenTest.cpp
    tests/client/PackFormTest.cpp
    tests/client/PackHudTest.cpp
    tests/client/CreativeInventoryTest.cpp
    tests/client/DebugOverlayTest.cpp
    tests/client/EntitySkinningTest.cpp
    tests/client/HandlerDispatchTest.cpp
    tests/client/HeldItemUseTest.cpp
    tests/client/HudScreenTest.cpp
    tests/client/InputReportingTest.cpp
    tests/client/ItemUsePacketsTest.cpp
    tests/client/JavaTraceTest.cpp
    tests/client/JoinSequenceTest.cpp
    tests/client/LevelCollisionTest.cpp
    tests/client/LightBandCacheTest.cpp
    tests/client/MovementEffectsTest.cpp
    tests/client/MovementProtocolTest.cpp
    tests/client/PackManagerTest.cpp
    tests/client/PacketBatchingTest.cpp
    tests/client/PlayerDispatchTest.cpp
    tests/client/PlayerInteractionTest.cpp
    tests/client/RangedItemTest.cpp
    tests/client/RecipePacketsTest.cpp
    tests/client/PotionLookTest.cpp
    tests/client/ServerBlockItemsTest.cpp
    tests/client/TextTokensTest.cpp
    tests/client/ServerBrowserTest.cpp
    tests/client/ServerUiPacketsTest.cpp
    tests/client/SafeAreaTest.cpp
    tests/client/SessionCodecContextTest.cpp
    tests/client/SmithingTableTest.cpp
    tests/client/StatusEffectReplayTest.cpp
    tests/client/StudioTest.cpp
    tests/client/TitleControllerTest.cpp
    tests/client/TitlePortsTest.cpp
    tests/client/WorldviewTest.cpp
    tests/client/ClientEnvironment.cpp
    ${PERLIN_CLIENT_TEST_RESOURCES})
perlin_discover_tests(perlin_client_tests FILTER "*Preview*" PREFIX "preview/" ENVIRONMENT "PERLIN_PREVIEW=1")
if(PERLIN_CLIENT_TEST_RESOURCES)
    add_dependencies(perlin_client_tests perlin_shader_pack)
endif()

if(NOT CMAKE_CROSSCOMPILING AND NOT APPLE)
    add_test(NAME executable_boot_resources COMMAND Perlin --help)
    set_tests_properties(executable_boot_resources PROPERTIES FAIL_REGULAR_EXPRESSION "required resource missing"
        PASS_REGULAR_EXPRESSION "Perlin options")
endif()
