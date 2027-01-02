#include "server/level/WorldLight.hpp"
#include "server/Server.hpp"
#include "server/level/Daylight.hpp"

#include "network/auth/LoginVerifier.hpp"
#include "plugin/api/Ops.hpp"
#include "perlite/StartStep.hpp"
#include "protocol/Version.hpp"
#include "server/EmbeddedPause.hpp"
#include "server/GameData.hpp"
#include "server/JoinTerrain.hpp"
#include "server/TickTimer.hpp"
#include "server/blocks/BlockReading.hpp"
#include "server/commands/builtin/Builtins.hpp"
#include "server/player/PlayerTick.hpp"
#include "server/player/system/PlayerSystem.hpp"
#include "util/Log.hpp"
#include "util/ThreadPool.hpp"
#include "world/container/kind/Beacon.hpp"
#include "world/container/kind/BrewingStand.hpp"
#include "world/container/kind/Campfire.hpp"
#include "world/container/kind/Chest.hpp"
#include "world/container/kind/Crafter.hpp"
#include "world/container/kind/Dispenser.hpp"
#include "world/container/kind/Furnace.hpp"
#include "world/container/kind/Hopper.hpp"
#include "world/container/kind/ShulkerBox.hpp"
#include "world/level/block/BlockCatalog.hpp"
#include "world/level/block/Blocks.hpp"
#include "world/level/levelgen/bedrock/BlockTraits.hpp"
#include "world/level/storage/WorldStorage.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <random>
#include <thread>
#include <utility>

namespace perlin::server {
    namespace {
        // Mods of the last world may have left blocks, items or mobs behind.
        bool contentLeft = false;

        bool RunsPlugins(const ServerConfig& config) {
            return !config.loopbackOnly || !config.hostPluginsProvided || !config.hostPlugins.empty();
        }

        // Workers run at a lower priority than the tick, so a small machine can use all its cores.
        std::unique_ptr<ThreadPool> MakeWorkers(const ServerConfig& config) {
            const unsigned cores = HardwareThreads();
            unsigned count = std::clamp(cores <= 4 ? cores : cores - 1, 1u, 16u);
            if (config.maxThreads > 0)
                count = std::min(count, config.maxThreads);
            return std::make_unique<ThreadPool>(count, true, "Worker-Main");
        }
    }

    Server::Server(ServerConfig cfg)
        : config(std::move(cfg)), ownWorkers(config.workers ? nullptr : MakeWorkers(config)),
          workers(config.workers ? *config.workers : *ownWorkers) {
        spawn.y = FlatSurfaceY(config);
        fight.Load("");
        // Who hears of a changed block, in this order.
        blocks.OnChange([this](const BlockChange& c) {
            containers.OnBlockChanged(c);
        });
        blocks.OnChange([this](const BlockChange& c) {
            gravity.OnBlockChanged(c);
            randomTicks.OnBlockChanged(c);
        });
        blocks.OnChange([this](const BlockChange& c) {
            fluids.OnBlockChanged(c);
        });
        blocks.OnChange([this](const BlockChange& c) {
            support.OnBlockChanged(c);
        });
        blocks.OnChange([this](const BlockChange& c) {
            connections.OnBlockChanged(c);
        });
        blocks.OnChange([this](const BlockChange& c) {
            rails.OnBlockChanged(c);
        });
        blocks.OnChange([this](const BlockChange& c) {
            redstone.OnBlockChanged(c);
        });
        blocks.OnChange([this](const BlockChange& c) {
            fire.OnBlockChanged(c);
        });
        blocks.OnChange([this](const BlockChange& c) {
            sponges.OnBlockChanged(c);
        });
        blocks.OnChange([this](const BlockChange& c) {
            portals.OnBlockChanged(c);
        });
        blocks.OnChange([this](const BlockChange& c) {
            events.BlockChanged(c);
        });
        player::prepare(players.Bodies(), {config, rules, clock, weather, blocks, touches},
                        {damage, effects, itemUse});
        AddContainerKinds();
        AddPluginOps();
    }

