#include "world/movement/java/1.20.1/Physics.hpp"
#include "network/java/1.20.1/Java1201Traits.hpp"

#include <algorithm>
#include <cmath>

namespace perlin::physics::java1201 {
    namespace {
        // The same server state can have different collision boxes for two players.
        // Leave the cached block and its outline intact when resolving a movement query.
        class PlayerWorld final : public World {
        public:
            PlayerWorld(const World& source, const State& player, bool descending, const TravelInput& input);
            BlockShape Query(int x, int y, int z) const override;
            BlockShape CollisionQuery(int x, int y, int z) const override;
            bool CollisionColumnPresent(int x, int z) const override;
            bool CollisionChunkReady(int x, int z) const override;
            const std::vector<Box>* CollisionEntityBoxes() const override;

        private:
            const World& source;
            const State& player;
            bool descending;
            const TravelInput& input;
        };

        PlayerWorld::PlayerWorld(const World& source, const State& player, bool descending,
                                 const TravelInput& input)
            : source(source), player(player), descending(descending), input(input) {}

        BlockShape PlayerWorld::Query(int x, int y, int z) const {
            auto shape = source.Query(x, y, z);
            if (shape.surface == 4 && input.soulSpeed)
                shape.speedFactor = 1.0f;

            return shape;
        }

        bool PlayerWorld::CollisionColumnPresent(int x, int z) const {
            return source.CollisionColumnPresent(x, z);
        }

        bool PlayerWorld::CollisionChunkReady(int x, int z) const {
            return source.CollisionChunkReady(x, z);
        }

        const std::vector<Box>* PlayerWorld::CollisionEntityBoxes() const {
            return source.CollisionEntityBoxes();
        }

        void ResolvePlayerShape(BlockShape& shape, int y, const State& player, bool descending,
                                bool leatherBoots) {
            const bool above = player.y > y + 1.0 - 1e-5f;
            if (shape.powderSnow) {
                if (player.fallDistance > 2.5f)
                    shape.boxes = {{0, 0, 0, 1, 0.9f, 1}};
                else if (leatherBoots && above && !descending)
                    shape.boxes = {{0, 0, 0, 1, 1, 1}};
                else
                    shape.boxes.clear();
            } else if (shape.scaffoldingStability >= 0 && (!above || descending)) {
                if (shape.scaffoldingStability > 0 && player.y > y - 1e-5f)
                    shape.boxes = {{0, 0, 0, 1, 0.125, 1}};
                else
                    shape.boxes.clear();
            }
        }

        BlockShape PlayerWorld::CollisionQuery(int x, int y, int z) const {
            auto shape = source.CollisionQuery(x, y, z);
            ResolvePlayerShape(shape, y, player, descending, input.leatherBoots);
            return shape;
        }

        constexpr double shapeEpsilon = 1e-7;
        constexpr double stepHeight = 0.6f;

        // Some shapes extend past the cell that owns them, including piston rods and fences.
        // Query one more cell on every face and retain only intersecting boxes.
        bool Gather(const World& world, const Box& region, std::vector<Box>* obstacles = nullptr) {
            if (const auto* entities = world.CollisionEntityBoxes()) {
                for (const auto& entity : *entities) {
                    if (!java189::Intersects(region, entity))
                        continue;

                    if (!obstacles)
                        return true;

                    obstacles->push_back(entity);
                }
            }

            const int minX = java189::Floor(region.x0 - shapeEpsilon) - 1;
            const int minY = std::max(-64, java189::Floor(region.y0 - shapeEpsilon) - 1);
            const int minZ = java189::Floor(region.z0 - shapeEpsilon) - 1;
            const int maxX = java189::Floor(region.x1 + shapeEpsilon) + 1;
            const int maxY = std::min(319, java189::Floor(region.y1 + shapeEpsilon) + 1);
            const int maxZ = java189::Floor(region.z1 + shapeEpsilon) + 1;

            for (int z = minZ; z <= maxZ; ++z) {
                for (int y = minY; y <= maxY; ++y) {
                    for (int x = minX; x <= maxX; ++x) {
                        if (!world.CollisionColumnPresent(x, z))
                            continue;

                        const auto shape = world.CollisionQuery(x, y, z);
                        if (shape.Empty())
                            continue;

                        const auto offset = shape.OffsetAt(x, y, z);
                        for (const auto& box : shape.boxes) {
                            const auto obstacle =
                                box.Offset(x + double(offset.x), y + double(offset.y), z + double(offset.z));
                            if (!java189::Intersects(region, obstacle))
                                continue;

                            if (!obstacles)
                                return true;

                            obstacles->push_back(obstacle);
                        }
                    }
                }
            }

            return obstacles && !obstacles->empty();
        }

        double HorizontalDistanceSquared(const SweepResult& result) {
            return result.x * result.x + result.z * result.z;
        }

        bool SuffocatesAt(const World& world, const Box& body, int x, int z) {
            if (!world.CollisionColumnPresent(x, z))
                return false;

            const double bottom = body.y0 + shapeEpsilon;
            const double top = body.y1 - shapeEpsilon;
            for (int y = java189::Floor(bottom); y <= java189::Floor(top); ++y) {
                const auto block = world.CollisionQuery(x, y, z);
                if (!block.javaSuffocates)
                    continue;

                for (const auto& box : block.boxes) {
                    if (y + box.y1 > bottom && y + box.y0 < top)
                        return true;
                }
            }

            return false;
        }

