#include "client/systems/attachable/Geometry.hpp"
#include "client/systems/camera/Camera.hpp"
#include "client/systems/entity/BedrockAnimation.hpp"
#include "client/systems/entity/JavaAnimation.hpp"
#include "client/systems/renderer/gpu/passes/CameraSpace.hpp"

#include <gtest/gtest.h>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

namespace {
    using namespace perlin;
    using attachable::Geometry;
    using attachable::Pose;
    using attachable::WornPose;

    // Two faces that are closer than this, in pixels of a skin, look the same to the depth buffer.
    constexpr float kDepthStep = 0.0015f;

    struct Part {
        const char* name;
        const char* parent;
        glm::vec3 pivot;
        glm::vec3 origin{0.0f}, size{0.0f};
        float inflate = 0.0f;
    };

    Geometry model(std::initializer_list<Part> parts) {
        Geometry out;
        for (const Part& part : parts) {
            const auto parent =
                std::ranges::find(out.bones, std::string(part.parent), &attachable::Bone::name);
            const int above = parent == out.bones.end() ? -1 : static_cast<int>(parent - out.bones.begin());
            attachable::Bone& bone = out.bones.emplace_back();
            bone.name = part.name;
            bone.parent = above;
            bone.pivot = part.pivot;
            if (part.size != glm::vec3(0.0f)) {
                attachable::Cube& cube = bone.cubes.emplace_back();
                cube.origin = part.origin;
                cube.size = part.size;
                cube.inflate = part.inflate;
            }
        }
        return out;
    }

    // The player of the game with both layers of its skin.
    Geometry playerModel(bool slim) {
        const float shoulder = slim ? 21.5f : 22.0f, width = slim ? 3.0f : 4.0f, hand = shoulder - 10.0f;
        const glm::vec3 arm(width, 12, 4), leg(4, 12, 4), torso(8, 12, 4), head(8, 8, 8);
        const glm::vec3 left(4, hand, -2), right(-4 - width, hand, -2);
        return model({
            {"root", "", {0, 0, 0}},
            {"waist", "root", {0, 12, 0}},
            {"body", "waist", {0, 24, 0}, {-4, 12, -2}, torso},
            {"jacket", "body", {0, 24, 0}, {-4, 12, -2}, torso, 0.25f},
            {"head", "body", {0, 24, 0}, {-4, 24, -4}, head},
            {"hat", "head", {0, 24, 0}, {-4, 24, -4}, head, 0.5f},
            {"leftarm", "body", {5, shoulder, 0}, left, arm},
            {"leftsleeve", "leftarm", {5, shoulder, 0}, left, arm, 0.25f},
            {"rightarm", "body", {-5, shoulder, 0}, right, arm},
            {"rightsleeve", "rightarm", {-5, shoulder, 0}, right, arm, 0.25f},
            {"leftleg", "root", {1.9f, 12, 0}, {-0.1f, 0, -2}, leg},
            {"leftpants", "leftleg", {1.9f, 12, 0}, {-0.1f, 0, -2}, leg, 0.25f},
            {"rightleg", "root", {-1.9f, 12, 0}, {-3.9f, 0, -2}, leg},
            {"rightpants", "rightleg", {-1.9f, 12, 0}, {-3.9f, 0, -2}, leg, 0.25f},
        });
    }

    // One piece of armor. A part that it does not cover has no size.
    Geometry armorModel(float torso, float arms, float legs) {
        const auto shown = [](float inflate, glm::vec3 size) {
            return inflate > 0.0f ? size : glm::vec3(0.0f);
        };
        const glm::vec3 limb(4, 12, 4);
        return model({
            {"body", "", {0, 24, 0}, {-4, 12, -2}, shown(torso, {8, 12, 4}), torso},
            {"leftarm", "body", {5, 22, 0}, {4, 12, -2}, shown(arms, limb), arms},
            {"rightarm", "body", {-5, 22, 0}, {-8, 12, -2}, shown(arms, limb), arms},
            {"leftleg", "body", {1.9f, 12, 0}, {-0.1f, 0, -2}, shown(legs, limb), legs},
            {"rightleg", "body", {-1.9f, 12, 0}, {-3.9f, 0, -2}, shown(legs, limb), legs},
        });
    }