    Server::~Server() {
        Stop();
    }

    Redstone::Outside Server::CircuitSurroundings() {
        const auto carriesNothing = [this](const BlockPos& at, uint16_t block) {
            return blocks.ReadLiquid(at) == BlockRegistry::kAir &&
                   blockRules[block].container == container::None;
        };
        const auto play = [this](const BlockPos& at, const char* sound, int data) {
            for (Session* s : players.In(at.dimension))
                s->PlaySound(sound, at.x + 0.5, at.y + 0.5, at.z + 0.5, data);
        };
        return {
            .conducts =
                [](uint16_t block) {
                    return block < bedrock::kFloodedBit && bedrock::Blocks::Get().Entry(block).full;
                },
            .analog =
                [this](const BlockPos& at) {
                    const auto reading = containers.Reading(at);
                    return reading ? reading : BlockReading(blocks.Read(at).value_or(BlockRegistry::kAir));
                },
            .movable = carriesNothing,
            .drop =
                [this](const BlockPos& at, uint16_t block) {
                    drops.Drop(at, block);
                },
            .primeTnt =
                [this](const BlockPos& at) {
                    return rules.Value("tntexplodes") != 0 &&
                           static_cast<bool>(
                               actors.In(at.dimension).Spawn().tnt(at.x + 0.5, at.y, at.z + 0.5, 80));
                },
            .opened =
                [this, play](const BlockPos& at, bool open) {
                    const uint16_t block = blocks.Read(at).value_or(BlockRegistry::kAir);
                    play(at, BlockUse::OpenSound(block, open), BlockRegistry::Instance().Hash(block));
                },
            .rang =
                [play](const BlockPos& at) {
                    play(at, "Bell", -1);
                },
            .chestViewers =
                [this](const BlockPos& at) {
                    const BlockContainer* c = containers.Find(at);
                    return c ? std::min(windows.Viewers(Containers::WindowOf(*c)), 15) : 0;
                },
            .daylight =
                [this](const BlockPos& at, bool inverted) {
                    if (at.dimension != kOverworld)
                        return inverted ? 15 : 0;
                    const auto* world = dimensions.Loaded(at.dimension);
                    if (!world)
                        return 0;
                    const int sky = lighting::measure<1>(*world, blockRules, at, 15, true);
                    const auto sun = Daylight::at(clock.TimeOfDay(), rules.Value("dodaylightcycle") != 0,
                                                  weather.Raining(), weather.Thundering());
                    return sun.power(sky, inverted);
                },
            .bedrockTiming =
                config.generator == "bedrock" || config.generator == "vanilla" || config.generator == "flat",
        };
    }

