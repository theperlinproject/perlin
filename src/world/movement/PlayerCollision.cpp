#include "world/movement/PlayerCollision.hpp"
#include <array>
#include "world/movement/PlayerPhysics.hpp"
#include "world/movement/PerlinPhysicsNumerics.hpp"
#include "world/movement/PerlinSineTable.hpp"
#include "world/movement/PerlinWaterDrag.hpp"
#include "world/movement/PerlinGliding.hpp"
#include "world/movement/PerlinRelativeMovement.hpp"
#include "world/movement/PerlinMoveFinalization.hpp"
#include "world/movement/PerlinSupport.hpp"
#include "world/movement/PerlinScaffolding.hpp"
#include "world/movement/PerlinPowderSnow.hpp"
#include "world/movement/PerlinFallDistance.hpp"
#include "world/movement/PerlinWorldCollision.hpp"
#include "world/movement/PerlinBlockGeometry.hpp"
#include "world/movement/PerlinCollisionCache.hpp"
#include "world/movement/PerlinBlockSlowdown.hpp"
#include "world/movement/PerlinSneak.hpp"
#include "world/movement/PerlinInsideQuery.hpp"
#include "world/movement/PerlinJumpRequests.hpp"
#include "world/movement/PerlinHoney.hpp"
#include "world/movement/PerlinFluidState.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <vector>

namespace perlin::physics {
    bds::ScaffoldingCell World::ClimberCell(int x, int y, int z) const {
        using Cell = bds::ScaffoldingCell;
        const auto shape = Query(x, y, z);
        if (shape.scaffoldingStability >= 0)
            return Cell::Scaffold;
        if (shape.powderSnow)
            return Cell::PowderSnow;
        if (shape.fluid == 1)
            return Cell::Water;
        return shape.isAir && shape.Empty() ? Cell::Air : Cell::Other;
    }
    namespace collision {
        namespace {
            constexpr float kFloatEps = 1.1920929e-7f;
            struct ShapeMetadata {
                uint8_t surface;
                bool preserveHorizontalMotion;
                bool hasBlock;
                bds::BlockPosition position;
            };

            void Gather(const World& world, const Box& region, std::vector<Box>& out,
                        std::vector<ShapeMetadata>* metadata = nullptr, const Box* actorBox = nullptr,
                        bool fallThrough = false, float fallDistance = 0, bool canStandOnSnow = false) {
                out.clear();
                if (metadata)
                    metadata->clear();
                const auto nativeRegion = CollisionBox(region);
                bds::CollectUnavailableChunkBarriers(
                    nativeRegion,
                    [&](int32_t x, int32_t z) {
                        return bds::ChunkCollisionState{world.CollisionChunkReady(x, z)};
                    },
                    [&](const bds::CollisionBox& box) {
                        out.push_back({box[0], box[1], box[2], box[3], box[4], box[5]});
                        if (metadata)
                            metadata->push_back({0, true, false, {}});
                    });
                bds::CollectTerrainCells(
                    nativeRegion, world.CollisionHeightLimits(),
                    [&](int32_t x, int32_t z) {
                        return world.CollisionColumnPresent(x, z);
                    },
                    [&](int32_t x, int32_t y, int32_t z) {
                        BlockShape shape = world.CollisionQuery(x, y, z);
                        const bds::BlockPosition position{x, y, z};
                        if (shape.scaffoldingStability >= 0 && actorBox &&
                            bds::ScaffoldingSupports(CollisionBox(*actorBox), position,
                                                     shape.scaffoldingStability, fallThrough)) {
                            shape.boxes.push_back({0, 0, 0, 1, 1, 1});
                        }
                        if (shape.powderSnow && actorBox) {
                            const float height = bds::PowderSnowSupportHeight(
                                static_cast<float>(actorBox->y0), static_cast<float>(y) + 1.0f, fallThrough,
                                fallDistance, canStandOnSnow);
                            if (height > 0)
                                shape.boxes.push_back({0, 0, 0, 1, height, 1});
                        }
                        const auto offset = shape.randomOffset
                                                ? bds::GenerateBlockOffset(*shape.randomOffset, position)
                                                : bds::Float3{};
                        const auto origin = bds::BlockCollisionOrigin(offset, position);
                        for (const auto& local : shape.boxes) {
                            const auto box = bds::TranslateBlockCollisionShape(CollisionBox(local), origin);
                            if (bds::AcceptBlockCollisionShape(box, &nativeRegion)) {
                                out.push_back({box[0], box[1], box[2], box[3], box[4], box[5]});
                                if (metadata)
                                    metadata->push_back({shape.surface, false, true, {x, y, z}});
                            }
                        }
                    },
                    [&](const bds::CollisionBox& box) {
                        out.push_back({box[0], box[1], box[2], box[3], box[4], box[5]});
                        if (metadata)
                            metadata->push_back({0, false, false, {}});
                    });
            }