    struct Face {
        std::string part;
        glm::vec3 corner, across, down, normal;
        float area = 0.0f;
    };

    void addFaces(const Geometry& layer, const std::vector<glm::mat4>& bones, std::vector<Face>& out) {
        std::vector<SkinVertex> vertices;
        std::vector<attachable::SkinBox> boxes;
        attachable::BuildSkin(layer, true, vertices, boxes);
        for (size_t i = 0; i + 3 < vertices.size(); i += 4) {
            const glm::mat4& bone = bones[vertices[i].bone];
            const auto corner = [&](size_t k) {
                const SkinVertex& v = vertices[i + k];
                return glm::vec3(bone * glm::vec4(v.x, v.y, v.z, 1.0f));
            };
            const glm::vec3 first = corner(0), across = corner(1) - first, down = corner(3) - first;
            const glm::vec3 outward(vertices[i].nx, vertices[i].ny, vertices[i].nz);
            out.push_back({layer.bones[vertices[i].bone].name, first, across, down,
                           glm::normalize(glm::mat3(bone) * outward), glm::length(glm::cross(across, down))});
        }
    }

    // The largest area, in square pixels, over which the depth buffer cannot order the faces of two parts.
    std::pair<float, std::string> undecided(const std::vector<Face>& faces) {
        constexpr int steps = 24;
        std::pair<float, std::string> worst{0.0f, ""};
        for (size_t i = 0; i < faces.size(); ++i)
            for (size_t j = i + 1; j < faces.size(); ++j) {
                const Face &a = faces[i], &b = faces[j];
                if (a.part == b.part || glm::dot(a.normal, b.normal) < 0.999f ||
                    std::abs(glm::dot(b.corner - a.corner, a.normal)) > 1.5f)
                    continue;
                int same = 0;
                for (int u = 0; u < steps; ++u)
                    for (int v = 0; v < steps; ++v) {
                        const glm::vec3 at = a.corner + a.across * ((u + 0.5f) / steps) +
                                             a.down * ((v + 0.5f) / steps) - b.corner;
                        const float s = glm::dot(at, b.across) / glm::dot(b.across, b.across);
                        const float t = glm::dot(at, b.down) / glm::dot(b.down, b.down);
                        same +=
                            s > 0 && s < 1 && t > 0 && t < 1 && std::abs(glm::dot(at, b.normal)) < kDepthStep;
                    }
                const float area = a.area * static_cast<float>(same) / static_cast<float>(steps * steps);
                if (area > worst.first)
                    worst = {area, a.part + " and " + b.part};
            }
        return worst;
    }

    // How far a joint is from the box of the torso.
    float jointGap(const Geometry& body, const std::vector<glm::mat4>& bones, const char* limb) {
        const auto index = [&](const char* name) {
            return static_cast<size_t>(
                std::ranges::find(body.bones, std::string(name), &attachable::Bone::name) -
                body.bones.begin());
        };
        const glm::vec4 joint = bones[index(limb)] * glm::vec4(body.bones[index(limb)].pivot, 1.0f);
        const glm::vec3 inTorso(glm::inverse(bones[index("body")]) * joint);
        return glm::distance(inTorso, glm::clamp(inTorso, glm::vec3(-4, 12, -2), glm::vec3(4, 24, 2)));
    }

    struct Motion {
        std::string name;
        // The pose of a frame, for a clock that runs from 0 to 1.
        std::function<Pose(float, const Geometry&)> pose;
        WornPose::Fit fit;
    };