        void EscapeBlock(State& state, const World& world, double px, double pz) {
            const int x = java189::Floor(px);
            const int z = java189::Floor(pz);
            const auto body = java189::Body(state);
            if (!SuffocatesAt(world, body, x, z))
                return;

            struct Side {
                int dx;
                int dz;
                double distance;
            };

            const double fx = px - x;
            const double fz = pz - z;
            const Side sides[] = {{-1, 0, fx}, {1, 0, 1 - fx}, {0, -1, fz}, {0, 1, 1 - fz}};
            const Side* closest = nullptr;
            for (const auto& side : sides) {
                if (closest && side.distance >= closest->distance)
                    continue;

                if (!SuffocatesAt(world, body, x + side.dx, z + side.dz))
                    closest = &side;
            }

            if (!closest)
                return;

            if (closest->dx != 0)
                state.vx = 0.1 * closest->dx;
            else
                state.vz = 0.1 * closest->dz;
        }

        void PushOutOfBlocks(State& state, const World& world) {
            constexpr double offset = double(0.6f) * 0.35;
            EscapeBlock(state, world, state.x - offset, state.z + offset);
            EscapeBlock(state, world, state.x - offset, state.z - offset);
            EscapeBlock(state, world, state.x + offset, state.z - offset);
            EscapeBlock(state, world, state.x + offset, state.z + offset);
        }

        bool FitsPose(const State& state, const World& world, float height) {
            const auto body = java189::Body(state);
            const Box probe{
                body.x0 + shapeEpsilon, body.y0 + shapeEpsilon,          body.z0 + shapeEpsilon,
                body.x1 - shapeEpsilon, body.y0 + height - shapeEpsilon, body.z1 - shapeEpsilon,
            };

            return !Gather(world, probe);
        }

        void UpdatePose(State& state, const World& world, const java189::Controls& controls) {
            // The player chooses a pose after travelling. Preserve the old box if even
            // the lowest pose would intersect the level.
            if (!FitsPose(state, world, 0.6f))
                return;

            float height = 1.8f;
            if (state.gliding || state.swimming || state.spinAttack) {
                height = 0.6f;
            } else if (controls.sneak && !controls.flying && !controls.noClip) {
                height = 1.5f;
            }

            if (!controls.noClip && height > 0.6f && !FitsPose(state, world, height)) {
                height = height > 1.5f && FitsPose(state, world, 1.5f) ? 1.5f : 0.6f;
            }

            auto body = java189::Body(state);
            body.y1 = body.y0 + height;
            state.collisionHeight = height;
            state.box = body;
            state.hasBox = true;
        }

        java189::Controls MovementInput(const State& state, const World& world,
                                        const java189::Controls& controls, const TravelInput& input) {
            auto adjusted = controls;
            const bool canCrouch =
                !controls.flying && !controls.noClip && !state.swimming && FitsPose(state, world, 1.5f);
            const bool crouching = canCrouch && (controls.sneak || !FitsPose(state, world, 1.8f));
            if (crouching || (state.crawling && !state.inWater)) {
                const float speed = std::clamp(0.3f + 0.15f * input.swiftSneak, 0.0f, 1.0f);
                adjusted.forward *= speed;
                adjusted.strafe *= speed;
            }

            if (controls.usingItem) {
                adjusted.forward *= 0.2f;
                adjusted.strafe *= 0.2f;
            }

            adjusted.forward *= 0.98f;
            adjusted.strafe *= 0.98f;
            return adjusted;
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
            const double lower[] = {body.x0, body.y0, body.z0};
            const double upper[] = {body.x1, body.y1, body.z1};
            const int first = (axis + 1) % 3;
            const int second = (axis + 2) % 3;

            for (const auto& obstacle : obstacles) {
                if (std::abs(distance) < shapeEpsilon)
                    return 0;

                const double start[] = {obstacle.x0, obstacle.y0, obstacle.z0};
                const double end[] = {obstacle.x1, obstacle.y1, obstacle.z1};

                // The reference locates the occupied cells just inside each face.
                // A grazing overlap on either transverse axis can be below this tolerance.
                if (upper[first] - shapeEpsilon < start[first] || lower[first] + shapeEpsilon >= end[first] ||
                    upper[second] - shapeEpsilon < start[second] ||
                    lower[second] + shapeEpsilon >= end[second])
                    continue;

                if (distance > 0 && upper[axis] - shapeEpsilon < start[axis]) {
                    const double gap = start[axis] - upper[axis];
                    if (gap >= -shapeEpsilon)
                        distance = std::min(distance, gap);
                } else if (distance < 0 && lower[axis] + shapeEpsilon >= end[axis]) {
                    const double gap = end[axis] - lower[axis];
                    if (gap <= shapeEpsilon)
                        distance = std::max(distance, gap);
                }
            }

            return distance;
        }

        SweepResult Step(const World& world, const Box& body, double x, double y, double z,
                         const SweepResult& flat) {
            auto step = Sweep(world, body, x, stepHeight, z);
            const auto swept = body.Expand(x, 0, z);
            const double rise = Sweep(world, swept, 0, stepHeight, 0).y;

            if (rise < stepHeight) {
                auto partial = Sweep(world, body.Offset(0, rise, 0), x, 0, z);
                partial.y = rise;
                if (HorizontalDistanceSquared(partial) > HorizontalDistanceSquared(step))
                    step = partial;
            }

            if (HorizontalDistanceSquared(step) <= HorizontalDistanceSquared(flat))
                return flat;

            const auto descent = Sweep(world, step.box, 0, y - step.y, 0);
            step.y += descent.y;
            step.box = descent.box;
            return step;
        }

