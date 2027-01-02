cmake_minimum_required(VERSION 3.28)

if(NOT DEFINED CMAKE_POLICY_VERSION_MINIMUM)
    set(CMAKE_POLICY_VERSION_MINIMUM 3.10)
endif()
set(CMAKE_POLICY_DEFAULT_CMP0091 NEW)
set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
set(CMAKE_POLICY_DEFAULT_CMP0074 NEW)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

project(perlite VERSION 0.2.0 LANGUAGES C CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(PERLITE_TOP_LEVEL ON)
    set(CMAKE_CXX_STANDARD 23)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
        set(CMAKE_BUILD_TYPE Release)
    endif()
    if(WIN32)
        set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    endif()
    # The static OpenSSL of a Linux distribution cannot go into the shared library.
    if(NOT DEFINED OPENSSL_USE_STATIC_LIBS AND UNIX AND NOT APPLE)
        set(OPENSSL_USE_STATIC_LIBS OFF)
    endif()
    set(PERLIN_WASM3 ON)
else()
    set(PERLITE_TOP_LEVEL OFF)
endif()

option(PERLITE_NETHERNET "NetherNet transport (libdatachannel); without it only loopback connections work" ON)
option(PERLITE_BUILD_SHARED "Build the perlite shared library with the C embedding API" ${PERLITE_TOP_LEVEL})
option(PERLITE_BUILD_EXE "Build the perlite executable" ${PERLITE_TOP_LEVEL})
option(PERLITE_BUILD_TESTS "Build the Perlite tests" ${PERLITE_TOP_LEVEL})
if(PERLITE_BUILD_EXE AND NOT PERLITE_NETHERNET)
    message(FATAL_ERROR "The standalone Perlite server requires NetherNet. Disable PERLITE_BUILD_EXE for a private embedded-only build.")
endif()
option(PERLITE_LEVELDB "Save worlds in the Bedrock LevelDB format (needs zlib)" ON)

get_filename_component(PERLIN_REPOSITORY_DIR "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
set(PERLIN_DATA_DIR "${PERLIN_REPOSITORY_DIR}/resources/data")
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake" "${PERLIN_REPOSITORY_DIR}/cmake")
if(PERLITE_TOP_LEVEL)
    include(CPM)
    include(PerlinApiPackage)
    include(PerlinOpenSSL)
    include(PerlinSharedDependencies)
endif()
include(PerliteDependencies)
include(EnTT)
include(PerlinCommon)
set(PERLIN_PROTOCOL_CURRENT_ONLY ${PERLITE_TOP_LEVEL})
include(PerlinProtocol)
include(PerliteBedrockData)

set(PERLITE_SOURCES
    src/embed/CApi.cpp
    src/embed/HostConfig.cpp
    src/embed/LocalWorld.cpp
    src/network/auth/Handshake.cpp
    src/network/auth/LoginVerifier.cpp
    src/network/loopback/LocalChannel.cpp
    src/network/loopback/LoopbackListener.cpp
    src/network/session/ChunkStreamer.cpp
    src/network/session/EntityView.cpp
    src/network/session/LoginHandler.cpp
    src/network/session/PlayerData.cpp
    src/network/session/PlayerState.cpp
    src/network/session/ClientLink.cpp
    src/network/session/InventoryPackets.cpp
    src/network/session/Messages.cpp
    src/network/session/PlayerView.cpp
    src/network/session/Position.cpp
    src/network/session/Skins.cpp
    src/network/session/handler/Actions.cpp
    src/network/session/handler/Chat.cpp
    src/network/session/handler/Connection.cpp
    src/network/session/handler/Inventory.cpp
    src/network/session/handler/Items.cpp
    src/network/session/handler/Movement.cpp
    src/network/session/handler/Routes.cpp
    src/network/session/handler/Social.cpp
    src/network/session/Session.cpp
    src/network/session/WorldSync.cpp
    src/plugin/api/ActorOps.cpp
    src/plugin/api/BlockOps.cpp
    src/plugin/api/CommandOps.cpp
    src/plugin/api/ContentOps.cpp
    src/plugin/api/EntityOps.cpp
    src/plugin/api/ItemOps.cpp
    src/plugin/api/JobOps.cpp
    src/plugin/api/MachineOps.cpp
    src/plugin/api/MessageOps.cpp
    src/plugin/api/PlayerOps.cpp
    src/plugin/api/RecipeOps.cpp
    src/plugin/api/VolumeOps.cpp
    src/plugin/api/WorldOps.cpp
    src/plugin/ApiTypes.cpp
    src/plugin/ContentRegistry.cpp
    src/plugin/CustomProjectiles.cpp
    src/plugin/PluginEvents.cpp
    src/plugin/PluginHost.cpp
    src/plugin/VolumeEdits.cpp
    src/server/Config.cpp
    src/server/Server.cpp
    src/server/GameData.cpp
    src/server/ItemPackets.cpp
    src/server/TickTimer.cpp
    src/server/blocks/BlockBreaking.cpp
    src/server/blocks/BlockDrops.cpp
    src/server/blocks/BlockPlacement.cpp
    src/server/blocks/BlockReading.cpp
    src/server/blocks/BlockRules.cpp
    src/server/blocks/BlockUpdates.cpp
    src/server/blocks/BlockUse.cpp
    src/server/blocks/Buckets.cpp
    src/server/blocks/Connections.cpp
    src/server/blocks/Fire.cpp
    src/server/blocks/Fluids.cpp
    src/server/blocks/Gravity.cpp
    src/server/blocks/ItemOnBlock.cpp
    src/server/blocks/LevelBlocks.cpp
    src/server/blocks/PressurePlates.cpp
    src/server/blocks/Rails.cpp
    src/server/blocks/RandomTicks.cpp
    src/server/blocks/Redstone.cpp
    src/server/blocks/ScheduledTicks.cpp
    src/server/blocks/Sponges.cpp
    src/server/blocks/Support.cpp
    src/server/level/ActorWorlds.cpp
    src/server/level/ChunkArrivals.cpp
    src/server/level/Dimensions.cpp
    src/server/level/DroppedItems.cpp
    src/server/level/GameRules.cpp
    src/server/level/Portals.cpp
    src/server/level/SleepCycle.cpp
    src/server/level/Weather.cpp
    src/server/level/WorldClock.cpp
    src/server/level/WorldSaver.cpp
    src/server/level/WorldSpawn.cpp
    src/server/player/BlockDigging.cpp
    src/server/player/BlockTouch.cpp
    src/server/player/Equipment.cpp
    src/server/player/Foods.cpp
    src/server/player/HeldItemUse.cpp
    src/server/player/ItemClick.cpp
    src/server/player/PlayerAttack.cpp
    src/server/player/PlayerBody.cpp
    src/server/player/PlayerDamage.cpp
    src/server/player/PlayerDeath.cpp
    src/server/player/PlayerEffects.cpp
    src/server/player/PlayerList.cpp
    src/server/player/PlayerTick.cpp
    src/server/player/Presence.cpp
    src/server/player/RangedUse.cpp
    src/server/player/StackRequests.cpp
    src/server/TickRate.cpp
    src/server/ServerData.cpp
    src/server/vanilla/BedrockData.cpp
    src/server/vanilla/CreativeCatalog.cpp
    src/server/packs/ResourcePackManager.cpp
    src/server/access/Access.cpp
    src/server/access/AccessControl.cpp
    src/server/access/BanList.cpp
    src/server/commands/CommandRegistry.cpp
    src/server/commands/Console.cpp
    src/server/commands/Commands.cpp
    src/server/commands/LocateSearch.cpp
    src/server/commands/builtin/AccessCommands.cpp
    src/server/commands/builtin/BlockCommands.cpp
    src/server/commands/builtin/EffectCommands.cpp
    src/server/commands/builtin/ExecuteCommand.cpp
    src/server/commands/builtin/InfoCommands.cpp
    src/server/commands/builtin/LocateCommand.cpp
    src/server/commands/builtin/PlayerCommands.cpp
    src/server/commands/builtin/ServerCommands.cpp
    src/server/commands/builtin/WorldCommands.cpp
    src/world/level/block/VoxelShapes.cpp
    src/world/container/ContainerBehaviour.cpp
    src/world/container/ContainerKind.cpp
    src/world/container/ContainerStorage.cpp
    src/world/container/ContainerWindows.cpp
    src/world/container/Containers.cpp
    src/world/container/ItemTransfer.cpp
    src/world/container/kind/Beacon.cpp
    src/world/container/kind/BrewingStand.cpp
    src/world/container/kind/Campfire.cpp
    src/world/container/kind/Chest.cpp
    src/world/container/kind/Crafter.cpp
    src/world/container/kind/Dispenser.cpp
    src/world/container/kind/EnchantingTable.cpp
    src/world/container/kind/Furnace.cpp
    src/world/container/kind/Hopper.cpp
    src/world/container/kind/ShulkerBox.cpp
    src/world/crafting/Crafter.cpp
    src/world/crafting/RecipeData.cpp
    src/world/crafting/Recipes.cpp
    src/world/inventory/Inventory.cpp
    src/world/inventory/request/Ingredients.cpp
    src/world/inventory/request/StackRequest.cpp
    src/world/inventory/request/StackWork.cpp
    src/world/inventory/request/Transfers.cpp
    src/world/inventory/request/station/Anvil.cpp
    src/world/inventory/request/station/Beacon.cpp
    src/world/inventory/request/station/Crafting.cpp
    src/world/inventory/request/station/Creative.cpp
    src/world/inventory/request/station/Enchanting.cpp
    src/world/inventory/request/station/Grindstone.cpp
    src/world/inventory/request/station/Loom.cpp
    src/world/inventory/request/station/Smithing.cpp
    src/world/inventory/Stations.cpp
    src/world/inventory/ItemNbt.cpp
    src/world/level/block/BlockCatalog.cpp
    src/world/level/block/BlockTurn.cpp
    src/world/level/block/Waterlog.cpp
    src/world/level/chunk/Chunk.cpp
    src/world/level/chunk/ChunkManager.cpp
    src/world/level/storage/LevelDb.cpp
    src/world/level/storage/WorldStorage.cpp
    src/world/loot/BedrockLoot.cpp
    src/world/loot/Loot.cpp
    src/world/loot/LootData.cpp)

file(GLOB_RECURSE PERLITE_ACTOR_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/world/actor/*.cpp")
list(APPEND PERLITE_SOURCES ${PERLITE_ACTOR_SOURCES})
file(GLOB_RECURSE PERLITE_WORLDGEN_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/world/level/levelgen/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/world/level/structure/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/world/level/end/*.cpp")
list(APPEND PERLITE_SOURCES ${PERLITE_WORLDGEN_SOURCES})

if(PERLITE_NETHERNET)
    list(APPEND PERLITE_SOURCES
        src/network/nethernet/NetherNetListener.cpp
        src/network/nethernet/SignalingServer.cpp
        src/network/nethernet/LanDiscovery.cpp
        src/network/nethernet/ServerIdentity.cpp)
else()
    list(APPEND PERLITE_SOURCES src/network/nethernet/NetherNetStub.cpp)
endif()

list(APPEND PERLITE_SOURCES "${PERLITE_BEDROCK_EMBED}")
add_library(perlite_objects OBJECT ${PERLITE_SOURCES})
if(PERLITE_TOP_LEVEL)
    set(PERLITE_LIB perlite_core)
    add_library(perlite_core STATIC $<TARGET_OBJECTS:perlite_objects>
        ${PERLIN_API_HOST_WASM3_SOURCES} ${PERLIN_API_HOST_CORE_SOURCES})
    target_link_libraries(perlite_core PRIVATE ${PERLIN_WASM_ENGINE})
else()
    # The client that embeds the server brings its own wasm runtime.
    set(PERLITE_LIB perlite_embed)
    add_library(perlite_embed STATIC $<TARGET_OBJECTS:perlite_objects>)
    target_compile_definitions(perlite_embed INTERFACE PERLITE_STATIC)
endif()
target_include_directories(${PERLITE_LIB} PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")

foreach(t perlite_objects ${PERLITE_LIB})
    target_include_directories(${t} PRIVATE src include ${PERLIN_API_INCLUDE_DIRS})
    target_compile_features(${t} PUBLIC cxx_std_23)
    set_target_properties(${t} PROPERTIES POSITION_INDEPENDENT_CODE ON CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
    target_compile_definitions(${t} PRIVATE PERLITE_BUILD_SHARED "PERLITE_DATA_DIR=\"${PERLIN_DATA_DIR}\"")
    target_link_libraries(${t} PRIVATE perlin_common perlin_protocol miniz EnTT::EnTT)
    if(PERLITE_NETHERNET)
        target_link_libraries(${t} PRIVATE datachannel-static)
        target_compile_definitions(${t} PRIVATE PERLITE_HAS_NETHERNET=1)
    endif()
    if(PERLITE_LEVELDB)
        target_link_libraries(${t} PRIVATE leveldb)
        target_compile_definitions(${t} PRIVATE PERLITE_HAS_LEVELDB=1)
    endif()
    if(WIN32)
        target_compile_definitions(${t} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
        target_link_libraries(${t} PRIVATE ws2_32 crypt32 bcrypt iphlpapi advapi32 user32)
    endif()
    if(MSVC)
        target_compile_options(${t} PRIVATE /W4 /utf-8)
    else()
        target_compile_options(${t} PRIVATE -Wall -Wextra -Wno-unused-parameter)
    endif()
endforeach()

if(NOT MSVC)
    # A seed must give the same blocks on processors with fused multiply-add.
    set_source_files_properties(${PERLITE_WORLDGEN_SOURCES} TARGET_DIRECTORY perlite_objects PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
endif()

if(PERLITE_BUILD_SHARED)
    add_library(perlite_shared SHARED src/embed/ShimExports.cpp)
    set_target_properties(perlite_shared PROPERTIES OUTPUT_NAME perlite CXX_VISIBILITY_PRESET hidden)
    target_include_directories(perlite_shared PRIVATE include)
    target_compile_definitions(perlite_shared PRIVATE PERLITE_BUILD_SHARED)
    if(MSVC)
        target_link_options(perlite_shared PRIVATE "/WHOLEARCHIVE:$<TARGET_FILE:perlite_core>")
    elseif(APPLE)
        target_link_options(perlite_shared PRIVATE "LINKER:-force_load,$<TARGET_FILE:perlite_core>")
    else()
        target_link_options(perlite_shared PRIVATE -Wl,--whole-archive "$<TARGET_FILE:perlite_core>" -Wl,--no-whole-archive)
    endif()
    target_link_libraries(perlite_shared PRIVATE perlite_core)
    install(TARGETS perlite_shared RUNTIME DESTINATION . LIBRARY DESTINATION . ARCHIVE DESTINATION sdk/lib)
    install(DIRECTORY include/ DESTINATION sdk/include)
endif()

if(PERLITE_BUILD_EXE)
    add_executable(perlite src/main/Main.cpp src/main/ServerLog.cpp)
    target_include_directories(perlite PRIVATE src include ${PERLIN_API_INCLUDE_DIRS})
    target_link_libraries(perlite PRIVATE perlite_core perlin_common perlin_protocol miniz EnTT::EnTT)
    if(UNIX AND NOT APPLE)
        target_link_options(perlite PRIVATE $<$<CONFIG:Release>:-s>)
    endif()
    # Ship the commented default settings next to the program.
    add_custom_command(TARGET perlite POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/server.properties"
                "$<TARGET_FILE_DIR:perlite>/server.properties")
    install(TARGETS perlite RUNTIME DESTINATION .)
    install(FILES server.properties DESTINATION .)
    install(FILES "${PERLIN_DATA_DIR}/blocks/block_states.json" "${PERLIN_DATA_DIR}/blocks/block_versions.json"
        "${PERLIN_DATA_DIR}/blocks/block_destroy.tsv" DESTINATION data/blocks)
endif()

# The macOS, iOS, Android, FreeBSD and web builds use libc++, which lacks some C++20/23 library
# features that libstdc++ and MSVC have; stop at configure time on every platform instead of
# failing the compile on only some of them.
find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_FOUND)
    execute_process(
        COMMAND ${Python3_EXECUTABLE} ${PERLIN_REPOSITORY_DIR}/tools/check_portability.py ${CMAKE_CURRENT_SOURCE_DIR}
        RESULT_VARIABLE PERLITE_PORTABILITY_RESULT
        OUTPUT_VARIABLE PERLITE_PORTABILITY_OUTPUT)
    if(NOT PERLITE_PORTABILITY_RESULT EQUAL 0)
        message(FATAL_ERROR "Non-portable standard library use:\n${PERLITE_PORTABILITY_OUTPUT}")
    endif()
endif()

if(PERLITE_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
    if(Python3_FOUND)
        add_test(NAME libcxx_portability COMMAND ${Python3_EXECUTABLE} ${PERLIN_REPOSITORY_DIR}/tools/check_portability.py ${CMAKE_CURRENT_SOURCE_DIR})
    endif()
    if(Python3_FOUND AND COMMAND perlin_api_add_checks)
        perlin_api_add_checks(SERVER "${CMAKE_CURRENT_SOURCE_DIR}/src")
    endif()
endif()
