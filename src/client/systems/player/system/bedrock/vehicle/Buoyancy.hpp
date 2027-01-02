#pragma once
#include "client/systems/player/component/bedrock/vehicle/Position.hpp"

namespace perlin::physics {
    class World;
}

namespace perlin::movement::vehicle {
    // The boat's waterline is this far above its model origin, matching where the server floats it.
    constexpr float kBoatWaterlineOffset = 0.15f;
    enum class Immersion { None, Surface, Submerged };
    enum class Liquids { Water, WaterAndLava };

    // `fluidHeight` receives the surface height of the liquid in its block, from 0 to 1.
    Immersion immersionAt(const physics::World& world, const Position& position, Liquids liquids,
                          float* fluidHeight = nullptr);
    // How strongly the liquid carries, from 0 to 1. The lift is 0.1 at its surface.
    float liftAt(Immersion immersion, float y, float fluidHeight = 1.0f);
    float floatingSpeed(float lift, float wave);
}