        void StayOnLedge(const World& world, const Box& body, double& x, double& z) {
            while (x != 0 && !Gather(world, body.Offset(x, -stepHeight, 0)))
                x = java189::TowardsZero(x, 0.05);

            while (z != 0 && !Gather(world, body.Offset(0, -stepHeight, z)))
                z = java189::TowardsZero(z, 0.05);

            while (x != 0 && z != 0 && !Gather(world, body.Offset(x, -stepHeight, z))) {
                x = java189::TowardsZero(x, 0.05);
                z = java189::TowardsZero(z, 0.05);
            }
        }

        BlockShape Support(const State& state, const World& world) {
            return world.Query(java189::Floor(state.x), java189::Floor(state.y - 0.500001f),
                               java189::Floor(state.z));
        }

        void SlideOnHoney(State& state, int x, int y, int z) {
            if (state.onGround || state.y > y + 0.9375 - 1e-7 || state.vy >= -0.08)
                return;

            const double edge = 0.4375 + java189::kHalfWidth;
            if (std::abs(x + 0.5 - state.x) + 1e-7 <= edge && std::abs(z + 0.5 - state.z) + 1e-7 <= edge)
                return;

            if (state.vy < -0.13) {
                const double factor = -0.05 / state.vy;
                state.vx *= factor;
                state.vz *= factor;
            }

            state.vy = -0.05;
            state.fallDistance = 0;
        }

        void Stuck(State& state, float horizontal, float vertical) {
            state.stuckX = horizontal;
            state.stuckY = vertical;
            state.stuckZ = horizontal;
            state.fallDistance = 0;
        }

