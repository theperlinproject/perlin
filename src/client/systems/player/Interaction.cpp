#include "client/systems/player/Interaction.hpp"
#include "client/systems/actor/EntityMotion.hpp"
#include "world/movement/java/1.8.9/Aim.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string_view>
#include <tuple>

namespace perlin {
    using targeting::RayBox;

    glm::vec3 EntityClickPoint(const glm::dvec3& eye, const glm::dvec3& dir, const glm::dvec3& feet,
                               double halfWidth, double height, const glm::dvec3& fallback) {
        const double pad = targeting::PickRadius;
        const glm::dvec3 lo(feet.x - halfWidth - pad, feet.y - pad, feet.z - halfWidth - pad);
        const glm::dvec3 hi(feet.x + halfWidth + pad, feet.y + height + pad, feet.z + halfWidth + pad);
        glm::dvec3 point = fallback;
        double t;
        int face;
        const double length = glm::length(dir);
        if (length > 1e-9 && RayBox(eye, dir / length, lo, hi, 64.0, t, face))
            point = eye + dir / length * t;
        return glm::vec3(glm::clamp(point, lo, hi));
    }

    FluidAim FluidAimFor(const std::string& held) {
        std::string_view n = held;
        if (n.starts_with("minecraft:"))
            n.remove_prefix(10);
        if (n == "bucket")
            return FluidAim::Sources;
        if (n == "glass_bottle" || n == "waterlily" || n == "lily_pad" || n == "frog_spawn" ||
            n.ends_with("_boat") || n.ends_with("_raft") || n == "boat")
            return FluidAim::Water;
        return FluidAim::None;
    }

    namespace {
        AimHit aim189(const LevelCollision& world, const Level& level,
                      const std::vector<entity::Entity>& entities,
                      const std::function<glm::vec2(const entity::Entity&)>& bounds, const glm::dvec3& eye,
                      const glm::dvec3& look, double reach, double entityReach,
                      const session::PickRules& rules, const EntityOrder& order,
                      const EntityFilter& ignored) {
            using namespace physics::java189;
            static thread_local std::vector<physics::Box> boxes;
            const auto trace = TraceBlocks(
                eye, eye + look * reach,
                [&](const glm::ivec3& cell) -> const std::vector<physics::Box>& {
                    level.JavaAimedBounds().remember(
                        level.GetJavaBlock(cell.x, cell.y, cell.z).value_or(0), [&](int dx, int dz) {
                            return level.GetJavaBlock(cell.x + dx, cell.y, cell.z + dz).value_or(0);
                        });
                    world.Selection(cell.x, cell.y, cell.z, boxes);
                    return boxes;
                },
                [&](const glm::ivec3& cell) {
                    const int id = level.GetJavaBlock(cell.x, cell.y, cell.z).value_or(0) >> 4;
                    constexpr int fire = 51, firstLiquid = 8, lastLiquid = 11;
                    return id == 0 || id == fire || (id >= firstLiquid && id <= lastLiquid);
                });
            AimHit best;
            best.distance = reach;
            if (trace.hit) {
                const auto& hit = *trace.hit;
                const glm::dvec3 base(hit.cell);
                best.kind = AimHit::Kind::Block;
                best.bx = hit.cell.x;
                best.by = hit.cell.y;
                best.bz = hit.cell.z;
                best.face = hit.face;
                best.point = hit.point;
                best.distance = AimDistance(eye, hit.point);
                world.Selection(hit.cell.x, hit.cell.y, hit.cell.z, boxes);
                for (const physics::Box& x : boxes)
                    best.shape.emplace_back(base + glm::dvec3(x.x0, x.y0, x.z0),
                                            base + glm::dvec3(x.x1, x.y1, x.z1));
                std::tie(best.boxLo, best.boxHi) = best.shape.front();
            }
            // An entity up to the reach of the blocks hides what is behind it, even if it is out of its own.
            const double search = std::max(reach, entityReach);
            const double blocked = trace.hit      ? best.distance
                                   : trace.passed ? AimDistance(eye, *trace.passed)
                                                  : search;
            std::vector<const entity::Entity*> candidates;
            for (const entity::Entity& e : entities) {
                const glm::dvec3 d = e.pos - eye;
                const double range = search + 8.0;
                if (!e.isSelf && !e.isItem && !e.localOnly && !e.NoBox() && !e.spectator &&
                    glm::dot(d, d) <= range * range && rules.entityMargin(e.type) && !(ignored && ignored(e)))
                    candidates.push_back(&e);
            }
            if (order)
                std::ranges::stable_sort(candidates, [&](const auto* a, const auto* b) {
                    return order(*a, *b);
                });
            std::vector<AimTarget> targets;
            for (const auto* e : candidates) {
                const glm::vec2 size = bounds(*e);
                const double half = size.x * 0.5;
                targets.push_back({physics::Box{e->pos.x - half, e->pos.y, e->pos.z - half, e->pos.x + half,
                                                e->pos.y + size.y, e->pos.z + half}
                                       .Inflate(*rules.entityMargin(e->type))});
            }
            const auto picked = PickEntity(eye, eye + look * search, blocked, targets);
            if (!picked)
                return best;
            const double distance = AimDistance(eye, picked->point);
            if (search > entityReach && distance > entityReach)
                return AimHit{};
            const auto& box = targets[picked->index].box;
            const glm::dvec3 border(*rules.entityMargin(candidates[picked->index]->type));
            AimHit hit;
            hit.kind = AimHit::Kind::Entity;
            hit.entity = candidates[picked->index]->runtimeId;
            hit.distance = distance;
            hit.point = picked->point;
            hit.boxLo = glm::dvec3(box.x0, box.y0, box.z0) + border;
            hit.boxHi = glm::dvec3(box.x1, box.y1, box.z1) - border;
            hit.shape.emplace_back(hit.boxLo, hit.boxHi);
            return hit;
        }
    }