    std::vector<Motion> motions() {
        std::vector<Motion> out;
        struct State {
            const char* name;
            uint64_t flags;
            float speed, attack, swim;
            const char* item;
        };
        for (const State& state :
             std::initializer_list<State>{{"standing", 0, 0, 0, 0, ""},
                                          {"walking", 0, 1, 0, 0, ""},
                                          {"sneaking", entity::flag::Sneaking, 0.4f, 0, 0, ""},
                                          {"swinging", 0, 0, 1, 0, ""},
                                          {"swinging and sneaking", entity::flag::Sneaking, 0.4f, 1, 0, ""},
                                          {"drawing a bow", 0, 0, 0, 0, "minecraft:bow"},
                                          {"swimming", entity::flag::Swimming, 1, 0, 1, ""},
                                          {"leaving the water", 0, 1, 0, 0.5f, ""}}) {
            out.push_back({std::string("Bedrock ") + state.name,
                           [state](float clock, const Geometry&) {
                               entity::Entity e;
                               e.isPlayer = true;
                               e.flags = state.flags;
                               e.mainHand = state.item;
                               entity::QueryContext c;
                               c.e = &e;
                               c.life = 6 * clock;
                               c.limbSwing = 20 * clock;
                               c.limbAmount = state.speed * clock;
                               c.swimAmount = state.swim;
                               c.swimTime = 3 * clock;
                               c.pitch = 120 * clock - 60;
                               c.headYaw = 100 * clock - 50;
                               c.using_ = !e.mainHand.empty();
                               c.usedTicks = 1 + 20 * clock;
                               c.maxUseTicks = 72000;
                               return entity::bedrock::PlayerPose(c, state.attack * clock, false);
                           },
                           WornPose::Fit::Joints});
            if (state.swim > 0)
                continue;
            for (const bool classic : {true, false})
                out.push_back(
                    {std::string(classic ? "old Java " : "new Java ") + state.name,
                     [state, classic](float clock, const Geometry& body) {
                         entity::java::PlayerState s;
                         s.age = 120 * clock;
                         s.walk = 20 * clock;
                         s.speed = state.speed * clock;
                         s.attack = state.attack * clock;
                         s.pitch = 120 * clock - 60;
                         s.headYaw = 100 * clock - 50;
                         s.crouching = (state.flags & entity::flag::Sneaking) != 0;
                         s.right = *state.item ? entity::java::ArmPose::Bow : entity::java::ArmPose::Empty;
                         Pose pose;
                         EXPECT_TRUE(entity::java::ApplyPlayerPose(
                             classic ? entity::java::AnimatePlayerClassic(s) : entity::java::AnimatePlayer(s),
                             &body, pose));
                         return pose;
                     },
                     WornPose::Fit::Bones});
        }
        return out;
    }
}

TEST(BodySeams, NoTwoPartsShareAPlane) {
    // Inflated by what the game gives every piece.
    const Geometry chestplate = armorModel(1.01f, 1.0f, 0.0f), leggings = armorModel(0.5f, 0.0f, 0.49f),
                   boots = armorModel(0.0f, 0.0f, 1.0f);
    for (const bool slim : {false, true}) {
        const Geometry body = playerModel(slim);
        for (const Motion& motion : motions()) {
            SCOPED_TRACE(motion.name + (slim ? ", slim" : ""));
            std::pair<float, std::string> worst{0.0f, ""};
            for (int frame = 0; frame < 6; ++frame) {
                const Pose pose = motion.pose(static_cast<float>(frame) / 6, body);
                std::vector<glm::mat4> bones;
                attachable::ComputeBoneMatrices(body, pose, nullptr, nullptr, bones);
                WornPose worn;
                worn.Capture(body, bones);
                std::vector<Face> faces;
                addFaces(body, bones, faces);
                for (const Geometry* piece : {&chestplate, &leggings, &boots}) {
                    std::vector<glm::mat4> fitted;
                    worn.Skin(*piece, motion.fit == WornPose::Fit::Joints ? Pose{} : pose, motion.fit,
                              fitted);
                    addFaces(*piece, fitted, faces);
                }
                worst = std::max(worst, undecided(faces));
            }
            // Legs that cross at 0.35 degrees stay this close along a line: 0.49 by 12 pixels.
            EXPECT_LT(worst.first, 6.0f) << worst.second;
        }
    }
}