        void SurfaceEffects(State& state, const World& world, bool sneak) {
            const auto support = Support(state, world);
            if (state.verticalCollision) {
                if (support.surface == 1 && !sneak && state.vy < 0)
                    state.vy = -state.vy;
                else if (support.surface == 2 && !sneak && state.vy < 0)
                    state.vy = -state.vy * 0.66f;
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
                        const auto cell = world.Query(x, y, z);
                        if (cell.bubbleColumn != 0) {
                            const bool exposed = world.Query(x, y + 1, z).isAir;
                            if (cell.bubbleColumn < 0)
                                state.vy = std::max(exposed ? -0.9 : -0.3, state.vy - 0.03);
                            else
                                state.vy = std::min(exposed ? 1.8 : 0.7, state.vy + (exposed ? 0.1 : 0.06));

                            if (!exposed)
                                state.fallDistance = 0;
                        }

                        if (cell.web)
                            Stuck(state, 0.25f, 0.05f);
                        else if (cell.berryBush)
                            Stuck(state, 0.8f, 0.75f);
                        else if (cell.honey)
                            SlideOnHoney(state, x, y, z);
                        else if (cell.powderSnow && x == java189::Floor(state.x) &&
                                 y == java189::Floor(state.y) && z == java189::Floor(state.z))
                            Stuck(state, 0.9f, 1.5f);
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

            if (state.stuckX != 0 || state.stuckY != 0 || state.stuckZ != 0) {
                x *= state.stuckX;
                y *= state.stuckY;
                z *= state.stuckZ;
                state.stuckX = state.stuckY = state.stuckZ = 0;
                state.vx = state.vy = state.vz = 0;
            }

            if (sneak && y <= 0 && state.onGround)
                StayOnLedge(world, body, x, z);

            auto travel = Sweep(world, body, x, y, z);
            const bool canStep = state.onGround || (y < 0 && y != travel.y);
            if (canStep && (travel.x != x || travel.z != z))
                travel = Step(world, body, x, y, z, travel);

            if (HorizontalDistanceSquared(travel) + travel.y * travel.y > 1e-7) {
                state.x += travel.x;
                state.y += travel.y;
                state.z += travel.z;
                state.hasBox = false;
                state.box = java189::Body(state);
                state.hasBox = true;
            }

            state.javaWalkDistance += static_cast<float>(std::sqrt(HorizontalDistanceSquared(travel))) * 0.6f;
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
            const auto support = Support(state, world);
            Jump(state, controls, support);

            const float friction = support.friction;
            const float drag = state.onGround ? friction * 0.91f : 0.91f;
            float acceleration = controls.sprint ? 0.025999999f : 0.02f;
            if (state.onGround)
                acceleration = controls.speed * (0.21600002f / (friction * friction * friction));

            Accelerate(state, controls.forward, controls.strafe, acceleration);

            if (state.onClimbable) {
                state.vx = std::clamp(state.vx, -double(0.15f), double(0.15f));
                state.vz = std::clamp(state.vz, -double(0.15f), double(0.15f));
                const auto feet =
                    world.Query(java189::Floor(state.x), java189::Floor(state.y), java189::Floor(state.z));
                const bool hold = controls.sneak && feet.scaffoldingStability < 0;
                state.vy = std::max(state.vy, hold ? 0.0 : -double(0.15f));
                state.fallDistance = 0;
            }

            Move(state, world, controls.sneak);

            if (state.horizontalCollision || controls.jump) {
                const auto feet =
                    world.Query(java189::Floor(state.x), java189::Floor(state.y), java189::Floor(state.z));
                if (feet.climbable || (feet.powderSnow && input.leatherBoots))
                    state.vy = 0.2;
            }

            if (input.levitation > 0) {
                state.vy += (0.05 * input.levitation - state.vy) * 0.2;
                state.fallDistance = 0;
            } else if (world.CollisionColumnPresent(java189::Floor(state.x), java189::Floor(state.z))) {
                state.vy -= gravity;
            } else {
                state.vy = state.y > input.minimumY ? -0.1 : 0;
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

        java189::Flow Unit(java189::Flow flow) {
            const double length = std::sqrt(flow.x * flow.x + flow.y * flow.y + flow.z * flow.z);
            if (length < 1e-4)
                return {};

            return {flow.x / length, flow.y / length, flow.z / length};
        }

        java189::Flow FlowAt(const World& world, int x, int y, int z, const BlockShape& liquid) {
            constexpr int directions[][2] = {{0, -1}, {1, 0}, {0, 1}, {-1, 0}};
            bool fallingWall = false;
            java189::Flow current;

            for (const auto& [dx, dz] : directions) {
                const auto neighbor = world.Query(x + dx, y, z + dz);
                if (liquid.fluidDepth >= 8) {
                    const auto above = world.Query(x + dx, y + 1, z + dz);
                    fallingWall |= (neighbor.javaNormalCube && !neighbor.javaIceMaterial) ||
                                   (above.javaNormalCube && !above.javaIceMaterial);
                }

                float difference = 0;
                if (neighbor.fluid == liquid.fluid) {
                    difference = liquid.fluidLevel - neighbor.fluidLevel;
                } else if (!neighbor.fluid && !neighbor.javaMaterialSolid) {
                    const auto below = world.Query(x + dx, y - 1, z + dz);
                    if (below.fluid == liquid.fluid)
                        difference = liquid.fluidLevel - (below.fluidLevel - 8.f / 9.f);
                }

                current.x += dx * difference;
                current.z += dz * difference;
            }

            if (fallingWall) {
                current = Unit(current);
                current.y = -6;
            }

            return Unit(current);
        }

        bool CanEmerge(const World& world, const State& state, double startY) {
            const double rise = state.vy + 0.6f - state.y + startY;
            const auto body = java189::Offset(java189::Body(state), state.vx, rise, state.vz);
            if (Gather(world, body))
                return false;

            for (int x = java189::Floor(body.x0); x < std::ceil(body.x1); ++x) {
                for (int y = java189::Floor(body.y0); y < std::ceil(body.y1); ++y) {
                    for (int z = java189::Floor(body.z0); z < std::ceil(body.z1); ++z) {
                        if (world.Query(x, y, z).fluid)
                            return false;
                    }
                }
            }

            return true;
        }

        void FluidGravity(State& state, double gravity, bool falling, bool sprint) {
            if (sprint)
                return;

            const double next = state.vy - gravity / 16.0;
            if (falling && std::abs(state.vy - 0.005) >= 0.003 && std::abs(next) < 0.003)
                state.vy = -0.003;
            else
                state.vy = next;
        }

        void Lava(State& state, const java189::Controls& controls, const World& world, double depth,
                  double gravity) {
            const double startY = state.y;
            const bool falling = state.vy <= 0;

            Accelerate(state, controls.forward, controls.strafe, 0.02f);
            Move(state, world, controls.sneak);
            state.vx *= 0.5;
            state.vz *= 0.5;

            if (depth <= 0.4) {
                state.vy *= 0.8f;
                FluidGravity(state, gravity, falling, controls.sprint);
            } else {
                state.vy *= 0.5;
            }

            state.vy -= gravity / 4.0;
            if (state.horizontalCollision && CanEmerge(world, state, startY))
                state.vy = 0.3f;
        }

        void Fly(State& state, const java189::Controls& controls, const World& world) {
            const float vertical = float(int(controls.jump) - int(controls.sneak)) * controls.flySpeed * 3.f;
            const auto velocity = state.vy + vertical;
            state.vy = velocity;
            const float acceleration = controls.flySpeed * (controls.sprint ? 2.f : 1.f);
            Accelerate(state, controls.forward, controls.strafe, acceleration);

            if (controls.noClip) {
                state.x += state.vx;
                state.y += state.vy;
                state.z += state.vz;
                state.hasBox = false;
                state.onGround = false;
                state.horizontalCollision = false;
                state.horizontalCollisionX = false;
                state.horizontalCollisionZ = false;
                state.verticalCollision = false;
                state.collision = false;
            } else {
                Move(state, world, false);
            }

            state.vx *= 0.91f;
            state.vz *= 0.91f;
            state.vy = velocity * 0.6;
            state.fallDistance = 0;
        }

        double FluidContact(State& state, const World& world, uint8_t fluid, double strength,
                            bool normalize = false) {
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
                        if (block.fluid != fluid)
                            continue;

                        const bool submerged = world.Query(x, y + 1, z).fluid == fluid;
                        const double surface = double(y) + (submerged ? 1.f : block.fluidLevel);
                        if (surface < body.y0 + 0.001)
                            continue;

                        depth = std::max(depth, surface - body.y0 - 0.001);
                        const auto flow = FlowAt(world, x, y, z, block);
                        const double scale = depth < 0.4 ? depth : 1.0;
                        current.x += flow.x * scale;
                        current.y += flow.y * scale;
                        current.z += flow.z * scale;
                        ++samples;
                    }
                }
            }

            if (!samples)
                return 0;

            const double average = 1.0 / samples;
            current.x *= average;
            current.y *= average;
            current.z *= average;
            if (normalize)
                current = Unit(current);

            current.x *= strength;
            current.y *= strength;
            current.z *= strength;
            constexpr double minimum = 0.0045000000000000005;
            const double length =
                std::sqrt(current.x * current.x + current.y * current.y + current.z * current.z);
            if (std::abs(state.vx) < 0.003 && std::abs(state.vz) < 0.003 && length < minimum) {
                current = Unit(current);
                current.x *= minimum;
                current.y *= minimum;
                current.z *= minimum;
            }

            state.vx += current.x;
            state.vy += current.y;
            state.vz += current.z;
            if (fluid == 1)
                state.fallDistance = 0;

            return depth;
        }

