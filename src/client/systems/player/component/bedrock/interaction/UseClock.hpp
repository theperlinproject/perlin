#pragma once
#include <chrono>
#include <cstdint>

namespace perlin::interaction {
    struct UseClock {
        using Time = std::chrono::steady_clock::time_point;
        static constexpr double kRepeatSeconds = 0.2;
        static constexpr std::chrono::milliseconds kAirUseDelay{200};

        uint64_t tick = 0;
        bool beta = false;
        uint64_t lastUseTick = 0;
        Time frame{};
        Time nextAirUse{};
        double sinceUse = 0.0;
        // This press already interacted with an entity; do not also use the block under it.
        bool entityUse = false;

        bool repeatDue() const {
            return beta ? tick - lastUseTick >= 5 : sinceUse >= kRepeatSeconds;
        }

        bool airUseReady() const {
            if (beta)
                return true;
            return frame >= nextAirUse;
        }
        void delayAirUse() {
            nextAirUse = frame + kAirUseDelay;
        }
    };
}