TEST(BodySeams, PartsHardlyDifferFromTheModel) {
    Geometry named = playerModel(false), plain = named;
    for (attachable::Bone& bone : plain.bones)
        bone.name.insert(0, "a");
    std::vector<SkinVertex> moved, still;
    std::vector<attachable::SkinBox> boxes;
    attachable::BuildSkin(named, true, moved, boxes);
    attachable::BuildSkin(plain, true, still, boxes);
    ASSERT_EQ(moved.size(), still.size());
    for (size_t i = 0; i < moved.size(); ++i) {
        const glm::vec3 a(moved[i].x, moved[i].y, moved[i].z), b(still[i].x, still[i].y, still[i].z);
        const std::string& bone = named.bones[moved[i].bone].name;
        EXPECT_LT(glm::distance(a, b), 0.07f) << bone;
        if (bone.contains("arm") || bone.contains("sleeve") || bone == "head" || bone == "hat")
            EXPECT_EQ(a, b) << bone;
    }
}

TEST(BodySeams, LimbsStayOnTheTorso) {
    for (const bool slim : {false, true}) {
        const Geometry body = playerModel(slim);
        for (const Motion& motion : motions()) {
            SCOPED_TRACE(motion.name + (slim ? ", slim" : ""));
            for (int frame = 0; frame < 120; ++frame) {
                std::vector<glm::mat4> bones;
                attachable::ComputeBoneMatrices(body, motion.pose(static_cast<float>(frame) / 120, body),
                                                nullptr, nullptr, bones);
                for (const char* limb : {"head", "leftarm", "rightarm", "leftleg", "rightleg"})
                    ASSERT_LT(jointGap(body, bones, limb), 1.01f) << limb << " in frame " << frame;
            }
        }
    }
}

TEST(BodySeams, PartsStayTogetherFarFromTheOrigin) {
    // The last place is where some servers put their islands.
    for (const float away : {750.0f, 20000.0f, 96960.0f}) {
        SCOPED_TRACE(away);
        Camera camera;
        camera.x = away + 1.3f;
        camera.y = 65.6f;
        camera.z = 0.4f - away;
        const glm::vec3 eye = camera.EyePosition();
        glm::mat4 actor = glm::translate(glm::mat4(1.0f), glm::vec3(away + 0.3f, 64.0f, 0.1f - away));
        actor = glm::rotate(actor, 0.7f, glm::vec3(0, 1, 0));
        actor = glm::scale(actor, glm::vec3(0.9375f / 16.0f));
        const glm::vec3 rest(0.0f); // the eye is exact here
        const glm::mat4 placed = gpu::FromCamera(actor, &eye.x, &rest.x);
        const Geometry body = playerModel(false);
        const Pose pose = motions().front().pose(0.3f, body);
        std::vector<glm::mat4> bones;
        attachable::ComputeBoneMatrices(body, pose, nullptr, nullptr, bones);
        std::vector<SkinVertex> vertices;
        std::vector<attachable::SkinBox> boxes;
        attachable::BuildSkin(body, true, vertices, boxes);
        double apart = 0;
        for (const SkinVertex& v : vertices) {
            const glm::vec4 posed = bones[v.bone] * glm::vec4(v.x, v.y, v.z, 1.0f);
            const glm::dvec3 exact = glm::dvec3(glm::dmat4(actor) * glm::dvec4(posed)) - glm::dvec3(eye);
            apart = std::max(apart, glm::distance(exact, glm::dvec3(placed * posed)));
        }
        EXPECT_LT(apart * 16.0 / 0.9375, kDepthStep);
    }
}

TEST(BodySeams, DepthOrdersFacesTenBlocksAway) {
    Camera camera;
    camera.x = 96960.0f;
    camera.nearPlane = 0.05f;
    const glm::mat4 clip = camera.RelativeViewProjection();
    // Depth grows towards the camera.
    glm::mat4 reversed = clip;
    for (int column = 0; column < 4; ++column)
        reversed[column][2] = clip[column][3] - clip[column][2];
    const auto depth = [&](float blocks) {
        const glm::vec4 at = reversed * glm::vec4(camera.Direction() * blocks, 1.0f);
        return at.z / at.w;
    };
    const float step = kDepthStep * 0.9375f / 16.0f;
    for (int i = 0; i < 200; ++i) {
        const float blocks = 1.0f + 0.045f * static_cast<float>(i);
        EXPECT_GT(depth(blocks), depth(blocks + step)) << blocks;
    }
}