    void Server::AddContainerKinds() {
        using Window = proto::WindowType;
        using Slot = proto::ContainerSlotType;
        const auto station = [this](container::Kind kind, Window window) {
            containers.Use(kind,
                           std::make_unique<ContainerBehaviour>(ContainerBehaviour::Shape{.window = window}));
        };
        station(container::Workbench, Window::Workbench);
        station(container::Stonecutter, Window::Stonecutter);
        station(container::SmithingTable, Window::SmithingTable);
        station(container::Grindstone, Window::Grindstone);
        station(container::Loom, Window::Loom);
        station(container::Cartography, Window::Cartography);
        station(container::Anvil, Window::Anvil);
        station(container::Enchanting, Window::Enchantment);

        containers.Use(container::Chest, std::make_unique<ChestBehaviour>(blocks));
        containers.Use(container::Barrel, std::make_unique<BarrelBehaviour>());
        containers.Use(container::EnderChest, std::make_unique<EnderChestBehaviour>());
        containers.Use(container::Shulker, std::make_unique<ShulkerBoxBehaviour>(blocks, actors));
        const auto furnace = [this](container::Kind kind, int station,
                                    const ContainerBehaviour::Shape& shape) {
            containers.Use(kind, std::make_unique<FurnaceBehaviour>(shape, station, blocks, clock));
        };
        furnace(container::Furnace, 0, {3, Window::Furnace, Slot::FurnaceIngredient, "Furnace"});
        furnace(container::BlastFurnace, 1,
                {3, Window::BlastFurnace, Slot::BlastFurnaceIngredient, "BlastFurnace"});
        furnace(container::Smoker, 2, {3, Window::Smoker, Slot::SmokerIngredient, "Smoker"});
        containers.Use(container::Beacon,
                       std::make_unique<BeaconBehaviour>(blocks, blockRules, players, clock));
        containers.Use(container::BrewingStand, std::make_unique<BrewingStandBehaviour>());
        containers.Use(container::Campfire, std::make_unique<CampfireBehaviour>(blocks, items));

        containers.Use(container::Hopper, std::make_unique<HopperBehaviour>(blocks, containers, items));
        containers.Use(container::Crafter,
                       std::make_unique<CrafterBehaviour>(blocks, containers, items, players));
        containers.Use(container::Dropper,
                       std::make_unique<DropperBehaviour>(
                           ContainerBehaviour::Shape{9, Window::Dropper, Slot::Container, "Dropper"}, blocks,
                           containers, items));
        containers.Use(container::Dispenser,
                       std::make_unique<DispenserBehaviour>(
                           ContainerBehaviour::Shape{9, Window::Dispenser, Slot::Container, "Dispenser"},
                           blocks, containers, items, players, actors, fluids, fire, portals, blockRules));
    }

    void Server::AddPluginOps() {
        auto& ops = plugins.Ops();
        api::AddMessageOps(ops, players, dimensions, events);
        api::AddPlayerOps(ops, players, dimensions, presence, access);
        api::AddItemOps(ops, players, dimensions, items);
        api::AddBlockOps(ops, dimensions, blocks);
        api::AddWorldOps(ops, config, players, dimensions, rules, clock, weather, spawn, rate);
        api::AddEntityOps(ops, actors);
        api::AddActorOps(ops, actors, players, dimensions);
        api::AddRecipeOps(ops, pluginRecipes, players);
        api::AddContentOps(ops, content, dimensions, saver);
        api::AddMachineOps(ops, content, blocks, containers, windows);
        api::AddJobOps(ops, pluginJobs);
        api::AddCommandOps(ops, commands, console, players);
        api::AddVolumeOps(ops, volumes);
        api::AddProjectileOps(ops, projectiles);
        plugins.OnFailed([this](const std::string& plugin) {
            volumes.Drop(plugin);
            projectiles.Drop(plugin);
        });
    }

    void Server::AddCommands() {
        const CommandScope scope{players, spawn, &config};
        RegisterInfoCommands(commands, config, players, plugins);
        RegisterPlayerCommands(commands, scope, config, access, actors, presence);
        RegisterAccessCommands(commands, config, access, players);
        RegisterWorldCommands(commands, config, players, rules, clock, weather, spawn);
        RegisterBlockCommands(commands, dimensions, blocks);
        RegisterLocateCommand(commands, config, dimensions, spawn, locate);
        RegisterExecuteCommand(commands, scope, dimensions);
        RegisterServerCommands(commands, config, rate, clock, dimensions, players, actors, saver, [this] {
            RequestStop();
        });
        RegisterEffectCommands(commands, players, spawn);
    }

