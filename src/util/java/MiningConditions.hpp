#pragma once

#include <string_view>

namespace perlin::physics::java189 {
    struct MiningConditions {
        std::string_view item;
        int efficiency = 0, haste = 0, fatigue = 0;
        bool headInWater = false, aquaAffinity = false, onGround = true;
    };
}
