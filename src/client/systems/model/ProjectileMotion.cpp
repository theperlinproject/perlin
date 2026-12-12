#include "client/systems/model/ProjectileMotion.hpp"
#include "client/systems/model/RayBox.hpp"
#include "world/movement/PerlinFluidState.hpp"
#include "world/movement/PlayerPhysics.hpp"

#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <limits>

namespace perlin::entity::motion {
    std::optional<ProjectileProfile> Profile(std::string_view type, bool javaEdition) {
        using P = ProjectileProfile;
        if (javaEdition) {
            // Java 1.8 uses EntityArrow and EntityThrowable's distinct drag.
            // Fireballs need their own acceleration vector; use existing server corrections for those.
            if (type == "minecraft:arrow")
                return P{0.05f, 0.99f, 0.6f};
            if (type == "minecraft:snowball" || type == "minecraft:egg" || type == "minecraft:ender_pearl")
                return P{0.03f, 0.99f, 0.8f};
            if (type == "minecraft:splash_potion")
                return P{0.05f, 0.99f, 0.8f};
            if (type == "minecraft:xp_bottle")
                return P{0.07f, 0.99f, 0.8f};
        }
        if (type == "minecraft:arrow" || type == "minecraft:splash_potion" ||
            type == "minecraft:lingering_potion" || type == "minecraft:xp_bottle")
            return P{0.05, 0.99, 0.6};
        if (type == "minecraft:thrown_trident")
            return P{0.10, 0.99, 0.99, 0.25f, 0.35f};
        if (type == "minecraft:snowball" || type == "minecraft:egg")
            return P{0.03, 0.99, 0.6};
        if (type == "minecraft:ender_pearl")
            return P{0.025, 1.0, 1.0};
        if (type == "minecraft:llama_spit")
            return P{0.06, 1.0, 0.6, 0.31f, 0.31f};
        // A guided bullet follows server motion updates between turns.
        if (type == "minecraft:shulker_bullet")
            return P{0.0, 1.0, 1.0, 0.625f, 0.625f};
        if (type == "minecraft:wind_charge_projectile" || type == "minecraft:breeze_wind_charge_projectile")
            return P{0.0, 1.0, 1.0, 0.3125f, 0.3125f};
        if (type == "minecraft:wither_skull" || type == "minecraft:wither_skull_dangerous")
            return P{0.0, 1.0, 1.0, 0.15f, 0.15f};
        if (type == "minecraft:fireball")
            return P{0.0, 1.0, 1.0, 1.0f, 1.0f};
        if (type == "minecraft:small_fireball")
            return P{0.0, 1.0, 1.0, 0.31f, 0.31f};
        if (type == "minecraft:dragon_fireball")
            return P{0.0, 1.0, javaEdition ? 1.0 : 0.6, 0.31f, 0.31f};
        return std::nullopt;
    }

    glm::dvec3 AdvanceVelocity(glm::dvec3 velocity, ProjectileProfile profile, bool water, bool javaEdition) {
        const double drag = water ? profile.liquidDrag : profile.airDrag;
        if (javaEdition) {
            velocity *= drag;
            velocity.y -= profile.gravity;
            return velocity;
        }
        // Bedrock stores the scaled velocity before subtracting gravity.
        glm::vec3 next = glm::vec3(velocity) * static_cast<float>(drag);
        next.y = physics::bds::detail::Round(next.y) - static_cast<float>(profile.gravity);
        return next;
    }

    // Recover the velocity at the latest sample by inverting the per-tick recurrence.
    // Bit zero describes the first step after the previous wire position.
    glm::dvec3 EndVelocity(glm::dvec3 displacement, int ticks, ProjectileProfile profile,
                           uint32_t waterTicks) {
        ticks = std::clamp(ticks, 1, kMaxPredictionTicks);
        double weight = 1.0, grav = 0.0, sumWeight = 0.0, sumGrav = 0.0;
        for (int i = 0; i < ticks; ++i) {
            const double drag = (waterTicks & (1u << i)) ? profile.liquidDrag : profile.airDrag;
            sumWeight += weight;
            sumGrav += grav;
            weight *= drag;
            grav = grav * drag - profile.gravity;
        }
        displacement.y -= sumGrav;
        glm::dvec3 v = displacement * (weight / sumWeight);
        v.y += grav;
        return v;
    }

    glm::mat4 OrientModel(glm::mat4 model, std::string_view type, float pitch, float scale,
                          bool javaEdition) {
        // The entity pass has already mirrored Z. The Bedrock arrow points
        // down local -Z and pitches through its pack animation. The trident
        // points up local +Y and has no flight animation.
        if (type == "minecraft:arrow" && javaEdition)
            return glm::rotate(model, glm::radians(180.0f), glm::vec3(0, 1, 0));
        if (type == "minecraft:thrown_trident") {
            const float angle = javaEdition ? 90.0f + pitch : -90.0f - pitch;
            model = glm::rotate(model, glm::radians(angle), glm::vec3(1, 0, 0));
            model = glm::translate(model, glm::vec3(0.0f, -12.0f / 16.0f * scale, 0.0f));
        }
        return model;
    }

    bool Terrain::Ready(glm::dvec3 from, glm::dvec3 to, double halfWidth) const {
        for (int i = 0; i < 3; ++i) {
            constexpr int limit = std::numeric_limits<int>::max() - 512;
            if (!(std::abs(from[i]) < limit && std::abs(to[i]) < limit))
                return false;
        }
        if (!columnReady)
            return true;
        const auto first = glm::ivec3(glm::floor((glm::min(from, to) - halfWidth) / 16.0));
        const auto last = glm::ivec3(glm::floor((glm::max(from, to) + halfWidth) / 16.0));
        for (int x = first.x; x <= last.x; ++x)
            for (int z = first.z; z <= last.z; ++z)
                if (!columnReady(x, z))
                    return false;
        return true;
    }

