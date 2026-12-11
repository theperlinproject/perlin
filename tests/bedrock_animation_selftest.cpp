#include "client/systems/entity/BedrockAnimation.hpp"
#include "client/systems/attachable/AnimationStyle.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>

using namespace perlin::entity;

namespace {
    void Check(bool ok, const char* message) {
        if (!ok) {
            std::fprintf(stderr, "%s\n", message);
            std::exit(1);
        }
    }

    bool Close(float a, float b) {
        return std::abs(a - b) < 0.0001f;
    }
}

int main() {
    Check(bedrock::UsePlayerPose(true, false, true), "standard Bedrock player skips pack controllers");
    Check(!bedrock::UsePlayerPose(false, false, true), "custom rigs keep pack controllers");
    Check(!bedrock::UsePlayerPose(true, false, false), "Java remains the default");
    perlin::anim::gFirstPersonStyle.store(1);
    Check(!bedrock::UsePlayerPose(true, true, true) && bedrock::UsePlayerPose(true, false, true),
          "first-person override leaves third person alone");
    perlin::anim::gFirstPersonStyle.store(0);
    Check(Close(bedrock::WalkStep(2, true, false), 1.2f), "grounded distance");
    Check(bedrock::WalkStep(2, false, false) == 0 && bedrock::WalkStep(2, true, true) == 0 &&
              bedrock::WalkStep(9, true, false) == 0,
          "air travel, sneaking and teleports do not advance the walk phase");

    Entity player;
    player.isPlayer = true;
    QueryContext c;
    c.e = &player;
    c.bodyYaw = 175;
    c.headYaw = -175;
    c.limbAmount = 1;
    const auto pose = [&](float attack = 0, bool left = false, bool eating = false) {
        return bedrock::PlayerPose(c, attack, left, eating);
    };

    const auto walking = pose();
    Check(Close(walking.at("head").rotation.y, 10), "wrap head yaw");
    Check(Close(walking.at("rightarm").rotation.x, -57.3f), "forward arm swing");
    Check(Close(walking.at("leftleg").rotation.x, -80.22f), "opposite leg swing");
    player.molangVariables["tcos0"] = 400;
    player.molangVariables["attack_time"] = 1;
    Check(pose().at("rightarm").rotation == walking.at("rightarm").rotation,
          "pack variables changed native stride");
    player.mainHand = "minecraft:stick";
    Check(Close(pose().at("rightarm").rotation.x, -46.65f), "reduce stride with a held item");
    c.limbAmount = 0;
    player.mainHand.clear();
    const auto attack = pose(0.25f);
    const auto mirrored = pose(0.25f, true);
    Check(attack.at("rightarm").rotation.x < attack.at("leftarm").rotation.x, "main arm leads attack");
    Check(attack.at("rightarm").rotation.y == -mirrored.at("leftarm").rotation.y, "mirror swing yaw");
    Check(pose(1).at("rightarm").rotation == pose().at("rightarm").rotation,
          "finished swing returns to idle");

    player.flags = flag::Sneaking;
    Check(Close(pose().at("root").rotation.x, 28), "crouch at the root");
    player.flags = flag::Riding;
    Check(Close(pose().at("leftleg").rotation.y, -18), "riding leg spread");
    player.flags = 0;
    c.using_ = true;
    player.mainHand = "minecraft:bow";
    const auto bow = pose();
    Check(Close(bow.at("leftarm").rotation.y, 37.5f) && Close(bow.at("rightarm").rotation.x, -90),
          "draw bow with both arms");
    player.mainHand = "minecraft:crossbow";
    c.usedTicks = 25;
    Check(Close(pose().at("leftarm").rotation.y, 30), "crossbow reaches full draw");
    player.mainHand = "minecraft:apple";
    c.usedTicks = 4;
    Check(Close(pose(0, false, true).at("rightarm").rotation.x, -78), "lift food");
    c.using_ = false;
    c.swimAmount = 1;
    c.pitch = 30;
    Check(Close(pose().at("root").rotation.x, 120), "swim follows pitch");
    c.life = 21;
    c.swimTime = 0.7f;
    Check(Close(pose().at("rightarm").rotation.z, -107.2f), "stroke follows swim time");
    c.swimTime += 1.3f;
    Check(Close(pose().at("rightarm").rotation.z, -107.2f), "stroke repeats");
    player.crawling = true;
    const auto crawling = pose();
    c.life += 0.5f;
    c.swimTime += 0.5f;
    Check(Close(crawling.at("root").rotation.x, 90) &&
              crawling.at("leftarm").rotation == pose().at("leftarm").rotation,
          "crawl follows distance and stays level");

    const glm::vec4 wrist(0, 7, 0, 1);
    const auto rest = bedrock::ItemTransform(0, 0, false);
    const auto offset = rest[3] - bedrock::ArmTransform(0, 0, false, false) * wrist;
    for (bool slim : {false, true}) {
        for (int frame = 0; frame <= 20; ++frame) {
            const float swing = frame / 20.0f;
            const auto arm = bedrock::ArmTransform(swing, 0, false, slim);
            const auto right = arm * glm::vec4(-1, 10, 0, 1);
            const auto left = bedrock::ArmTransform(swing, 0, true, slim) * glm::vec4(1, 10, 0, 1);
            Check(Close(right.x, -left.x) && Close(right.y, left.y) && Close(right.z, left.z) && right.z < 0,
                  "first-person fists mirror in front of camera");
            const auto grip = bedrock::ItemTransform(swing, 0, false)[3];
            const auto mirroredGrip = bedrock::ItemTransform(swing, 0, true)[3];
            Check(Close(grip.x, -mirroredGrip.x) && Close(grip.y, mirroredGrip.y) &&
                      Close(grip.z, mirroredGrip.z),
                  "mirror item grip");
            if (!slim)
                Check(glm::length(grip - arm * wrist - offset) < 0.0001f,
                      "item follows wrist throughout attack");
        }
    }
    Check(bedrock::ItemTransform(1, 0, false) == rest, "item swing returns to rest");
    Check(bedrock::ItemTransform(0, 1, false)[3].y < rest[3].y, "equip lowers the item");
    Check(Close(bedrock::HandBob(0.5f, 0.1f).x, -0.0609375f), "horizontal step amplitude");
    Check(bedrock::HandBob(1.0f, 0) == glm::vec3(0), "idle hand has no step displacement");
    std::puts("bedrock_animation_selftest passed");
}
