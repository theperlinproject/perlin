#pragma once

#include "world/movement/Java189Physics.hpp"

namespace perlin::physics::java1201 {
    struct TravelInput {
        float pitch = 0;
        bool glide = false;
        bool slowFalling = false;
        bool dolphinsGrace = false;
        int levitation = 0;
    };

    float AttackStrength(uint64_t ticks, double speed);

    void Tick(State& state, const java189::Controls& controls, const TravelInput& input, const World& world);
}