    bool Server::Start(std::string& error, const std::function<void(StartStep)>& onStep) {
        if (started)
            return true;
        const net::context::ScopedSettings codec({kBedrockProtocol, -1});
        const auto report = [&](StartStep step) {
            if (onStep)
                onStep(step);
        };
        if (config.generator == "vanilla")
            config.generator = "bedrock"; // legacy embedded hosts and configuration
        if (!worldgen::FindGenerator(config.generator)) {
            error = "unknown generator '" + config.generator + "' (bedrock, java, beta-1.7.3 or flat)";
            return false;
        }

        const auto startClock = std::chrono::steady_clock::now();
        {
            static const char* modes[] = {"SURVIVAL", "CREATIVE", "ADVENTURE", "SPECTATOR"};
            Log("perlite", "Default game type: {}", modes[std::clamp(config.gameMode, 0, 3)]);
        }
        if (config.randomSeed) {
            std::random_device device;
            config.seed = (static_cast<uint64_t>(device()) << 32) ^ device();
            config.randomSeed = false;
            Log("perlite", "No level-seed set, using random seed {}", static_cast<int64_t>(config.seed));
        }
        Log("perlite", "Preparing level \"{}\"", config.levelName);
        report(StartStep::OpenWorld);
        if (!saver.Open(error))
            return false;
        if (config.udpPublicBegin != 0 || !config.udpPublicAddress.empty())
            LogWarn(
                "perlite",
                "server-udp-ports: the public side of the mapping is not announced to clients (webrtc picks the candidate address); forward the same port numbers");
        if (!config.blockNetworkIdsAreHashes) {
            LogWarn("perlite", "block-network-ids-are-hashes=false is not supported; block ids stay hashes");
            config.blockNetworkIdsAreHashes = true;
        }
        report(StartStep::LoadData);
        if (!LoadGameData(config.blockDataDir, error))
            return false;
        // A shield stack carries one more field, so the codec needs its id before any item packet.
        if (const CatalogItem* shield = BlockCatalog::Instance().ItemByName("minecraft:shield"))
            shieldItemId = shield->networkId;
        net::context::UpdateBoundShieldItemID(shieldItemId);
        if (RunsPlugins(config) || std::exchange(contentLeft, false))
            ResetGameContent();
        contentLeft = RunsPlugins(config);
        if (stopRequested) {
            error = "stopped while starting";
            return false;
        }
        report(StartStep::PrepareTerrain);
        std::unique_ptr<TerrainBackend> terrain = CreateTerrainBackend(config, kOverworld);
        if (!terrain) {
            error = "unknown generator: " + config.generator;
            return false;
        }
        Log("perlite", "Terrain generator: {}", terrain->Name());
        // Bedrock writes a spawn far above the world until somebody has been there.
        const int ceiling = RangeOf(kOverworld).MaxY();
        const bool heightUnknown = saver.Known() && spawn.y > ceiling;
        {
            int x = 0, y = FlatSurfaceY(config), z = 0;
            const auto spawnStart = std::chrono::steady_clock::now();
            if (saver.Known()) {
                x = spawn.x;
                y = std::min(spawn.y, ceiling);
                z = spawn.z;
            } else if (!config.Flat() && terrain->FindSpawn(x, y, z))
                Log("perlite", "World spawn at {}, {}, {} ({} ms)", x, y, z,
                    static_cast<int>(std::chrono::duration<double, std::milli>(
                                         std::chrono::steady_clock::now() - spawnStart)
                                         .count()));
            spawn.x = x;
            spawn.y = y;
            spawn.z = z;
        }
        dimensions.Open(kOverworld, std::move(terrain));
        if (!saver.Known())
            saver.SaveLevel();
        arrivals.bonusChest = !saver.Known() && config.bonusChest;
        spawn.unsettled = !saver.Known() || heightUnknown;

        AddCommands();

        std::string listenError;
        if (!loopback.Start(messages, listenError)) {
            error = "loopback: " + listenError;
            return false;
        }
        if (config.xboxAuth && !config.loopbackOnly)
            auth::StartTokenKeyRefresh();
        const bool wantNetherNet = config.nethernet && !config.loopbackOnly;
        if (wantNetherNet) {
            nethernet = CreateNetherNetListener(config, [this] {
                return NetherNetServerInfo{.name = config.name,
                                           .protocol = kBedrockProtocol,
                                           .version = kBedrockVersion,
                                           .level = config.levelName,
                                           .players = onlineCount.load(),
                                           .maxPlayers = static_cast<int>(config.maxPlayers),
                                           .gameType = config.gameMode};
            });
            if (!nethernet) {
                error = "this build has no NetherNet support (rebuild with PERLITE_NETHERNET=ON), or "
                        "set loopback_only";
                return false;
            }
            if (!nethernet->Start(messages, error))
                return false;
            Log("perlite", "Starting Minecraft server on {}:{} (TCP join requests, UDP gameplay)",
                (config.bindAddress == "0.0.0.0" || config.bindAddress.empty() ? std::string("*")
                                                                               : config.bindAddress),
                config.port);
        }
        access.Load();
        report(StartStep::LoadMods);
        packs.Load(config.loopbackOnly ? std::string() : config.dataDir, config.texturepackRequired);
        if (config.loopbackOnly && config.hostPluginsProvided) {
            // A separate server instance and data directory for each local save.
            std::string folder = !config.worldFolder.empty() ? config.worldFolder : config.levelName;
            for (char& c : folder)
                if (std::string_view("/\\:*?\"<>|").find(c) != std::string_view::npos)
                    c = '_';
            if (folder.empty() || folder == "." || folder == "..")
                folder = "world";
            const std::string worldDirectory =
                saver.Storage() ? saver.Storage()->Directory()
                                : (std::filesystem::path(config.dataDir) / "worlds" / folder).string();
            plugins.LoadEmbedded(config.hostPlugins, worldDirectory);
        } else
            plugins.LoadDirectory(config.pluginDir);
        if (RunsPlugins(config))
            BlockCatalog::Instance().LockContent();
        itemPackets = ItemPackets::Build(config.Beta());
        if (!saver.LoadActors(error)) {
            UnloadPlugins();
            if (nethernet)
                nethernet->Stop();
            loopback.Stop();
            return false;
        }

        report(StartStep::Ready);
        started = true;
        PrepareSpawnArea();
        Log("perlite", "Done ({}s)! For help, type \"help\"", [&] {
            char buf[32];
            std::snprintf(
                buf, sizeof buf, "%.3f",
                std::chrono::duration<double>(std::chrono::steady_clock::now() - startClock).count());
            return std::string(buf);
        }());

        return true;
    }

