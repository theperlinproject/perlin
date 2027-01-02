#pragma once
#include "host/PluginDataCodec.hpp"
#include "network/Connection.hpp"
#include "network/loopback/LoopbackListener.hpp"
#include "network/session/Session.hpp"
#include "plugin/ContentRegistry.hpp"
#include "plugin/CustomProjectiles.hpp"
#include "plugin/PluginEvents.hpp"
#include "plugin/PluginHost.hpp"
#include "plugin/PluginRecipes.hpp"
#include "plugin/VolumeEdits.hpp"
#include "server/Config.hpp"
#include "server/ItemPackets.hpp"
#include "server/TickRate.hpp"
#include "server/access/AccessControl.hpp"
#include "server/blocks/BlockBreaking.hpp"
#include "server/blocks/BlockDrops.hpp"
#include "server/blocks/BlockPlacement.hpp"
#include "server/blocks/BlockRules.hpp"
#include "server/blocks/BlockUpdates.hpp"
#include "server/blocks/BlockUse.hpp"
#include "server/blocks/Buckets.hpp"
#include "server/blocks/Connections.hpp"
#include "server/blocks/Fire.hpp"
#include "server/blocks/Fluids.hpp"
#include "server/blocks/Gravity.hpp"
#include "server/blocks/ItemOnBlock.hpp"
#include "server/blocks/LevelBlocks.hpp"
#include "server/blocks/PressurePlates.hpp"
#include "server/blocks/Rails.hpp"
#include "server/blocks/RandomTicks.hpp"
#include "server/blocks/Redstone.hpp"
#include "server/blocks/Sponges.hpp"
#include "server/blocks/Support.hpp"
#include "server/commands/CommandRegistry.hpp"
#include "server/commands/Console.hpp"
#include "server/commands/LocateSearch.hpp"
#include "server/level/ActorSurroundings.hpp"
#include "server/level/ActorWorlds.hpp"
#include "server/level/ChunkArrivals.hpp"
#include "server/level/Dimensions.hpp"
#include "server/level/DroppedItems.hpp"
#include "server/level/GameRules.hpp"
#include "server/level/Portals.hpp"
#include "server/level/SleepCycle.hpp"
#include "server/level/Weather.hpp"
#include "server/level/WorldClock.hpp"
#include "server/level/WorldSaver.hpp"
#include "server/level/WorldSpawn.hpp"
#include "server/packs/ResourcePackManager.hpp"
#include "server/player/BlockDigging.hpp"
#include "server/player/BlockTouch.hpp"
#include "server/player/Equipment.hpp"
#include "server/player/HeldItemUse.hpp"
#include "server/player/ItemClick.hpp"
#include "server/player/PlayerAttack.hpp"
#include "server/player/PlayerDamage.hpp"
#include "server/player/PlayerDeath.hpp"
#include "server/player/PlayerEffects.hpp"
#include "server/player/PlayerList.hpp"
#include "server/player/Presence.hpp"
#include "server/player/RangedUse.hpp"
#include "server/player/StackRequests.hpp"
#include "world/container/ContainerWindows.hpp"
#include "world/container/Containers.hpp"
#include "world/level/end/DragonFight.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <string>

namespace perlin::server {
    enum class StartStep;

    // Builds the parts of the server and runs their tick steps in order. Everything else is done by
    // the parts, which know only what they were given here.
    class Server {
    public:
        explicit Server(ServerConfig config);
        ~Server();

        // onStep hears about each step on the calling thread. RequestStop ends the start early.
        bool Start(std::string& error, const std::function<void(StartStep)>& onStep = {});
        void Run();
        void Tick();
        void Stop();
        // Pauses a private server from the host's thread, in order with the loopback packets.
        bool SetEmbeddedPaused(bool paused);
        void RequestStop() {
            stopRequested = true;
        }
        // Makes Run look at its work now, from any thread.
        void Wake() {
            messages.Wake();
        }
        bool StopRequested() const {
            return stopRequested;
        }
        void RunConsoleCommand(const std::string& line);
        LoopbackListener& Loopback() {
            return loopback;
        }

        ServerConfig config;

    private:
        std::unique_ptr<ThreadPool> ownWorkers;
        ThreadPool& workers;
        // Before the dimensions: the chunk workers wake it until they are gone.
        EventQueue messages;

    public:
        Console console;
        ItemPackets itemPackets;
        ResourcePackManager packs;
        PlayerList players{console};
        TickRate rate{static_cast<double>(std::max<uint32_t>(1, config.tickRate))};
        AccessControl access{config, players};

