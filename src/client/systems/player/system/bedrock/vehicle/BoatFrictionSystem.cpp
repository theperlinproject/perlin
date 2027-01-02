#include "client/systems/player/system/bedrock/vehicle/BoatFrictionSystem.hpp"

#include "client/systems/player/system/bedrock/vehicle/Buoyancy.hpp"
#include "world/movement/PlayerPhysics.hpp"

#include <cmath>

namespace perlin::movement::vehicle {
    namespace {
        constexpr BoatGrip kWaterGrip{0.9f, true};

        BoatGrip gripOutOfWater(const physics::World& world, const Position& position, bool onGround,
                                BoatGrip inAir) {
            const int x = static_cast<int>(std::floor(position.x));
            // The game tests the blocks at the boat's waterline, not at its model origin.
            const int y = static_cast<int>(std::floor(position.y + kBoatWaterlineOffset));
            const int z = static_cast<int>(std::floor(position.z));
            const physics::BlockShape here = world.Query(x, y, z);
            const physics::BlockShape below = world.Query(x, y - 1, z);
            if (here.fluid == 1) {
                return kWaterGrip;
            }
            const bool air = here.isAir && here.fluid == 0;
            if (!onGround) {
                return air && below.fluid == 1 ? kWaterGrip : inAir;
            }
            if (!air) {
                const physics::BlockShape solid = world.CollisionQuery(x, y, z);
                if (!solid.Empty()) {
                    return {solid.friction, true};
                }
            }
            return {below.friction, true};
        }
    }

    void slowBoats(Query<ReadWrite<BoatGrip>, ReadWrite<Submersion>, ReadWrite<Velocity>,
                         ReadWrite<AngularVelocity>, Read<Position>, Maybe<Leashed, OnGround>>
                       boats,
                   Shared<Terrain> terrain) {
        for (const auto [boat, grip, submersion, velocity, turning, position] : boats.each()) {
            const Position waterline{position.x, position.y + kBoatWaterlineOffset, position.z};
            switch (immersionAt(*terrain->blocks, waterline, Liquids::Water)) {
            case Immersion::Surface:
                submersion.ticks = 0;
                grip = kWaterGrip;
                break;
            case Immersion::Submerged:
                ++submersion.ticks;
                grip = kWaterGrip;
                break;
            case Immersion::None:
                grip = gripOutOfWater(*terrain->blocks, position, boats.has<OnGround>(boat),
                                      {boats.has<Leashed>(boat) ? 0.91f : 1.0f, false});
                break;
            }
            velocity.x = grip.friction * velocity.x;
            velocity.z = grip.friction * velocity.z;
            turning.value = grip.friction * turning.value;
        }
    }
}
