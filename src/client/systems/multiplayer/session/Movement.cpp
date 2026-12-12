#include "client/systems/multiplayer/GameSession.hpp"
#include "util/Log.hpp"
#include "util/Env.hpp"
#include <cmath>

namespace perlin {
    void GameSession::NoteHurt() {
        const auto now = std::chrono::steady_clock::now();
        {
            std::lock_guard lock(playerState.hurtMutex);
            playerState.lastHurtAt = now;
            const bool recentKnock = playerState.knockAt.time_since_epoch().count() != 0 &&
                                     now - playerState.knockAt < std::chrono::milliseconds(150);
            playerState.hurtSource.known = recentKnock;
            playerState.hurtSource.dx = recentKnock ? -playerState.knockX : 0.0f;
            playerState.hurtSource.dz = recentKnock ? -playerState.knockZ : 0.0f;
            playerState.hurtSource.serial++;
        }
        playerState.hurtCounter++;
    }

    void GameSession::NoteKnockback(float vx, float vz) {
        if (std::hypot(vx, vz) <= 1.0e-6f)
            return;
        const auto now = std::chrono::steady_clock::now();
        std::lock_guard lock(playerState.hurtMutex);
        playerState.knockX = vx;
        playerState.knockZ = vz;
        playerState.knockAt = now;
        if (playerState.lastHurtAt.time_since_epoch().count() != 0 &&
            now - playerState.lastHurtAt < std::chrono::milliseconds(150)) {
            playerState.hurtSource.known = true;
            playerState.hurtSource.dx = -vx;
            playerState.hurtSource.dz = -vz;
            playerState.hurtSource.serial++;
        }
    }

    void GameSession::ResetMovementProtocolState() {
        std::lock_guard lock(motionState.pendingInputMutex);
        ++motionState.movementInputEpoch;
        motionState.pendingInputFlags.clear();
        motionState.pendingBlockActions.clear();
        motionState.blockActionGroup = 0;
        motionState.pendingTeleportAck = false;
        motionState.pendingTeleportSerial = 0;
        loadProgress.initializedSent = false;
        loadProgress.spawnPlacementPending = false;
        loadProgress.spawnPoseConfirmed = false;
        motionState.authTick = 0;
        motionState.haveLastAuthPos = false;
        motionState.movePacketsSent = 0;
        playerState.predictionSyncCountdown = -1;
    }

    void GameSession::QueueTeleportAcknowledgment() {
        std::lock_guard lock(motionState.pendingInputMutex);
        motionState.pendingTeleportAck = true;
        ++motionState.pendingTeleportSerial;
    }

    void GameSession::QueueServerMotion(ServerMotion motion) {
        motionState.serverMotions.push_back(motion);
        if (PERLIN_ENV("PERLIN_BLOCK_DEBUG"))
            Log("move", "queued_motion depth={} teleport={} correction={} stamped={} tick={} ground={}",
                motionState.serverMotions.size(), motion.teleport, motion.correction, motion.stampedVelocity,
                motion.tick, motion.onGround);
    }

    bool GameSession::TakeServerMotion(ServerMotion& out) {
        if (motionState.serverMotions.empty())
            return false;
        out = motionState.serverMotions.front();
        motionState.serverMotions.pop_front();
        return true;
    }

    bool GameSession::TakeVehicleCorrection(VehicleCorrection& out) {
        std::lock_guard lock(motionState.vehicleCorrectionMutex);
        if (motionState.vehicleCorrections.empty())
            return false;
        out = motionState.vehicleCorrections.front();
        motionState.vehicleCorrections.pop_front();
        return true;
    }

    void GameSession::SetPose(float x, float y, float z, float yaw, float pitch) {
        if (!movement::ValidPlayerPosition(x, y, z) || !std::isfinite(yaw) || !std::isfinite(pitch))
            return;

        motionState.pose.x = x;
        motionState.pose.y = y;
        motionState.pose.z = z;
        motionState.pose.yaw = yaw;
        motionState.pose.pitch = pitch;
        motionState.pose.headYaw = yaw;
        motionState.pose.known = true;
    }

    void session::MovementState::DismountJava() {
        ridingUid = 0;
        ridingDriver = false;
        javaPassengerCount = 0;
        javaPassengerIndex = 0;
    }

    proto::Vec3F GameSession::HeadPos(const float fallback[3]) const {
        if (!motionState.haveLastAuthPos)
            return {fallback[0], fallback[1], fallback[2]};
        return {motionState.lastAuthHead[0], motionState.lastAuthHead[1], motionState.lastAuthHead[2]};
    }

    void GameSession::EndBlockActionTick() {
        std::lock_guard lock(motionState.pendingInputMutex);
        motionState.blockActionGroup++;
    }

    std::optional<std::array<float, 3>> GameSession::OwnSeatOffset() const {
        std::lock_guard lock(playerState.attrMutex);
        return motionState.ownSeatOffset;
    }

    void GameSession::SetPredictedVehicle(uint64_t runtime) {
        motionState.predictedVehicleRuntime = runtime;
    }

    void GameSession::ArmPredictionSync() {
        if (playerState.predictionSyncCountdown < 0)
            playerState.predictionSyncCountdown = 200;
    }

    void GameSession::QueueInputFlag(uint32_t flag) {
        std::lock_guard lock(motionState.pendingInputMutex);
        motionState.pendingInputFlags.push_back(flag);
    }
}
