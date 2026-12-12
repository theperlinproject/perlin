#pragma once

#include <algorithm>
#include <cmath>
#include <optional>
#include <string_view>

namespace perlin::entity::motion {
    // Client-side visual prediction, not authoritative hit or damage logic.
    // Vanilla Bedrock behavior definitions: Mojang/bedrock-samples,
    // behavior_pack/entities/{arrow,thrown_trident,ender_pearl,xp_bottle,...}.json.
    // Guided or returning projectiles use frequent server motion corrections.
    struct ProjectileProfile {
        double gravity, airDrag, liquidDrag;
        bool guided = false;
    };
    inline std::optional<ProjectileProfile> Profile(std::string_view type, bool javaEdition = false) {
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
            return P{0.10, 0.99, 0.99};
        if (type == "minecraft:snowball" || type == "minecraft:egg")
            return P{0.03, 0.99, 0.6};
        if (type == "minecraft:ender_pearl")
            return P{0.025, 1.0, 1.0};
        if (type == "minecraft:llama_spit")
            return P{0.06, 1.0, 0.6};
        if (type == "minecraft:shulker_bullet")
            return P{0.0, 1.0, 1.0, true};
        if (type == "minecraft:wind_charge_projectile" || type == "minecraft:breeze_wind_charge_projectile" ||
            type == "minecraft:fireball" || type == "minecraft:small_fireball" ||
            type == "minecraft:dragon_fireball" || type == "minecraft:wither_skull" ||
            type == "minecraft:wither_skull_dangerous")
            return P{0.0, 1.0, 1.0};
        return std::nullopt;
    }
    inline constexpr int kMaxPredictionTicks = 20; // vanilla arrows can omit 7 ticks between updates
    template <class V> inline V AdvanceVelocity(V velocity, ProjectileProfile p, bool liquid) {
        velocity *= liquid ? p.liquidDrag : p.airDrag;
        velocity.y -= p.gravity;
        return velocity;
    }
    // Recover the velocity at the latest sample, not the average displacement
    // across several ticks. Invert the discrete v[n+1] = drag*v[n] - gravity rule.
    template <class V>
    inline V EndVelocity(V displacement, int ticks, ProjectileProfile profile, bool liquid) {
        const double drag = liquid ? profile.liquidDrag : profile.airDrag;
        ticks = std::clamp(ticks, 1, kMaxPredictionTicks);
        double weight = 1.0, grav = 0.0, sumWeight = 0.0, sumGrav = 0.0;
        for (int i = 0; i < ticks; ++i) {
            sumWeight += weight;
            sumGrav += grav;
            weight *= drag;
            grav = grav * drag - profile.gravity;
        }
        displacement.y -= sumGrav;
        V v = displacement * (weight / sumWeight);
        v.y += grav;
        return v;
    }
    // Bound step length even for exceptionally fast updates; inspect the entire
    // path and refine the first contact. Caller supplies the appropriate shape.
    template <class V, class Blocked>
    inline double SweepFraction(const V& from, const V& delta, Blocked&& blocked) {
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
                return lo;
            }
            previous = t;
        }
        return 1.0;
    }
    // Resolve a late/quantized ground sample against the actual collision surface.
    // Search upward in small increments so a ceiling cannot hide the first free interval.
    template <class V, class Blocked> inline bool ResolveSupportOverlap(V& pos, Blocked&& blocked) {
        if (!blocked(pos))
            return true;
        const V start = pos;
        for (int step = 1; step <= 16; ++step) {
            V candidate = start;
            candidate.y += step / 16.0;
            if (blocked(candidate))
                continue;
            double lo = (step - 1) / 16.0, hi = step / 16.0;
            for (int i = 0; i < 14; ++i) {
                V probe = start;
                const double mid = (lo + hi) * 0.5;
                probe.y += mid;
                (blocked(probe) ? lo : hi) = mid;
            }
            pos.y = start.y + hi;
            return true;
        }
        return false;
    }
    inline constexpr float BlockCentreAboveFeet(float scale) {
        return scale * 0.5f;
    }
}
