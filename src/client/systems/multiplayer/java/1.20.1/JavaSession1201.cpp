#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/java/shared/JavaSessionInternal.hpp"

#include "network/java/JavaWire.hpp"
#include "network/java/1.20.1/Java1201Traits.hpp"
#include "world/movement/java/1.20.1/Physics.hpp"

#include <cmath>

namespace perlin {
    namespace {
        java::v763::Uuid ReadUuid(java::Reader& in) {
            java::v763::Uuid uuid{};
            std::ranges::copy(in.Raw(uuid.size()), uuid.begin());
            return uuid;
        }

        float Rotation(uint8_t value) {
            return value * (360.f / 256.f);
        }
    }

    void GameSession::ApplyJavaBlockCorrection(const java::v763::BlockCorrection& correction) {
        const auto [x, y, z] = correction.position;
        const auto& block = correction.block;
        const auto states = netLevel.JavaStatesSnapshot(x >> 4, z >> 4);
        if (!states)
            return;

        const auto current = states->WireState(x, y, z);
        const bool changed =
            current != UINT16_MAX ? current != block.wireState : states->Get(x, y, z) != block.raw;
        netLevel.SetJavaBlock(x, y, z, block.local, block.raw, block.wireState);
        if (!block.raw)
            blockEntities.Remove(x, y, z);

        if (!changed || block.wireState == UINT16_MAX)
            return;

        physics::State player;
        player.x = javaPlay.position[0];
        player.y = javaPlay.position[1];
        player.z = javaPlay.position[2];
        player.collisionHeight = javaPlay.collisionPose.height;
        player.fallDistance = javaPlay.collisionPose.fallDistance;
        if (!physics::java1201::OverlapsBlock(player, block.wireState, x, y, z,
                                              javaPlay.collisionPose.descending,
                                              javaPlay.collisionPose.leatherBoots))
            return;

        javaPlay.position = correction.playerPosition;
        javaPlay.position[0] = std::clamp(javaPlay.position[0], -30000000.0, 30000000.0);
        javaPlay.position[2] = std::clamp(javaPlay.position[2], -30000000.0, 30000000.0);
        motionState.pose.x = static_cast<float>(javaPlay.position[0]);
        motionState.pose.y = static_cast<float>(javaPlay.position[1]);
        motionState.pose.z = static_cast<float>(javaPlay.position[2]);

        // Block correction moves the player without changing rotation or velocity.
        ServerMotion motion;
        motion.poseChanged = true;
        motion.teleport = true;
        motion.javaRelativeAxes = 7;
        std::ranges::copy(javaPlay.position, motion.pos);
        QueueServerMotion(motion);
    }

    bool GameSession::ReadJavaPlayerChat(java::Reader& in) {
        std::unique_lock lock(javaPlay.chatMutex);
        java::v763::ChatMessage message;
        message.sender = ReadUuid(in);
        message.index = in.Var();

        java::RichChat line;
        if (in.U8()) {
            const auto signature = in.Raw(256);
            line.signature.assign(signature.begin(), signature.end());
        }

        message.text = in.String(256 * 4);
        message.timestamp = int64_t(in.U64());
        message.salt = in.U64();

        const auto count = in.Var();
        if (count > 20)
            return false;

        for (uint32_t i = 0; i < count; ++i) {
            auto previous = javaPlay.chatHistory.Unpack(in);
            if (previous.empty())
                return false;

            message.seen.push_back(std::move(previous));
        }

        bool visible = false;
        if (!java::v763::ReadChatLine(in, javaPlay.chatTypes, message.text, line, visible))
            return false;

        if (!line.signature.empty()) {
            javaPlay.chatHistory.Remember(message.seen, line.signature);
            const auto found = javaPlay.chatPeers.find(message.sender);
            if (found != javaPlay.chatPeers.end()) {
                auto& peer = found->second;
                message.session = peer.session;
                if (message.index <= peer.lastIndex || message.timestamp > peer.expires ||
                    !java::v763::VerifyChat(message, line.signature, peer.publicKey)) {
                    visible = false;
                } else {
                    peer.lastIndex = message.index;
                }
            } else if (javaPlay.secureChat) {
                visible = false;
            }
        }

        if (javaPlay.chatHistory.Track(line.signature, visible)) {
            java::Writer ack;
            javaPlay.chatHistory.WriteOffset(ack);
            if (!JavaTransport()->Send(0x03, ack.bytes))
                return false;

            javaPlay.chatHistory.CommitOffset();
        }

        lock.unlock();
        if (visible)
            PushRichChat(std::move(line));

        return true;
    }

