#include "client/systems/multiplayer/bedrock/handlers/Handlers.hpp"
#include "util/Log.hpp"
#include "util/Strings.hpp"
#include "client/systems/multiplayer/bedrock/handlers/HandlerSupport.hpp"

#include <unordered_set>

namespace perlin {
    using namespace proto;
    using namespace handlers;

    void bedrock::Handlers::BindWorldState(GameSession& game) {
        game.On<BiomeDefinitionListPacket>([&game](const BiomeDefinitionListPacket& p) {
            BiomeWeatherTable table{};
            size_t count = 0;
            for (const auto& biome : p.biomeDefinitions) {
                if (biome.biomeId >= table.size())
                    continue;
                BiomeWeather climate{biome.temperature, biome.downfall, biome.rain};
                if (!ValidBiomeWeather(climate))
                    continue;
                table[biome.biomeId] = climate;
                ++count;
            }
            if (count) {
                game.NetLevel().SetBiomeWeather(std::move(table));
                Log("bedrock", "received climate for {} biome IDs", count);
            }
        });
        game.On<NetworkChunkPublisherUpdatePacket>([&game](const NetworkChunkPublisherUpdatePacket& p) {
            auto& loading = game.Loading();

            const int cx = static_cast<int>(std::floor(static_cast<double>(p.coordinates.x) / 16.0));
            const int cz = static_cast<int>(std::floor(static_cast<double>(p.coordinates.z) / 16.0));
            const int radius = static_cast<int>((p.radius + 15) / 16);
            loading.viewCenterChunk[0] = cx;
            loading.viewCenterChunk[1] = cz;
            loading.viewRadiusChunks = radius;
            static int logged = 0;
            if (logged++ < 6)
                Log("chunk", "publisher centre ({},{},{}) radius {} blocks, {} server-built chunks listed",
                    p.coordinates.x, p.coordinates.y, p.coordinates.z, p.radius, p.savedChunks.size());
            // While a replay jumps back, its world is already the one of the target. The places that the
            // player saw before must not take chunks out of it, because nothing sends them again.
            if (radius > 0 && !game.Observers().worldRetained)
                game.chunkPipeline.PruneChunks(cx, cz, radius + 2);
        });

        game.On<DimensionDataPacket>([](const DimensionDataPacket& p) {
            for (const DimensionDataPacketDefinitionsEntry& d : p.definitions) {
                const int id = d.id.contains("nether") ? 1 : d.id.contains("end") ? 2 : 0;
                Log("chunk", "dimension {} minY={} height={}", d.id, d.minY, d.heightRange);
                ChunkCodec::SetDimension(id, d.minY, d.heightRange);
            }
        });

        game.On<ChunkRadiusUpdatePacket>([&game](const ChunkRadiusUpdatePacket& p) {
            auto& loading = game.Loading();

            loading.grantedRadius = p.chunkRadius;
            Log("chunk", "server granted chunk radius {} (asked {})", p.chunkRadius, loading.chunkRadius);
            if (p.chunkRadius < loading.chunkRadius)
                Log("chunk",
                    "the server limits the view distance to {} chunks; LODs can only show terrain the server "
                    "sends",
                    p.chunkRadius);
        });

        game.On<ItemRegistryPacket>([&game](const ItemRegistryPacket& p) {
            // A later registry updates the items it lists and keeps the rest.
            // Some networks resend only their custom items after the player
            // spawns; dropping the vanilla entries then turns every vanilla
            // item into an unknown one.
            std::map<std::string, itemcooldown::Definition, std::less<>> cooldowns;
            Log("items", "server defines {} custom items ({} items listed)",
                RegisterCustomItems(p.itemstates, cooldowns), p.itemstates.size());
            for (auto& [name, cooldown] : cooldowns)
                game.Cooldowns().definitions.insert_or_assign(name, std::move(cooldown));
            game.inventoryState.RegisterItemNames(p.itemstates);
            const auto rename = [&game](session::ItemStackInfo& info) {
                if (!info.networkId)
                    return;
                if (const auto it = game.inventoryState.itemNames.find(info.networkId);
                    it != game.inventoryState.itemNames.end())
                    info.name = it->second;
                else
                    info.name = "minecraft:unknown";
            };
            session::InventoryView& v = game.Carried().inventory;
            for (std::span<session::ItemStackInfo> group :
                 {std::span<session::ItemStackInfo>(v.hotbar), std::span<session::ItemStackInfo>(v.main),
                  std::span<session::ItemStackInfo>(v.armor), std::span<session::ItemStackInfo>(v.craft),
                  std::span<session::ItemStackInfo>(v.work), std::span<session::ItemStackInfo>(v.horse),
                  std::span<session::ItemStackInfo>(v.chest)})
                for (session::ItemStackInfo& info : group)
                    rename(info);
            rename(v.offhand);
            rename(v.output);
            rename(v.cursor);
        });

        game.On<SetTimePacket>([&game](const SetTimePacket& p) {
            if (PERLIN_ENV("PERLIN_NETWORK_DEBUG"))
                Log("bedrock", "SetTime {}", p.time);
            game.World().NoteTime(p.time);
        });

        game.On<SyncWorldClocksPacket>([&game](const SyncWorldClocksPacket& p) {
            constexpr uint64_t kOverworldClockId = 0x63d7ede73c38f916ULL;
            if (p.payloadType == SyncWorldClocksPacketPayloadType::InitializeRegistry) {
                for (const WorldClockData& clock : p.clocks)
                    if (clock.id == kOverworldClockId || clock.name == "minecraft:overworld") {
                        game.World().overworldClockId = clock.id;
                        Log("bedrock", "clock init {} time={} paused={}", clock.name, clock.time,
                            clock.paused);
                        game.World().NoteClock(clock.time, clock.paused);
                    }
            } else if (p.payloadType == SyncWorldClocksPacketPayloadType::SyncState) {
                for (const SyncWorldClockStateData& state : p.syncStates)
                    if (state.clockId == game.World().overworldClockId ||
                        state.clockId == kOverworldClockId) {
                        Log("bedrock", "clock sync time={} paused={}", state.time, state.paused);
                        game.World().NoteClock(state.time, state.paused);
                    }
            }
        });

        game.On<ChangeDimensionPacket>([&game](const ChangeDimensionPacket& p) {
            auto& world = game.World();

            game.Entities().Clear();
            Log("bedrock", "ChangeDimension {} -> {} pos=({},{},{})", world.dimensionId.load(), p.dimension,
                p.position.x, p.position.y, p.position.z);
            world.dimensionId = p.dimension;
            game.ResetWorldForDimension();
            if (SaneWorldPos(p.position.x, p.position.y, p.position.z)) {
                game.Loading().spawnPoseConfirmed = true;
                game.Movement().pose = {p.position.x,
                                        p.position.y,
                                        p.position.z,
                                        game.Movement().pose.yaw,
                                        world.betaWorld ? 0.0f : game.Movement().pose.pitch,
                                        game.Movement().pose.headYaw,
                                        false,
                                        true};
                game.Movement().haveLastAuthPos = false;
                session::ServerMotion motion;
                motion.poseChanged = true;
                motion.teleport = true;
                motion.hasVelocity = true;
                game.bedrockPlayer.QueueMotion(motion);
            }
            world.dimLoadingId = p.loadingScreenId;
            world.dimAckSince = std::chrono::steady_clock::now();
            world.dimSpawnAnnounced = false;
            world.dimAckPending = true;
            game.bedrockSession.SendLoadingScreen(true, p.loadingScreenId);
        });

        game.On<PlaySoundPacket>([&game](const PlaySoundPacket& p) {
            session::SoundRequest r;
            r.kind = session::SoundRequest::Kind::Named;
            r.name = p.name;
            r.x = static_cast<float>(p.coordinates.x) / 8.0f;
            r.y = static_cast<float>(p.coordinates.y) / 8.0f;
            r.z = static_cast<float>(p.coordinates.z) / 8.0f;
            r.volume = p.volume;
            r.pitch = p.pitch;
            r.bypassListenerRangeCheck = p.bypassListenerRangeCheck;
            r.serverInitiated = true;
            r.handle = p.handle;
            r.loopCount = p.loopCount;
            r.playbackPositionSeconds = p.playbackPositionSeconds;
            game.Events().PushSound(std::move(r));
        });

        game.On<StopSoundPacket>([&game](const StopSoundPacket& p) {
            session::SoundRequest r;
            r.kind = session::SoundRequest::Kind::Stop;
            r.name = p.name;
            r.stopAll = p.stopAll;
            game.Events().PushSound(std::move(r));
        });

        game.On<LevelSoundEventPacket>([&game](const LevelSoundEventPacket& p) {
            session::SoundRequest r;
            r.kind = session::SoundRequest::Kind::Level;
            r.name = p.soundId;
            r.x = p.position.x;
            r.y = p.position.y;
            r.z = p.position.z;
            r.extra = p.extraData;
            r.entityType = p.entityType;
            r.baby = p.isBabyMob;
            r.global = p.isGlobal;
            game.Events().PushSound(std::move(r));
        });

        game.On<AvailableCommandsPacket>([&game](const AvailableCommandsPacket& p) {
            auto& uiState = game.ServerUi();

            using VT = AvailableCommandsPacketCommandDataEntryOverloadsEntryParametersEntryValueType;
            std::vector<ui::CommandInfo> list;
            list.reserve(p.commandData.size());
            // Command aliases index a hard enum. Reserve real names first so a shortcut never
            // shadows another command or duplicates the canonical name in its own enum.
            std::unordered_set<std::string> names;
            for (const auto& command : p.commandData)
                names.insert(str::Lower(command.name));
            std::vector<bool> usedAliases(p.enums.size());
            for (const auto& c : p.commandData) {
                ui::CommandInfo info;
                info.name = c.name;
                info.description = c.description;
                if (c.alias >= 0 && static_cast<size_t>(c.alias) < p.enums.size() && !usedAliases[c.alias]) {
                    usedAliases[c.alias] = true;
                    for (const auto index : p.enums[c.alias].values) {
                        if (index >= p.enumValues.size())
                            continue;
                        const auto& alias = p.enumValues[index];
                        if (!alias.empty() && names.insert(str::Lower(alias)).second)
                            info.aliases.push_back(alias);
                    }
                }
                info.overloads.reserve(c.overloads.size());
                for (const auto& o : c.overloads) {
                    std::vector<ui::CommandParam> params;
                    params.reserve(o.parameters.size());
                    for (const auto& a : o.parameters) {
                        ui::CommandParam cp;
                        cp.name = a.parameterName;
                        cp.optional = a.optional;
                        const uint16_t flags = static_cast<uint16_t>(a.enumType);
                        const size_t index = static_cast<uint16_t>(a.valueType);
                        if (flags ==
                            static_cast<uint16_t>(
                                AvailableCommandsPacketCommandDataEntryOverloadsEntryParametersEntryEnumType::
                                    SoftEnum)) {
                            if (index < p.dynamicEnums.size()) {
                                cp.values = p.dynamicEnums[index].values;
                                cp.softEnum = p.dynamicEnums[index].name;
                            }
                        } else if (flags & 0x20) {
                            cp.hardEnum = true;
                            if (index < p.enums.size()) {
                                cp.block = p.enums[index].name == "Block";
                                cp.values.reserve(p.enums[index].values.size());
                                for (const uint32_t v : p.enums[index].values)
                                    if (v < p.enumValues.size())
                                        cp.values.push_back(p.enumValues[v]);
                            }
                        } else if (a.valueType == VT::Target || a.valueType == VT::WildcardTarget) {
                            cp.target = true;
                        } else if (a.valueType == VT::Position || a.valueType == VT::BlockPosition) {
                            cp.position = true;
                            cp.values = {"~", "^"};
                        } else if (a.valueType == VT::RawText) {
                            cp.rest = true;
                        }
                        params.push_back(std::move(cp));
                    }
                    info.overloads.push_back(std::move(params));
                }
                list.push_back(std::move(info));
            }
            uiState.commands = std::move(list);
            uiState.commandVersion++;
        });
    }
}