    AimHit Raycast(const Level& level, const BlockLibrary* blocks,
                   const std::vector<entity::Entity>& entities,
                   const std::function<glm::vec2(const entity::Entity&)>& bounds, const glm::dvec3& eye,
                   const glm::dvec3& dirIn, double reach, double entityReach, FluidAim fluids,
                   const session::PickRules& rules, double actorPartialTick, const EntityOrder& entityOrder,
                   const EntityFilter& ignored) {
        AimHit best;
        best.distance = rules.farEntityCoversBlock ? std::max(reach, entityReach) : reach;
        const double len = glm::length(dirIn);
        if (len < 1e-9)
            return best;
        const glm::dvec3 dir = dirIn / len;

        const LevelCollision world(level, blocks);
        if (rules.traces189)
            return aim189(world, level, entities, bounds, eye, dirIn, reach,
                          entityReach >= 0.0 ? entityReach : reach, rules, entityOrder, ignored);
        glm::ivec3 cell(static_cast<int>(std::floor(eye.x)), static_cast<int>(std::floor(eye.y)),
                        static_cast<int>(std::floor(eye.z)));
        glm::ivec3 step(dir.x > 0 ? 1 : -1, dir.y > 0 ? 1 : -1, dir.z > 0 ? 1 : -1);
        glm::dvec3 tMax, tDelta;
        for (int a = 0; a < 3; a++) {
            if (std::fabs(dir[a]) < 1e-12) {
                tMax[a] = std::numeric_limits<double>::infinity();
                tDelta[a] = std::numeric_limits<double>::infinity();
            } else {
                const double next = step[a] > 0 ? std::floor(eye[a]) + 1.0 : std::floor(eye[a]);
                tMax[a] = (next - eye[a]) / dir[a];
                tDelta[a] = std::fabs(1.0 / dir[a]);
            }
        }
        static thread_local std::vector<physics::Box> selectionScratch;
        double traveled = 0;
        for (int i = 0; i < 64 && traveled <= reach; i++) {
            std::vector<physics::Box>& boxes = selectionScratch;
            bool targetable = world.Selection(cell.x, cell.y, cell.z, boxes);
            const auto solids = boxes.size();
            if (fluids != FluidAim::None) {
                const physics::BlockShape shape = world.Query(cell.x, cell.y, cell.z);
                const bool hit = shape.fluid != 0 &&
                                 (fluids == FluidAim::Water ? shape.fluid == 1 : shape.fluidDepth == 0);
                if (hit) {
                    const bool covered = world.Query(cell.x, cell.y + 1, cell.z).fluid == shape.fluid;
                    boxes.push_back({0, 0, 0, 1, covered ? 1.0f : shape.fluidLevel, 1});
                    targetable = true;
                }
            }
            if (targetable) {
                double bestT = std::numeric_limits<double>::infinity();
                int bestFace = 1;
                glm::dvec3 lo(0), hi(0);
                bool fluidHit = false;
                const auto test = [&](const glm::dvec3& l, const glm::dvec3& h, bool fluid) {
                    double t;
                    int f;
                    if (RayBox(eye, dir, l, h, reach, t, f) && t < bestT) {
                        bestT = t;
                        bestFace = f;
                        fluidHit = fluid;
                        lo = l;
                        hi = h;
                    }
                };
                const glm::dvec3 base(cell);
                for (const physics::Box& x : boxes)
                    test(base + glm::dvec3(x.x0, x.y0, x.z0), base + glm::dvec3(x.x1, x.y1, x.z1),
                         &x == &boxes.back() && boxes.size() > solids);
                if (bestT <= reach) {
                    best.kind = AimHit::Kind::Block;
                    best.bx = cell.x;
                    best.by = cell.y;
                    best.bz = cell.z;
                    best.face = bestFace;
                    best.fluidHit = fluidHit;
                    best.distance = bestT;
                    best.point = eye + dir * bestT;
                    best.boxLo = lo;
                    best.boxHi = hi;
                    best.shape.clear();
                    for (const physics::Box& x : boxes)
                        best.shape.emplace_back(base + glm::dvec3(x.x0, x.y0, x.z0),
                                                base + glm::dvec3(x.x1, x.y1, x.z1));
                    break;
                }
            }
            int axis = tMax.x < tMax.y ? (tMax.x < tMax.z ? 0 : 2) : (tMax.y < tMax.z ? 1 : 2);
            traveled = tMax[axis];
            cell[axis] += step[axis];
            tMax[axis] += tDelta[axis];
        }

        for (const entity::Entity& e : entities) {

            if (e.isSelf || e.isItem || e.localOnly || e.NoBox() || e.spectator)
                continue;
            const glm::dvec3 feet = e.InterpolatedPosition(actorPartialTick) -
                                    glm::dvec3(0.0, entity::motion::VehicleHeight(e), 0.0);
            {
                const double maxSearchDistance = (entityReach >= 0.0 ? entityReach : reach) + 6.0;
                const glm::dvec3 d = feet - eye;
                if (d.x * d.x + d.y * d.y + d.z * d.z > maxSearchDistance * maxSearchDistance)
                    continue;
            }
            const auto margin = rules.entityMargin(e.type);
            if (!margin)
                continue;
            const double pad = *margin;
            const glm::vec2 wh = bounds(e);
            const double hw = wh.x * 0.5;
            const glm::dvec3 lo(feet.x - hw - pad, feet.y - pad, feet.z - hw - pad),
                hi(feet.x + hw + pad, feet.y + wh.y + pad, feet.z + hw + pad);
            double t;
            int f;
            const double cap = rules.farEntityCoversBlock ? std::max(reach, entityReach)
                               : entityReach >= 0.0       ? entityReach
                                                          : reach;
            // A boat in hand aims at water, but that must not hide an entity behind the surface.
            const double limit =
                best.kind == AimHit::Kind::Block && best.fluidHit ? cap : std::min(best.distance, cap);
            if (RayBox(eye, dir, lo, hi, limit, t, f) &&
                (best.kind == AimHit::Kind::Entity
                     ? t < best.distance
                     : (rules.entityNeedsLead ? targeting::EntityBeforeLimit(t, limit) : t < limit)) &&
                !(ignored && ignored(e))) {
                best.kind = AimHit::Kind::Entity;
                best.entity = e.runtimeId;
                best.distance = t;
                best.point = eye + dir * t;
                best.face = f;
                best.boxLo = lo + glm::dvec3(pad);
                best.boxHi = hi - glm::dvec3(pad);
                best.shape.clear();
                best.shape.emplace_back(best.boxLo, best.boxHi);
            }
        }
        if (rules.farEntityCoversBlock && best.kind == AimHit::Kind::Entity && entityReach >= 0 &&
            best.distance > entityReach)
            return AimHit{};
        return best;
    }
}