    bool GameSession::DecodeJava1201(uint32_t id, java::Reader& in) {
        namespace modern = java::v763;

        switch (id) {
        case 0x05:
        case 0x10:
        case 0x15:
        case 0x16:
        case 0x17:
        case 0x33:
        case 0x36:
        case 0x37:
        case 0x3d:
        case 0x44:
        case 0x69:
        case 0x6b:
        case 0x6d:
        case 0x6e:
            return DecodeJavaPlayState(id, in);

        case 0x09:
        case 0x0d:
        case 0x18:
        case 0x26:
        case 0x2e:
        case 0x3b:
        case 0x4e:
        case 0x53:
        case 0x5c:
        case 0x63:
        case 0x66:
            return DecodeJavaWorldEvent(id, in);

        case 0x02: {
            const auto eid = in.Var();
            glm::dvec3 position{in.F64(), in.F64(), in.F64()};
            const auto count = in.U16();

            if (!in.ok || !java::ValidPositionLook({{position.x, position.y, position.z}}))
                return false;

            entities.AddEntity(eid, eid, "minecraft:xp_orb", position, 0, 0, 0, 0, 1, count, 0, 0);
            return true;
        }

        case 0x06: {
            const auto sequence = in.Var();
            if (!in.ok || in.Remaining())
                return false;

            for (const auto& correction : javaPlay.predictions.Acknowledge(sequence))
                ApplyJavaBlockCorrection(correction);

            return true;
        }

        case 0x08: {
            const auto position = in.U64();
            modern::BlockEntityUpdate update;
            if (!modern::ReadBlockEntity(in, update) || in.Remaining())
                return false;

            const int x = modern::Signed(position >> 38, 26);
            const int y = modern::Signed(position, 12);
            const int z = modern::Signed(position >> 12, 26);

            if (update.data.IsNull())
                blockEntities.Remove(x, y, z);
            else
                blockEntities.Set(x, y, z, update.data);

            return true;
        }

        case 0x07:
        case 0x50: {
            java::Writer common;
            if (id == 0x07)
                common.Var(in.Var());

            const auto packed = in.U64();
            common.Position(modern::Signed(packed >> 38, 26), modern::Signed(packed, 12),
                            modern::Signed(packed >> 12, 26));

            if (id == 0x07)
                common.U8(in.U8());
            else
                in.F32();

            java::Reader body{common.bytes};
            return in.ok && DecodeJavaPacket(id == 0x07 ? 0x25 : 0x05, body);
        }

        case 0x0b: {
            const auto uuid = in.Raw(16);
            const std::string key(uuid.begin(), uuid.end());
            const auto action = in.Var();
            if (!in.ok || action > 5)
                return false;

            BossBar update;
            if (action == 0 || action == 3)
                update.title = java::ChatText(in.String());

            if (action == 0 || action == 2)
                update.progress = std::clamp(in.F32(), 0.f, 1.f);

            if (action == 0 || action == 4) {
                update.color = in.Var();
                update.overlay = in.Var();
            }

            if (action == 0 || action == 5)
                in.U8();

            if (!in.ok || in.Remaining() || !std::isfinite(update.progress))
                return false;

            std::lock_guard lock(serverUi.mutex);
            auto found = javaPlay.bossIds.find(key);
            if (found == javaPlay.bossIds.end()) {
                if (action != 0)
                    return true;

                update.id = ++javaPlay.bossSerial;
                javaPlay.bossIds.emplace(key, update.id);
                serverUi.bossBars.push_back(std::move(update));
                return true;
            }

            const auto bar = std::ranges::find(serverUi.bossBars, found->second, &BossBar::id);
            if (bar == serverUi.bossBars.end())
                return true;

            if (action == 1) {
                serverUi.bossBars.erase(bar);
                javaPlay.bossIds.erase(found);
                return true;
            }

            if (action == 0 || action == 2)
                bar->progress = update.progress;

            if (action == 0 || action == 3)
                bar->title = std::move(update.title);

            if (action == 0 || action == 4) {
                bar->color = update.color;
                bar->overlay = update.overlay;
            }

            return true;
        }

        case 0x0e:
        case 0x5d:
        case 0x5f:
        case 0x60: {
            java::Writer title;
            if (id == 0x0e)
                title.Var(in.U8() ? 4 : 3);
            else if (id == 0x60)
                title.Var(2);
            else
                title.Var(id == 0x5f ? 0 : 1);

            title.Raw(in.Raw(in.Remaining()));
            java::Reader body{title.bytes};
            return in.ok && DecodeJavaPacket(0x45, body) && !body.Remaining();
        }

        case 0x22:
        case 0x47:
        case 0x48:
        case 0x49:
        case 0x4a:
        case 0x4b: {
            // Modern packets split the six actions in the original border codec.
            constexpr uint8_t actions[] = {2, 1, 0, 4, 5};
            java::Writer border;
            border.Var(id == 0x22 ? 3 : actions[id - 0x47]);
            border.Raw(in.Raw(in.Remaining()));

            java::Reader body{border.bytes};
            return DecodeJavaPacket(0x44, body);
        }

        case 0x3f:
        case 0x6c: {
            const auto eid = in.Var();
            const auto effect = in.Var();
            if (!in.ok || effect > INT32_MAX)
                return false;

            int amplifier = 0;
            int duration = 0;
            uint8_t flags = 0;

            if (id == 0x6c) {
                amplifier = in.U8();
                duration = int32_t(in.Var());
                flags = in.U8();

                if (in.U8() && !java::ReadNbtRoot(in))
                    return false;
            }

            if (!in.ok || in.Remaining())
                return false;

            if (eid == motionState.runtimeId) {
                std::lock_guard lock(statusMutex);
                std::erase_if(playerState.activeEffects, [&](const auto& entry) {
                    return entry.id == int(effect);
                });

                if (id == 0x6c) {
                    playerState.activeEffects.push_back({int(effect), amplifier, duration,
                                                         static_cast<uint64_t>(motionState.authTick),
                                                         bool(flags & 1), bool(flags & 2)});
                }
            }

            return true;
        }

        case 0x59: {
            const auto vehicle = in.Var();
            const auto count = in.Var();
            if (!in.ok || count > in.Remaining())
                return false;

            std::vector<uint32_t> riders;
            for (uint32_t i = 0; i < count; ++i)
                riders.push_back(in.Var());

            if (!in.ok)
                return false;

            auto& previous = javaPlay.passengers[vehicle];
            for (const auto rider : previous) {
                if (std::ranges::find(riders, rider) != riders.end())
                    continue;

                entity::Entity passenger;
                if (entities.Find(rider, passenger) && passenger.vehicleUid == vehicle)
                    entities.SetVehicle(rider, 0);
            }

            const auto self = std::ranges::find(riders, motionState.runtimeId);
            if (self != riders.end()) {
                motionState.javaPassengerIndex = static_cast<int>(self - riders.begin());
                motionState.javaPassengerCount = static_cast<int>(riders.size());
                motionState.ridingDriver = self == riders.begin();
                motionState.ridingUid = vehicle;
            } else if (motionState.ridingUid.load() == vehicle) {
                motionState.ridingUid = 0;
                motionState.ridingDriver = false;
                motionState.javaPassengerIndex = 0;
                motionState.javaPassengerCount = 0;
            }

            for (const auto rider : riders) {
                const entity::JavaPassengerSeat seat{rider == riders.front(), riders.size() > 1};
                entities.SetVehicle(rider, vehicle, seat);
            }

            if (riders.empty())
                javaPlay.passengers.erase(vehicle);
            else
                previous = std::move(riders);

            return true;
        }

        case 0x61:
        case 0x62: {
            SoundRequest sound;
            const auto index = in.Var();
            if (index == 0) {
                sound.name = in.String();
                if (in.U8())
                    in.F32();
            } else {
                sound.name = modern::SoundName(index - 1);
            }

            sound.javaSource = in.Var();
            if (id == 0x61) {
                const auto eid = in.Var();
                entity::Entity source;
                if (eid == motionState.runtimeId) {
                    sound.x = motionState.pose.x;
                    sound.y = motionState.pose.y;
                    sound.z = motionState.pose.z;
                } else if (entities.Find(eid, source)) {
                    sound.x = source.pos.x;
                    sound.y = source.pos.y;
                    sound.z = source.pos.z;
                } else {
                    sound.name.clear();
                }
            } else {
                sound.x = int32_t(in.U32()) / 8.f;
                sound.y = int32_t(in.U32()) / 8.f;
                sound.z = int32_t(in.U32()) / 8.f;
            }

            sound.volume = in.F32();
            sound.pitch = in.F32();
            in.U64();
            if (!in.ok)
                return false;

            if (sound.name.starts_with("minecraft:"))
                sound.name.erase(0, 10);

            if (!sound.name.empty() && std::isfinite(sound.volume) && std::isfinite(sound.pitch)) {
                sound.serverInitiated = true;
                PushSound(std::move(sound));
            }

            return true;
        }

        case 0x67: {
            const auto item = in.Var();
            const auto collector = in.Var();
            in.Var();

            if (in.ok)
                entities.Pickup(item, collector);

            return in.ok;
        }

        case 0x0f: {
            const auto request = in.Var();
            std::lock_guard lock(worldExtraMutex);
            if (request != javaPlay.completionId || !javaPlay.completionPending) {
                in.Raw(in.Remaining());
                return in.ok;
            }

            std::vector<std::string> values;
            if (!modern::ReadSuggestions(in, *javaPlay.completionPending, values))
                return false;

            javaPlay.completion = std::pair{std::move(*javaPlay.completionPending), std::move(values)};
            javaPlay.completionPending.reset();
            return true;
        }

        case 0x25: {
            const auto event = in.U32();
            const auto packed = in.U64();
            auto data = in.U32();

            if (event == 2001) {
                const auto raw = Java1201Block(data).second;
                data = (raw >> 4) | ((raw & 15) << 12);
            }

            java::Writer effect;
            effect.U32(event);
            effect.Position(modern::Signed(packed >> 38, 26), modern::Signed(packed, 12),
                            modern::Signed(packed >> 12, 26));
            effect.U32(data);
            effect.U8(in.U8());

            java::Reader common{effect.bytes};
            return in.ok && DecodeJavaPacket(0x28, common);
        }

        case 0x4f:
            loadProgress.grantedRadius = std::min(in.Var(), 32u);
            return in.ok;

        case 0x29:
            return DecodeJavaPacket(0x34, in);

        case 0x1b: {
            java::RichChat line;
            bool visible = false;
            if (!modern::ReadChatLine(in, javaPlay.chatTypes, std::nullopt, line, visible))
                return false;

            if (visible)
                PushRichChat(std::move(line));

            return true;
        }

        case 0x21: {
            const auto entity = in.Var();
            in.F32();

            if (!in.ok)
                return false;

            if (entity == motionState.runtimeId)
                NoteHurt();
            else
                entities.Hurt(entity);

            return true;
        }

        case 0x1d:
            return DecodeJavaPacket(0x27, in);

        case 0x38: {
            const auto id = in.Var();
            const auto cause = java::ChatText(in.String());
            if (!in.ok)
                return false;

            if (id == motionState.runtimeId) {
                std::lock_guard lock(playerState.deathMutex);
                playerState.deathCause = cause;
                playerState.deathPending = true;
            }

            return true;
        }

        case 0x51:
            return DecodeJavaPacket(0x3d, in);

        case 0x58:
            return DecodeJavaPacket(0x3b, in);

        case 0x5a: {
            java::TeamUpdate team;
            if (!modern::ReadTeamUpdate(in, team))
                return false;

            std::lock_guard lock(serverUi.mutex);
            javaPlay.teams.Apply(team);
            serverUi.scoreboardCache.Invalidate();
            return true;
        }

        case 0x5b:
            return DecodeJavaPacket(0x3c, in);

        case 0x1c:
            return DecodeJavaPacket(0x1a, in);
        case 0x6a:
            return DecodeJavaPacket(0x20, in);

        case 0x28:
            return Java1201World(in, false);

        case 0x41:
            return Java1201World(in, true);

        case 0x24:
        case 0x27:
            return Java1201Column(in, id == 0x24);

        case 0x1e: {
            const int x = int32_t(in.U32());
            const int z = int32_t(in.U32());
            if (!in.ok || !java_session_detail::SaneColumn(x, z))
                return false;

            javaPlay.predictions.Forget(x, z);
            netLevel.RemoveChunk(x, z);
            blockEntities.RemoveChunk(x, z);
            return true;
        }

        case 0x23:
        case 0x32: {
            auto body = in.Raw(id == 0x23 ? 8 : 4);
            return in.ok && !in.Remaining() && JavaTransport()->Send(id == 0x23 ? 0x12 : 0x20, body);
        }

        case 0x3c:
            return javaPlay.joined && DecodeJavaPacket(0x08, in);

        case 0x0a:
        case 0x43: {
            const auto position = in.U64();
            const bool section = id == 0x43;
            const auto count = section ? in.Var() : 1;
            if (count > 4096)
                return false;

            for (uint32_t i = 0; i < count; ++i) {
                const auto change = section ? modern::VarLong(in) : in.Var();
                const auto stateId = section ? change >> 12 : change;
                if (!in.ok || stateId > UINT16_MAX || modern::BlockName(stateId).empty())
                    return false;

                const int x = section ? modern::Signed(position >> 42, 22) * 16 + int(change >> 8 & 15)
                                      : modern::Signed(position >> 38, 26);
                const int y = section ? modern::Signed(position, 20) * 16 + int(change & 15)
                                      : modern::Signed(position, 12);
                const int z = section ? modern::Signed(position >> 20, 22) * 16 + int(change >> 4 & 15)
                                      : modern::Signed(position >> 12, 26);

                const auto [local, raw] = Java1201Block(stateId);
                const auto wireState = static_cast<uint16_t>(stateId);
                if (javaPlay.predictions.Update({x, y, z}, {local, raw, wireState}))
                    continue;

                if (!raw)
                    blockEntities.Remove(x, y, z);

                netLevel.SetJavaBlock(x, y, z, local, raw, wireState);
            }

            return true;
        }

        case 0x01: {
            const auto eid = in.Var();
            in.Raw(16);
            const auto typeId = in.Var();
            const auto type = modern::EntityName(typeId);
            glm::dvec3 position{in.F64(), in.F64(), in.F64()};
            const auto pitch = Rotation(in.U8());
            const auto yaw = Rotation(in.U8());
            const auto head = Rotation(in.U8());
            in.Var();
            glm::dvec3 velocity{java::WireVelocity(in.U16()), java::WireVelocity(in.U16()),
                                java::WireVelocity(in.U16())};

            if (!in.ok || type.empty() || !java::ValidPositionLook({{position.x, position.y, position.z}}))
                return false;

            entities.AddEntity(eid, eid, std::string(type), position, pitch, yaw, head, 0, 1, 0, 0, 0, true);
            if (const auto* size = modern::DimensionsForEntity(typeId))
                entities.SetBoundingBox(eid, size->width, size->height);

            entities.SetMotion(eid, velocity);
            return true;
        }

        case 0x68: {
            const auto eid = in.Var();
            glm::dvec3 position{in.F64(), in.F64(), in.F64()};
            const auto yaw = Rotation(in.U8());
            const auto pitch = Rotation(in.U8());
            const bool ground = in.U8() != 0;

            if (!in.ok || !java::ValidPositionLook({{position.x, position.y, position.z}}))
                return false;

            entities.MoveJava(eid, position, false, true, yaw, pitch, ground);
            return true;
        }

        case 0x0c: {
            const auto difficulty = in.U8();
            in.U8();
            if (!in.ok)
                return false;

            std::lock_guard lock(worldState.settingsMutex);
            worldState.settings.difficulty = difficulty;
            return true;
        }

        case 0x19: {
            std::unique_lock lock(javaPlay.chatMutex);
            auto signature = javaPlay.chatHistory.Unpack(in);
            if (!in.ok || in.Remaining())
                return false;

            if (!signature.empty()) {
                javaPlay.chatHistory.Ignore(signature);
                lock.unlock();
                java::RichChat remove;
                remove.signature = std::move(signature);
                remove.deleted = true;
                PushRichChat(std::move(remove));
            }

            return true;
        }

        case 0x35:
            return ReadJavaPlayerChat(in);

        case 0x45: {
            in.String();
            if (in.U8())
                in.Array(java::kMaxPacket);

            const bool secure = in.U8() != 0;
            if (!in.ok || in.Remaining())
                return false;

            std::lock_guard lock(javaPlay.chatMutex);
            javaPlay.secureChat = secure;
            return true;
        }

        case 0x46:
        case 0x64: {
            auto line = java::ReadRichChat(in.String());
            const bool overlay = id == 0x46 || in.U8();
            if (!in.ok)
                return false;

            if (overlay) {
                std::lock_guard lock(statusMutex);
                serverUi.titleText.SetAction(line.text, TitleText::Clock::now());
            } else {
                PushRichChat(std::move(line));
            }

            return true;
        }

        case 0x20: {
            java::Writer horse;
            horse.U8(in.U8());
            const auto slots = in.Var();
            if (slots > 255)
                return false;

            horse.String("EntityHorse");
            horse.String(R"({"translate":"entity.minecraft.horse"})");
            horse.U8(slots);
            horse.U32(in.U32());

            java::Reader common{horse.bytes};
            return in.ok && JavaWindowPacket(0x2d, common);
        }

        case 0x2a: {
            const auto window = in.Var();
            std::vector<java::Trade> trades;
            if (!modern::ReadOffers(in, trades))
                return false;

            std::lock_guard lock(statusMutex);
            if (javaPlay.inventory.kind == java::WindowKind::Villager && window == javaPlay.inventory.window)
                javaPlay.trades = std::move(trades);

            return true;
        }

        case 0x2f: {
            const auto hand = in.Var();
            if (!in.ok)
                return false;

            if (hand == 0 && JavaHeldStack().id == 387)
                OpenHeldBook();

            return true;
        }

        case 0x31: {
            const auto position = in.U64();
            const bool front = in.U8() != 0;
            if (!in.ok)
                return false;

            QueueSignEditor(modern::Signed(position >> 38, 26), modern::Signed(position, 12),
                            modern::Signed(position >> 12, 26), front);
            return true;
        }

        case 0x30: {
            const auto window = in.Var();
            const auto menu = in.Var();
            auto title = in.String();
            if (!in.ok || window > 255)
                return false;

            const auto layout = modern::MenuLayout(menu);
            if (!layout) {
                java::Writer close;
                close.U8(window);
                return JavaTransport()->Send(0x0c, close.bytes);
            }

            java::Writer open;
            open.U8(window);
            open.String(layout->type);
            open.String(title);
            open.U8(layout->slots);

            java::Reader common{open.bytes};
            return JavaWindowPacket(0x2d, common);
        }

        case 0x39: {
            java::Writer remove;
            remove.Var(4);
            const auto count = in.Var();
            if (count > in.Remaining() / 16)
                return false;

            remove.Var(count);
            for (uint32_t i = 0; i < count; ++i) {
                const auto uuid = ReadUuid(in);
                javaPlay.chatPeers.erase(uuid);
                remove.Raw(uuid);
            }

            java::Reader common{remove.bytes};
            return DecodeJavaPacket(0x38, common) && !common.Remaining();
        }

        case 0x3a: {
            const auto actions = in.U8();
            const auto count = in.Var();
            if ((actions & 0xc0) || count > in.Remaining() / 16)
                return false;

            for (uint32_t i = 0; i < count; ++i) {
                const auto uuid = ReadUuid(in);
                const auto start = in.at;

                if (actions & 1) {
                    in.String(64);
                    const auto properties = in.Var();
                    if (properties > in.Remaining() / 3)
                        return false;

                    for (uint32_t property = 0; property < properties; ++property) {
                        in.String();
                        in.String();
                        if (in.U8())
                            in.String();
                    }
                }

                const auto profile = in.data.subspan(start, in.at - start);

                if (actions & 2) {
                    if (in.U8()) {
                        JavaChatPeer peer;
                        peer.session = ReadUuid(in);
                        peer.expires = int64_t(in.U64());
                        const auto key = in.Array(8192);
                        peer.publicKey.assign(key.begin(), key.end());
                        in.Array(8192);

                        if (!in.ok)
                            return false;

                        javaPlay.chatPeers.insert_or_assign(uuid, std::move(peer));
                    } else {
                        javaPlay.chatPeers.erase(uuid);
                    }
                }

                const auto mode = actions & 4 ? in.Var() : 0;
                if (actions & 8)
                    in.U8();

                const auto latency = actions & 16 ? in.Var() : 0;
                const auto displayStart = in.at;
                if ((actions & 32) && in.U8())
                    in.String();

                if (!in.ok)
                    return false;

                const auto display = in.data.subspan(displayStart, in.at - displayStart);

                // Feed individual changes into the common tab list and skin cache.
                for (int action = 0; action < 4; ++action) {
                    constexpr int flags[] = {1, 4, 16, 32};
                    if (!(actions & flags[action]))
                        continue;

                    java::Writer entry;
                    entry.Var(action);
                    entry.Var(1);
                    entry.Raw(uuid);

                    if (action == 0)
                        entry.Raw(profile);
                    if (action == 0 || action == 1)
                        entry.Var(mode);
                    if (action == 0 || action == 2)
                        entry.Var(latency);
                    if (action == 0 || action == 3) {
                        if (display.empty())
                            entry.U8(0);
                        else
                            entry.Raw(display);
                    }

                    java::Reader common{entry.bytes};
                    if (!DecodeJavaPacket(0x38, common))
                        return false;

                    if (action == 0)
                        break;
                }
            }

            return true;
        }

        case 0x52: {
            const auto eid = in.Var();
            std::vector<java::Metadata> fields;

            entity::Entity target;
            const bool known = entities.Find(eid, target);
            const bool player = eid == motionState.runtimeId || (known && target.isPlayer);
            const std::string_view type = player ? std::string_view("minecraft:player") : target.type;
            if (!modern::MetadataFields(in, fields, type) || in.Remaining())
                return false;

            ApplyJavaMetadata(eid, fields);
            return true;
        }

        case 0x55: {
            const auto eid = in.Var();
            bool more;
            do {
                const auto header = in.U8();
                more = (header & 0x80) != 0;
                const auto slot = header & 0x7f;
                java::Slot item;
                if (!modern::ReadItem(in, item))
                    return false;

                auto view = JavaItemView(item);
                if (slot == 0)
                    entities.SetHeld(eid, view.name, view.damage);
                else if (slot == 1)
                    entities.SetOffHand(eid, view.name, view.damage);
                else if (slot >= 2 && slot <= 5)
                    entities.SetArmor(eid, 5 - slot, view.name, view.color, view.enchanted);
            } while (more);

            return true;
        }

        case 0x40: {
            modern::PackOffer offer;
            if (!modern::ReadPackOffer(in, offer))
                return false;

            JavaResourcePack(offer.url, offer.hash, offer.required, offer.prompt);
            return true;
        }

        // These payloads share a session handler with protocol 47.
        case 0x03:
            return DecodeJavaPacket(0x0c, in);
        case 0x04:
            return DecodeJavaPacket(0x0b, in);
        case 0x11:
            return JavaWindowPacket(0x2e, in);
        case 0x12:
            return JavaWindowPacket(0x30, in);
        case 0x13:
            return JavaWindowPacket(0x31, in);
        case 0x14:
            return JavaWindowPacket(0x2f, in);
        case 0x1a:
            return DecodeJavaPacket(0x40, in);
        case 0x1f:
            return DecodeJavaPacket(0x2b, in);
        case 0x2b:
            return DecodeJavaPacket(0x15, in);
        case 0x2c:
            return DecodeJavaPacket(0x17, in);
        case 0x2d:
            return DecodeJavaPacket(0x16, in);
        case 0x34:
            return DecodeJavaPacket(0x39, in);
        case 0x3e:
            return DecodeJavaPacket(0x13, in);
        case 0x42:
            return DecodeJavaPacket(0x19, in);
        case 0x4c:
            return DecodeJavaPacket(0x43, in);
        case 0x4d:
            return DecodeJavaPacket(0x09, in);
        case 0x54:
            return DecodeJavaPacket(0x12, in);
        case 0x56:
            return DecodeJavaPacket(0x1f, in);
        case 0x57:
            return DecodeJavaPacket(0x06, in);
        case 0x5e:
            return DecodeJavaPacket(0x03, in);
        case 0x65:
            return DecodeJavaPacket(0x47, in);

        default:
            return false;
        }
    }
}
