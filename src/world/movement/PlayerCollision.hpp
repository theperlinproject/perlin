#pragma once
#include "world/movement/PlayerPhysics.hpp"
#include "world/movement/PerlinMoveFinalization.hpp"
#include "world/movement/PerlinWorldCollision.hpp"
#include <vector>

namespace perlin::physics::collision {
    struct Vec3 {
        double x = 0, y = 0, z = 0;
    };

    struct Motion {
        Box box;
        Vec3 resolved;
        bds::Float3 requested;
        Vec3 velocity;
        bool cx = false, cy = false, cz = false;
        bool stepped = false;
        uint8_t supportingSurface = 0;
        bool preserveHorizontalMotion = false;
        float penetration = 0;
    };

    bds::CollisionBox CollisionBox(const Box& box);
    Box PhysicsBox(const bds::CollisionBox& box);
    bool NoCollision(const World& world, const Box& box, std::vector<Box>& scratch);
    Motion ResolveMotion(const World& world, const Box& start, const Vec3& velocity, Vec3 storedVelocity,
                         bool wasOnGround, std::vector<Box>& scratch, bds::CollisionVector recoveryLimits,
                         float stepHeight, bool flyingAbility, bool& oneShotStep, bool sneakEdge = false,
                         bool fallThrough = false, float fallDistance = 0, bool canStandOnSnow = false);
    Vec3 FinalizeMotion(State& state, const Motion& motion, const Vec3& velocity);
    Vec3 LandingResponse(State& state, Vec3 velocity, uint8_t supportingSurface, bool collided, bool sneaking,
                         std::optional<float>* appliedRestitutionY = nullptr);

}
