#pragma once
#include "world/movement/PlayerPhysics.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace perlin {
    struct RenderMotion {
        std::array<double, 3> feet;
        std::array<double, 3> velocity;
        double alpha;

        static RenderMotion Sample(const physics::State& previous, const physics::State& current,
                                   double elapsed) {
            const double t = std::clamp(elapsed / physics::kTickSeconds, 0.0, 1.0);
            return {{std::lerp(previous.x, current.x, t), std::lerp(previous.y, current.y, t),
                     std::lerp(previous.z, current.z, t)},
                    {std::lerp(previous.vx, current.vx, t), std::lerp(previous.vy, current.vy, t),
                     std::lerp(previous.vz, current.vz, t)},
                    t};
        }
    };
}