            template <class Emit>
            void CollectEntityBoxes(const World& world, const bds::CollisionBox& region, Emit&& emit) {
                const auto* entities = world.CollisionEntityBoxes();
                if (!entities)
                    return;
                bds::CollisionBox grown;
                for (int axis = 0; axis < 3; ++axis) {
                    const float low = bds::detail::Round(region[axis] + -0.25f);
                    const float high = bds::detail::Round(region[axis + 3] + 0.25f);
                    grown[axis] = low < high ? low : high;
                    grown[axis + 3] = low > high ? low : high;
                }
                for (const Box& entity : *entities) {
                    const auto box = CollisionBox(entity);
                    if (box[0] < grown[3] && grown[0] < box[3] && box[1] < grown[4] && grown[1] < box[4] &&
                        box[2] < grown[5] && grown[2] < box[5])
                        emit(box);
                }
            }

        }
        bool NoCollision(const World& world, const Box& box, std::vector<Box>& scratch) {
            Gather(world, box, scratch);
            CollectEntityBoxes(world, CollisionBox(box), [&](const bds::CollisionBox& b) {
                scratch.push_back(PhysicsBox(b));
            });
            for (const Box& b : scratch)
                if (b.Intersects(box))
                    return false;
            return true;
        }

        bds::CollisionBox CollisionBox(const Box& box) {
            return {static_cast<float>(box.x0), static_cast<float>(box.y0), static_cast<float>(box.z0),
                    static_cast<float>(box.x1), static_cast<float>(box.y1), static_cast<float>(box.z1)};
        }

        Box PhysicsBox(const bds::CollisionBox& box) {
            return {box[0], box[1], box[2], box[3], box[4], box[5]};
        }

