#include "client/systems/multiplayer/bedrock/handlers/Handlers.hpp"
#include "util/Log.hpp"
#include "client/systems/multiplayer/bedrock/handlers/HandlerSupport.hpp"
#include "client/systems/blocks/BlockCollision.hpp"
#include "world/level/block/Blocks.hpp"

namespace perlin {
    using namespace proto;
    using namespace handlers;

    void bedrock::Handlers::BindEntityLifecycle(GameSession& game) {
        // Collision is part of session simulation, not of drawing the entity pass.
        // Query neighbor-dependent shapes (fences, doors, walls), including boxes
        // that extend out of the block cell. Unknown chunks remain solid.
        game.Entities().SetItemCollider([collision = LevelCollision(game.NetLevel(), nullptr)](
                                            double x0, double y0, double z0, double x1, double y1,
                                            double z1) {
            for (int bx = static_cast<int>(std::floor(x0)); bx <= static_cast<int>(std::floor(x1)); ++bx)
                for (int bz = static_cast<int>(std::floor(z0)); bz <= static_cast<int>(std::floor(z1)); ++bz)
                    for (int by = static_cast<int>(std::floor(y0)) - 1;
                         by <= static_cast<int>(std::floor(y1)); ++by) {
                        const auto shape = collision.CollisionQuery(bx, by, bz);
                        const auto offset = shape.OffsetAt(bx, by, bz);
                        for (const auto& local : shape.boxes) {
                            const auto b = local.Offset(offset.x, offset.y, offset.z);
                            if (x0 < bx + b.x1 && x1 > bx + b.x0 && y0 < by + b.y1 && y1 > by + b.y0 &&
                                z0 < bz + b.z1 && z1 > bz + b.z0)
                                return true;
                        }
                    }
            return false;
        });
        game.Entities().SetPredictionTerrain(
            {[&game](int cx, int cz) {
                 return game.NetLevel().ColumnReady(cx, cz);
             },
             [collision = LevelCollision(game.NetLevel(), nullptr)](int x, int y, int z) {
                 return collision.QueryTerrain(x, y, z);
             },
             [&game](int x, int y, int z) -> std::optional<int> {
                 const auto& blocks = game.Palette().Registry();
                 const uint16_t block = game.NetLevel().GetBlock(x, y, z);
                 if (!blocks.HasState(block, "rail_direction"))
                     return std::nullopt;
                 return blocks.StateInt(block, "rail_direction", 0);
             }});
        game.On<AddPlayerPacket>([&game](const AddPlayerPacket& p) {
            auto& uiState = game.ServerUi();

            if (game.Movement().runtimeId != 0 && p.runtimeId == game.Movement().runtimeId)
                return;
            uiState.permByUid[p.uniqueId] = static_cast<int>(p.permissionLevel);
            for (session::TabPlayer& t : uiState.tabPlayers)
                if (t.uid == p.uniqueId)
                    t.perm = static_cast<int>(p.permissionLevel);
            std::string held;
            if (const auto it = game.inventoryState.itemNames.find(p.heldItem.networkId);
                p.heldItem.networkId != 0 && it != game.inventoryState.itemNames.end())
                held = it->second;
            game.Entities().AddPlayer(p.runtimeId, p.uniqueId, UuidKey(p.uuid), p.username,
                                      {p.position.x, p.position.y, p.position.z}, p.pitch, p.yaw, p.headYaw,
                                      MetaFlags(p.metadata), held);
            game.Entities().SetSpectator(p.uniqueId, IsSpectator(game, p.gamemode));
            const CrossbowState crossbow = held == "minecraft:crossbow"
                                               ? game.inventoryState.ConvertItemStack(p.heldItem).crossbow
                                               : CrossbowState{};
            game.Entities().SetHeld(p.runtimeId, held, static_cast<int>(p.heldItem.metadata), {}, crossbow);
            game.inventoryState.KeepActorItem(p.runtimeId, session::ActorItems::MainHand, p.heldItem);
            if (std::getenv("PERLIN_DEBUG_NAMETAGS") != nullptr) {
                std::string flat = p.username;
                for (char& c : flat)
                    if (c == '\n')
                        c = '|';
                Log("npcname", "addplayer rid={} user={}", p.runtimeId, flat);
            }
            ApplyMetadata(game.Entities(), p.runtimeId, p.metadata);
            for (const auto& link : p.links)
                ApplyEntityLink(game, link);
            game.bedrockSession.ApplyEntityProperties(p.runtimeId, "minecraft:player", p.properties);
        });

        game.On<AddPaintingPacket>([&game](const AddPaintingPacket& p) {
            auto& entities = game.Entities();

            entities.AddEntity(p.runtimeEntityId, p.entityIdSelf, "minecraft:painting",
                               {p.coordinates.x, p.coordinates.y, p.coordinates.z}, 0.0f, 0.0f, 0.0f, 0, 1.0f,
                               0, 0, 0);
            entities.SetPropertyText(p.runtimeEntityId, "painting_motive", p.title);
            entities.SetProperty(p.runtimeEntityId, "painting_direction", static_cast<float>(p.direction));
        });

        game.On<AddEntityPacket>([&game](const AddEntityPacket& p) {
            auto& entities = game.Entities();

            if (game.Movement().runtimeId != 0 && p.runtimeId == game.Movement().runtimeId)
                return;
            entities.AddEntity(p.runtimeId, p.uniqueId, p.entityType,
                               {p.position.x, p.position.y, p.position.z}, p.pitch, p.yaw, p.headYaw,
                               MetaFlags(p.metadata), 1.0f, 0, 0, 0, false, game.World().betaWorld);
            entities.SetMotion(p.runtimeId, {p.velocity.x, p.velocity.y, p.velocity.z});
            ApplyMetadata(game.Entities(), p.runtimeId, p.metadata);
            for (const auto& link : p.links)
                ApplyEntityLink(game, link);
            game.bedrockSession.ApplyEntityProperties(p.runtimeId, p.entityType, p.properties);
            for (const EntityAttributesEntry& a : p.attributes) {
                entities.SetAttribute(p.runtimeId, a.name, a.min, a.value, a.max);
                if (a.name == "minecraft:health")
                    entities.SetHealth(p.runtimeId, a.value);
            }
        });

        game.On<VoxelShapesPacket>([](const VoxelShapesPacket& p) {
            VoxelShapeRegistry::Instance().Set(p);
            Log("bedrock", "VoxelShapes: {} shapes, {} named", p.shapes.size(), p.nameMap.size());
        });

        game.On<AddItemEntityPacket>([&game](const AddItemEntityPacket& p) {
            auto& items = game.inventoryState;

            const auto it = items.itemNames.find(p.item.networkId);
            if (p.item.networkId == 0 || it == items.itemNames.end() || p.item.count == 0)
                return;
            if (items.droppedRaw.size() > 1024)
                items.droppedRaw.clear();
            items.droppedRaw[p.runtimeEntityId] = p.item;
            game.inventoryState.KeepActorItem(p.runtimeEntityId, session::ActorItems::Dropped, p.item);
            game.Entities().AddItem(p.runtimeEntityId, p.entityIdSelf,
                                    {p.position.x, p.position.y, p.position.z}, it->second, p.item.count,
                                    static_cast<int>(p.item.metadata), p.item.blockRuntimeId, false, {},
                                    items.ConvertItemStack(p.item).trim);
            game.Entities().SetMotion(p.runtimeEntityId, {p.velocity.x, p.velocity.y, p.velocity.z});
        });
        game.On<SetEntityMotionPacket>([&game](const SetEntityMotionPacket& p) {
            game.Entities().SetMotion(p.runtimeEntityId, {p.velocity.x, p.velocity.y, p.velocity.z});
        });

        game.On<TakeItemEntityPacket>([&game](const TakeItemEntityPacket& p) {
            game.inventoryState.droppedRaw.erase(p.itemRuntimeId);
            entity::Entity taken;
            const bool found = game.Entities().Find(p.itemRuntimeId, taken);
            if (found && taken.type != "minecraft:xp_orb") {
                // Servers send no sound for a pickup: the client plays the pop for every collector.
                session::SoundRequest r;
                r.kind = session::SoundRequest::Kind::Named;
                r.name = "pop";
                r.x = static_cast<float>(taken.pos.x);
                r.y = static_cast<float>(taken.pos.y);
                r.z = static_cast<float>(taken.pos.z);
                game.Events().PushSound(std::move(r));
            } else if (found && game.Movement().runtimeId != 0 &&
                       p.takerRuntimeId == game.Movement().runtimeId) {
                session::SoundRequest r;
                r.kind = session::SoundRequest::Kind::Named;
                r.name = "random.orb";
                r.x = static_cast<float>(taken.pos.x);
                r.y = static_cast<float>(taken.pos.y);
                r.z = static_cast<float>(taken.pos.z);
                r.volume = 0.35f;
                r.pitch = 1.0f + (static_cast<float>(taken.runtimeId % 5) * 0.03f);
                game.Events().PushSound(std::move(r));
                auto& orb = game.bedrockSession.lastOrb;
                orb.timeMs = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                       std::chrono::steady_clock::now().time_since_epoch())
                                                       .count());
                orb.x = r.x;
                orb.y = r.y;
                orb.z = r.z;
            }
            game.Entities().Pickup(p.itemRuntimeId, p.takerRuntimeId);
        });

        game.On<RemoveEntityPacket>([&game](const RemoveEntityPacket& p) {
            // Some servers remove a mount without a word to its riders.
            if (auto& motion = game.Movement(); p.entityIdSelf != 0 && motion.ridingUid == p.entityIdSelf) {
                motion.ridingUid = 0;
                motion.ridingDriver = false;
            }
            game.Entities().Remove(p.entityIdSelf);
        });

        const auto placeLocalActor = [&game](float x, float y, float z, bool onGround) {
            if (!game.Movement().pose.known || !SaneWorldPos(x, y, z))
                return;
            game.Loading().spawnPoseConfirmed = true;
            game.Movement().pose.x = x;
            game.Movement().pose.y = y - kPlayerEyeHeight;
            game.Movement().pose.z = z;
            game.Movement().pose.onGround = onGround;
            game.Movement().haveLastAuthPos = false;
            session::ServerMotion motion;
            motion.poseChanged = true;
            motion.onGround = onGround;
            game.bedrockPlayer.QueueMotion(motion);
            Log("move", "server actor placement pos=({},{},{}) afterAuthTick={}", x, y, z,
                game.Movement().LastAuthTick());
        };
        game.On<MoveEntityPacket>([&game, placeLocalActor](const MoveEntityPacket& p) {
            auto& motion = game.Movement();
            constexpr uint8_t teleport = 1u << 1, forceLocal = 1u << 2;

            if (motion.runtimeId != 0 && p.runtimeEntityId == motion.runtimeId) {
                if (p.flags & (teleport | forceLocal))
                    placeLocalActor(p.position.x, p.position.y, p.position.z, (p.flags & 1u) != 0);
                return;
            }
            if (p.runtimeEntityId == motion.predictedVehicleRuntime) {
                if (!(p.flags & (teleport | forceLocal)))
                    return;
                motion.vehicleTeleported = true;
            }
            constexpr float kByte = 360.0f / 256.0f;
            game.Entities().Move(p.runtimeEntityId, {p.position.x, p.position.y, p.position.z},
                                 p.rotation.pitch * kByte, p.rotation.yaw * kByte, p.rotation.headYaw * kByte,
                                 (p.flags & 1) != 0,
                                 (p.flags & teleport) != 0 ? entity::EntityTracker::MoveKind::Teleport
                                                           : entity::EntityTracker::MoveKind::Lerp);
        });

        game.On<MoveEntityDeltaPacket>([&game, placeLocalActor](const MoveEntityDeltaPacket& p) {
            auto& motion = game.Movement();

            if (motion.runtimeId != 0 && p.runtimeEntityId == motion.runtimeId) {
                if ((p.forceMove || p.forceMoveLocalEntity) && (p.x || p.y || p.z))
                    placeLocalActor(p.x.value_or(motion.pose.x),
                                    p.y.value_or(motion.pose.y + kPlayerEyeHeight),
                                    p.z.value_or(motion.pose.z), p.onGround);
                return;
            }
            if (p.runtimeEntityId == motion.predictedVehicleRuntime) {
                if (!p.forceMove && !p.forceMoveLocalEntity)
                    return;
                motion.vehicleTeleported = true;
            }
            constexpr float kByte = 360.0f / 256.0f;
            double x = 0, y = 0, z = 0;
            float pitch = 0, yaw = 0, head = 0;
            if (p.x)
                x = *p.x;
            if (p.y)
                y = *p.y;
            if (p.z)
                z = *p.z;
            if (p.rotX)
                pitch = *p.rotX * kByte;
            if (p.rotY)
                yaw = *p.rotY * kByte;
            if (p.rotZ)
                head = *p.rotZ * kByte;
            game.Entities().MoveDelta(p.runtimeEntityId, p.x ? &x : nullptr, p.y ? &y : nullptr,
                                      p.z ? &z : nullptr, p.rotX ? &pitch : nullptr, p.rotY ? &yaw : nullptr,
                                      p.rotZ ? &head : nullptr, p.onGround, p.forceMove, p.ticks,
                                      p.forceCompletion);
        });

        game.On<MovePlayerPacket>([&game](const MovePlayerPacket& p) {
            if (game.Movement().runtimeId != 0 && p.runtimeId == game.Movement().runtimeId)
                return;
            if (!SanePlayerMove(p))
                return;
            if (p.mode == MovePlayerPacketMode::Rotation) {
                game.Entities().RotateHead(p.runtimeId, p.pitch, p.headYaw, p.onGround);
                return;
            }
            game.Entities().Move(p.runtimeId, {p.position.x, p.position.y, p.position.z}, p.pitch, p.yaw,
                                 p.headYaw, p.onGround,
                                 p.mode == MovePlayerPacketMode::Normal
                                     ? entity::EntityTracker::MoveKind::Lerp
                                     : entity::EntityTracker::MoveKind::Teleport);
        });

        game.On<SetEntityDataPacket>([&game](const SetEntityDataPacket& p) {
            auto& motion = game.Movement();
            auto& player = game.Player();

            if (motion.runtimeId != 0 && p.runtimeEntityId == motion.runtimeId) {
                game.bedrockSession.ApplyEntityProperties(p.runtimeEntityId, "minecraft:player",
                                                          p.properties);
                const bool wasSleeping = player.Sleeping();
                std::array<bool, 2> flagWords{};
                bool sized = false;
                for (const MetadataDictionaryEntry& m : p.metadata) {
                    if (MetaRiderRotation(m, motion.ownRiderRotation))
                        continue;
                    int64_t integer = 0;
                    if (m.key == MetadataDictionaryEntryKey::Flags ||
                        m.key == MetadataDictionaryEntryKey::FlagsExtended) {
                        if (MetaInt(m, integer)) {
                            const size_t word = m.key == MetadataDictionaryEntryKey::Flags ? 0 : 1;
                            player.ownFlagWords[word] = static_cast<uint64_t>(integer);
                            player.ownFlagWordsKnown[word] = true;
                            flagWords[word] = true;
                        }
                        continue;
                    }
                    if (m.key == MetadataDictionaryEntryKey::RiderSeatPosition) {
                        if (const auto seat = MetaRiderSeat(m)) {
                            if (*seat == std::array<float, 3>{})
                                motion.ownSeatOffset.reset();
                            else
                                motion.ownSeatOffset = seat;
                        }
                        continue;
                    }
                    if (m.key == MetadataDictionaryEntryKey::Nametag) {
                        if (const auto* inner = std::get_if<4>(&m.value))
                            if (const auto* str = std::get_if<5>(inner))
                                player.ownNameTag = *str;
                        continue;
                    }
                    if (const auto bed = MetaBedPosition(m)) {
                        player.ownBedPosition = *bed;
                        continue;
                    }
                    double n = 0;
                    if (!MetaNumber(m, n))
                        continue;
                    if (m.key == MetadataDictionaryEntryKey::PlayerFlags)
                        player.ownPlayerFlags = static_cast<int64_t>(n);
                    else if (m.key == MetadataDictionaryEntryKey::FreezingEffectStrength)
                        player.freezeUpdates.push_back({p.tick, static_cast<float>(n)});
                    else if (m.key == MetadataDictionaryEntryKey::Scale)
                        player.ownScale = static_cast<float>(n);
                    else if (m.key == MetadataDictionaryEntryKey::BoundingboxWidth) {
                        player.ownWidth = static_cast<float>(n);
                        sized = true;
                    } else if (m.key == MetadataDictionaryEntryKey::BoundingboxHeight) {
                        player.ownHeight = static_cast<float>(n);
                        sized = true;
                    }
                }
                if (flagWords[0]) {
                    const auto has = [&](size_t word, uint64_t flag) {
                        return (player.ownFlagWords[word] & flag) != 0;
                    };
                    session::MovementFlagUpdate update{
                        .tick = p.tick,
                        .gliding = has(0, proto::FlagsMetadataFlags1::Gliding),
                        .sprinting = has(0, proto::FlagsMetadataFlags1::Sprinting),
                        .swimming = has(0, proto::FlagsMetadataFlags1::Swimming),
                        .crawling = {}};
                    if (flagWords[1])
                        update.crawling = has(1, proto::FlagsMetadataFlags2::Crawling);
                    player.movementFlagUpdates.push_back(update);
                }
                if (sized)
                    player.bodySizeUpdates.push_back({p.tick, player.ownWidth, player.ownHeight});
                if (wasSleeping && !player.Sleeping())
                    player.ownBedPosition.reset();
                return;
            }
            ApplyMetadata(game.Entities(), p.runtimeEntityId, p.metadata);
            if (p.properties.ints.empty() && p.properties.floats.empty())
                return;
            entity::Entity target;
            if (game.Entities().Find(p.runtimeEntityId, target))
                game.bedrockSession.ApplyEntityProperties(p.runtimeEntityId, target.type, p.properties);
        });
    }
}
