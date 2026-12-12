#include "util/Log.hpp"
#include "client/systems/multiplayer/bedrock/handlers/HandlerSupport.hpp"

namespace perlin {
    using namespace proto;
    using namespace handlers;

    void bedrock::Handlers::BindWorldState(GameSession& game) {
        game.On<NetworkChunkPublisherUpdatePacket>([&game](const NetworkChunkPublisherUpdatePacket& p) {
            auto& loading = game.loadProgress;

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
            if (radius > 0)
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
            auto& loading = game.loadProgress;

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
            // Vanilla registries replace the shield codec ID; custom-only extensions do not.
            const bool hasVanilla = std::ranges::any_of(p.itemstates, [](const ItemstatesEntry& item) {
                return item.name.starts_with("minecraft:");
            });
            {
                std::lock_guard lock(game.statusMutex);
                if (hasVanilla)
                    std::erase_if(game.inventoryState.itemNames, [](const auto& entry) {
                        return entry.second == "minecraft:shield";
                    });
                for (auto& [name, cooldown] : cooldowns)
                    game.inventoryState.itemCooldownDefinitions.insert_or_assign(name, std::move(cooldown));
                for (const ItemstatesEntry& item : p.itemstates)
                    game.inventoryState.itemNames[item.runtimeId] = item.name;
                const auto rename = [&game](session::ItemStackInfo& info) {
                    if (info.name != "minecraft:unknown")
                        return;
                    if (const auto it = game.inventoryState.itemNames.find(info.networkId);
                        it != game.inventoryState.itemNames.end())
                        info.name = it->second;
                };
                session::InventoryView& v = game.inventory;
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
            }
            if (hasVanilla) {
                int32_t shield = -1;
                for (const ItemstatesEntry& item : p.itemstates)
                    if (item.name == "minecraft:shield") {
                        shield = item.runtimeId;
                        break;
                    }
                game.connectionState.shieldItemId.store(shield, std::memory_order_relaxed);
                net::context::UpdateBoundShieldItemID(shield);
                net::context::SetShieldItemID(shield);
            }
        });

        game.On<SetTimePacket>([&game](const SetTimePacket& p) {
            if (PERLIN_ENV("PERLIN_NETWORK_DEBUG"))
                Log("bedrock", "SetTime {}", p.time);
            game.NoteTime(p.time);
        });

        game.On<SyncWorldClocksPacket>([&game](const SyncWorldClocksPacket& p) {
            constexpr uint64_t kOverworldClockId = 0x63d7ede73c38f916ULL;
            if (p.payloadType == SyncWorldClocksPacketPayloadType::InitializeRegistry) {
                for (const WorldClockData& clock : p.clocks)
                    if (clock.id == kOverworldClockId || clock.name == "minecraft:overworld") {
                        game.worldState.overworldClockId = clock.id;
                        Log("bedrock", "clock init {} time={} paused={}", clock.name, clock.time,
                            clock.paused);
                        game.NoteClock(clock.time, clock.paused);
                    }
            } else if (p.payloadType == SyncWorldClocksPacketPayloadType::SyncState) {
                for (const SyncWorldClockStateData& state : p.syncStates)
                    if (state.clockId == game.worldState.overworldClockId ||
                        state.clockId == kOverworldClockId) {
                        Log("bedrock", "clock sync time={} paused={}", state.time, state.paused);
                        game.NoteClock(state.time, state.paused);
                    }
            }
        });

        game.On<ChangeDimensionPacket>([&game](const ChangeDimensionPacket& p) {
            auto& world = game.worldState;

            game.entities.Clear();
            Log("bedrock", "ChangeDimension {} -> {} pos=({},{},{})", world.dimensionId.load(), p.dimension,
                p.position.x, p.position.y, p.position.z);
            world.dimensionId = p.dimension;
            game.ResetWorldForDimension();
            if (SaneWorldPos(p.position.x, p.position.y, p.position.z)) {
                game.loadProgress.spawnPoseConfirmed = true;
                game.motionState.pose = {p.position.x,
                                         p.position.y,
                                         p.position.z,
                                         game.motionState.pose.yaw,
                                         game.motionState.pose.pitch,
                                         game.motionState.pose.headYaw,
                                         false,
                                         true};
                game.motionState.haveLastAuthPos = false;
                session::ServerMotion motion;
                motion.poseChanged = true;
                motion.teleport = true;
                motion.hasVelocity = true;
                game.bedrockPlayer.QueueMotion(motion);
            }
            world.dimLoadingId = p.loadingScreenId;
            world.dimAckSince = std::chrono::steady_clock::now();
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
            game.PushSound(std::move(r));
        });

        game.On<StopSoundPacket>([&game](const StopSoundPacket& p) {
            session::SoundRequest r;
            r.kind = session::SoundRequest::Kind::Stop;
            r.name = p.name;
            r.stopAll = p.stopAll;
            game.PushSound(std::move(r));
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
            game.PushSound(std::move(r));
        });

        game.On<AvailableCommandsPacket>([&game](const AvailableCommandsPacket& p) {
            auto& uiState = game.serverUi;

            using VT = AvailableCommandsPacketCommandDataEntryOverloadsEntryParametersEntryValueType;
            std::vector<ui::CommandInfo> list;
            list.reserve(p.commandData.size());
            for (const auto& c : p.commandData) {
                ui::CommandInfo info;
                info.name = c.name;
                info.description = c.description;
                for (const auto& o : c.overloads) {
                    std::vector<ui::CommandParam> params;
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
                            if (index < p.enums.size())
                                for (const uint32_t v : p.enums[index].values)
                                    if (v < p.enumValues.size())
                                        cp.values.push_back(p.enumValues[v]);
                        } else if (a.valueType == VT::Target || a.valueType == VT::WildcardTarget) {
                            cp.target = true;
                        }
                        params.push_back(std::move(cp));
                    }
                    info.overloads.push_back(std::move(params));
                }
                list.push_back(std::move(info));
            }
            std::lock_guard lock(uiState.commandMutex);
            uiState.commands = std::move(list);
            uiState.commandVersion++;
        });
    }
}
