#include "client/systems/attachable/BedrockHandAnimation.hpp"
#include "client/systems/attachable/Geometry.hpp"
#include "client/systems/model/EntityTracker.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace perlin::entity::bedrock {
    namespace {
        constexpr float pi = std::numbers::pi_v<float>;
    }
    float WalkStep(float horizontal, bool onGround, bool sneaking) {
        return onGround && !sneaking && horizontal <= 8.0f ? horizontal * 0.6f : 0.0f;
    }

    attachable::BoneXform FirstPersonArm(float attack, float equip) {
        const float t = std::clamp(attack, 0.0f, 1.0f);
        const float envelope = t == 1 ? 0 : std::sin(pi * t);
        const float pull = envelope * (1 - t) * (1 - t);
        const float push = envelope * t;
        const float across = std::sin(glm::radians(112 * push));
        attachable::BoneXform arm;
        arm.position = {13.5f - across * std::min(7.0f, 15.5f * across),
                        -10 - 10 * equip + 7.5f * std::sin(glm::radians(200 * pull)) - 15 * push,
                        12 + 1.75f * std::sin(glm::radians(120 * push))};
        arm.rotation = glm::vec3(95, -45, 115) + glm::vec3(-60, 40, 20) * std::sin(glm::radians(280 * pull));
        return arm;
    }

    glm::mat4 ArmTransform(float attack, float equip, bool left, bool slim) {
        const auto arm = FirstPersonArm(attack, equip);
        // Hand meshes are in pixels relative to the shoulder with Y down.
        const float side = left ? -1.0f : 1.0f;
        const glm::mat4 view = glm::scale(glm::mat4(1), glm::vec3(side, 1, -1) / 16.0f);
        const glm::vec3 shoulder(-5, (slim ? 21.5f : 22.0f) - static_cast<float>(kPlayerEye) * 16, 0);
        return glm::translate(view, arm.position + shoulder) * attachable::EulerZYX(arm.rotation) *
               glm::scale(glm::mat4(1), glm::vec3(side, -1, 1));
    }

    glm::mat4 ItemTransform(float attack, float equip, bool left) {
        // Item models supply their own resting grip. Apply the change at the wrist
        // so rotating the arm also carries the item around the shoulder.
        static const glm::mat4 rest = ArmTransform(0, 0, false, false);
        static const glm::mat3 inverseRest = glm::inverse(glm::mat3(rest));
        const glm::mat4 arm = ArmTransform(attack, equip, false, false);
        const glm::vec4 wrist(0, 7, 0, 1);
        const glm::vec3 grip = glm::vec3(0.56f, -0.52f, -0.72f) + glm::vec3((arm - rest) * wrist);
        const glm::mat3 turn = glm::mat3(arm) * inverseRest;
        const glm::mat4 item = glm::translate(glm::mat4(1), grip) * glm::mat4(turn);
        if (!left)
            return item;
        const glm::mat4 mirror = glm::scale(glm::mat4(1), glm::vec3(-1, 1, 1));
        return mirror * item * mirror;
    }

    glm::vec3 HandBob(float distance, float amount) {
        const float phase = pi * distance;
        return glm::vec3(-9.75f * std::sin(phase), -15 * std::abs(std::cos(phase)), 0) * (amount / 16);
    }
}
