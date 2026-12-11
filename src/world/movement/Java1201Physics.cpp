#include "world/movement/Java1201Physics.hpp"

#include <algorithm>
#include <cmath>

namespace perlin::physics::java1201 {
    namespace {
        void Resize(State& state, const World& world, float height) {
            auto box = java189::Body(state);
            box.y1 = box.y0 + height;

            if (height > state.collisionHeight && java189::AnyCollision(world, box))
                return;

            state.collisionHeight = height;
            state.box = box;
            state.hasBox = true;
        }

        void Glide(State& state, const World& world, float pitch, double gravity) {
            const float yaw = state.yaw * 0.017453292f;
            const float angle = pitch * 0.017453292f;
            const float horizontal = java189::JavaCos(angle);
            const double lookX = -java189::JavaSin(yaw) * horizontal;
            const double lookZ = java189::JavaCos(yaw) * horizontal;
            const double length = std::sqrt(lookX * lookX + lookZ * lookZ);
            const double speed = std::sqrt(state.vx * state.vx + state.vz * state.vz);
            const double cosine = std::cos(double(angle));
            const double lift = cosine * cosine;

            state.vy += gravity * (-1.0 + lift * 0.75);

            if (length > 0) {
                if (state.vy < 0) {
                    const double dive = state.vy * -0.1 * lift;
                    state.vx += lookX * dive / length;
                    state.vy += dive;
                    state.vz += lookZ * dive / length;
                }

                if (angle < 0) {
                    const double climb = speed * -java189::JavaSin(angle) * 0.04;
                    state.vx -= lookX * climb / length;
                    state.vy += climb * 3.2;
                    state.vz -= lookZ * climb / length;
                }

                state.vx += (lookX / length * speed - state.vx) * 0.1;
                state.vz += (lookZ / length * speed - state.vz) * 0.1;
            }

            state.vx *= 0.99f;
            state.vy *= 0.98f;
            state.vz *= 0.99f;

            java189::Move(state, world, state.vx, state.vy, state.vz, false, false);
            state.gliding = !state.onGround && !state.inWater;
        }

        bool WaterContact(State& state, const World& world) {
            const auto body = java189::Body(state);
            const auto minX = java189::Floor(body.x0 + 0.001);
            const auto minY = java189::Floor(body.y0 + 0.001);
            const auto minZ = java189::Floor(body.z0 + 0.001);
            const auto maxX = java189::Floor(body.x1 - 0.001);
            const auto maxY = java189::Floor(body.y1 - 0.001);
            const auto maxZ = java189::Floor(body.z1 - 0.001);

            java189::Flow current;
            int samples = 0;
            double depth = 0;

            for (int x = minX; x <= maxX; ++x) {
                for (int y = minY; y <= maxY; ++y) {
                    for (int z = minZ; z <= maxZ; ++z) {
                        const auto block = world.Query(x, y, z);
                        if (block.fluid != 1)
                            continue;

                        const bool submerged = world.Query(x, y + 1, z).fluid == 1;
                        const double surface = y + (submerged ? 1.f : block.fluidLevel);
                        if (surface < body.y0 + 0.001)
                            continue;

                        depth = std::max(depth, surface - body.y0 - 0.001);
                        const auto flow = java189::WaterFlow(world, x, y, z, block.fluidDepth);
                        const double scale = depth < 0.4 ? depth : 1.0;
                        current.x += flow.x * scale;
                        current.y += flow.y * scale;
                        current.z += flow.z * scale;
                        ++samples;
                    }
                }
            }

            if (!samples)
                return false;

            double scale = 0.014 / samples;
            const double length =
                std::sqrt(current.x * current.x + current.y * current.y + current.z * current.z);
            if (std::abs(state.vx) < 0.003 && std::abs(state.vz) < 0.003 && length > 0 &&
                length * scale < 0.0045)
                scale = 0.0045 / length;

            state.vx += current.x * scale;
            state.vy += current.y * scale;
            state.vz += current.z * scale;
            state.fallDistance = 0;
            return true;
        }

        void Swim(State& state, const java189::Controls& controls, const TravelInput& input,
                  const World& world, double gravity) {
            if (state.swimming) {
                const double lookY = -java189::JavaSin(input.pitch * 0.017453292f);
                const double response = lookY < -0.2 ? 0.085 : 0.06;
                const auto above = world.Query(java189::Floor(state.x), java189::Floor(state.y + 0.9),
                                               java189::Floor(state.z));

                if (lookY <= 0 || controls.jump || above.fluid == 1)
                    state.vy += (lookY - state.vy) * response;
            }

            if (controls.jump)
                state.vy += 0.04f;
            if (controls.sneak)
                state.vy -= 0.04f;

            float drag = controls.sprint ? 0.9f : 0.8f;
            float acceleration = 0.02f;
            const float depth = std::clamp(controls.depthStrider, 0, 3) * (state.onGround ? 1.f : 0.5f);
            drag += (0.54600006f - drag) * depth / 3.f;
            acceleration += (controls.speed - acceleration) * depth / 3.f;

            if (input.dolphinsGrace)
                drag = 0.96f;

            const float scale = controls.usingItem ? 0.2f * 0.98f : 0.98f;
            java189::Accelerate(state, controls.forward * scale, controls.strafe * scale, acceleration);
            java189::Move(state, world, state.vx, state.vy, state.vz, false, false);

            state.vx *= drag;
            state.vz *= drag;
            state.vy *= 0.8f;
            if (!controls.sprint)
                state.vy -= gravity / 16.0;
        }
    }

