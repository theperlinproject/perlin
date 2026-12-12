#pragma once

#include <algorithm>
#include <cmath>

namespace perlin::jump_tilt {
    inline float Tick(float current, bool onGround, double movedY) {
        const float target =
            onGround || !std::isfinite(movedY)
                ? 0.0f
                : std::atan(static_cast<float>(-std::clamp(movedY, -3.92, 3.92)) * 0.2f) * 15.0f;
        return current + (target - current) * 0.8f;
    }
    constexpr float Angle(bool enabled, float previous, float current, float partial) {
        return enabled ? previous + (current - previous) * std::clamp(partial, 0.0f, 1.0f) : 0.0f;
    }
}
