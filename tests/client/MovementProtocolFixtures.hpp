#pragma once

#include "client/systems/multiplayer/java/GameSession.hpp"
#include "client/systems/multiplayer/bedrock/GameSession.hpp"
#include "client/systems/player/LocalPlayer.hpp"
#include "world/level/block/BlockPalette.hpp"

namespace perlin {
    struct MovementProtocolTestAccess {
        static void Initialize(GameSession& session) {
            session.Loading().initializedSent = true;
        }
        // A joined Java session whose packets are exchanged with the caller instead of a socket.
        static void OpenJava(java::GameSession& session, java::Connection::Sink sink) {
            session.javaPlay.OpenReplay("PerlinTest", "00000000-0000-0001-0000-000000000002",
                                        std::move(sink));
        }
        static bool ReceiveJava(java::GameSession& session, uint32_t id, java::Reader& body) {
            return session.javaPackets.Handle(id, body);
        }
        static java::PlayState& JavaPlay(java::GameSession& session) {
            return session.javaPlay;
        }
        // A connection to the caller with compression from a threshold of 256 bytes on.
        static void SetTransport(bedrock::GameSession& session, std::unique_ptr<Transport> transport) {
            session.bedrockSession.net = std::move(transport);
            session.bedrockSession.ConfigureCompression(256, 0);
        }
        static net::PacketDispatcher& Dispatcher(bedrock::GameSession& session) {
            return session.dispatcher;
        }
        static void HandleBatch(bedrock::GameSession& session, PreparedBatch batch) {
            session.bedrockSession.HandleBatch(std::move(batch));
        }
        static void SetUniqueId(GameSession& session, int64_t id) {
            session.Movement().uniqueId = id;
        }
        static void SetPing(GameSession& session, float ms) {
            session.Stats().transportPingMs = ms;
        }
        // Block packets are applied by the chunk worker.
        static void FinishBlockUpdates(bedrock::GameSession& session) {
            session.chunkPipeline.WaitUntilIdle();
        }
        static void ResetPlayerState(bedrock::GameSession& session) {
            session.ResetPlayerState();
        }
        static void SetAuthTick(GameSession& session, uint64_t tick) {
            session.Movement().authTick = tick;
        }
        static void SettleColumn(bedrock::GameSession& session, int x, int z) {
            std::lock_guard lock(session.chunkPipeline.requestMutex);
            session.chunkPipeline.seenColumns.insert({x, z});
            session.chunkPipeline.colPending.erase({x, z});
        }
        static void Stock(bedrock::GameSession& session, int slot, proto::ItemV4 item) {
            session.inventoryState.inventoryRaw[slot] = std::move(item);
        }
        static void ReplayTransport(GameSession& session, bool available) {
            session.Observers().replayMode = available;
        }
        static void Reset(GameSession& session) {
            session.Movement().ResetProtocol();
            session.Loading().ResetPlacement();
        }
        static bool HasSentPosition(const GameSession& session) {
            return session.Movement().haveLastAuthPos;
        }
        static bool SendPrediction(bedrock::GameSession& session) {
            return session.bedrockPlayer.SendPredictionSync();
        }
        static bool SendInitialized(bedrock::GameSession& session) {
            return session.bedrockSession.AcknowledgeSpawn();
        }
        static void MarkInitialSpawn(GameSession& session) {
            session.Loading().spawnSeen = true;
            session.Loading().startGameSeen = true;
        }
        static void FinishSpawn(bedrock::GameSession& session) {
            session.bedrockSession.FinishLoadingIfReady();
        }
        static bool RepeatedSpawn(const GameSession& session) {
            return session.Loading().repeatSpawn;
        }
        static auto SpawnTime(const GameSession& session) {
            return session.Loading().spawnAt;
        }
        static void ReceiveMotion(LocalPlayer& player, GameSession& session, Camera& camera,
                                  const session::ServerMotion& motion) {
            player.ReceiveBedrockMotion(session, camera, motion);
        }
        static void Place(LocalPlayer& player, const physics::State& state) {
            movement::resetBody(player.actors, player.self);
            player.state = state;
            player.previous = state;
            player.history.ticks.clear();
            player.upcoming.motion.clear();
            player.upcoming.teleports.clear();
            player.upcoming.effects.clear();
            player.upcoming.attributes.clear();
        }
        static void Wear(GameSession& session, size_t armorSlot, std::string item) {
            session.Carried().inventory.armor[armorSlot].name = std::move(item);
            session.Carried().inventory.armor[armorSlot].count = 1;
        }
        static void Attributes(LocalPlayer& player, GameSession& session) {
            player.ApplyAttributeUpdates(session);
        }
        static void AttributeFrame(LocalPlayer& player, GameSession& session, uint64_t tick, bool sprinting,
                                   float freeze) {
            movement::PredictedTick record;
            record.tick = tick;
            record.orders.edit<physics::MoveVector>().forward = 1;
            record.orders.set<movement::Sprinting>(sprinting);
            record.freeze = freeze;
            auto& attributes = record.orders.edit<physics::Attributes>();
            attributes.speed = session.Player().movementState.Predict(sprinting, freeze);
            record.movementAttribute = session.Player().movementState;
            attributes.underwaterSpeed = session.Player().UnderwaterMovementSpeedAttribute();
            attributes.lavaSpeed = session.Player().LavaMovementSpeedAttribute();
            attributes.airDrag = session.Player().AirDragAttribute();
            record.attributePresence = session.Player().MovementAttributePresence();
            record.attributeUpdates.swap(player.upcoming.attributes);
            record.before = record.after = movement::Body(player.actors, player.self);
            player.history.ticks.push_back(std::move(record));
        }
        static size_t AttributeEvents(const LocalPlayer& player, size_t index) {
            return player.history.ticks.at(index).attributeUpdates.size();
        }
        static const session::MovementAttributeState& FrameMovementAttribute(const LocalPlayer& player,
                                                                             size_t index) {
            return player.history.ticks.at(index).movementAttribute;
        }
        static const movement::Body& FrameBefore(const LocalPlayer& player, size_t index) {
            return player.history.ticks.at(index).before;
        }
        static size_t PendingAttributes(const LocalPlayer& player) {
            return player.upcoming.attributes.size();
        }
        static void SetRewindWindow(GameSession& session, int32_t ticks) {
            session.Movement().rewindHistorySize = ticks;
        }
        static void Flags(LocalPlayer& player, GameSession& session) {
            player.ApplyMovementFlagUpdates(session);
        }
        static void Effects(LocalPlayer& player, GameSession& session) {
            player.ApplyEffectUpdates(session);
        }
        static void EffectFrame(LocalPlayer& player, uint64_t tick,
                                const std::vector<session::EffectState>& effects,
                                const movement::StatusEffects& status) {
            movement::PredictedTick record;
            record.tick = tick;
            record.effects = effects;
            record.orders.edit<movement::StatusEffects>() = status;
            record.before = record.after = movement::Body(player.actors, player.self);
            player.history.ticks.push_back(std::move(record));
        }
        static const physics::Attributes& FrameAttributes(const LocalPlayer& player, size_t index) {
            return player.history.ticks.at(index).orders.get<physics::Attributes>();
        }
        static const movement::Orders& FrameOrders(const LocalPlayer& player, size_t index) {
            return player.history.ticks.at(index).orders;
        }
        static void Replay(LocalPlayer& player, GameSession& session, size_t first) {
            player.ReplayFrom(session, first);
        }
        static const std::vector<session::EffectState>& FrameEffects(const LocalPlayer& player,
                                                                     size_t index) {
            return player.history.ticks.at(index).effects;
        }
        static size_t EffectEvents(const LocalPlayer& player, size_t index) {
            return player.history.ticks.at(index).effectUpdates.size();
        }
        static const session::EffectUpdate& EffectEvent(const LocalPlayer& player, size_t frame,
                                                        size_t index) {
            return player.history.ticks.at(frame).effectUpdates.at(index);
        }
        static size_t PendingEffects(const LocalPlayer& player) {
            return player.upcoming.effects.size();
        }
        static bool ItemSlow(const LocalPlayer& player) {
            return player.itemSlow;
        }
        static void Tick(LocalPlayer& player, GameSession& session, const InputManager& input,
                         const Camera& camera, const physics::World& world) {
            player.Tick(session, input, camera, world);
        }
    };
}