    void Server::PrepareSpawnArea() {
        constexpr int kRadius = 4; // 9 x 9 chunks, the area kept loaded around spawn
        constexpr auto kLimit = std::chrono::seconds(60);
        if (config.loopbackOnly) {
            if (spawn.unsettled)
                PreloadJoinTerrain(dimensions.World(kOverworld), spawn.x, spawn.z);
            return;
        }
        Log("perlite", "Preparing start region for dimension minecraft:overworld");
        ChunkManager& world = dimensions.World(kOverworld);
        const ChunkPos centre{spawn.x >> 4, spawn.z >> 4};
        std::vector<ChunkPos> area;
        for (int dx = -kRadius; dx <= kRadius; dx++)
            for (int dz = -kRadius; dz <= kRadius; dz++)
                area.push_back({centre.x + dx, centre.z + dz});
        const auto begin = std::chrono::steady_clock::now();
        auto lastReport = begin;
        int lastPercent = -1;
        while (true) {
            size_t ready = 0;
            for (const ChunkPos& pos : area)
                ready += world.Get(pos) ? 1 : 0;
            const int percent = static_cast<int>(ready * 100 / area.size());
            const auto now = std::chrono::steady_clock::now();
            if (percent != lastPercent &&
                (now - lastReport >= std::chrono::seconds(1) || ready == area.size())) {
                Log("perlite", "Preparing spawn area: {}%", percent);
                lastReport = now;
                lastPercent = percent;
            }
            if (ready == area.size())
                break;
            if (now - begin > kLimit) {
                LogWarn("perlite", "Spawn area is still generating after {}s; finishing it in the background",
                        kLimit.count());
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            world.Pump();
        }
        Log("perlite", "Time elapsed: {} ms",
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - begin)
                .count());
    }

    void Server::UnloadPlugins() {
        plugins.UnloadAll();
        pluginJobs.Clear();
        pluginRecipes.Clear();
        volumes.Clear();
        projectiles.Clear();
    }

