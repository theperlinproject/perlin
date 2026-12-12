#include "client/systems/entity/BedrockAnimation.hpp"
#include "client/systems/attachable/AnimationStyle.hpp"
#include "client/systems/attachable/Geometry.hpp"
#include "util/Angles.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace perlin::entity::bedrock {
    namespace {
        constexpr float pi = std::numbers::pi_v<float>;

        void Swim(attachable::Pose& pose, const QueryContext& c) {
            const bool crawl = c.e->crawling;
            const float amount = c.swimAmount;
            const float pitch = crawl ? 0.0f : c.pitch;
            auto& root = pose["root"];
            root.rotation.x = amount * (90.0f + pitch);
            root.position = amount * glm::vec3(0, 5 + 17 * std::sin(glm::radians(pitch)),
                                               17 * std::cos(glm::radians(pitch)));
            auto& head = pose["head"].rotation;
            head.x = std::lerp(c.pitch, -45.0f, amount);

            // Crawling follows distance, so stopping mid-stride holds the arms in place.
            const float phase = std::fmod(crawl ? c.limbSwing / 15.0f : c.swimTime, 1.3f);
            const float reach = std::clamp((phase - 0.7f) / 0.4f, 0.0f, 1.0f);
            const float recover = std::max(0.0f, (phase - 1.1f) / 0.2f);
            const float sweep = 107.2f * std::min(phase / 0.7f, 1.0f - reach);
            const float kick = 17.2f * std::cos(glm::radians(crawl ? 30 * c.limbSwing : 390 * c.life));
            for (const bool left : {false, true}) {
                const float side = left ? -1.0f : 1.0f;
                auto& leg = pose[left ? "leftleg" : "rightleg"].rotation;
                leg.x = std::lerp(leg.x, side * kick, amount);
                auto& arm = pose[left ? "leftarm" : "rightarm"].rotation;
                // Fold the half-turns on Y and Z into X so the transition
                // does not twist the forearm about its length.
                arm = glm::mix(arm, glm::vec3(-180 + 90 * (reach - recover), 0, -side * sweep), amount);
            }
        }

        void UseItem(attachable::Pose& pose, const QueryContext& c, bool left, bool eating, float yaw) {
            const auto& e = *c.e;
            const std::string& item = c.useOffhand ? e.offHand : e.mainHand;
            auto& arm = pose[left ? "leftarm" : "rightarm"];
            auto& other = pose[left ? "rightarm" : "leftarm"];
            const float side = left ? -1.0f : 1.0f;
            const float crouch = e.Has(flag::Sneaking) ? 15.0f : 0.0f;
            if (item == "minecraft:bow") {
                arm.rotation = {c.pitch - 90 - crouch, yaw - side * 5, 0};
                other.rotation = {arm.rotation.x, yaw + side * 27.5f, 0};
            } else if (item == "minecraft:crossbow") {
                const float draw = std::clamp(c.usedTicks / 25.0f, 0.0f, 1.0f);
                arm.rotation = {-60, -45 * side, -2.5f * side};
                other.position.z = 0.5f;
                other.rotation = {-65 - 5 * draw, side * 30 * draw, side * (20 + 10 * draw)};
            } else if (item == "minecraft:trident") {
                arm.rotation = {-143.5f - 22.5f * std::clamp(c.usedTicks / 10.0f, 0.0f, 1.0f), 0, 0};
            } else if (item == "minecraft:spyglass") {
                arm.rotation = {std::clamp(c.pitch - 105 - crouch, -170.0f, 180.0f),
                                side * std::clamp(side * yaw - 15, -60.0f, 90.0f), side * 5};
            } else if (item == "minecraft:goat_horn" || item == "minecraft:brush") {
                const bool horn = item == "minecraft:goat_horn";
                arm.rotation = {std::clamp(c.pitch, -43.0f, 14.0f) - (horn ? 75 : 50),
                                side * (std::clamp(side * yaw, -37.0f, 43.0f) - (horn ? 30 : 0)), side * 5};
            } else if (eating) {
                const float lift = std::clamp(c.usedTicks / 4.0f, 0.0f, 1.0f);
                const float bite = 11.25f * std::abs(std::sin(c.usedTicks * pi / 4));
                arm.rotation += lift * glm::vec3(bite - 60, side * (bite - 22.5f), side * (bite - 5.625f));
            }
        }
    }

    bool UsePlayerPose(bool standardRig, bool firstPerson, bool bedrockAnimations) {
        return standardRig && !(firstPerson ? anim::ClassicFirstPerson(bedrockAnimations)
                                            : anim::ClassicThirdPerson(bedrockAnimations));
    }

    attachable::Pose PlayerPose(const QueryContext& c, float attack, bool leftHanded, bool eating) {
        const auto& e = *c.e;
        attachable::Pose pose;
        const float yaw = math::WrapDegrees(c.headYaw - c.bodyYaw);
        const bool riding = e.Has(flag::Riding);
        const bool crouch = e.Has(flag::Sneaking) && !riding && !e.sleeping;
        const float stride =
            std::cos(glm::radians(38.17f * c.limbSwing)) * std::min(c.limbAmount, 1.0f) * 57.3f;
        const float idle = 2.865f * (1 + std::cos(glm::radians(c.life * 103.2f)));
        pose["head"].rotation = {e.Has(flag::Gliding) ? -45.0f : c.pitch, yaw, 0};
        for (const bool left : {false, true}) {
            const float side = left ? -1.0f : 1.0f;
            const bool main = left == leftHanded;
            const auto& item = main ? e.mainHand : e.offHand;
            auto& arm = pose[left ? "leftarm" : "rightarm"].rotation;
            auto& leg = pose[left ? "leftleg" : "rightleg"].rotation;
            leg = riding ? glm::vec3(-81, side * 18, 0) : side * glm::vec3(stride * 1.4f, 0.1f, 0.1f);
            arm = {-side * stride - (riding ? 36 : 0), 0, side * idle};
            if (!item.empty() && item != "minecraft:air")
                arm.x = arm.x * 0.5f - 18;
            if (crouch) {
                arm.x -= 5.7f;
                leg.x -= 28;
            }
            if (item == "minecraft:shield" && (c.blocking || crouch))
                arm += glm::vec3(-20, side * (main ? -30 : -20), -side * (main ? 25 : 20));
        }
        if (crouch) {
            pose["root"].position = {0, 1.25f, 9};
            pose["root"].rotation.x = 28;
            pose["body"].position.y = -2;
            pose["head"].position.y = -1;
            pose["head"].rotation.x -= 28;
        }
        if (c.swimAmount > 0)
            Swim(pose, c);
        if (e.sleeping)
            pose["head"].rotation = {30, 0, 0};
        if (attack > 0 && attack < 1) {
            const float side = leftHanded ? -1.0f : 1.0f;
            const float remaining = 1 - attack;
            const float square = remaining * remaining;
            const float windup = std::sin(pi * square * square);
            const float strike = std::sin(pi * attack) + 1.2f * windup;
            pose["body"].rotation.y = side * 5 * std::sin(2 * pi * std::sqrt(attack));
            auto& lead = pose[leftHanded ? "leftarm" : "rightarm"].rotation;
            lead.x -= 30 * strike;
            lead.y += side * (90 * windup - 30);
            pose[leftHanded ? "rightarm" : "leftarm"].rotation.x -= 10 * strike;
        }
        if (c.using_)
            UseItem(pose, c, leftHanded != c.useOffhand, eating, yaw);
        return pose;
    }

}
