#pragma once
#include "client/systems/input/LookDelta.hpp"

#include <cmath>

namespace perlin {
    // The mouse turns by whole steps. The rest of a turn waits for the next frame.
    class TurnSteps {
    public:
        struct Count {
            double yaw = 0, pitch = 0;
        };

        Count take(LookDelta turn, double step, bool continuous = false) {
            // Zoom already provides angular motion. Preserve sub-count turns on each frame.
            if (continuous)
                return {turn.yaw / step, turn.pitch / step};
            return {whole(restYaw, turn.yaw / step), whole(restPitch, turn.pitch / step)};
        }

    private:
        static double whole(double& rest, double steps) {
            rest += steps;
            // The turn was a float: rounding must not cost a step.
            const double nearest = std::round(rest);
            const double taken = std::abs(rest - nearest) < 1e-3 ? nearest : std::trunc(rest);
            rest -= taken;
            return taken;
        }

        double restYaw = 0, restPitch = 0;
    };
}