    void Server::Stop() {
        if (!started)
            return;
        started = false;
        Log("perlite", "Stopping server");
        locate.Stop();
        dimensions.StopWork();
        // Chunks that came in during a pause still have to give up their structure loot.
        if (rate.Paused() && saver.Storage())
            arrivals.Tick();
        saver.Close();
        players.KickAll("Server closed");
        if (nethernet)
            nethernet->Stop();
        loopback.Stop();
        UnloadPlugins();
        dimensions.Close();
    }

    void Server::Run() {
        const net::context::ScopedSettings codec({kBedrockProtocol, shieldItemId});
        using clock = std::chrono::steady_clock;
        auto next = clock::now();
        while (!stopRequested) {
            Tick();
            next += rate.Delay();
            const auto now = clock::now();
            if (next < now) {
                rate.NoteLag(std::chrono::duration_cast<std::chrono::milliseconds>(now - next));
                next = now;
                continue;
            }
            while (!stopRequested && messages.WaitUntil(next))
                Serve();
        }
        TakeMessages(); // what arrived before the stop
    }

    // Between two ticks: answers packets as they arrive and sends chunks as they are finished.
    void Server::Serve() {
        dimensions.Pump();
        TakeMessages();
        dimensions.SetViewers(players);
        if (rate.Runs())
            arrivals.Tick();
        chunkSendDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(5);
        for (int d = 0; d < kDimensionCount; d++)
            actors.In(d).SyncNews();
        for (Session* s : players.Connected())
            s->Serve();
        players.ForgetClosed();
    }

    void Server::RunConsoleCommand(const std::string& line) {
        const net::context::ScopedSettings codec({kBedrockProtocol, shieldItemId});
        commands.Run(nullptr, line);
    }

    bool Server::SetEmbeddedPaused(bool paused) {
        return QueueEmbeddedPause(messages, config.loopbackOnly, paused);
    }

    struct Server::Step {
        const char* name;
        void (*run)(Server&);
    };

    // What moves the world on, in order. A pause or /tick freeze stops all of it.
    const Server::Step Server::worldSteps[] = {
        {"time",
         [](Server& s) {
             s.clock.tick++;
             if (s.rules.Value("dodaylightcycle"))
                 s.clock.dayTime++;
         }},
        {"weather",
         [](Server& s) {
             s.weather.Tick();
         }},
        {"sleep",
         [](Server& s) {
             s.sleep.Tick();
         }},
        {"items",
         [](Server& s) {
             for (int d = 0; d < kDimensionCount; d++)
                 if (s.dimensions.Loaded(d))
                     s.actors.In(d).TickItems();
         }},
        {"chunks ready",
         [](Server& s) {
             s.arrivals.Tick();
         }},
        {"mobs",
         [](Server& s) {
             for (int d = 0; d < kDimensionCount; d++)
                 if (d == kOverworld ||
                     (s.dimensions.Loaded(d) && (!s.players.In(d).empty() || s.actors.In(d).Count() > 0)))
                     s.actors.In(d).Tick();
         }},
        {"plugin projectiles",
         [](Server& s) {
             s.projectiles.Tick([&s](const abi::EventProjectileHit& hit) {
                 s.events.ProjectileHit(hit);
             });
         }},
        {"dragon fight",
         [](Server& s) {
             s.fight.Tick();
         }},
        {"content spawns",
         [](Server& s) {
             s.content.TickSpawns();
         }},
        {"containers",
         [](Server& s) {
             s.containers.Tick();
         }},
        {"machines",
         [](Server& s) {
             s.containers.TickMachines();
         }},
        {"portals",
         [](Server& s) {
             s.portals.Tick();
         }},
        {"gravity",
         [](Server& s) {
             s.gravity.Tick();
         }},
        {"support",
         [](Server& s) {
             s.support.Tick();
         }},
        {"plates",
         [](Server& s) {
             s.plates.Tick();
         }},
        {"redstone",
         [](Server& s) {
             s.redstone.Tick();
         }},
        {"fire",
         [](Server& s) {
             s.fire.Tick();
         }},
        {"fluids",
         [](Server& s) {
             s.fluids.Tick();
         }},
        {"random ticks",
         [](Server& s) {
             s.randomTicks.Tick();
         }},
        {"plugins",
         [](Server& s) {
             s.plugins.Pump();
             s.events.ContentActors(s.clock.tick);
         }},
        {"autosave",
         [](Server& s) {
             s.saver.Autosave();
         }},
        {"plugin tick",
         [](Server& s) {
             s.events.Tick(s.clock.tick);
         }},
    };