    void TickBoat(State& boat, float& turn, const World& world, float forward, float strafe) {
        constexpr double radius = 1.375 / 2;
        constexpr double height = 0.5625;
        const Box hull{boat.x - radius, boat.y,          boat.z - radius,
                       boat.x + radius, boat.y + height, boat.z + radius};
        double water = hull.y0;
        bool flowing = false;
        float friction = 0;
        int contacts = 0;

        for (int x = java189::Floor(hull.x0); x < std::ceil(hull.x1); ++x) {
            for (int z = java189::Floor(hull.z0); z < std::ceil(hull.z1); ++z) {
                for (int y = java189::Floor(hull.y0 - 0.001); y <= java189::Floor(hull.y1 + 0.001); ++y) {
                    const auto block = world.Query(x, y, z);
                    if (block.fluid == 1) {
                        const double surface = y + block.fluidLevel;
                        water = std::max(water, surface);
                        if (surface > hull.y1 + 0.001 && block.fluidDepth)
                            flowing = true;
                    }

                    for (const auto& box : block.boxes) {
                        const auto obstacle = java189::Offset(box, x, y, z);
                        if (obstacle.y1 <= hull.y0 && obstacle.y1 > hull.y0 - 0.001 &&
                            java189::Intersects(java189::Offset(hull, 0, -0.001, 0), obstacle)) {
                            friction += block.friction;
                            ++contacts;
                            break;
                        }
                    }
                }
            }
        }

        float drag = 0.9f;
        double gravity = -0.04f;
        double buoyancy = 0;
        if (water > hull.y1 + 0.001) {
            if (flowing) {
                gravity = -0.0007;
            } else {
                drag = 0.45f;
                buoyancy = 0.01f;
            }
        } else if (water > hull.y0) {
            buoyancy = (water - hull.y0) / height;
        } else if (contacts) {
            drag = friction / contacts;
        }

        boat.vx *= drag;
        boat.vz *= drag;
        boat.vy += gravity;
        if (buoyancy > 0)
            boat.vy = (boat.vy + buoyancy * 0.06153846016296973) * 0.75;

        turn *= drag;
        if (strafe != 0)
            turn += std::copysign(1.f, strafe);

        boat.yaw += turn;
        float thrust = 0;
        if (forward > 0)
            thrust = 0.04f;
        else if (forward < 0)
            thrust = -0.005f;
        else if (strafe != 0)
            thrust = 0.005f;

        boat.vx += java189::JavaSin(-boat.yaw * 0.017453292f) * thrust;
        boat.vz += java189::JavaCos(boat.yaw * 0.017453292f) * thrust;

        // Boats have no player step-up. Clip the complete hull against the swept volume.
        const auto obstacles = java189::Collision(world, java189::Expand(hull, boat.vx, boat.vy, boat.vz));
        const auto travel = java189::Slide(hull, boat.vx, boat.vy, boat.vz, obstacles);
        boat.x += travel.x;
        boat.y += travel.y;
        boat.z += travel.z;
        boat.onGround = boat.vy < 0 && boat.vy != travel.y;
        if (boat.vx != travel.x)
            boat.vx = 0;

        if (boat.vy != travel.y)
            boat.vy = 0;

        if (boat.vz != travel.z)
            boat.vz = 0;
    }

    float AttackStrength(uint64_t ticks, double speed) {
        if (speed <= 0.0)
            return 0.0f;

        const float delay = static_cast<float>(1.0 / speed * 20.0);
        return std::clamp((static_cast<float>(ticks) + 0.5f) / delay, 0.0f, 1.0f);
    }

    void Tick(State& state, const java189::Controls& controls, const TravelInput& input, const World& world) {
        const auto medium = java189::Sense(world, state);
        const bool water = !controls.flying && !controls.noClip && WaterContact(state, world);
        state.inWater = water;
        const bool glide = input.glide && !water && !medium.lava && !controls.flying && !state.onGround;
        const bool slow = input.slowFalling && state.vy <= 0;
        const double gravity = slow ? 0.01 : 0.08;

        if (slow)
            state.fallDistance = 0;

        const auto eye =
            world.Query(java189::Floor(state.x), java189::Floor(state.y + 1.62), java189::Floor(state.z));
        state.swimming = water && controls.sprint && (state.swimming || eye.fluid == 1);
        state.gliding = glide;
        state.crawling = false;

        const float height = glide || state.swimming              ? 0.6f
                             : controls.sneak && !controls.flying ? 1.5f
                                                                  : 1.8f;
        Resize(state, world, height);

        if (glide) {
            Glide(state, world, input.pitch, gravity);
            return;
        }

        if (water) {
            Swim(state, controls, input, world, gravity);
            return;
        }

        const auto actualHeight = state.collisionHeight;
        java189::TravelRules rules;
        rules.variablePose = true;
        rules.motionEpsilon = 0.003;
        java189::Tick(state, controls, world, rules);
        state.collisionHeight = actualHeight;
        state.crawling = actualHeight == 0.6f;

        if (controls.flying || medium.lava)
            return;

        if (input.levitation > 0) {
            const double velocity = state.vy / 0.98f + 0.08;
            state.vy = (velocity + (0.05 * input.levitation - velocity) * 0.2) * 0.98f;
            state.fallDistance = 0;
        } else if (slow) {
            state.vy += (0.08 - gravity) * 0.98f;
        }
    }
}