    bool Terrain::InWater(glm::dvec3 pos, double halfWidth, double height) const {
        if (!query)
            return false;
        const glm::vec3 lo = pos - glm::dvec3(halfWidth, 0, halfWidth);
        const glm::vec3 hi = pos + glm::dvec3(halfWidth, height, halfWidth);
        const auto bounds = physics::bds::MakeLiquidQueryBounds({lo.x, lo.y, lo.z, hi.x, hi.y, hi.z});
        const auto touches = [&](const physics::bds::CollisionBox& box, uint32_t material) {
            return physics::bds::CollectLiquidCells(
                box, material, false,
                [&](physics::bds::BlockPosition cell) {
                    const auto fluid = query(cell[0], cell[1], cell[2]).fluid;
                    return physics::bds::SelectFluidMaterial(fluid == 1, fluid == 2);
                },
                [](physics::bds::BlockPosition, uint8_t) {});
        };
        return touches(bounds.water, 5) && !touches(bounds.lava, 6);
    }

    std::optional<double> Terrain::Trace(glm::dvec3 from, glm::dvec3 delta) const {
        // Bound the broad phase for diagonal shots. Test the complete segment
        // against each candidate, including the cell below tall fences/walls.
        const double length = std::max({std::abs(delta.x), std::abs(delta.y), std::abs(delta.z)});
        if (!query || length == 0)
            return std::nullopt;
        const int steps = std::max(1, static_cast<int>(std::ceil(length)));
        std::optional<double> hit;
        glm::dvec3 a = from;
        for (int i = 1; i <= steps; ++i) {
            const glm::dvec3 b = from + delta * (static_cast<double>(i) / steps);
            auto lo = glm::ivec3(glm::floor(glm::min(a, b)));
            // Include the block touched exactly at its positive face.
            for (int axis : {0, 2})
                if (delta[axis] < 0 && b[axis] == lo[axis])
                    --lo[axis];
            const auto hi = glm::ivec3(glm::floor(glm::max(a, b)));
            for (int x = lo.x; x <= hi.x; ++x)
                for (int z = lo.z; z <= hi.z; ++z)
                    for (int y = lo.y - 1; y <= hi.y; ++y) {
                        const auto shape = query(x, y, z);
                        const auto offset = shape.OffsetAt(x, y, z);
                        const auto base = glm::dvec3(x, y, z) + glm::dvec3(offset.x, offset.y, offset.z);
                        for (const auto& box : shape.boxes) {
                            const auto min = base + glm::dvec3(box.x0, box.y0, box.z0);
                            const auto max = base + glm::dvec3(box.x1, box.y1, box.z1);
                            // A ray leaving or travelling along a face must not stick there.
                            if ((from.x <= min.x && delta.x <= 0) || (from.x >= max.x && delta.x >= 0) ||
                                (from.y <= min.y && delta.y <= 0) || (from.y >= max.y && delta.y >= 0) ||
                                (from.z <= min.z && delta.z <= 0) || (from.z >= max.z && delta.z >= 0))
                                continue;
                            double t;
                            int face;
                            if (targeting::RayBox(from, delta, min, max, hit.value_or(1.0), t, face))
                                hit = t;
                        }
                    }
            if (hit && *hit <= static_cast<double>(i) / steps)
                break;
            a = b;
        }
        return hit;
    }

    // Bound step length even for exceptionally fast updates; inspect the entire
    // path and refine the first contact. Caller supplies the appropriate shape.
    double SweepFraction(const glm::dvec3& from, const glm::dvec3& delta, const Blocked& blocked) {
        const double length = std::max({std::abs(delta.x), std::abs(delta.y), std::abs(delta.z)});
        const int steps = static_cast<int>(std::clamp(std::ceil(length / 0.0625), 1.0, 512.0));
        double previous = 0;
        for (int i = 1; i <= steps; ++i) {
            const double t = static_cast<double>(i) / steps;
            if (blocked(from + delta * t)) {
                double lo = previous, hi = t;
                for (int j = 0; j < 12; ++j) {
                    const double mid = (lo + hi) * 0.5;
                    (blocked(from + delta * mid) ? hi : lo) = mid;
                }
                // Keep contact on the free side even if the caller fuses the multiply-add.
                return std::nextafter(lo, 0.0);
            }
            previous = t;
        }
        return 1.0;
    }

    // Resolve a late/quantized ground sample against the actual collision surface.
    // Search upward in small increments so a ceiling cannot hide the first free interval.
    bool ResolveSupportOverlap(glm::dvec3& pos, const Blocked& blocked) {
        if (!blocked(pos))
            return true;
        const glm::dvec3 start = pos;
        // A 0.98-high TNT can fit in a one-block gap with only 0.02 to spare.
        constexpr int subdivisions = 64;
        for (int step = 1; step <= subdivisions; ++step) {
            glm::dvec3 candidate = start;
            candidate.y += step / static_cast<double>(subdivisions);
            if (blocked(candidate))
                continue;
            double lo = (step - 1) / static_cast<double>(subdivisions),
                   hi = step / static_cast<double>(subdivisions);
            for (int i = 0; i < 14; ++i) {
                glm::dvec3 probe = start;
                const double mid = (lo + hi) * 0.5;
                probe.y += mid;
                (blocked(probe) ? lo : hi) = mid;
            }
            pos.y = start.y + hi;
            return true;
        }
        return false;
    }

    float BlockCentreAboveFeet(float scale) {
        return scale * 0.5f;
    }
}
