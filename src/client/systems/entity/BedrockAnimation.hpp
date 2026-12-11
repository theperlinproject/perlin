#pragma once

#include "client/systems/attachable/Animation.hpp"
#include "client/systems/entity/EntityQuery.hpp"

namespace perlin::entity::bedrock {
    bool UsePlayerPose(bool standardRig, bool firstPerson, bool bedrockAnimations);
    float WalkStep(float horizontal, bool onGround, bool sneaking);
    attachable::Pose PlayerPose(const QueryContext& context, float attack, bool leftHanded, bool eating);
    attachable::BoneXform FirstPersonArm(float attack, float equip);
    glm::mat4 ArmTransform(float attack, float equip, bool left, bool slim);
    glm::mat4 ItemTransform(float attack, float equip, bool left);
    glm::vec3 HandBob(float distance, float amount);
}