    void Server::Tick() {
        const net::context::ScopedSettings codec({kBedrockProtocol, shieldItemId});
        rate.Begin();
        volumes.Refill();
        TickTimer timer;
        dimensions.Pump();
        timer.Mark("chunk pump");
        TakeMessages();
        dimensions.SetViewers(players);
        locate.SendAnswers(players);
        timer.Mark("network");
        const bool advanced = rate.Advance();
        if (advanced)
            for (const Step& step : worldSteps) {
                step.run(*this);
                timer.Mark(step.name);
            }
        ShowMovement();
        timer.Mark("movement");
        for (int d = 0; d < kDimensionCount; d++)
            actors.In(d).Sync();
        timer.Mark("actors to players");
        updates.Send(containers);
        timer.Mark("block updates");
        if (!rate.Paused())
            player::tick(players.Bodies());
        timer.Mark("players");
        TickSessions();
        timer.Mark("sessions");
        players.ForgetClosed();
        // Chunks that came in during a pause wait for the first tick after it. Do not lose them.
        if (!rate.Paused() && --unloadCountdown <= 0) {
            unloadCountdown = 100;
            dimensions.UnloadFar(players, fight.Anchors());
        }
        timer.Mark("unload");
        timer.Report(clock.tick);
        if (const auto report = rate.End(advanced))
            players.Say(*report);
    }

    void Server::ShowMovement() {
        const std::vector<Session*> inGame = players.InGame();
        onlineCount = static_cast<int>(inGame.size());
        for (Session* s : inGame)
            if (s->TakeMoved())
                for (Session* other : inGame)
                    if (other != s && other->DimensionId() == s->DimensionId())
                        other->SendMove(*s, 0);
    }

    // Chunk sending gets a share of the tick. Another session goes first every tick, so that none is
    // always last when the time runs out.
    void Server::TickSessions() {
        chunkSendDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(15);
        const std::vector<Session*> sessions = players.Connected();
        const size_t first = sessions.empty() ? 0 : firstSession++ % sessions.size();
        for (size_t i = 0; i < sessions.size(); i++)
            sessions[(first + i) % sessions.size()]->Tick();
    }

    void Server::TakeMessages() {
        std::vector<NetEvent> batch;
        messages.Drain(batch);
        for (NetEvent& e : batch) {
            Session* s = e.connection ? players.Find(e.connection->id) : nullptr;
            switch (e.type) {
            case NetEvent::Type::Open:
                e.connection->id = nextRuntimeId++;
                players.Add(std::make_unique<Session>(*this, e.connection, e.connection->id));
                break;
            case NetEvent::Type::Message:
                if (s)
                    s->OnMessage(e.data);
                break;
            case NetEvent::Type::Packet:
                if (s)
                    s->OnPacket(e.packet, e.data);
                break;
            case NetEvent::Type::Close:
                if (s)
                    s->Close();
                break;
            case NetEvent::Type::HostPause:
            case NetEvent::Type::HostResume: {
                const bool paused = e.type == NetEvent::Type::HostPause;
                if (!config.loopbackOnly || paused == rate.Paused())
                    break;
                rate.Pause(paused);
                for (Session* player : players.Connected())
                    player->OnEmbeddedPause(paused);
                // The system may end a paused game without a word.
                if (paused && saver.Storage() && !saver.held) {
                    arrivals.Tick();
                    saver.Save();
                }
                break;
            }
            }
        }
    }
}
