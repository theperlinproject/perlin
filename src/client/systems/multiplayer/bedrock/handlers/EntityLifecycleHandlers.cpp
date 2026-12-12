#include "util/Log.hpp"
#include "client/systems/multiplayer/bedrock/handlers/HandlerSupport.hpp"
#include "client/systems/blocks/BlockCollision.hpp"

namespace perlin {
    using namespace proto;
    using namespace handlers;

    void bedrock::Handlers::BindEntityLifecycle(GameSession& game) {
        // Collision is part of session simulation, not of drawing the entity pass.
        // Query neighbor-dependent shapes (fences, doors, walls), including boxes
        // that extend out of the block cell. Unknown chunks remain solid.
        game.entities.SetItemCollider([collision = LevelCollision(game.netLevel, nullptr)](
                                          double x0, double y0, double z0, double x1, double y1, double z1) {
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
        game.entities.SetPredictionTerrain(
            {[&game](int cx, int cz) {
                 return game.netLevel.ColumnReady(cx, cz);
             },
             [collision = LevelCollision(game.netLevel, nullptr)](int x, int y, int z) {
                 return collision.QueryTerrain(x, y, z);
             }});
        game.On<AddPlayerPacket>([&game](const AddPlayerPacket& p) {
            auto& uiState = game.serverUi;

            if (game.motionState.runtimeId != 0 && p.runtimeId == game.motionState.runtimeId)
                return;
            {
                std::lock_guard<std::mutex> lk(uiState.tabMutex);
                uiState.permByUid[p.uniqueId] = static_cast<int>(p.permissionLevel);
                for (session::TabPlayer& t : uiState.tabPlayers)
                    if (t.uid == p.uniqueId)
                        t.perm = static_cast<int>(p.permissionLevel);
            }
            std::string held;
            if (const auto it = game.inventoryState.itemNames.find(p.heldItem.networkId);
                p.heldItem.networkId != 0 && it != game.inventoryState.itemNames.end())
                held = it->second;
            game.entities.AddPlayer(p.runtimeId, p.uniqueId, UuidKey(p.uuid), p.username,
                                    {p.position.x, p.position.y, p.position.z}, p.pitch, p.yaw, p.headYaw,
                                    MetaFlags(p.metadata), held);
            game.entities.SetHeld(p.runtimeId, held, static_cast<int>(p.heldItem.metadata));
            if (std::getenv("PERLIN_DEBUG_NAMETAGS") != nullptr) {
                std::string flat = p.username;
                for (char& c : flat)
                    if (c == '\n')
                        c = '|';
                Log("npcname", "addplayer rid={} user={}", p.runtimeId, flat);
            }
            ApplyMetadata(game.entities, p.runtimeId, p.metadata, true);
            game.bedrockSession.ApplyEntityProperties(p.runtimeId, "minecraft:player", p.properties);
        });

        game.On<AddPaintingPacket>([&game](const AddPaintingPacket& p) {
            auto& entities = game.entities;

            entities.AddEntity(p.runtimeEntityId, p.entityIdSelf, "minecraft:painting",
                               {p.coordinates.x, p.coordinates.y, p.coordinates.z}, 0.0f, 0.0f, 0.0f, 0, 1.0f,
                               0, 0, 0);
            entities.SetPropertyText(p.runtimeEntityId, "painting_motive", p.title);
            entities.SetProperty(p.runtimeEntityId, "painting_direction", static_cast<float>(p.direction));
        });

        game.On<AddEntityPacket>([&game](const AddEntityPacket& p) {
            auto& entities = game.entities;

            if (game.motionState.runtimeId != 0 && p.runtimeId == game.motionState.runtimeId)
                return;
            entities.AddEntity(p.runtimeId, p.uniqueId, p.entityType,
                               {p.position.x, p.position.y, p.position.z}, p.pitch, p.yaw, p.headYaw,
                               MetaFlags(p.metadata), 1.0f, 0, 0, 0);
            entities.SetMotion(p.runtimeId, {p.velocity.x, p.velocity.y, p.velocity.z});
            ApplyMetadata(game.entities, p.runtimeId, p.metadata);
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
            game.entities.AddItem(p.runtimeEntityId, p.entityIdSelf,
                                  {p.position.x, p.position.y, p.position.z}, it->second, p.item.count,
                                  static_cast<int>(p.item.metadata), p.item.blockRuntimeId, false);
            game.entities.SetMotion(p.runtimeEntityId, {p.velocity.x, p.velocity.y, p.velocity.z});
        });
        game.On<SetEntityMotionPacket>([&game](const SetEntityMotionPacket& p) {
            game.entities.SetMotion(p.runtimeEntityId, {p.velocity.x, p.velocity.y, p.velocity.z});
        });

        game.On<TakeItemEntityPacket>([&game](const TakeItemEntityPacket& p) {
            game.inventoryState.droppedRaw.erase(p.runtimeEntityId);
            entity::Entity taken;
            const bool found = game.entities.Find(p.runtimeEntityId, taken);
            if (found && taken.type != "minecraft:xp_orb") {
                // Servers send no sound for a pickup: the client plays the pop for every collector.
                session::SoundRequest r;
                r.kind = session::SoundRequest::Kind::Named;
                r.name = "pop";
                r.x = static_cast<float>(taken.pos.x);
                r.y = static_cast<float>(taken.pos.y);
                r.z = static_cast<float>(taken.pos.z);
                game.PushSound(std::move(r));
            } else if (found && game.motionState.runtimeId != 0 && p.target == game.motionState.runtimeId) {
                session::SoundRequest r;
                r.kind = session::SoundRequest::Kind::Named;
                r.name = "random.orb";
                r.x = static_cast<float>(taken.pos.x);
                r.y = static_cast<float>(taken.pos.y);
                r.z = static_cast<float>(taken.pos.z);
                r.volume = 0.35f;
                r.pitch = 1.0f + (static_cast<float>(taken.runtimeId % 5) * 0.03f);
                game.PushSound(std::move(r));
                auto& orb = game.bedrockSession.lastOrb;
                orb.timeMs = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                       std::chrono::steady_clock::now().time_since_epoch())
                                                       .count());
                orb.x = r.x;
                orb.y = r.y;
                orb.z = r.z;
            }
            game.entities.Pickup(p.runtimeEntityId, p.target);
        });

        game.On<RemoveEntityPacket>([&game](const RemoveEntityPacket& p) {
            game.entities.Remove(p.entityIdSelf);
        });

        const auto placeLocalActor = [&game](float x, float y, float z, bool onGround) {
            if (!game.motionState.pose.known || !SaneWorldPos(x, y, z))
                return;
            game.loadProgress.spawnPoseConfirmed = true;
            game.motionState.pose.x = x;
            game.motionState.pose.y = y - kPlayerEyeHeight;
            game.motionState.pose.z = z;
            game.motionState.pose.onGround = onGround;
            game.motionState.haveLastAuthPos = false;
            session::ServerMotion motion;
            motion.poseChanged = true;
            motion.onGround = onGround;
            game.bedrockPlayer.QueueMotion(motion);
            Log("move", "server actor placement pos=({},{},{}) afterAuthTick={}", x, y, z,
                game.motionState.LastAuthTick());
        };
        game.On<MoveEntityPacket>([&game, placeLocalActor](const MoveEntityPacket& p) {
            auto& motion = game.motionState;

            if (motion.runtimeId != 0 && p.runtimeEntityId == motion.runtimeId) {
                constexpr uint8_t teleport = 1u << 1, forceLocal = 1u << 2;
                if (p.flags & (teleport | forceLocal))
                    placeLocalActor(p.position.x, p.position.y, p.position.z, (p.flags & 1u) != 0);
                return;
            }
            if (p.runtimeEntityId == motion.predictedVehicleRuntime.load())
                return;
            constexpr float kByte = 360.0f / 256.0f;
            game.entities.Move(p.runtimeEntityId, {p.position.x, p.position.y, p.position.z},
                               p.rotation.pitch * kByte, p.rotation.yaw * kByte, p.rotation.headYaw * kByte,
                               (p.flags & 1) != 0,
                               (p.flags & 2) != 0 ? entity::EntityTracker::MoveKind::Teleport
                                                  : entity::EntityTracker::MoveKind::Lerp);
        });

        game.On<MoveEntityDeltaPacket>([&game, placeLocalActor](const MoveEntityDeltaPacket& p) {
            auto& motion = game.motionState;

            if (motion.runtimeId != 0 && p.runtimeEntityId == motion.runtimeId) {
                if ((p.forceMove || p.forceMoveLocalEntity) && (p.x || p.y || p.z))
                    placeLocalActor(p.x.value_or(motion.pose.x),
                                    p.y.value_or(motion.pose.y + kPlayerEyeHeight),
                                    p.z.value_or(motion.pose.z), p.onGround);
                return;
            }
            if (p.runtimeEntityId == motion.predictedVehicleRuntime.load())
                return;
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
            game.entities.MoveDelta(p.runtimeEntityId, p.x ? &x : nullptr, p.y ? &y : nullptr,
                                    p.z ? &z : nullptr, p.rotX ? &pitch : nullptr, p.rotY ? &yaw : nullptr,
                                    p.rotZ ? &head : nullptr, p.onGround, p.forceMove, p.ticks,
                                    p.forceCompletion);
        });

        game.On<MovePlayerPacket>([&game](const MovePlayerPacket& p) {
            if (game.motionState.runtimeId != 0 && p.runtimeId == game.motionState.runtimeId)
                return;
            if (!SanePlayerMove(p))
                return;
            if (p.mode == MovePlayerPacketMode::Rotation) {
                game.entities.RotateHead(p.runtimeId, p.pitch, p.headYaw, p.onGround);
                return;
            }
            game.entities.Move(p.runtimeId, {p.position.x, p.position.y, p.position.z}, p.pitch, p.yaw,
                               p.headYaw, p.onGround,
                               p.mode == MovePlayerPacketMode::Normal
                                   ? entity::EntityTracker::MoveKind::Lerp
                                   : entity::EntityTracker::MoveKind::Teleport);
        });

        game.On<SetEntityDataPacket>([&game](const SetEntityDataPacket& p) {
            auto& motion = game.motionState;
            auto& player = game.playerState;

            if (motion.runtimeId != 0 && p.runtimeEntityId == motion.runtimeId) {
                std::lock_guard lk(player.attrMutex);
                for (const MetadataDictionaryEntry& m : p.metadata) {
                    int64_t integer = 0;
                    if (m.key == MetadataDictionaryEntryKey::Flags ||
                        m.key == MetadataDictionaryEntryKey::FlagsExtended) {
                        if (MetaInt(m, integer)) {
                            const size_t word = m.key == MetadataDictionaryEntryKey::Flags ? 0 : 1;
                            player.ownFlagWords[word] = static_cast<uint64_t>(integer);
                            player.ownFlagWordsKnown[word] = true;
                        }
                        continue;
                    }
                    if (m.key == MetadataDictionaryEntryKey::RiderSeatPosition) {
                        if (const auto* inner = std::get_if<4>(&m.value))
                            if (const auto* seat = std::get_if<9>(inner))
                                motion.ownSeatOffset = std::array<float, 3>{seat->x, seat->y, seat->z};
                        continue;
                    }
                    if (m.key == MetadataDictionaryEntryKey::Nametag) {
                        if (const auto* inner = std::get_if<4>(&m.value))
                            if (const auto* str = std::get_if<5>(inner))
                                player.ownNameTag = *str;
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
                    else if (m.key == MetadataDictionaryEntryKey::BoundingboxWidth)
                        player.ownWidth = static_cast<float>(n);
                    else if (m.key == MetadataDictionaryEntryKey::BoundingboxHeight)
                        player.ownHeight = static_cast<float>(n);
                }
                return;
            }
            ApplyMetadata(game.entities, p.runtimeEntityId, p.metadata);
            entity::Entity target;
            if (game.entities.Find(p.runtimeEntityId, target))
                game.bedrockSession.ApplyEntityProperties(p.runtimeEntityId, target.type, p.properties);
        });
    }
}
