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

        void Accelerate(State& state, float forward, float right, float speed) {
            double x = -right;
            double z = forward;
            const double lengthSquared = x * x + z * z;
            if (lengthSquared < 1e-7)
                return;

            if (lengthSquared > 1) {
                const double length = std::sqrt(lengthSquared);
                x /= length;
                z /= length;
            }

            x *= speed;
            z *= speed;

            const float radians = state.yaw * 0.017453292f;
            const double sine = java189::JavaSin(radians);
            const double cosine = java189::JavaCos(radians);
            state.vx += x * cosine - z * sine;
            state.vz += z * cosine + x * sine;
        }

        double ClipAxis(const std::vector<Box>& obstacles, const Box& body, double distance, int axis) {
            for (const auto& obstacle : obstacles) {
                if (std::abs(distance) < 1e-7)
                    return 0;

                distance = java189::Clip(obstacle, body, distance, axis);
            }

            return distance;
        }

        java189::Travel Slide(const World& world, Box body, double x, double y, double z) {
            const auto obstacles = java189::Collision(world, java189::Expand(body, x, y, z));
            y = ClipAxis(obstacles, body, y, 1);
            body = java189::Offset(body, 0, y, 0);

            // The dominant horizontal component moves first. Ties resolve along X.
            if (std::abs(x) < std::abs(z)) {
                z = ClipAxis(obstacles, body, z, 2);
                body = java189::Offset(body, 0, 0, z);
                x = ClipAxis(obstacles, body, x, 0);
                body = java189::Offset(body, x, 0, 0);
            } else {
                x = ClipAxis(obstacles, body, x, 0);
                body = java189::Offset(body, x, 0, 0);
                z = ClipAxis(obstacles, body, z, 2);
                body = java189::Offset(body, 0, 0, z);
            }

            return {body, x, y, z};
        }

        java189::Travel Step(const World& world, const Box& body, double x, double y, double z,
                             const java189::Travel& flat) {
            auto step = Slide(world, body, x, java189::kStep, z);
            const auto swept = java189::Expand(body, x, 0, z);
            const double rise = Slide(world, swept, 0, java189::kStep, 0).y;

            if (rise < java189::kStep) {
                auto partial = Slide(world, java189::Offset(body, 0, rise, 0), x, 0, z);
                partial.y = rise;
                if (java189::HorizontalSq(partial) > java189::HorizontalSq(step))
                    step = partial;
            }

            if (java189::HorizontalSq(step) <= java189::HorizontalSq(flat))
                return flat;

            const auto descent = Slide(world, step.box, 0, y - step.y, 0);
            step.y += descent.y;
            step.box = descent.box;
            return step;
        }

        void StayOnLedge(const World& world, const Box& body, double& x, double& z) {
            while (x != 0 && !java189::Supported(world, body, x, 0, java189::kStep))
                x = java189::TowardsZero(x, 0.05);

            while (z != 0 && !java189::Supported(world, body, 0, z, java189::kStep))
                z = java189::TowardsZero(z, 0.05);

            while (x != 0 && z != 0 && !java189::Supported(world, body, x, z, java189::kStep)) {
                x = java189::TowardsZero(x, 0.05);
                z = java189::TowardsZero(z, 0.05);
            }
        }

        BlockShape Support(const State& state, const World& world) {
            return world.Query(java189::Floor(state.x), java189::Floor(state.y - 0.500001f),
                               java189::Floor(state.z));
        }

        void SurfaceEffects(State& state, const World& world, bool sneak) {
            const auto support = Support(state, world);
            if (state.verticalCollision) {
                if (support.surface == 1 && !sneak && state.vy < 0)
                    state.vy = -state.vy;
                else
                    state.vy = 0;
            }

            if (state.onGround && support.surface == 1 && !sneak && std::abs(state.vy) < 0.1) {
                const double factor = 0.4 + std::abs(state.vy) * 0.2;
                state.vx *= factor;
                state.vz *= factor;
            }

            const auto body = java189::Body(state);
            for (int x = java189::Floor(body.x0 + 0.001); x <= java189::Floor(body.x1 - 0.001); ++x) {
                for (int z = java189::Floor(body.z0 + 0.001); z <= java189::Floor(body.z1 - 0.001); ++z) {
                    for (int y = java189::Floor(body.y0 + 0.001); y <= java189::Floor(body.y1 - 0.001); ++y) {
                        if (world.Query(x, y, z).web) {
                            state.javaWebPending = true;
                            state.fallDistance = 0;
                        }
                    }
                }
            }

            const auto feet =
                world.Query(java189::Floor(state.x), java189::Floor(state.y), java189::Floor(state.z));
            const float factor =
                feet.speedFactor != 1 || feet.fluid == 1 ? feet.speedFactor : support.speedFactor;
            state.vx *= factor;
            state.vz *= factor;
        }

        void Move(State& state, const World& world, bool sneak) {
            const auto body = java189::Body(state);
            double x = state.vx;
            double y = state.vy;
            double z = state.vz;

            if (state.javaWebPending) {
                state.javaWebPending = false;
                x *= 0.25;
                y *= 0.05f;
                z *= 0.25;
                state.vx = state.vy = state.vz = 0;
            }

            if (sneak && y <= 0 && state.onGround)
                StayOnLedge(world, body, x, z);

            auto travel = Slide(world, body, x, y, z);
            const bool canStep = state.onGround || (y < 0 && y != travel.y);
            if (canStep && (travel.x != x || travel.z != z))
                travel = Step(world, body, x, y, z, travel);

            if (java189::HorizontalSq(travel) + travel.y * travel.y > 1e-7) {
                state.x += travel.x;
                state.y += travel.y;
                state.z += travel.z;
                state.hasBox = false;
                state.box = java189::Body(state);
                state.hasBox = true;
            }

            state.horizontalCollisionX = std::abs(x - travel.x) >= 1e-5f;
            state.horizontalCollisionZ = std::abs(z - travel.z) >= 1e-5f;
            state.horizontalCollision = state.horizontalCollisionX || state.horizontalCollisionZ;
            state.verticalCollision = y != travel.y;
            state.collision = state.horizontalCollision || state.verticalCollision;
            state.onGround = state.verticalCollision && y < 0;

            if (state.onGround)
                state.fallDistance = 0;
            else if (travel.y < 0)
                state.fallDistance = static_cast<float>(state.fallDistance - travel.y);

            if (state.horizontalCollisionX)
                state.vx = 0;
            if (state.horizontalCollisionZ)
                state.vz = 0;

            SurfaceEffects(state, world, sneak);
        }

        void Jump(State& state, const java189::Controls& controls, const BlockShape& support) {
            if (state.jumpDelay > 0)
                --state.jumpDelay;

            if (!controls.jump) {
                state.jumpDelay = 0;
                return;
            }

            if (!state.onGround || state.jumpDelay > 0)
                return;

            const float factor = support.honey ? 0.5f : 1.0f;
            state.vy = 0.42f * factor + 0.1f * controls.jumpBoost;
            state.jumpDelay = 10;

            if (controls.sprint) {
                const float yaw = state.yaw * 0.017453292f;
                state.vx -= java189::JavaSin(yaw) * 0.2f;
                state.vz += java189::JavaCos(yaw) * 0.2f;
            }
        }

        void Travel(State& state, const java189::Controls& controls, const TravelInput& input,
                    const World& world, double gravity) {
            java189::PushOutOfBlocks(state, world);
            const auto support = Support(state, world);
            Jump(state, controls, support);

            const float friction = support.friction;
            const float drag = state.onGround ? friction * 0.91f : 0.91f;
            float acceleration = controls.sprint ? 0.025999999f : 0.02f;
            if (state.onGround)
                acceleration = controls.speed * (0.21600002f / (friction * friction * friction));

            float forward = controls.forward;
            float right = controls.strafe;

            if (state.collisionHeight <= 1.5f) {
                forward *= 0.3f;
                right *= 0.3f;
            }

            if (controls.usingItem) {
                forward *= 0.2f;
                right *= 0.2f;
            }

            Accelerate(state, forward * 0.98f, right * 0.98f, acceleration);

            if (state.onClimbable) {
                state.vx = std::clamp(state.vx, -double(0.15f), double(0.15f));
                state.vz = std::clamp(state.vz, -double(0.15f), double(0.15f));
                state.vy = std::max(state.vy, controls.sneak ? 0.0 : -double(0.15f));
                state.fallDistance = 0;
            }

            Move(state, world, controls.sneak);

            if ((state.horizontalCollision || controls.jump) &&
                world.Query(java189::Floor(state.x), java189::Floor(state.y), java189::Floor(state.z))
                    .climbable)
                state.vy = 0.2;

            if (input.levitation > 0) {
                state.vy += (0.05 * input.levitation - state.vy) * 0.2;
                state.fallDistance = 0;
            } else if (world.CollisionColumnPresent(java189::Floor(state.x), java189::Floor(state.z))) {
                state.vy -= gravity;
            } else {
                state.vy = state.y > -64 ? -0.1 : 0;
            }

            state.vx *= drag;
            state.vy *= 0.98f;
            state.vz *= drag;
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

            Move(state, world, false);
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
            Accelerate(state, controls.forward * scale, controls.strafe * scale, acceleration);
            Move(state, world, false);

            state.vx *= drag;
            state.vz *= drag;
            state.vy *= 0.8f;
            if (!controls.sprint)
                state.vy -= gravity / 16.0;
        }
    }

    bool Underwater(const State& state, const World& world) {
        const float eyeHeight = state.swimming || state.gliding || state.crawling ? 0.4f
                                : state.collisionHeight == 1.5f                   ? 1.27f
                                                                                  : 1.62f;
        const double eye = state.y + eyeHeight - 0.1111111119389534;
        const int x = java189::Floor(state.x);
        const int y = java189::Floor(eye);
        const int z = java189::Floor(state.z);
        const auto fluid = world.Query(x, y, z);
        return fluid.fluid == 1 && (world.Query(x, y + 1, z).fluid == 1 || eye < y + fluid.fluidLevel);
    }

    bool UpdateSprint(const State& state, const SprintInput& input, bool& sprinting, int& tapTicks) {
        const bool previous = sprinting;
        if (tapTicks > 0)
            --tapTicks;
        if (input.previousSneak || input.usingItem)
            tapTicks = 0;

        const bool forward = input.forward > 1e-5f;
        const bool impulse = input.underwater ? forward : input.forward >= 0.8;
        const bool canStart = !sprinting && impulse && input.enoughFood && !input.usingItem && !input.blind &&
                              !input.riding && !state.gliding;
        const bool pressed = !input.previousSneak && !input.previousForward;

        if (canStart && (state.onGround || input.underwater) && pressed) {
            if (tapTicks > 0 || input.key)
                sprinting = true;
            else
                tapTicks = 7;
        }

        if (canStart && input.key && (!state.inWater || input.underwater))
            sprinting = true;

        const bool released = !forward || !input.enoughFood;
        if (state.swimming) {
            if (!state.inWater || (!state.onGround && released))
                sprinting = false;
        } else if (released || state.horizontalCollision || (state.inWater && !input.underwater)) {
            sprinting = false;
        }

        return previous != sprinting;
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
        const auto travel = Slide(world, hull, boat.vx, boat.vy, boat.vz);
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
        state.inLava = medium.lava;
        state.onClimbable = medium.ladder;
        state.spinAttack = false;

        if (std::abs(state.vx) < 0.003)
            state.vx = 0;
        if (std::abs(state.vy) < 0.003)
            state.vy = 0;
        if (std::abs(state.vz) < 0.003)
            state.vz = 0;

        const bool glide = input.glide && !water && !medium.lava && !controls.flying && !state.onGround;
        const bool slow = input.slowFalling && state.vy <= 0;
        const double gravity = slow ? 0.01 : 0.08;

        if (slow)
            state.fallDistance = 0;

        state.swimming = water && controls.sprint && (state.swimming || Underwater(state, world));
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

        state.crawling = state.collisionHeight == 0.6f;
        if (controls.flying || controls.noClip || medium.lava) {
            java189::TravelRules rules;
            rules.variablePose = true;
            rules.motionEpsilon = 0.003;
            java189::Tick(state, controls, world, rules);
            return;
        }

        Travel(state, controls, input, world, gravity);
    }
}
