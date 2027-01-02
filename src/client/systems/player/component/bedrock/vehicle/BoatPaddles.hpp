#pragma once
#include <cstdint>

namespace perlin::movement::vehicle {
    struct BoatPaddles {
        struct Paddle {
            float force = 0;
            float rowTime = 0;
            int32_t strokeStart = 0;
        };

        Paddle left, right;
        int32_t tick = 0;
    };
}
