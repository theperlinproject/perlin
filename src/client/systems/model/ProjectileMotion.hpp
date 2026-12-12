#pragma once

#include <cstdint>
#include <functional>
#include <glm/glm.hpp>
#include <optional>
#include <string_view>

namespace perlin::physics {
    struct BlockShape;
}

namespace perlin::entity::motion {
    // Client-side visual prediction, not authoritative hit or damage logic.
    // Vanilla Bedrock behavior definitions: Mojang/bedrock-samples,
    // behavior_pack/entities/{arrow,thrown_trident,ender_pearl,xp_bottle,...}.json.
    // Guided or returning projectiles use frequent server motion corrections.
    struct ProjectileProfile {
        double gravity, airDrag, liquidDrag;
        float width = 0.25f, height = 0.25f;
    };
    std::optional<ProjectileProfile> Profile(std::string_view type, bool javaEdition = false);
    inline constexpr int kMaxPredictionTicks = 20; // vanilla arrows can omit 7 ticks between updates
    glm::dvec3 AdvanceVelocity(glm::dvec3 velocity, ProjectileProfile profile, bool water, bool javaEdition);
    glm::dvec3 EndVelocity(glm::dvec3 displacement, int ticks, ProjectileProfile profile,
                           uint32_t waterTicks);

    glm::mat4 OrientModel(glm::mat4 model, std::string_view type, float pitch, float scale, bool javaEdition);

    struct Terrain {
        std::function<bool(int, int)> columnReady;
        std::function<physics::BlockShape(int, int, int)> query;

        bool Ready(glm::dvec3 from, glm::dvec3 to, double halfWidth) const;
        bool InWater(glm::dvec3 pos, double halfWidth, double height) const;
        std::optional<double> Trace(glm::dvec3 from, glm::dvec3 delta) const;
    };

    using Blocked = std::function<bool(const glm::dvec3&)>;
    double SweepFraction(const glm::dvec3& from, const glm::dvec3& delta, const Blocked& blocked);
    bool ResolveSupportOverlap(glm::dvec3& pos, const Blocked& blocked);
    float BlockCentreAboveFeet(float scale);
}
