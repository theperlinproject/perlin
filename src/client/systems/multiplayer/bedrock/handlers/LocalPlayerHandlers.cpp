#include "client/systems/multiplayer/bedrock/handlers/Handlers.hpp"
#include "util/Log.hpp"
#include "client/systems/multiplayer/bedrock/handlers/HandlerSupport.hpp"

namespace perlin {
    using namespace proto;
    using namespace handlers;

    namespace {
        void QueueVehicleCorrection(session::MovementState& movement,
                                    const CorrectPlayerMovePredictionPacket& packet) {
            if (!std::isfinite(packet.rotation.x) || !std::isfinite(packet.rotation.z) ||
                (packet.angularVelocity && !std::isfinite(*packet.angularVelocity)))
                return;
            session::VehicleCorrection correction;
            correction.tick = packet.tick;
            correction.pos[0] = packet.position.x;
            correction.pos[1] = packet.position.y;
            correction.pos[2] = packet.position.z;
            correction.delta[0] = packet.delta.x;
            correction.delta[1] = packet.delta.y;
            correction.delta[2] = packet.delta.z;
            correction.rotation[0] = packet.rotation.x;
            correction.rotation[1] = packet.rotation.z;
            correction.angularVelocity = packet.angularVelocity;
            correction.onGround = packet.onGround;
            movement.vehicleCorrections.push_back(correction);
            constexpr size_t maxPendingCorrections = 64;
            while (movement.vehicleCorrections.size() > maxPendingCorrections)
                movement.vehicleCorrections.pop_front();
        }
    }

