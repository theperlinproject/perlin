#pragma once
#include <algorithm>
#include <cmath>
#include <numbers>

namespace perlin::entity::classic {
    // Java 1.8 visual curves only. Actual spawn, motion, fuse and explosion
    // events continue to originate from Bedrock packets.
    inline float TntScale(float remaining) {
        const float f = std::clamp(1.0f - remaining / 10.0f, 0.0f, 1.0f);
        return 1.0f + f * f * f * f * 0.3f;
    }
    inline float TntFlash(float remaining) {
        return (static_cast<int>(std::max(0.0f, remaining)) / 5) % 2 == 0
                   ? std::clamp((1.0f - remaining / 100.0f) * 0.8f, 0.0f, 0.8f)
                   : 0.0f;
    }
    inline float ArrowShake(float remaining) {
        return remaining > 0.0f ? -std::sin(remaining * 3.0f) * remaining : 0.0f;
    }
    struct EatPose {
        float bob, ease;
    };
    inline EatPose Eating(float remaining, float duration = 32.0f) {
        const float f = std::clamp(remaining / std::max(1.0f, duration), 0.0f, 1.0f);
        return {f < 0.8f ? std::abs(std::cos(remaining * std::numbers::pi_v<float> / 4.0f) * 0.1f) : 0.0f,
                1.0f - std::pow(f, 27.0f)};
    }
}
