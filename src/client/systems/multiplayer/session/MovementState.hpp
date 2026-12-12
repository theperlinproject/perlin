#pragma once
#include "client/systems/multiplayer/session/Views.hpp"
#include "client/systems/multiplayer/MoveInput.hpp"
#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <mutex>
#include <optional>
#include <vector>

namespace perlin::session {
    struct MovementState {
        uint64_t CurrentServerTick() const;
        int64_t RidingUid() const;
        int64_t SelfUid() const;
        bool GetSpawnPosition(float out[3]) const;
        PlayerPose Pose() const;
        uint64_t RuntimeId() const;
        bool RidingAsDriver() const;
        uint64_t LastAuthTick() const;
        uint64_t CorrectionCount() const;

        void DismountJava();

        PlayerPose pose;
        uint64_t runtimeId = 0;
        int64_t uniqueId = 0;
        uint64_t authTick = 0;
        uint64_t serverTick = 0;
        float lastAuthPos[3] = {0, 0, 0};
        float lastAuthHead[3] = {0, 0, 0};
        bool haveLastAuthPos = false;

        bool pendingTeleportAck = false;
        uint64_t pendingTeleportSerial = 0;
        uint64_t movementInputEpoch = 0;
        std::vector<uint32_t> pendingInputFlags;
        std::mutex pendingInputMutex;

        std::chrono::steady_clock::time_point lastSwingAt;
        std::deque<movement::BlockActionData> pendingBlockActions;
        uint32_t blockActionGroup = 0;
        std::deque<ServerMotion> serverMotions;

        uint64_t movePacketsSent = 0;
        std::atomic<uint64_t> correctionsReceived{0};

        std::atomic<int64_t> ridingUid{0};
        std::atomic<int> javaPassengerIndex{0}, javaPassengerCount{0};
        std::atomic<bool> ridingDriver{false};
        std::atomic<uint64_t> predictedVehicleRuntime{0};
        std::optional<std::array<float, 3>> ownSeatOffset;

        std::mutex vehicleCorrectionMutex;
        std::deque<VehicleCorrection> vehicleCorrections;
    };
}
