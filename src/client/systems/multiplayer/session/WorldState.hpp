#pragma once
#include "client/systems/multiplayer/session/Views.hpp"
#include <atomic>
#include <chrono>
#include <mutex>
#include <optional>
#include <string>

namespace perlin::session {
    struct WorldState {
        bool clientGen = false;
        bool flatWorld = false;
        std::atomic<uint64_t> serial{0};
        bool hardcore = false;

        mutable std::mutex settingsMutex;
        WorldSettings settings;
        AdventureSettings adventure;
        ScreenAnimation screenAnimation;
        std::atomic<bool> creditsRequested{false};

        std::string name;

        int spawn[3] = {0, 0, 0};
        bool haveWorldSpawn = false;

        mutable std::mutex timeMutex;
        int64_t timeTotal = -1;
        bool clockPaused = false;
        std::atomic<bool> embeddedPaused{false}; // changes serialized by timeMutex
        uint64_t overworldClockId = 0x63d7ede73c38f916ULL;
        std::atomic<int> dimensionId{0};

        std::atomic<bool> dimAckPending{false};
        std::chrono::steady_clock::time_point dimAckSince;
        std::optional<uint32_t> dimLoadingId;

        std::atomic<float> rainTarget{0.0f};
        std::atomic<float> thunderTarget{0.0f};
        bool dayCycleRunning = true;

        std::chrono::steady_clock::time_point timeAt;

        // Call with timeMutex held. A pause or a rule change commits elapsed whole ticks.
        bool ClockRunning() const;
        void CommitElapsedTicks();
    };
}
