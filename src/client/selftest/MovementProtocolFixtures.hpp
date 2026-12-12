#pragma once

#include "client/systems/player/LocalPlayer.hpp"

namespace perlin {
    struct MovementProtocolTestAccess {
        static void Initialize(GameSession& session) {
            session.loadProgress.initializedSent = true;
        }
        static void SetUniqueId(GameSession& session, int64_t id) {
            session.motionState.uniqueId = id;
        }
        static void ResetPlayerState(GameSession& session) {
            session.ResetPlayerState();
        }
        static void SetAuthTick(GameSession& session, uint64_t tick) {
            session.motionState.authTick = tick;
        }
        static void SettleColumn(GameSession& session, int x, int z) {
            std::lock_guard lock(session.loadProgress.reqMutex);
            session.loadProgress.seenColumns.insert({x, z});
            session.chunkPipeline.colPending.erase({x, z});
        }
        static void ReplayTransport(GameSession& session, bool available) {
            session.observers.replayMode = available;
        }
        static void Reset(GameSession& session) {
            session.ResetMovementProtocolState();
        }
        static bool HasSentPosition(const GameSession& session) {
            return session.motionState.haveLastAuthPos;
        }
        static bool SendPrediction(GameSession& session) {
            return session.bedrockPlayer.SendPredictionSync();
        }
        static bool SendInitialized(GameSession& session) {
            return session.bedrockSession.AcknowledgeSpawn();
        }
        static void MarkInitialSpawn(GameSession& session) {
            session.loadProgress.spawnSeen = true;
            session.loadProgress.startGameSeen = true;
        }
        static void FinishSpawn(GameSession& session) {
            session.bedrockSession.FinishLoadingIfReady();
        }
        static bool RepeatedSpawn(const GameSession& session) {
            return session.loadProgress.repeatSpawn;
        }
        static auto SpawnTime(const GameSession& session) {
            return session.loadProgress.spawnAt;
        }
        static void Place(LocalPlayer& player, const physics::State& state) {
            player.state = state;
            player.previous = state;
            player.history.clear();
            player.futureMotion.clear();
            player.futureTeleports.clear();
            player.futureEffectUpdates.clear();
            player.futureAttributeUpdates.clear();
        }
        static void Attributes(LocalPlayer& player, GameSession& session) {
            player.ApplyAttributeUpdates(session);
        }
        static void AttributeFrame(LocalPlayer& player, GameSession& session, uint64_t tick,
                                   const physics::Input& input, float freeze) {
            LocalPlayer::Record record;
            record.tick = tick;
            record.input = input;
            record.freeze = freeze;
            record.attributes.speed =
                session.PredictedMovementSpeed(input.sprint, freeze, record.movementAttribute);
            record.attributes.underwaterSpeed = session.Player().UnderwaterMovementSpeedAttribute();
            record.attributes.lavaSpeed = session.Player().LavaMovementSpeedAttribute();
            record.attributes.airDrag = session.Player().AirDragAttribute();
            record.attributePresence = session.Player().MovementAttributePresence();
            record.attributeUpdates.swap(player.futureAttributeUpdates);
            record.before = record.after = player.state;
            player.history.push_back(std::move(record));
        }
        static size_t AttributeEvents(const LocalPlayer& player, size_t index) {
            return player.history.at(index).attributeUpdates.size();
        }
        static const GameSession::MovementAttributeState& FrameMovementAttribute(const LocalPlayer& player,
                                                                                 size_t index) {
            return player.history.at(index).movementAttribute;
        }
        static const physics::State& FrameBefore(const LocalPlayer& player, size_t index) {
            return player.history.at(index).before;
        }
        static size_t PendingAttributes(const LocalPlayer& player) {
            return player.futureAttributeUpdates.size();
        }
        static void Effects(LocalPlayer& player, GameSession& session) {
            player.ApplyEffectUpdates(session);
        }
        static void EffectFrame(LocalPlayer& player, uint64_t tick,
                                const std::vector<GameSession::EffectState>& effects,
                                const physics::Attributes& attributes) {
            LocalPlayer::Record record;
            record.tick = tick;
            record.effects = effects;
            record.attributes = attributes;
            record.before = record.after = player.state;
            player.history.push_back(std::move(record));
        }
        static const physics::Attributes& FrameAttributes(const LocalPlayer& player, size_t index) {
            return player.history.at(index).attributes;
        }
        static const physics::Input& FrameInput(const LocalPlayer& player, size_t index) {
            return player.history.at(index).input;
        }
        static void Replay(LocalPlayer& player, GameSession& session, size_t first) {
            player.ReplayFrom(session, first);
        }
        static const std::vector<GameSession::EffectState>& FrameEffects(const LocalPlayer& player,
                                                                         size_t index) {
            return player.history.at(index).effects;
        }
        static size_t EffectEvents(const LocalPlayer& player, size_t index) {
            return player.history.at(index).effectUpdates.size();
        }
        static const GameSession::EffectUpdate& EffectEvent(const LocalPlayer& player, size_t frame,
                                                            size_t index) {
            return player.history.at(frame).effectUpdates.at(index);
        }
        static size_t PendingEffects(const LocalPlayer& player) {
            return player.futureEffectUpdates.size();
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