        void Swim(State& state, const java189::Controls& controls, const TravelInput& input,
                  const World& world, double gravity) {
            const double startY = state.y;
            if (state.swimming) {
                const double lookY = -java189::JavaSin(input.pitch * 0.017453292f);
                const double response = lookY < -0.2 ? 0.085 : 0.06;
                const auto above = world.Query(java189::Floor(state.x), java189::Floor(state.y + 0.9),
                                               java189::Floor(state.z));

                if (lookY <= 0 || controls.jump || above.fluid == 1)
                    state.vy += (lookY - state.vy) * response;
            }

            const bool falling = state.vy <= 0;

            float drag = controls.sprint ? 0.9f : 0.8f;
            float acceleration = 0.02f;
            const float depth = std::clamp(controls.depthStrider, 0, 3) * (state.onGround ? 1.f : 0.5f);
            drag += (0.54600006f - drag) * depth / 3.f;
            acceleration += (controls.speed - acceleration) * depth / 3.f;

            if (input.dolphinsGrace)
                drag = 0.96f;

            Accelerate(state, controls.forward, controls.strafe, acceleration);
            Move(state, world, false);

            state.vx *= drag;
            state.vz *= drag;
            if (state.horizontalCollision && state.onClimbable)
                state.vy = 0.2;

            state.vy *= 0.8f;
            FluidGravity(state, gravity, falling, controls.sprint);
            if (state.horizontalCollision && CanEmerge(world, state, startY))
                state.vy = 0.3f;
        }
    }

    namespace {
        std::vector<Box> ShapeBoxes(const java::v763::BlockTraits& block, java::v763::ShapeSlice slice, int x,
                                    int z) {
            const auto [dx, dy, dz] = java::v763::BlockOffset(block, x, z);
            const auto boxes = java::v763::Boxes(slice);
            std::vector<Box> result;
            result.reserve(boxes.size());

            for (const auto& box : boxes) {
                result.push_back(
                    {box[0] + dx, box[1] + dy, box[2] + dz, box[3] + dx, box[4] + dy, box[5] + dz});
            }

            return result;
        }
    }

    SweepResult Sweep(const World& world, Box body, double x, double y, double z) {
        std::vector<Box> obstacles;
        Gather(world, body.Expand(x, y, z), &obstacles);

        y = ClipAxis(obstacles, body, y, 1);
        body = body.Offset(0, y, 0);

        // The dominant horizontal component moves first. Ties resolve along X.
        if (std::abs(x) < std::abs(z)) {
            z = ClipAxis(obstacles, body, z, 2);
            body = body.Offset(0, 0, z);
            x = ClipAxis(obstacles, body, x, 0);
            body = body.Offset(x, 0, 0);
        } else {
            x = ClipAxis(obstacles, body, x, 0);
            body = body.Offset(x, 0, 0);
            z = ClipAxis(obstacles, body, z, 2);
            body = body.Offset(0, 0, z);
        }

        return {body, x, y, z};
    }

    BlockShape Collision(uint16_t state, int x, int z) {
        using java::v763::Contact;
        BlockShape shape;
        const auto* block = java::v763::Properties(state);
        if (!block)
            return shape;

        shape.boxes = ShapeBoxes(*block, block->collision, x, z);
        shape.friction = block->friction;
        shape.speedFactor = block->speed;
        shape.fluid = block->fluid;
        shape.fluidLevel = block->fluidHeight;
        shape.fluidDepth = block->depth;
        shape.javaNormalCube = block->full;
        shape.javaSuffocates = java::v763::Suffocates(state);
        shape.javaMaterialSolid = block->solid;
        shape.javaFenceSupport = block->contact == Contact::Fence;
        shape.javaIceMaterial = block->contact == Contact::Ice;
        shape.javaLilyPad = block->contact == Contact::LilyPad;
        shape.isAir = block->contact == Contact::Air;
        // Only a suspended bottom section provides the low platform while descending.
        if (block->contact == Contact::Scaffolding || block->contact == Contact::ScaffoldingBase)
            shape.scaffoldingStability = block->contact == Contact::ScaffoldingBase ? 1 : 0;

        shape.climbable = block->contact == Contact::Climbable || shape.scaffoldingStability >= 0;
        shape.web = block->contact == Contact::Web;
        shape.honey = block->contact == Contact::Honey;
        shape.powderSnow = block->contact == Contact::PowderSnow;
        shape.berryBush = block->contact == Contact::BerryBush;

        switch (block->contact) {
        case Contact::Slime:
            shape.surface = 1;
            break;
        case Contact::SoulSand:
            shape.surface = 4;
            break;
        case Contact::Bed:
            shape.surface = 2;
            break;
        case Contact::BubbleUp:
            shape.bubbleColumn = 1;
            break;
        case Contact::BubbleDown:
            shape.bubbleColumn = -1;
            break;
        default:
            break;
        }

        return shape;
    }

    std::vector<Box> Selection(uint16_t state, int x, int z) {
        const auto* block = java::v763::Properties(state);
        if (!block)
            return {};

        return ShapeBoxes(*block, block->outline, x, z);
    }

