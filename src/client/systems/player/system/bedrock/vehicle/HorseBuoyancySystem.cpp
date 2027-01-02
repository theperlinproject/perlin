#include "client/systems/player/system/bedrock/vehicle/HorseBuoyancySystem.hpp"

#include "client/systems/player/system/bedrock/vehicle/Buoyancy.hpp"

#include <cmath>

namespace perlin::movement::vehicle {
    void floatHorses(Query<ReadWrite<physics::State>, ReadWrite<WaveClock>, Has<Horse>> horses,
                     Shared<Terrain> terrain, Change<StepsUpOnce> once) {
        for (const auto [horse, state, waves] : horses.each()) {
            waves.time += 1.0;
            const Position position{static_cast<float>(state.x), static_cast<float>(state.y),
                                    static_cast<float>(state.z)};
            const float speed = static_cast<float>(state.vy);
            state.vy = speed;

            float fluidHeight = 1.0f;
            const Immersion immersion =
                immersionAt(*terrain->blocks, position, Liquids::WaterAndLava, &fluidHeight);
            if (immersion == Immersion::Surface) {
                once.put(horse);
            }
            const float lift = liftAt(immersion, position.y, fluidHeight);
            if (lift == 0.0f) {
                continue;
            }
            const float wave =
                immersion == Immersion::Surface
                    ? (static_cast<float>(std::sin(waves.time * static_cast<double>(0.31415927f))) + 1.2f) *
                          0.5f
                    : 0.0f;
            const float target = floatingSpeed(lift, wave);
            const float raised = speed * 0.7f + 0.05f;
            state.vy = target < raised ? target : raised;
        }
    }
}
