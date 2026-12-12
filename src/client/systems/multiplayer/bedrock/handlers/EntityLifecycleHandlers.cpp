#include "util/Log.hpp"
#include "client/systems/multiplayer/bedrock/handlers/HandlerSupport.hpp"
#include "client/systems/blocks/BlockCollision.hpp"

namespace perlin {
    using namespace proto;
    using namespace handlers;

    void GameSession::RegisterEntityLifecycleHandlers() {
        // Collision is part of session simulation, not of drawing the entity pass.
        // Query neighbor-dependent shapes (fences, doors, walls), including boxes
        // that extend out of the block cell. Unknown chunks remain solid.
        entities.SetItemCollider([collision = LevelCollision(netLevel, nullptr)](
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
        entities.SetProjectileLiquid([this](double x, double y, double z) {
            const int bx = static_cast<int>(std::floor(x)), by = static_cast<int>(std::floor(y)),
                      bz = static_cast<int>(std::floor(z));
            if (netLevel.GetLiquid(bx, by, bz) != 0)
                return true;
            bool loaded = false;
            const auto id = netLevel.GetBlock(bx, by, bz, loaded);
            if (!loaded || !id)
                return false;
            return LevelCollision::ShapeOf(id).fluid != 0;
        });
        On<AddPlayerPacket>([this](const AddPlayerPacket& p) {
            if (motionState.runtimeId != 0 && p.runtimeId == motionState.runtimeId)
                return;
            {
                std::lock_guard<std::mutex> lk(serverUi.tabMutex);
                serverUi.permByUid[p.uniqueId] = static_cast<int>(p.permissionLevel);
                for (TabPlayer& t : serverUi.tabPlayers)
                    if (t.uid == p.uniqueId)
                        t.perm = static_cast<int>(p.permissionLevel);
            }
            std::string held;
            if (const auto it = inventoryState.itemNames.find(p.heldItem.networkId);
                p.heldItem.networkId != 0 && it != inventoryState.itemNames.end())
                held = it->second;
            entities.AddPlayer(p.runtimeId, p.uniqueId, UuidKey(p.uuid), p.username,
                               {p.position.x, p.position.y, p.position.z}, p.pitch, p.yaw, p.headYaw,
                               MetaFlags(p.metadata), held);
            entities.SetHeld(p.runtimeId, held, static_cast<int>(p.heldItem.metadata));
            if (std::getenv("PERLIN_DEBUG_NAMETAGS") != nullptr) {
                std::string flat = p.username;
                for (char& c : flat)
                    if (c == '\n')
                        c = '|';
                Log("npcname", "addplayer rid={} user={}", p.runtimeId, flat);
            }
            ApplyMetadata(entities, p.runtimeId, p.metadata, true);
            ApplyEntityProperties(p.runtimeId, "minecraft:player", p.properties);
        });

        On<AddPaintingPacket>([this](const AddPaintingPacket& p) {
            entities.AddEntity(p.runtimeEntityId, p.entityIdSelf, "minecraft:painting",
                               {p.coordinates.x, p.coordinates.y, p.coordinates.z}, 0.0f, 0.0f, 0.0f, 0, 1.0f,
                               0, 0, 0);
            entities.SetPropertyText(p.runtimeEntityId, "painting_motive", p.title);
            entities.SetProperty(p.runtimeEntityId, "painting_direction", static_cast<float>(p.direction));
        });

        On<AddEntityPacket>([this](const AddEntityPacket& p) {
            if (motionState.runtimeId != 0 && p.runtimeId == motionState.runtimeId)
                return;
            entities.AddEntity(p.runtimeId, p.uniqueId, p.entityType,
                               {p.position.x, p.position.y, p.position.z}, p.pitch, p.yaw, p.headYaw,
                               MetaFlags(p.metadata), 1.0f, 0, 0, 0);
            entities.SetMotion(p.runtimeId, {p.velocity.x, p.velocity.y, p.velocity.z});
            ApplyMetadata(entities, p.runtimeId, p.metadata);
            ApplyEntityProperties(p.runtimeId, p.entityType, p.properties);
            for (const EntityAttributesEntry& a : p.attributes) {
                entities.SetAttribute(p.runtimeId, a.name, a.min, a.value, a.max);
                if (a.name == "minecraft:health")
                    entities.SetHealth(p.runtimeId, a.value);
            }
        });

        On<VoxelShapesPacket>([](const VoxelShapesPacket& p) {
            VoxelShapeRegistry::Instance().Set(p);
            Log("bedrock", "VoxelShapes: {} shapes, {} named", p.shapes.size(), p.nameMap.size());
        });

        On<AddItemEntityPacket>([this](const AddItemEntityPacket& p) {
            const auto it = inventoryState.itemNames.find(p.item.networkId);
            if (p.item.networkId == 0 || it == inventoryState.itemNames.end() || p.item.count == 0)
                return;
            if (inventoryState.droppedRaw.size() > 1024)
                inventoryState.droppedRaw.clear();
            inventoryState.droppedRaw[p.runtimeEntityId] = p.item;
            entities.AddItem(p.runtimeEntityId, p.entityIdSelf, {p.position.x, p.position.y, p.position.z},
                             it->second, p.item.count, static_cast<int>(p.item.metadata),
                             p.item.blockRuntimeId, false);
            entities.SetMotion(p.runtimeEntityId, {p.velocity.x, p.velocity.y, p.velocity.z});
        });
        On<SetEntityMotionPacket>([this](const SetEntityMotionPacket& p) {
            entities.SetMotion(p.runtimeEntityId, {p.velocity.x, p.velocity.y, p.velocity.z});
        });

        On<TakeItemEntityPacket>([this](const TakeItemEntityPacket& p) {
            inventoryState.droppedRaw.erase(p.runtimeEntityId);
            entity::Entity taken;
            const bool found = entities.Find(p.runtimeEntityId, taken);
            if (found && taken.type != "minecraft:xp_orb") {
                // Servers send no sound for a pickup: the client plays the pop for every collector.
                SoundRequest r;
                r.kind = SoundRequest::Kind::Named;
                r.name = "pop";
                r.x = static_cast<float>(taken.pos.x);
                r.y = static_cast<float>(taken.pos.y);
                r.z = static_cast<float>(taken.pos.z);
                PushSound(std::move(r));
            } else if (found && motionState.runtimeId != 0 && p.target == motionState.runtimeId) {
                SoundRequest r;
                r.kind = SoundRequest::Kind::Named;
                r.name = "random.orb";
                r.x = static_cast<float>(taken.pos.x);
                r.y = static_cast<float>(taken.pos.y);
                r.z = static_cast<float>(taken.pos.z);
                r.volume = 0.35f;
                r.pitch = 1.0f + (static_cast<float>(taken.runtimeId % 5) * 0.03f);
                PushSound(std::move(r));
                lastLocalOrbMs =
                    static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                              std::chrono::steady_clock::now().time_since_epoch())
                                              .count());
                lastOrbX = r.x;
                lastOrbY = r.y;
                lastOrbZ = r.z;
            }
            entities.Pickup(p.runtimeEntityId, p.target);
        });

        On<RemoveEntityPacket>([this](const RemoveEntityPacket& p) {
            entities.Remove(p.entityIdSelf);
        });

        const auto placeLocalActor = [this](float x, float y, float z, bool onGround) {
            if (!motionState.pose.known || !SaneWorldPos(x, y, z))
                return;
            loadProgress.spawnPoseConfirmed = true;
            motionState.pose.x = x;
            motionState.pose.y = y - kPlayerEyeHeight;
            motionState.pose.z = z;
            motionState.pose.onGround = onGround;
            motionState.haveLastAuthPos = false;
            ServerMotion motion;
            motion.poseChanged = true;
            motion.onGround = onGround;
            QueueServerMotion(motion);
            Log("move", "server actor placement pos=({},{},{}) afterAuthTick={}", x, y, z, LastAuthTick());
        };
        On<MoveEntityPacket>([this, placeLocalActor](const MoveEntityPacket& p) {
            if (motionState.runtimeId != 0 && p.runtimeEntityId == motionState.runtimeId) {
                constexpr uint8_t teleport = 1u << 1, forceLocal = 1u << 2;
                if (p.flags & (teleport | forceLocal))
                    placeLocalActor(p.position.x, p.position.y, p.position.z, (p.flags & 1u) != 0);
                return;
            }
            if (p.runtimeEntityId == motionState.predictedVehicleRuntime.load())
                return;
            constexpr float kByte = 360.0f / 256.0f;
            entities.Move(p.runtimeEntityId, {p.position.x, p.position.y, p.position.z},
                          p.rotation.pitch * kByte, p.rotation.yaw * kByte, p.rotation.headYaw * kByte,
                          (p.flags & 1) != 0,
                          (p.flags & 2) != 0 ? entity::EntityTracker::MoveKind::Teleport
                                             : entity::EntityTracker::MoveKind::Lerp);
        });

        On<MoveEntityDeltaPacket>([this, placeLocalActor](const MoveEntityDeltaPacket& p) {
            if (motionState.runtimeId != 0 && p.runtimeEntityId == motionState.runtimeId) {
                if ((p.forceMove || p.forceMoveLocalEntity) && (p.x || p.y || p.z))
                    placeLocalActor(p.x.value_or(motionState.pose.x),
                                    p.y.value_or(motionState.pose.y + kPlayerEyeHeight),
                                    p.z.value_or(motionState.pose.z), p.onGround);
                return;
            }
            if (p.runtimeEntityId == motionState.predictedVehicleRuntime.load())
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
            entities.MoveDelta(p.runtimeEntityId, p.x ? &x : nullptr, p.y ? &y : nullptr, p.z ? &z : nullptr,
                               p.rotX ? &pitch : nullptr, p.rotY ? &yaw : nullptr, p.rotZ ? &head : nullptr,
                               p.onGround, p.forceMove, p.ticks, p.forceCompletion);
        });

        On<MovePlayerPacket>([this](const MovePlayerPacket& p) {
            if (motionState.runtimeId != 0 && p.runtimeId == motionState.runtimeId)
                return;
            if (!SanePlayerMove(p))
                return;
            if (p.mode == MovePlayerPacketMode::Rotation) {
                entities.RotateHead(p.runtimeId, p.pitch, p.headYaw, p.onGround);
                return;
            }
            entities.Move(p.runtimeId, {p.position.x, p.position.y, p.position.z}, p.pitch, p.yaw, p.headYaw,
                          p.onGround,
                          p.mode == MovePlayerPacketMode::Normal ? entity::EntityTracker::MoveKind::Lerp
                                                                 : entity::EntityTracker::MoveKind::Teleport);
        });

        On<SetEntityDataPacket>([this](const SetEntityDataPacket& p) {
            if (motionState.runtimeId != 0 && p.runtimeEntityId == motionState.runtimeId) {
                std::lock_guard lk(playerState.attrMutex);
                for (const MetadataDictionaryEntry& m : p.metadata) {
                    int64_t integer = 0;
                    if (m.key == MetadataDictionaryEntryKey::Flags ||
                        m.key == MetadataDictionaryEntryKey::FlagsExtended) {
                        if (MetaInt(m, integer)) {
                            const size_t word = m.key == MetadataDictionaryEntryKey::Flags ? 0 : 1;
                            playerState.ownFlagWords[word] = static_cast<uint64_t>(integer);
                            playerState.ownFlagWordsKnown[word] = true;
                        }
                        continue;
                    }
                    if (m.key == MetadataDictionaryEntryKey::RiderSeatPosition) {
                        if (const auto* inner = std::get_if<4>(&m.value))
                            if (const auto* seat = std::get_if<9>(inner))
                                motionState.ownSeatOffset = std::array<float, 3>{seat->x, seat->y, seat->z};
                        continue;
                    }
                    if (m.key == MetadataDictionaryEntryKey::Nametag) {
                        if (const auto* inner = std::get_if<4>(&m.value))
                            if (const auto* str = std::get_if<5>(inner))
                                playerState.ownNameTag = *str;
                        continue;
                    }
                    double n = 0;
                    if (!MetaNumber(m, n))
                        continue;
                    if (m.key == MetadataDictionaryEntryKey::PlayerFlags)
                        playerState.ownPlayerFlags = static_cast<int64_t>(n);
                    else if (m.key == MetadataDictionaryEntryKey::FreezingEffectStrength)
                        playerState.freezeUpdates.push_back({p.tick, static_cast<float>(n)});
                    else if (m.key == MetadataDictionaryEntryKey::Scale)
                        playerState.ownScale = static_cast<float>(n);
                    else if (m.key == MetadataDictionaryEntryKey::BoundingboxWidth)
                        playerState.ownWidth = static_cast<float>(n);
                    else if (m.key == MetadataDictionaryEntryKey::BoundingboxHeight)
                        playerState.ownHeight = static_cast<float>(n);
                }
                return;
            }
            ApplyMetadata(entities, p.runtimeEntityId, p.metadata);
            entity::Entity target;
            if (entities.Find(p.runtimeEntityId, target))
                ApplyEntityProperties(p.runtimeEntityId, target.type, p.properties);
        });
    }
}
