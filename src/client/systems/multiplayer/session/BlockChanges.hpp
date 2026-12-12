#pragma once
#include "client/systems/multiplayer/session/Views.hpp"
#include <atomic>
#include <chrono>
#include <mutex>
#include <optional>
#include <vector>

namespace perlin::session {
    struct BlockChanges {
        std::atomic<bool> itemUseOnActive{false};
        int itemUseDest[3] = {0, 0, 0};
        mutable std::mutex placeMutex;
        PendingPlace pendingPlace;

        struct PredictedPlace {
            int x = 0, y = 0, z = 0;
            uint16_t id = 0, previous = 0;
            std::chrono::steady_clock::time_point at;
            uint64_t generation = 0;
        };
        std::mutex predictMutex;
        std::vector<PredictedPlace> predictedPlaces;

        struct CrackState {
            int x = 0, y = 0, z = 0;
            double progress = 0.0;
            double perSecond = 0.0;
            std::chrono::steady_clock::time_point since;
            std::optional<uint32_t> javaBreaker;
            int javaStage = 0;
        };
        std::mutex crackMutex;
        std::vector<CrackState> crackStates;
        int lastClearedCrack[3] = {0, 0, 0};
        std::chrono::steady_clock::time_point lastClearedAt;

        struct BrokenSupport {
            int x, y, z;
            std::vector<std::pair<int, uint16_t>> above;
            std::chrono::steady_clock::time_point at;
        };
        std::vector<BrokenSupport> brokenSupports;
        std::mutex supportMutex;
    };
}