        Motion ResolveMotion(const World& world, const Box& start, const Vec3& velocity, Vec3 storedVelocity,
                             bool wasOnGround, std::vector<Box>& scratch, bds::CollisionVector recoveryLimits,
                             float stepHeight, bool flyingAbility, bool& oneShotStep, bool sneakEdge,
                             bool fallThrough, float fallDistance, bool canStandOnSnow) {
            Motion result;
            const auto search =
                bds::SearchMovement(CollisionBox(start),
                                    {static_cast<float>(velocity.x), static_cast<float>(velocity.y),
                                     static_cast<float>(velocity.z)},
                                    stepHeight);
            std::vector<ShapeMetadata> metadata;
            bds::CollisionCache cache;
            bds::RefreshCollisionCache(cache, search.region, [&](const bds::CollisionBox& region) {
                std::vector<ShapeMetadata> incoming;
                Gather(world, PhysicsBox(region), scratch, &incoming, &start, fallThrough, fallDistance,
                       canStandOnSnow);
                const size_t base = metadata.size();
                metadata.insert(metadata.end(), incoming.begin(), incoming.end());
                std::vector<bds::CollisionRecord> records;
                records.reserve(scratch.size());
                for (size_t i = 0; i < scratch.size(); ++i) {
                    const auto& entry = incoming[i];
                    records.push_back(
                        {CollisionBox(scratch[i]),
                         {entry.hasBlock ? static_cast<uint64_t>(base + i + 1) : 0, entry.position},
                         entry.preserveHorizontalMotion});
                }
                return records;
            });

            CollectEntityBoxes(world, search.region, [&](const bds::CollisionBox& box) {
                cache.shapes.push_back(box);
                cache.blocks.push_back({});
            });
            const auto& shapes = cache.shapes;
            auto requested = search.movement;
            if (sneakEdge) {
                const auto clipped = bds::ClipSneakMovement(CollisionBox(start), stepHeight, requested,
                                                            {static_cast<float>(storedVelocity.x),
                                                             static_cast<float>(storedVelocity.y),
                                                             static_cast<float>(storedVelocity.z)},
                                                            shapes);
                requested = clipped.movement;
                storedVelocity = {clipped.velocity[0], clipped.velocity[1], clipped.velocity[2]};
            }
            result.velocity = storedVelocity;
            result.requested = {requested[0], requested[1], requested[2]};
            const std::array<bds::CollisionVector, 3> moves{
                {{0, requested[1], 0}, {requested[0], 0, 0}, {0, 0, requested[2]}}};
            auto resolved = bds::ResolveMoves(CollisionBox(start), moves, shapes, recoveryLimits);
            result.penetration = resolved.penetration;
            if (bds::ShouldAutoStep(stepHeight, requested, resolved.displacement, wasOnGround, flyingAbility,
                                    oneShotStep))
                result.stepped = bds::TryAutoStep(CollisionBox(start), requested, stepHeight, shapes,
                                                  recoveryLimits, resolved);
            result.box = PhysicsBox(resolved.box);
            const auto support = bds::SelectSupportingShape(resolved.box, shapes);
            if (support.index && cache.blocks[*support.index].block)
                result.supportingSurface = metadata[cache.blocks[*support.index].block - 1].surface;
            result.preserveHorizontalMotion = cache.preserveHorizontalMotion;
            result.resolved = {resolved.displacement[0], resolved.displacement[1], resolved.displacement[2]};
            result.cx = std::fabs(requested[0] - resolved.displacement[0]) > kFloatEps;
            result.cy = std::fabs(requested[1] - resolved.displacement[1]) > kFloatEps;
            result.cz = std::fabs(requested[2] - resolved.displacement[2]) > kFloatEps;
            return result;
        }

        Vec3 FinalizeMotion(State& state, const Motion& motion, const Vec3& velocity) {
            const auto result = bds::FinalizeMove(
                CollisionBox(motion.box), 0.0f, motion.requested,
                {static_cast<float>(motion.resolved.x), static_cast<float>(motion.resolved.y),
                 static_cast<float>(motion.resolved.z)},
                {static_cast<float>(velocity.x), static_cast<float>(velocity.y),
                 static_cast<float>(velocity.z)},
                {state.horizontalCollision, state.verticalCollision, state.onGround, state.collision,
                 state.collidableMobNear, state.horizontalCollisionX, state.horizontalCollisionZ},
                false, motion.preserveHorizontalMotion);
            state.x = result.position.x;
            state.y = result.position.y;
            state.z = result.position.z;
            state.box = motion.box;
            state.hasBox = true;
            state.horizontalCollision = result.flags.horizontalCollision;
            state.horizontalCollisionX = result.flags.horizontalCollisionX;
            state.horizontalCollisionZ = result.flags.horizontalCollisionZ;
            state.verticalCollision = result.flags.verticalCollision;
            state.onGround = result.flags.onGround;
            state.fallDistance = bds::FallDistanceAfterMove(
                state.fallDistance, static_cast<float>(motion.resolved.y), state.onGround, state.inWater);
            state.collision = result.flags.collision;
            state.collidableMobNear = result.flags.collidableMobNear;
            return {result.velocity.x, result.velocity.y, result.velocity.z};
        }