    bool OverlapsBlock(const State& player, uint16_t wireState, int x, int y, int z, bool descending,
                       bool leatherBoots) {
        auto shape = Collision(wireState, x, z);
        ResolvePlayerShape(shape, y, player, descending, leatherBoots);
        const auto body = java189::Body(player);

        for (const auto& local : shape.boxes) {
            const auto box = local.Offset(x, y, z);
            if (body.x1 > box.x0 + shapeEpsilon && body.x0 < box.x1 - shapeEpsilon &&
                body.y1 > box.y0 + shapeEpsilon && body.y0 < box.y1 - shapeEpsilon &&
                body.z1 > box.z0 + shapeEpsilon && body.z0 < box.z1 - shapeEpsilon)
                return true;
        }

        return false;
    }

    bool Underwater(const State& state, const World& world) {
        const float eyeHeight = state.collisionHeight == 0.6f   ? 0.4f
                                : state.collisionHeight == 1.5f ? 1.27f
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

    Passenger PassengerFor(std::string_view type, bool baby, bool marker) {
        if (type.starts_with("minecraft:"))
            type.remove_prefix(10);

        static constexpr std::string_view animals[] = {
            "axolotl", "bee",          "camel",  "cat",    "chicken",        "cow",
            "donkey",  "fox",          "frog",   "goat",   "hoglin",         "horse",
            "llama",   "mooshroom",    "mule",   "ocelot", "panda",          "parrot",
            "pig",     "polar_bear",   "rabbit", "sheep",  "skeleton_horse", "sniffer",
            "strider", "trader_llama", "turtle", "wolf",   "zombie_horse",
        };

        if (std::ranges::find(animals, type) != std::end(animals))
            return {0.14, true};
        if (type == "player")
            return {-0.35};
        if (type == "shulker")
            return {0, false, true};
        if (type == "armor_stand")
            return {marker ? 0.0 : double(0.1f)};
        if (type == "allay" || type == "vex")
            return {0.4};
        if (type == "silverfish" || type == "endermite")
            return {0.1};
        if (type == "skeleton" || type == "stray" || type == "wither_skeleton")
            return {-0.6};
        if (type == "zombie" || type == "zombie_villager" || type == "drowned" || type == "husk")
            return {baby ? 0.0 : -0.45};
        if (type == "piglin" || type == "piglin_brute" || type == "zombified_piglin")
            return {baby ? -0.05 : -0.45};
        if (type == "pillager" || type == "witch" || type == "vindicator" || type == "ravager" ||
            type == "evoker" || type == "illusioner")
            return {-0.45};

        return {};
    }

    std::array<float, 2> PaddleAngles(float phase, float partialTick, bool right) {
        constexpr float step = 0.3926991f;
        const float previous = phase - step;
        const float time = phase == 0 ? 0 : previous + (phase - previous) * std::clamp(partialTick, 0.f, 1.f);
        const float pitch =
            -1.0471976f + (-0.2617994f + 1.0471976f) * ((java189::JavaSin(-time) + 1.f) / 2.f);
        const float yaw = -0.7853982f + 1.5707964f * ((java189::JavaSin(1.f - time) + 1.f) / 2.f);
        return {pitch, right ? 3.1415927f - yaw : yaw};
    }

    std::array<double, 3> BoatSeat(float yaw, bool chest, bool bamboo, bool multiple, bool driver,
                                   Passenger rider) {
        float distance = multiple ? (driver ? 0.2f : -0.6f) : (chest ? 0.15f : 0.0f);
        if (multiple && rider.animal)
            distance += 0.2f;

        const float angle = -yaw * 0.017453292f - 1.5707964f;
        const float height =
            rider.shulker ? 0.1875f : static_cast<float>((bamboo ? 0.25 : -0.1) + rider.offset);
        return {double(distance) * java189::JavaCos(angle), height,
                -double(distance) * java189::JavaSin(angle)};
    }

    float BoatRiderYaw(float riderYaw, float boatYaw) {
        float difference = std::fmod(riderYaw - boatYaw, 360.f);
        if (difference >= 180.f)
            difference -= 360.f;

        if (difference < -180.f)
            difference += 360.f;

        return riderYaw + std::clamp(difference, -105.f, 105.f) - difference;
    }

    namespace {
        constexpr double boatRadius = 1.375 / 2;
        constexpr float boatHeight = 0.5625f;

        struct BoatContact {
            BoatMedium medium = BoatMedium::Air;
            double surface = 0;
            float friction = 0;
        };

        Box BoatHull(const State& boat) {
            return {boat.x - boatRadius, boat.y,
                    boat.z - boatRadius, boat.x + boatRadius,
                    boat.y + boatHeight, boat.z + boatRadius};
        }

        float WaterHeight(const World& world, const BlockShape& block, int x, int y, int z) {
            if (block.fluid != 1)
                return 0;

            return world.Query(x, y + 1, z).fluid == 1 ? 1.f : block.fluidLevel;
        }

        BoatContact BoatWater(const World& world, const Box& hull, bool top) {
            const double level = top ? hull.y1 : hull.y0;
            const double limit = level + 0.001;
            BoatContact contact;
            contact.surface = level;

            for (int x = java189::Floor(hull.x0); x < std::ceil(hull.x1); ++x) {
                for (int y = java189::Floor(level); y < std::ceil(limit); ++y) {
                    for (int z = java189::Floor(hull.z0); z < std::ceil(hull.z1); ++z) {
                        const auto block = world.Query(x, y, z);
                        if (block.fluid != 1)
                            continue;

                        // The client adds the cell coordinate in single precision.
                        const float water = float(y) + WaterHeight(world, block, x, y, z);
                        if (top) {
                            if (water <= limit)
                                continue;

                            if (block.fluidDepth != 0)
                                return {BoatMedium::Flowing, hull.y1};

                            contact.medium = BoatMedium::Submerged;
                        } else if (water > contact.surface) {
                            contact.medium = BoatMedium::Water;
                            contact.surface = water;
                        }
                    }
                }
            }

            return contact;
        }

        BoatContact SenseBoat(const World& world, const Box& hull) {
            const auto upper = BoatWater(world, hull, true);
            if (upper.medium != BoatMedium::Air)
                return upper;

            const auto lower = BoatWater(world, hull, false);
            if (lower.medium != BoatMedium::Air)
                return lower;

            const Box floor{hull.x0, hull.y0 - 0.001, hull.z0, hull.x1, hull.y0, hull.z1};
            float friction = 0;
            int contacts = 0;
            for (int x = java189::Floor(floor.x0) - 1; x <= std::ceil(floor.x1); ++x) {
                for (int z = java189::Floor(floor.z0) - 1; z <= std::ceil(floor.z1); ++z) {
                    for (int y = java189::Floor(floor.y0) - 1; y <= std::ceil(floor.y1); ++y) {
                        const auto block = world.Query(x, y, z);
                        if (block.javaLilyPad)
                            continue;

                        for (const auto& box : block.boxes) {
                            if (java189::Intersects(floor, box.Offset(x, y, z))) {
                                friction += block.friction;
                                ++contacts;
                                break;
                            }
                        }
                    }
                }
            }

            if (contacts && friction > 0)
                return {BoatMedium::Land, 0, friction / contacts};

            return {};
        }

        float EntrySurface(const World& world, const Box& hull, double previousVerticalSpeed) {
            const int end = static_cast<int>(std::ceil(hull.y1 - previousVerticalSpeed));
            for (int y = java189::Floor(hull.y1); y < end; ++y) {
                float height = 0;
                for (int x = java189::Floor(hull.x0); x < std::ceil(hull.x1) && height < 1.f; ++x) {
                    for (int z = java189::Floor(hull.z0); z < std::ceil(hull.z1); ++z) {
                        const auto block = world.Query(x, y, z);
                        height = std::max(height, WaterHeight(world, block, x, y, z));
                        if (height == 1.f)
                            break;
                    }
                }

                if (height < 1.f)
                    return float(y) + height;
            }

            return float(end + 1);
        }

        void FloatBoat(State& boat, BoatMotion& motion, const BoatContact& contact, bool noGravity) {
            float drag = 0.9f;
            double gravity = noGravity ? 0.0 : -0.04f;
            double buoyancy = 0;

            switch (contact.medium) {
            case BoatMedium::Water:
                buoyancy = (contact.surface - boat.y) / boatHeight;
                break;
            case BoatMedium::Flowing:
                gravity = -0.0007;
                break;
            case BoatMedium::Submerged:
                drag = 0.45f;
                buoyancy = 0.01f;
                break;
            case BoatMedium::Land:
                drag = contact.friction;
                break;
            case BoatMedium::Air:
            case BoatMedium::Unknown:
                break;
            }

            boat.vx *= drag;
            boat.vz *= drag;
            boat.vy += gravity;
            motion.turn *= drag;
            if (buoyancy > 0)
                boat.vy = (boat.vy + buoyancy * 0.06153846016296973) * 0.75;
        }

        void Row(State& boat, BoatMotion& motion, const BoatControls& input) {
            if (input.left)
                motion.turn -= 1.f;

            if (input.right)
                motion.turn += 1.f;

            boat.yaw += motion.turn;

            float thrust = 0;
            if (input.left != input.right && !input.forward && !input.back)
                thrust += 0.005f;

            if (input.forward)
                thrust += 0.04f;

            if (input.back)
                thrust -= 0.005f;

            boat.vx += java189::JavaSin(-boat.yaw * 0.017453292f) * thrust;
            boat.vz += java189::JavaCos(boat.yaw * 0.017453292f) * thrust;
        }
    }

    std::array<bool, 2> BoatControls::Paddles() const {
        return {forward || (right && !left), forward || (left && !right)};
    }

    void TickBoat(State& boat, BoatMotion& motion, const World& world, const BoatControls& input) {
        boat.box = BoatHull(boat);
        boat.hasBox = true;
        const auto contact = SenseBoat(world, boat.box);
        const auto previous = motion.medium;
        motion.medium = contact.medium;

        FluidContact(boat, world, 1, 0.014, true);
        if (previous == BoatMedium::Air && contact.medium != BoatMedium::Air &&
            contact.medium != BoatMedium::Land) {
            const float surface = EntrySurface(world, boat.box, motion.previousVerticalSpeed);
            boat.y = double(surface - boatHeight) + 0.101;
            boat.vy = 0;
            boat.box = BoatHull(boat);
            motion.medium = BoatMedium::Water;
        } else {
            FloatBoat(boat, motion, contact, input.noGravity);
        }

        Row(boat, motion, input);
        motion.previousVerticalSpeed = boat.vy;

        const auto travel = Sweep(world, boat.box, boat.vx, boat.vy, boat.vz);
        if (HorizontalDistanceSquared(travel) + travel.y * travel.y > 1e-7) {
            boat.x += travel.x;
            boat.y += travel.y;
            boat.z += travel.z;
            boat.box = BoatHull(boat);
        }

        boat.onGround = boat.vy < 0 && boat.vy != travel.y;
        if (std::abs(boat.vx - travel.x) >= 1e-5f)
            boat.vx = 0;

        if (boat.vy != travel.y)
            boat.vy = 0;

        if (std::abs(boat.vz - travel.z) >= 1e-5f)
            boat.vz = 0;
    }

    AttackResult PredictAttack(const State& state, const AttackInput& input, std::string_view target) {
        // Most living targets report an unsuccessful hit on the client. A remote
        // player explicitly accepts it. Hanging entities consume the interaction
        // before the ordinary attack path runs.
        constexpr std::string_view objects[] = {
            "minecraft:boat",
            "minecraft:chest_boat",
            "minecraft:minecart",
            "minecraft:chest_minecart",
            "minecraft:command_block_minecart",
            "minecraft:furnace_minecart",
            "minecraft:hopper_minecart",
            "minecraft:spawner_minecart",
            "minecraft:tnt_minecart",
            "minecraft:end_crystal",
            "minecraft:fireball",
            "minecraft:shulker_bullet",
        };

        const bool player = target == "minecraft:player";
        if (!player && std::ranges::find(objects, target) == std::end(objects))
            return {};

        AttackResult result;
        result.accepted = true;
        result.knockback = input.knockback + int(input.sprinting && input.charged);
        if (!input.charged || input.sprinting)
            return result;

        result.critical = player && state.fallDistance > 0 && !state.onGround && !state.onClimbable &&
                          !state.inWater && !input.blind && !input.riding;
        const float walked = state.javaWalkDistance - state.javaPreviousWalkDistance;
        result.sweep = input.sword && state.onGround && walked < input.speed;
        return result;
    }

    Velocity LivingKnockback(Velocity motion, bool onGround, double resistance, double strength, double x,
                             double z) {
        strength *= 1.0 - resistance;
        if (strength <= 0)
            return motion;

        const double length = std::sqrt(x * x + z * z);
        const double dx = length < 1e-4 ? 0 : x / length;
        const double dz = length < 1e-4 ? 0 : z / length;
        motion[0] = motion[0] / 2 - dx * strength;
        motion[2] = motion[2] / 2 - dz * strength;
        if (onGround)
            motion[1] = std::min(0.4, motion[1] / 2 + strength);

        return motion;
    }

    Velocity ObjectKnockback(Velocity motion, int level, float yaw) {
        const float angle = yaw * 0.017453292f;
        motion[0] -= java189::JavaSin(angle) * level * 0.5f;
        motion[1] += 0.1;
        motion[2] += java189::JavaCos(angle) * level * 0.5f;
        return motion;
    }

    bool WithinSweep(const State& player, const Box& primary, const Box& candidate) {
        const Box reach{primary.x0 - 1, primary.y0 - 0.25, primary.z0 - 1,
                        primary.x1 + 1, primary.y1 + 0.25, primary.z1 + 1};
        if (!java189::Intersects(reach, candidate))
            return false;

        const double dx = (candidate.x0 + candidate.x1) / 2 - player.x;
        const double dy = candidate.y0 - player.y;
        const double dz = (candidate.z0 + candidate.z1) / 2 - player.z;
        return dx * dx + dy * dy + dz * dz < 9;
    }

    float AttackStrength(uint64_t ticks, double speed, float partial) {
        if (speed <= 0.0)
            return 0.0f;

        const float delay = static_cast<float>(1.0 / speed * 20.0);
        return std::clamp((static_cast<float>(ticks) + partial) / delay, 0.0f, 1.0f);
    }

    void Tick(State& state, const java189::Controls& controls, const TravelInput& input,
              const World& source) {
        state.javaPreviousWalkDistance = state.javaWalkDistance;
        const PlayerWorld world(source, state, controls.sneak, input);
        const bool flying = controls.flying || controls.noClip;
        const auto feet =
            world.Query(java189::Floor(state.x), java189::Floor(state.y), java189::Floor(state.z));
        const double waterDepth = flying ? 0 : FluidContact(state, world, 1, 0.014);
        const double lavaStrength = input.ultraWarm ? 0.007 : 0.0023333333333333335;
        const double lavaDepth = flying ? 0 : FluidContact(state, world, 2, lavaStrength);
        const bool water = waterDepth > 0;
        state.inWater = water;
        state.inLava = lavaDepth > 0;
        state.onClimbable = !controls.noClip && feet.climbable;
        state.spinAttack = false;

        if (std::abs(state.vx) < 0.003)
            state.vx = 0;
        if (std::abs(state.vy) < 0.003)
            state.vy = 0;
        if (std::abs(state.vz) < 0.003)
            state.vz = 0;

        if (water && controls.sneak)
            state.vy -= 0.04f;

        if (water || state.inLava) {
            if (controls.jump && (!state.onGround || std::max(waterDepth, lavaDepth) > 0.4))
                state.vy += 0.04f;
            else
                Jump(state, controls, Support(state, world));
        }

        const bool glide = input.glide && !water && !state.inLava && !flying && !state.onGround;
        const bool slow = input.slowFalling && state.vy <= 0;
        const double gravity = slow ? 0.01 : 0.08;

        if (slow)
            state.fallDistance = 0;

        const auto movement = MovementInput(state, world, controls, input);
        if (!controls.noClip)
            PushOutOfBlocks(state, world);
        const bool startSwimming = feet.fluid == 1 && Underwater(state, world);
        state.swimming = water && controls.sprint && (state.swimming || startSwimming);
        state.gliding = glide;

        if (glide)
            Glide(state, world, input.pitch, gravity);
        else if (water)
            Swim(state, movement, input, world, gravity);
        else if (flying)
            Fly(state, movement, world);
        else if (state.inLava)
            Lava(state, movement, world, lavaDepth, gravity);
        else
            Travel(state, movement, input, world, gravity);

        UpdatePose(state, world, controls);
        state.crawling = state.collisionHeight == 0.6f && !state.gliding && !state.swimming;
    }
}
