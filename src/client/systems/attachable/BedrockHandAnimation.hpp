#pragma once

#include "client/systems/attachable/Animation.hpp"
#include <glm/mat4x4.hpp>

namespace perlin::entity::bedrock {
    float WalkStep(float horizontal, bool onGround, bool sneaking);
    attachable::BoneXform FirstPersonArm(float attack, float equip);
    glm::mat4 ArmTransform(float attack, float equip, bool left, bool slim);
    glm::mat4 ItemTransform(float attack, float equip, bool left);
    glm::vec3 HandBob(float distance, float amount);
}
