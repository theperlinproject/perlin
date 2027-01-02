#include "client/systems/player/system/bedrock/vehicle/BoatBuoyancySystem.hpp"

#include "client/systems/player/system/bedrock/vehicle/Buoyancy.hpp"

#include <cmath>

namespace perlin::movement::vehicle {
    void floatBoats(
        Query<ReadWrite<Velocity>, ReadWrite<WaveClock>, Read<Position>, Has<Boat>, Maybe<Leashed>> boats,
        Shared<Terrain> terrain) {
        for (const auto [boat, velocity, waves, position] : boats.each()) {
            const double speed =
                static_cast<double>(std::sqrt(velocity.z * velocity.z + velocity.x * velocity.x)) * 30.0 +
                1.0;
            waves.time += static_cast<double>(static_cast<float>(speed * static_cast<double>(0.05f)));

            const Position waterline{position.x, position.y + kBoatWaterlineOffset, position.z};
            float fluidHeight = 1.0f;
            const Immersion immersion =
                immersionAt(*terrain->blocks, waterline, Liquids::Water, &fluidHeight);
            const float lift = liftAt(immersion, waterline.y, fluidHeight);
            if (lift == 0.0f) {
                continue;
            }
            // A boat at rest floats still, exactly where the server puts it; waves only while rowing.
            const float rowing = std::fmin(
                1.0f, std::sqrt(velocity.x * velocity.x + velocity.z * velocity.z) * 20.0f);
            const float wave = immersion == Immersion::Surface
                                   ? (static_cast<float>(std::sin(waves.time)) + 1.0f) * 0.035f * rowing
                                   : 0.0f;
            const float target = floatingSpeed(lift, wave);
            const float damped = velocity.y * 0.7f;
            if (boats.has<Leashed>(boat) && damped > 0.0f) {
                const float held = damped * 0.05f;
                velocity.y = target > held ? target : held;
            } else {
                const float raised = damped + 0.05f;
                velocity.y = target < raised ? target : raised;
            }
        }
    }
}
