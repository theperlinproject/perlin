#include "client/systems/multiplayer/session/MovementState.hpp"

namespace perlin::session {

    uint64_t MovementState::CurrentServerTick() const {
        return serverTick;
    }

    int64_t MovementState::RidingUid() const {
        return ridingUid.load();
    }

    int64_t MovementState::SelfUid() const {
        return uniqueId;
    }

    bool MovementState::GetSpawnPosition(float out[3]) const {
        if (!pose.known)
            return false;
        out[0] = pose.x;
        out[1] = pose.y;
        out[2] = pose.z;
        return true;
    }

    PlayerPose MovementState::Pose() const {
        return pose;
    }

    uint64_t MovementState::RuntimeId() const {
        return runtimeId;
    }

    bool MovementState::RidingAsDriver() const {
        return ridingDriver.load();
    }

    uint64_t MovementState::LastAuthTick() const {
        return authTick;
    }

    uint64_t MovementState::CorrectionCount() const {
        return correctionsReceived.load();
    }
}