        WorldClock clock;
        GameRules rules{players};
        Dimensions dimensions{config, workers, messages};
        WorldSpawn spawn{dimensions, players};
        Weather weather{rules, dimensions, players};
        SleepCycle sleep{rules, players, clock, weather};
        BlockRuleTable blockRules;
        BlockUpdates updates{players, dimensions, workers};
        LevelBlocks blocks{dimensions, updates, clock};

        PluginHost plugins;
        mods::PluginAsync pluginJobs{mods::PluginDataCodec};
        PluginRecipes pluginRecipes;
        PluginEvents events{plugins, players, dimensions, actors};
        ActorSurroundings surroundings{config, players,  dimensions, blocks,  rules,
                                       clock,  weather,  actors,     fight,   items,
                                       drops,  redstone, events,     workers, blockRules};
        ActorWorlds actors{surroundings};
        DragonFight fight{surroundings};
        DroppedItems items{actors, events};

        Redstone redstone{blocks, clock, CircuitSurroundings()};
        PressurePlates plates{redstone, players, actors};
        Containers containers{blocks, blockRules, updates, players, redstone, items, windows};
        ContainerWindows windows{containers, blocks, blockRules, players, redstone, items, events};
        BlockDrops drops{config, blocks, items, actors, containers};
        Gravity gravity{blocks, actors.In(kOverworld)};
        Support support{blocks, blockRules, rules, drops, players};
        Connections connections{blocks, dimensions, blockRules};
        Rails rails{blocks};
        Fluids fluids{blocks, blockRules, drops, players, &config};
        Fire fire{blocks, blockRules, rules, weather, actors};
        Sponges sponges{blocks, blockRules, config, rules, weather, drops, players};
        RandomTicks randomTicks{config, dimensions, players, blocks, blockRules,
                                rules,  weather,    clock,   drops, sponges};

        Presence presence{players, dimensions, actors, windows, rules, weather, events};
        Portals portals{blocks, blockRules, dimensions, players, rules, spawn, fight, presence};
        Buckets buckets{blocks, blockRules, fluids, players, actors, items};
        ItemOnBlock itemOnBlock{blocks, buckets, fire, portals, fight, actors, players, randomTicks};
        BlockPlacement placement{blocks,      blockRules, support, rails,
                                 itemOnBlock, containers, players, events};
        BlockBreaking breaking{blocks,  blockRules, drops,   containers, support,
                               rules,      players, events,     equipment};
        BlockUse blockUse{blocks, blockRules, redstone, windows, containers, players, sleep, drops, actors, rules};

        // What players do and what happens to them.
        BlockTouches touches;
        BlockDigging digging{blocks, touches, players, breaking, fire};
        Equipment equipment{players, digging};
        PlayerEffects effects{clock, damage};
        PlayerDeath death{config, rules, players, events,  windows, items,
                          actors, spawn, effects, digging, presence};
        PlayerDamage damage{config, rules, players, events, effects, equipment, death};
        PlayerAttack attack{rules, weather, players, actors, redstone, events, damage, equipment};
        RangedUse ranged{clock, weather, players, actors, equipment};
        HeldItemUse itemUse{blocks, players, items, events, effects, ranged};
        ItemClick clicks{blocks, blockUse, placement, digging, equipment, itemUse, ranged, events};
        StackRequests requests{rate, players, windows, items, events};

        VolumeEdits volumes{dimensions, blocks};
        CustomProjectiles projectiles{blocks, actors, players};
        ContentRegistry content{config, dimensions, players, actors};
        WorldSaver saver{
            {config, clock, rules, weather, spawn, dimensions, players, containers, actors, portals, fight}};
        ChunkArrivals arrivals{{config, dimensions, blocks, containers, connections, redstone, actors, fight,
                                spawn, saver, content, events}};
        LocateSearch locate;
        CommandRegistry commands{{players, spawn, &config}, console, plugins, events};

        // Sessions stop sending chunks for the tick once this passes. Each still sends at least one.
        std::chrono::steady_clock::time_point chunkSendDeadline{};

    private:
        struct Step;
        static const Step worldSteps[];

        Redstone::Outside CircuitSurroundings();
        void AddContainerKinds();
        void AddPluginOps();
        void AddCommands();
        void UnloadPlugins();
        void PrepareSpawnArea();
        void Serve();
        void TakeMessages();
        void ShowMovement();
        void TickSessions();

        LoopbackListener loopback;
        std::unique_ptr<Listener> nethernet;
        int32_t shieldItemId = -1;
        uint64_t nextRuntimeId = 1;
        size_t firstSession = 0;
        int unloadCountdown = 100;
        // Read by the signalling and LAN discovery threads, written once per tick.
        std::atomic<int> onlineCount{0};
        std::atomic<bool> stopRequested{false};
        bool started = false;
    };
}
