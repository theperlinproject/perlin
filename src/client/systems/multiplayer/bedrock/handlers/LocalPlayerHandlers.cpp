#include "util/Log.hpp"
#include "client/systems/multiplayer/bedrock/handlers/HandlerSupport.hpp"

namespace perlin {
    using namespace proto;
    using namespace handlers;

    void bedrock::Handlers::BindLocalPlayer(GameSession& game) {
        game.On<MovePlayerPacket>([&game](const MovePlayerPacket& p) {
            if (game.motionState.runtimeId != 0 && p.runtimeId != game.motionState.runtimeId)
                return;
            if (!SanePlayerMove(p))
                return;
            if (p.mode == MovePlayerPacketMode::Rotation) {
                if (!game.motionState.pose.known)
                    return;
                // PositionMode::OnlyHeadRot leaves position and body yaw unchanged.
                game.motionState.pose.pitch = p.pitch;
                game.motionState.pose.headYaw = p.headYaw;
                game.motionState.pose.onGround = p.onGround;
                session::ServerMotion motion;
                motion.hasRotation = true;
                motion.yaw = game.motionState.pose.yaw;
                motion.pitch = p.pitch;
                game.bedrockPlayer.QueueMotion(motion);
                return;
            }
            const Vec3F& eye = p.position;
            const bool loadingPlacement = !game.loadProgress.Initialized();
            game.loadProgress.spawnPoseConfirmed = true;
            game.motionState.runtimeId = p.runtimeId;
            game.motionState.pose = {
                eye.x, eye.y - kPlayerEyeHeight, eye.z, p.yaw, p.pitch, p.headYaw, p.onGround, true};
            game.motionState.haveLastAuthPos = false;
            game.loadProgress.gotSpawn = true;
            const bool forced =
                p.mode == MovePlayerPacketMode::Teleport || p.mode == MovePlayerPacketMode::Reset;
            if (forced || loadingPlacement) {
                if (forced)
                    game.QueueTeleportAcknowledgment();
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
            }
        });

        game.On<DeathInfoPacket>([&game](const DeathInfoPacket& p) {
            auto& player = game.playerState;

            const std::string text = ui::FormatTextPacket(2, true, std::string(), p.cause, p.messages);
            Log("bedrock", "death_info {} -> {}", p.cause, text);
            std::lock_guard<std::mutex> lk(player.deathMutex);
            player.deathCause = text;
            player.deathPending = true;
        });

        game.On<RespawnPacket>([&game](const RespawnPacket& p) {
            auto& player = game.playerState;

            Log("bedrock", "Respawn pos=({},{},{}) state={}", p.position.x, p.position.y, p.position.z,
                static_cast<int>(p.state));
            if (p.state != 1)
                return;
            {
                std::lock_guard<std::mutex> lk(player.deathMutex);
                player.deathCause.clear();
                player.deathPending = false;
            }
            if (SaneWorldPos(p.position.x, p.position.y, p.position.z)) {
                game.loadProgress.spawnPoseConfirmed = true;
                game.motionState.pose = {p.position.x,
                                         p.position.y - kPlayerEyeHeight,
                                         p.position.z,
                                         game.motionState.pose.yaw,
                                         game.motionState.pose.pitch,
                                         game.motionState.pose.headYaw,
                                         false,
                                         true};
                game.loadProgress.gotSpawn = true;
                game.motionState.haveLastAuthPos = false;
                session::ServerMotion motion;
                motion.poseChanged = true;
                motion.teleport = true;
                motion.hasVelocity = true;
                game.bedrockPlayer.QueueMotion(motion);
            }
            proto::PlayerActionPacket done;
            done.runtimeEntityId = game.motionState.runtimeId;
            done.action = static_cast<proto::Action>(7);
            done.position = {0, 0, 0};
            done.resultPosition = {0, 0, 0};
            done.face = -1;
            Log("bedrock", "respawn ready -> PlayerAction Respawn");
            game.Send(done);
        });

        game.On<CorrectPlayerMovePredictionPacket>([&game](const CorrectPlayerMovePredictionPacket& p) {
            if (p.tick == 0 || !SaneWorldPos(p.position.x, p.position.y, p.position.z) ||
                !std::isfinite(p.delta.x) || !std::isfinite(p.delta.y) || !std::isfinite(p.delta.z))
                return;
            if (p.predictionType == CorrectPlayerMovePredictionPacketPredictionType::Vehicle) {
                if (!std::isfinite(p.rotation.x) || !std::isfinite(p.rotation.z) ||
                    (p.angularVelocity && !std::isfinite(*p.angularVelocity)))
                    return;
                session::VehicleCorrection c;
                c.tick = p.tick;
                c.pos[0] = p.position.x;
                c.pos[1] = p.position.y;
                c.pos[2] = p.position.z;
                c.delta[0] = p.delta.x;
                c.delta[1] = p.delta.y;
                c.delta[2] = p.delta.z;
                c.rotation[0] = p.rotation.x;
                c.rotation[1] = p.rotation.z;
                c.angularVelocity = p.angularVelocity;
                c.onGround = p.onGround;
                std::lock_guard lk(game.motionState.vehicleCorrectionMutex);
                game.motionState.vehicleCorrections.push_back(c);
                while (game.motionState.vehicleCorrections.size() > 64)
                    game.motionState.vehicleCorrections.pop_front();
                return;
            }
            if (p.predictionType != CorrectPlayerMovePredictionPacketPredictionType::Player)
                return;
            game.loadProgress.spawnPoseConfirmed = true;
            game.motionState.pose.x = p.position.x;
            game.motionState.pose.y = p.position.y - kPlayerEyeHeight;
            game.motionState.pose.z = p.position.z;
            game.motionState.pose.onGround = p.onGround;
            game.motionState.haveLastAuthPos = false;
            game.ArmPredictionSync();
            if (game.motionState.correctionsReceived++ < 5 || game.motionState.correctionsReceived % 100 == 0)
                Log("move", "server correction #{} tick={} pos=({},{},{}) delta=({},{},{})",
                    game.motionState.correctionsReceived.load(), p.tick, p.position.x, p.position.y,
                    p.position.z, p.delta.x, p.delta.y, p.delta.z);
            if (PERLIN_ENV("PERLIN_BLOCK_DEBUG"))
                Log("move", "correction_received #{} tick={} afterAuthTick={}",
                    game.motionState.correctionsReceived.load(), p.tick, game.motionState.LastAuthTick());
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
            if (game.motionState.runtimeId == 0 || p.runtimeEntityId != game.motionState.runtimeId)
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
                    game.motionState.LastAuthTick(), p.velocity.x, p.velocity.y, p.velocity.z);
            game.NoteKnockback(p.velocity.x, p.velocity.z);
        });
    }
}