        Vec3 LandingResponse(State& state, Vec3 velocity, uint8_t supportingSurface, bool collided,
                             bool sneaking, std::optional<float>* appliedRestitutionY) {
            bds::Float3 motion{static_cast<float>(velocity.x), static_cast<float>(velocity.y),
                               static_cast<float>(velocity.z)};
            if (collided) {
                const auto surface = supportingSurface == 1   ? bds::LandingSurface::Slime
                                     : supportingSurface == 2 ? bds::LandingSurface::Bed
                                                              : bds::LandingSurface::Ordinary;

                const bds::Float3 pos{static_cast<float>(state.x), static_cast<float>(state.y),
                                      static_cast<float>(state.z)};
                motion = bds::VerticalCollision(motion, pos, surface, sneaking, false, false, true,
                                                state.restitution)
                             .velocity;

                motion.y = 0.0f;
            }
            if (state.restitution) {
                if (appliedRestitutionY)
                    *appliedRestitutionY = state.restitution->y;
                motion = bds::ApplyRestitution(motion, *state.restitution);
                state.restitution.reset();
            }
            return {motion.x, motion.y, motion.z};
        }

    }
    using namespace collision;
    Box Box::Expand(double dx, double dy, double dz) const {
        Box b = *this;
        (dx < 0 ? b.x0 : b.x1) += dx;
        (dy < 0 ? b.y0 : b.y1) += dy;
        (dz < 0 ? b.z0 : b.z1) += dz;
        return b;
    }

    bool Box::Intersects(const Box& o) const {
        return static_cast<float>(x1) > static_cast<float>(o.x0) &&
               static_cast<float>(x0) < static_cast<float>(o.x1) &&
               static_cast<float>(y1) > static_cast<float>(o.y0) &&
               static_cast<float>(y0) < static_cast<float>(o.y1) &&
               static_cast<float>(z1) > static_cast<float>(o.z0) &&
               static_cast<float>(z0) < static_cast<float>(o.z1);
    }

    bool World::InsideRegionReady(const bds::CollisionBox& bounds) const {
        return bds::InsideRegionReady(bounds, false, [&](int32_t x, int32_t z) {
            return bds::ChunkCollisionState{CollisionChunkReady(x, z)};
        });
    }

    bool PoseFits(const State& s, const World& world, double height) {
        thread_local std::vector<Box> scratch;
        auto bounds = CollisionBox(BoundingBox(s, false));
        bounds[4] = bounds[1] + static_cast<float>(height);
        for (int axis = 0; axis < 3; ++axis) {
            bounds[axis] += 0.01f;
            bounds[axis + 3] -= 0.01f;
            if (bounds[axis] > bounds[axis + 3])
                bounds[axis] = bounds[axis + 3] = (bounds[axis] + bounds[axis + 3]) * 0.5f;
        }
        const Box box{bounds[0], bounds[1], bounds[2], bounds[3], bounds[4], bounds[5]};
        return NoCollision(world, box, scratch);
    }

    BoxMove MoveBox(const World& world, const Box& start, float dx, float dy, float dz, bool wasOnGround,
                    bds::RecoveryState& recovery) {
        std::vector<Box> scratch;
        bool oneShotStep = false;
        const Vec3 request{dx, dy, dz};
        const Motion m = ResolveMotion(world, start, request, request, wasOnGround, scratch,
                                       bds::RecoveryLimits(recovery), 0.0f, false, oneShotStep);
        bds::UpdateRecovery(recovery, m.penetration >= 1.0e-6f, false);
        bds::MovementFlags flags;
        flags.onGround = wasOnGround;
        const auto result =
            bds::FinalizeMove(CollisionBox(m.box), 0.0f, m.requested,
                              {static_cast<float>(m.resolved.x), static_cast<float>(m.resolved.y),
                               static_cast<float>(m.resolved.z)},
                              {dx, dy, dz}, flags, false, m.preserveHorizontalMotion);
        BoxMove out;
        out.x = result.position.x;
        out.y = result.position.y;
        out.z = result.position.z;
        out.vx = result.velocity.x;
        out.vy = result.velocity.y;
        out.vz = result.velocity.z;

        if (result.flags.verticalCollision)
            out.vy = 0.0f;
        out.onGround = result.flags.onGround;
        out.horizontalCollision = result.flags.horizontalCollision;
        out.verticalCollision = result.flags.verticalCollision;
        return out;
    }
}