    void bedrock::Handlers::BindLocalPlayer(GameSession& game) {
        game.On<MovePlayerPacket>([&game](const MovePlayerPacket& p) {
            if (game.Movement().runtimeId != 0 && p.runtimeId != game.Movement().runtimeId)
                return;
            if (!SanePlayerMove(p))
                return;
            if (p.mode == MovePlayerPacketMode::Rotation) {
                if (!game.Movement().pose.known)
                    return;
                // PositionMode::OnlyHeadRot leaves position and body yaw unchanged.
                game.Movement().pose.pitch = p.pitch;
                game.Movement().pose.headYaw = p.headYaw;
                game.Movement().pose.onGround = p.onGround;
                session::ServerMotion motion;
                motion.hasRotation = true;
                motion.yaw = game.Movement().pose.yaw;
                motion.pitch = p.pitch;
                game.bedrockPlayer.QueueMotion(motion);
                return;
            }
            const Vec3F& eye = p.position;
            const bool loadingPlacement = !game.Loading().Initialized();
            game.Loading().spawnPoseConfirmed = true;
            game.Movement().runtimeId = p.runtimeId;
            game.Movement().pose = {
                eye.x, eye.y - kPlayerEyeHeight, eye.z, p.yaw, p.pitch, p.headYaw, p.onGround, true};
            game.Movement().haveLastAuthPos = false;
            game.Loading().gotSpawn = true;
            const bool forced =
                p.mode == MovePlayerPacketMode::Teleport || p.mode == MovePlayerPacketMode::Reset;
            if (forced || loadingPlacement) {
                if (forced)
                    game.Movement().pendingTeleportAck = true;
                session::ServerMotion motion;
                motion.poseChanged = true;
                motion.teleport = forced;
                motion.hasRotation = true;
                motion.filterTravel = p.mode == MovePlayerPacketMode::Teleport;
                motion.tick = p.tick;
                motion.onGround = p.onGround;
                motion.yaw = p.yaw;
                motion.pitch = p.pitch;
                motion.hasVelocity = true;
                game.bedrockPlayer.QueueMotion(motion);
            } else {
                session::ServerMotion motion;
                motion.poseChanged = true;
                motion.plainMove = true;
                motion.hasRotation = true;
                motion.onGround = p.onGround;
                motion.yaw = p.yaw;
                motion.pitch = p.pitch;
                game.bedrockPlayer.QueueMotion(motion);
            }
        });

        game.On<DeathInfoPacket>([&game](const DeathInfoPacket& p) {
            auto& player = game.Player();

            const std::string text = ui::FormatTextPacket(static_cast<int>(TextPacketType::Translation), true,
                                                          std::string(), p.cause, p.messages);
            Log("bedrock", "death_info {} -> {}", p.cause, text);
            player.deathCause = text;
            player.deathPending = true;
        });

        game.On<RespawnPacket>([&game](const RespawnPacket& p) {
            auto& player = game.Player();

            Log("bedrock", "Respawn pos=({},{},{}) state={}", p.position.x, p.position.y, p.position.z,
                static_cast<int>(p.state));
            constexpr uint8_t serverReady = 1;
            if (p.state != serverReady)
                return;
            player.deathCause.clear();
            player.deathPending = false;
            if (SaneWorldPos(p.position.x, p.position.y, p.position.z)) {
                game.Loading().spawnPoseConfirmed = true;
                game.Movement().pose = {p.position.x,
                                        p.position.y - kPlayerEyeHeight,
                                        p.position.z,
                                        game.Movement().pose.yaw,
                                        game.Movement().pose.pitch,
                                        game.Movement().pose.headYaw,
                                        false,
                                        true};
                game.Loading().gotSpawn = true;
                game.Movement().haveLastAuthPos = false;
                session::ServerMotion motion;
                motion.poseChanged = true;
                motion.teleport = true;
                motion.hasVelocity = true;
                game.bedrockPlayer.QueueMotion(motion);
            }
            proto::PlayerActionPacket done;
            done.runtimeEntityId = game.Movement().runtimeId;
            done.action = proto::Action::Respawn;
            done.position = {0, 0, 0};
            done.resultPosition = {0, 0, 0};
            done.face = -1;
            Log("bedrock", "respawn ready -> PlayerAction Respawn");
            game.Send(done);
        });

        game.On<CorrectPlayerMovePredictionPacket>([&game](const CorrectPlayerMovePredictionPacket& p) {
            if (p.tick == 0 || game.Movement().ForgetsTick(p.tick) ||
                !SaneWorldPos(p.position.x, p.position.y, p.position.z) || !std::isfinite(p.delta.x) ||
                !std::isfinite(p.delta.y) || !std::isfinite(p.delta.z))
                return;
            if (p.predictionType == CorrectPlayerMovePredictionPacketPredictionType::Vehicle) {
                QueueVehicleCorrection(game.Movement(), p);
                return;
            }
            if (p.predictionType != CorrectPlayerMovePredictionPacketPredictionType::Player)
                return;
            auto& movement = game.Movement();
            // Before our first input the server can supply an initial pose. Once ticking,
            // only an outstanding input can be corrected, and each tick is consumed once.
            const auto sent = movement.LastAuthTick();
            if (sent != 0) {
                if (p.tick > sent || p.tick <= movement.lastPlayerCorrection)
                    return;
                movement.lastPlayerCorrection = p.tick;
            }
            game.Loading().spawnPoseConfirmed = true;
            game.Movement().pose.x = p.position.x;
            game.Movement().pose.y = p.position.y - kPlayerEyeHeight;
            game.Movement().pose.z = p.position.z;
            game.Movement().pose.onGround = p.onGround;
            game.Movement().haveLastAuthPos = false;
            game.Movement().ArmPredictionSync();
            constexpr uint64_t initialCorrectionLogs = 5;
            constexpr uint64_t correctionLogInterval = 100;
            if (game.Movement().correctionsReceived++ < initialCorrectionLogs ||
                game.Movement().correctionsReceived % correctionLogInterval == 0)
                Log("move", "server correction #{} tick={} pos=({},{},{}) delta=({},{},{})",
                    game.Movement().correctionsReceived, p.tick, p.position.x, p.position.y, p.position.z,
                    p.delta.x, p.delta.y, p.delta.z);
            if (PERLIN_ENV("PERLIN_BLOCK_DEBUG"))
                Log("move", "correction_received #{} tick={} afterAuthTick={}",
                    game.Movement().correctionsReceived, p.tick, game.Movement().LastAuthTick());
            session::ServerMotion motion;
            motion.poseChanged = true;
            motion.correction = true;
            motion.tick = p.tick;
            motion.onGround = p.onGround;
            motion.hasVelocity = true;
            motion.velocity[0] = p.delta.x;
            motion.velocity[1] = p.delta.y;
            motion.velocity[2] = p.delta.z;
            game.bedrockPlayer.QueueMotion(motion);
        });

        game.On<SetEntityMotionPacket>([&game](const SetEntityMotionPacket& p) {
            if (game.Movement().runtimeId == 0 || p.runtimeEntityId != game.Movement().runtimeId)
                return;
            if (!std::isfinite(p.velocity.x) || !std::isfinite(p.velocity.y) || !std::isfinite(p.velocity.z))
                return;
            session::ServerMotion motion;
            motion.hasVelocity = true;
            motion.stampedVelocity = p.tick != 0;
            motion.tick = p.tick;
            motion.velocity[0] = p.velocity.x;
            motion.velocity[1] = p.velocity.y;
            motion.velocity[2] = p.velocity.z;
            game.bedrockPlayer.QueueMotion(motion);
            if (PERLIN_ENV("PERLIN_BLOCK_DEBUG"))
                Log("move", "motion_received tick={} afterAuthTick={} velocity=({},{},{})", p.tick,
                    game.Movement().LastAuthTick(), p.velocity.x, p.velocity.y, p.velocity.z);
            game.Player().NoteKnockback(p.velocity.x, p.velocity.z);
        });
    }
}
