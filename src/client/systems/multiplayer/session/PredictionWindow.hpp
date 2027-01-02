#pragma once
#include <algorithm>
#include <cstdint>

namespace perlin::movement {
    inline constexpr int32_t kPredictionLimit = 200;

    // Whether a tick is older than the ones that are kept for the server's answers.
    constexpr bool expiredPrediction(uint64_t stamp, uint64_t current, int32_t window) {
        const auto kept = static_cast<uint64_t>(std::clamp<int32_t>(window, 1, kPredictionLimit));
        return stamp <= current && current - stamp >= kept;
    }
}
