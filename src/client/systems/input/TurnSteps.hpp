#pragma once
#include "client/systems/input/LookDelta.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace perlin {
    class TurnSteps {
    public:
        struct Count {
            double yaw = 0, pitch = 0;
        };

        static Count take(LookDelta turn, double step, bool continuous = false) {
            if (!(step > 0.0) || !std::isfinite(step))
                return {};
            const auto counts = [=](double angle) {
                const double value = angle / step;
                if (continuous)
                    return value;
                // Undo float scaling error for integer Java mouse counts only.
                const double nearest = std::round(value);
                const double error = 4 * std::numeric_limits<float>::epsilon() * std::abs(value);
                return std::abs(value - nearest) <= error ? nearest : value;
            };
            return {counts(turn.yaw), counts(turn.pitch)};
        }

        LookDelta apply(LookDelta camera, LookDelta turn, double pitchLimit) {
            // Another camera owner (for example a teleport) can replace either axis.
            if (static_cast<float>(yaw) != camera.yaw)
                yaw = camera.yaw;
            if (static_cast<float>(pitch) != camera.pitch)
                pitch = camera.pitch;
            yaw += turn.yaw;
            if (std::abs(yaw) > 360.0)
                yaw = std::remainder(yaw, 360.0);
            pitch = std::clamp(pitch + turn.pitch, -pitchLimit, pitchLimit);
            return {static_cast<float>(yaw), static_cast<float>(pitch)};
        }

    private:
        double yaw = 0, pitch = 0;
    };
}
