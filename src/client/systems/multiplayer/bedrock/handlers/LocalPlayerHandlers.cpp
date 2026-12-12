#include "util/Log.hpp"
#include "client/systems/multiplayer/bedrock/handlers/HandlerSupport.hpp"

namespace perlin {
    using namespace proto;
    using namespace handlers;

    void GameSession::RegisterLocalPlayerHandlers() {
        On<MovePlayerPacket>([this](const MovePlayerPacket& p) {
            if (motionState.runtimeId != 0 && p.runtimeId != motionState.runtimeId)
                return;
            if (!SanePlayerMove(p))
                return;
            if (p.mode == MovePlayerPacketMode::Rotation) {
                if (!motionState.pose.known)
                    return;
                // PositionMode::OnlyHeadRot leaves position and body yaw unchanged.
                motionState.pose.pitch = p.pitch;
                motionState.pose.headYaw = p.headYaw;
                motionState.pose.onGround = p.onGround;
                ServerMotion motion;
                motion.hasRotation = true;
                motion.yaw = motionState.pose.yaw;
                motion.pitch = p.pitch;
                QueueServerMotion(motion);
                return;
            }
            const Vec3F& eye = p.position;
            const bool loadingPlacement = !Initialized();
            loadProgress.spawnPoseConfirmed = true;
            motionState.runtimeId = p.runtimeId;
            motionState.pose = {eye.x, eye.y - kPlayerEyeHeight, eye.z, p.yaw, p.pitch, p.headYaw, p.onGround,
                                true};
            motionState.haveLastAuthPos = false;
            loadProgress.gotSpawn = true;
            const bool forced =
                p.mode == MovePlayerPacketMode::Teleport || p.mode == MovePlayerPacketMode::Reset;
            if (forced || loadingPlacement) {
                if (forced)
                    QueueTeleportAcknowledgment();
                ServerMotion motion;
                motion.poseChanged = true;
                motion.teleport = forced;
                motion.hasRotation = true;
                motion.filterTravel = p.mode == MovePlayerPacketMode::Teleport;
                motion.tick = p.tick;
                motion.onGround = p.onGround;
                motion.yaw = p.yaw;
                motion.pitch = p.pitch;
                motion.hasVelocity = true;
                QueueServerMotion(motion);
            }
        });

        On<DeathInfoPacket>([this](const DeathInfoPacket& p) {
            const std::string text = ui::FormatTextPacket(2, true, std::string(), p.cause, p.messages);
            Log("bedrock", "death_info {} -> {}", p.cause, text);
            std::lock_guard<std::mutex> lk(playerState.deathMutex);
            playerState.deathCause = text;
            playerState.deathPending = true;
        });

        On<RespawnPacket>([this](const RespawnPacket& p) {
            Log("bedrock", "Respawn pos=({},{},{}) state={}", p.position.x, p.position.y, p.position.z,
                static_cast<int>(p.state));
            if (p.state != 1)
                return;
            {
                std::lock_guard<std::mutex> lk(playerState.deathMutex);
                playerState.deathCause.clear();
                playerState.deathPending = false;
            }
            if (SaneWorldPos(p.position.x, p.position.y, p.position.z)) {
                loadProgress.spawnPoseConfirmed = true;
                motionState.pose = {p.position.x,
                                    p.position.y - kPlayerEyeHeight,
                                    p.position.z,
                                    motionState.pose.yaw,
                                    motionState.pose.pitch,
                                    motionState.pose.headYaw,
                                    false,
                                    true};
                loadProgress.gotSpawn = true;
                motionState.haveLastAuthPos = false;
                ServerMotion motion;
                motion.poseChanged = true;
                motion.teleport = true;
                motion.hasVelocity = true;
                QueueServerMotion(motion);
            }
            proto::PlayerActionPacket done;
            done.runtimeEntityId = motionState.runtimeId;
            done.action = static_cast<proto::Action>(7);
            done.position = {0, 0, 0};
            done.resultPosition = {0, 0, 0};
            done.face = -1;
            Log("bedrock", "respawn ready -> PlayerAction Respawn");
            Send(done);
        });

        On<CorrectPlayerMovePredictionPacket>([this](const CorrectPlayerMovePredictionPacket& p) {
            if (p.tick == 0 || !SaneWorldPos(p.position.x, p.position.y, p.position.z) ||
                !std::isfinite(p.delta.x) || !std::isfinite(p.delta.y) || !std::isfinite(p.delta.z))
                return;
            if (p.predictionType == CorrectPlayerMovePredictionPacketPredictionType::Vehicle) {
                if (!std::isfinite(p.rotation.x) || !std::isfinite(p.rotation.z) ||
                    (p.angularVelocity && !std::isfinite(*p.angularVelocity)))
                    return;
                VehicleCorrection c;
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
                std::lock_guard lk(motionState.vehicleCorrectionMutex);
                motionState.vehicleCorrections.push_back(c);
                while (motionState.vehicleCorrections.size() > 64)
                    motionState.vehicleCorrections.pop_front();
                return;
            }
            if (p.predictionType != CorrectPlayerMovePredictionPacketPredictionType::Player)
                return;
            loadProgress.spawnPoseConfirmed = true;
            motionState.pose.x = p.position.x;
            motionState.pose.y = p.position.y - kPlayerEyeHeight;
            motionState.pose.z = p.position.z;
            motionState.pose.onGround = p.onGround;
            motionState.haveLastAuthPos = false;
            ArmPredictionSync();
            if (motionState.correctionsReceived++ < 5 || motionState.correctionsReceived % 100 == 0)
                Log("move", "server correction #{} tick={} pos=({},{},{}) delta=({},{},{})",
                    motionState.correctionsReceived.load(), p.tick, p.position.x, p.position.y, p.position.z,
                    p.delta.x, p.delta.y, p.delta.z);
            if (PERLIN_ENV("PERLIN_BLOCK_DEBUG"))
                Log("move", "correction_received #{} tick={} afterAuthTick={}",
                    motionState.correctionsReceived.load(), p.tick, LastAuthTick());
            ServerMotion motion;
            motion.poseChanged = true;
            motion.correction = true;
            motion.tick = p.tick;
            motion.onGround = p.onGround;
            motion.hasVelocity = true;
            motion.velocity[0] = p.delta.x;
            motion.velocity[1] = p.delta.y;
            motion.velocity[2] = p.delta.z;
            QueueServerMotion(motion);
        });

        On<SetEntityMotionPacket>([this](const SetEntityMotionPacket& p) {
            if (motionState.runtimeId == 0 || p.runtimeEntityId != motionState.runtimeId)
                return;
            if (!std::isfinite(p.velocity.x) || !std::isfinite(p.velocity.y) || !std::isfinite(p.velocity.z))
                return;
            ServerMotion motion;
            motion.hasVelocity = true;
            motion.stampedVelocity = p.tick != 0;
            motion.tick = p.tick;
            motion.velocity[0] = p.velocity.x;
            motion.velocity[1] = p.velocity.y;
            motion.velocity[2] = p.velocity.z;
            QueueServerMotion(motion);
            if (PERLIN_ENV("PERLIN_BLOCK_DEBUG"))
                Log("move", "motion_received tick={} afterAuthTick={} velocity=({},{},{})", p.tick,
                    LastAuthTick(), p.velocity.x, p.velocity.y, p.velocity.z);
            NoteKnockback(p.velocity.x, p.velocity.z);
        });
    }
}
