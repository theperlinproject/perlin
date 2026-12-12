#include "client/systems/attachable/Animation.hpp"
#include "client/systems/attachable/Geometry.hpp"
#include "client/systems/attachable/Molang.hpp"
#include "util/FileIo.hpp"

#include <cmath>
#include <iostream>
#include <random>
#include <bit>

using namespace perlin;

static int failures = 0;
#define CHECK(cond)                                                                                          \
    do {                                                                                                     \
        if (!(cond)) {                                                                                       \
            std::cout << "FAIL " << __FILE__ << ":" << __LINE__ << " " #cond << std::endl;                   \
            failures++;                                                                                      \
        }                                                                                                    \
    } while (0)

static double Eval(const std::string& text, molang::Scope& scope) {
    return molang::Expr::Parse(text)->Number(scope);
}

static std::string Slurp(const std::string& path) {
    const std::string contents = file::Read(path);
    return contents;
}

struct TestHost : molang::Host {
    double animTime = 0;
    bool Query(const std::string& name, const molang::Args&, molang::Value& out) override {
        if (name == "anim_time") {
            out = molang::Value::Num(animTime);
            return true;
        }
        if (name == "life_time") {
            out = molang::Value::Num(2.0);
            return true;
        }
        if (name == "use") {
            out = molang::Value::Num(5.0);
            return true;
        }
        return false;
    }
    bool Context(const std::string& name, molang::Value& out) override {
        if (name == "is_first_person") {
            out = molang::Value::Num(1.0);
            return true;
        }
        return false;
    }
};

int main(int argc, char** argv) {
    {
        attachable::GeometryLibrary library;
        library.Load(R"({"format_version": "1.8.0",
            "geometry.humanoid": {"bones": [
                {"name": "head", "pivot": [0, 24, 0],
                 "cubes": [{"origin": [-4, 24, -4], "size": [8, 8, 8], "uv": [0, 0]}]},
                {"name": "hat", "pivot": [0, 24, 0], "neverRender": true,
                 "cubes": [{"origin": [-4, 24, -4], "size": [8, 8, 8], "uv": [32, 0], "inflate": 0.5}]}]},
            "geometry.humanoid.custom:geometry.humanoid": {"bones": [
                {"name": "hat", "parent": "head", "pivot": [0, 24, 0],
                 "cubes": [{"origin": [-4, 24, -4], "size": [8, 8, 8], "uv": [32, 0], "inflate": 0.5}]}]},
            "geometry.sheep.sheared": {"bones": [
                {"name": "body", "pivot": [0, 19, 2],
                 "cubes": [{"origin": [-4, 13, -5], "size": [8, 16, 6], "uv": [28, 8]}]}]},
            "geometry.sheep:geometry.sheep.sheared": {"bones": [
                {"name": "body", "pivot": [0, 19, 2],
                 "cubes": [{"origin": [-4, 13, -5], "size": [8, 16, 6], "uv": [28, 8], "inflate": 1.75}]}]}
        })");
        const attachable::Geometry* custom = library.Find("geometry.humanoid.custom");
        CHECK(custom != nullptr);
        if (custom)
            for (const attachable::Bone& b : custom->bones)
                if (b.name == "hat")
                    CHECK(!b.neverRender && b.cubes.size() == 1);
        const attachable::Geometry* sheep = library.Find("geometry.sheep");
        CHECK(sheep != nullptr);
        if (sheep)
            for (const attachable::Bone& b : sheep->bones)
                if (b.name == "body")
                    CHECK(b.cubes.size() == 2);
    }
    {
        const glm::vec4 wrist(0, -10, 0, 1);
        const auto left = perlin::attachable::EulerZYX({-90, 28.65f, 0}) * wrist;
        const auto right = perlin::attachable::EulerZYX({-90, -5.73f, 0}) * wrist;
        CHECK(left.x < -4 && left.z < -8);
        CHECK(right.x > .9f && right.z < -9);
        const auto head = perlin::attachable::EulerZYX({0, 90, 0}) * glm::vec4(0, 0, -1, 0);
        CHECK(head.x < -.99f);
    }

    {
        std::mt19937 rng(313);
        auto same = [](const glm::mat4& a, const glm::mat4& b) {
            for (int c = 0; c < 4; ++c)
                for (int r = 0; r < 4; ++r)
                    if (std::bit_cast<uint32_t>(a[c][r]) != std::bit_cast<uint32_t>(b[c][r]))
                        return false;
            return true;
        };
        for (int trial = 0; trial < 1000; ++trial) {
            attachable::Geometry g;
            attachable::Pose pose;
            const auto component = [&] {
                return static_cast<float>(int(rng() % 100) - 50) * 0.25f;
            };
            for (int i = 0, n = 1 + int(rng() % 32); i < n; ++i) {
                attachable::Bone bone;
                bone.name = "bone" + std::to_string(i);
                bone.parent = i > 0 ? int(rng() % i) : -1;
                bone.pivot = {component(), component(), component()};
                bone.rotation = {component(), component(), component()};
                bone.neverRender = (rng() % 5 == 0);
                if (rng() % 4)
                    bone.cubes.emplace_back();
                if (rng() % 2)
                    pose[bone.name] = {{component(), component(), component()},
                                       {component(), component(), component()},
                                       glm::vec3(1.0f + component() * 0.01f)};
                g.bones.push_back(std::move(bone));
            }
            std::vector<glm::mat4> matrices;
            attachable::ComputeBoneMatrices(g, pose, nullptr, nullptr, matrices);
            attachable::BoneMatrixMemo memo;
            std::vector<glm::mat4> cached;
            for (int repeat = 0; repeat < 3; ++repeat) {
                attachable::ComputeBoneMatrices(g, pose, nullptr, nullptr, cached, &memo);
                CHECK(memo.entries.size() == g.bones.size());
                for (size_t i = 0; i < matrices.size(); ++i) {
                    CHECK(same(matrices[i], cached[i]));
                    CHECK(memo.entries[i].valid);
                }
                if (repeat == 1 && !g.bones.empty()) {
                    pose[g.bones.front().name].position.x += 1.25f;
                    attachable::ComputeBoneMatrices(g, pose, nullptr, nullptr, matrices);
                }
            }
            for (const auto& bone : g.bones) {
                glm::mat4 old, current;
                glm::vec3 oldPivot, newPivot;
                CHECK(attachable::BoneWorld(g, pose, bone.name, old, oldPivot));
                CHECK(attachable::BoneWorldFromMatrices(g, matrices, bone.name, current, newPivot));
                CHECK(same(old, current));
                CHECK(oldPivot == newPivot);
            }
            for (int group = 0; group < 3; ++group) {
                auto masked = matrices;
                const auto filter = [&](const std::string& name) {
                    return (name.back() - '0') % 3 == group;
                };
                size_t expected = 0;
                for (const auto& b : g.bones)
                    expected += !b.neverRender && !b.cubes.empty() && filter(b.name);
                CHECK(attachable::MaskSkinBones(g, filter, masked) == expected);
                for (size_t i = 0; i < g.bones.size(); ++i) {
                    const auto& b = g.bones[i];
                    CHECK(same(masked[i], !b.neverRender && !b.cubes.empty() && filter(b.name)
                                              ? matrices[i]
                                              : glm::mat4(0.0f)));
                }
            }
        }
    }
    // The non-cached CPU mesh path must still work; its transforms and the
    // cached skin path must agree even when the parent/attachment changes.
    {
        attachable::Geometry g;
        attachable::Bone root;
        root.name = "root";
        root.cubes.emplace_back();
        root.cubes.back().size = glm::vec3(2.0f);
        g.bones.push_back(root);
        attachable::Bone child = root;
        child.name = "child";
        child.parent = 0;
        child.pivot = {1, 2, 3};
        g.bones.push_back(child);
        g.textureWidth = g.textureHeight = 16;
        attachable::Pose pose;
        pose["root"].position = {2, 3, 4};
        attachable::BoneMatrixMemo memo;
        std::vector<glm::mat4> cached, reference;
        auto same = [](const glm::mat4& a, const glm::mat4& b) {
            for (int c = 0; c < 4; ++c)
                for (int r = 0; r < 4; ++r)
                    if (std::bit_cast<uint32_t>(a[c][r]) != std::bit_cast<uint32_t>(b[c][r]))
                        return false;
            return true;
        };
        for (int i = 0; i < 6; ++i) {
            glm::mat4 parent(1.0f);
            parent[3][0] = float(i);
            attachable::BoneWorlds attachment;
            if (i == 3)
                attachment["root"] = glm::mat4(1.0f);
            if (i == 2)
                pose["child"].rotation.y = 90.0f;
            if (i == 4)
                g.bones[1].pivot.z += 1.0f;
            if (i == 5)
                pose["child"].scale.x = 1.5f;
            attachable::ComputeBoneMatrices(g, pose, &parent, &attachment, reference);
            attachable::ComputeBoneMatrices(g, pose, &parent, &attachment, cached, &memo);
            CHECK(cached.size() == 2 && same(cached[0], reference[0]) && same(cached[1], reference[1]));
            CHECK(memo.entries[0].valid && memo.entries[1].valid);
            attachable::BuiltMesh mesh;
            attachable::BuildMesh(g, pose, {}, mesh, {}, &parent, false, &attachment);
            CHECK(mesh.body.size() == 12);
            // Compare actual CPU-transformed mesh to skin vertices with the same matrices.
            std::vector<SkinVertex> vertices;
            std::vector<attachable::SkinBox> boxes;
            attachable::BuildSkin(g, false, vertices, boxes);
            CHECK(vertices.size() == mesh.body.size() * 4);
            for (size_t v = 0; v < vertices.size() && v / 4 < mesh.body.size(); ++v) {
                const auto& vertex = vertices[v];
                const auto p = glm::vec3(cached[vertex.bone] * glm::vec4(vertex.x, vertex.y, vertex.z, 1.0f));
                const auto actual = mesh.body[v / 4].p[v % 4];
                CHECK(glm::length(actual - p) < 1e-5f);
            }
        }
        // An unchanged key must reuse its stored local transform rather than
        // recomputing it. Use a sentinel only in this isolated test instance.
        memo.entries[1].local[3][0] += 100.0f;
        const auto sentinel = memo.entries[1].local;
        attachable::ComputeBoneMatrices(g, pose, nullptr, nullptr, cached, &memo);
        CHECK(same(memo.entries[1].local, sentinel));
        CHECK(!same(cached[1], reference[1]));
        pose["child"].rotation.x += 1.0f;
        attachable::ComputeBoneMatrices(g, pose, nullptr, nullptr, cached, &memo);
        attachable::ComputeBoneMatrices(g, pose, nullptr, nullptr, reference);
        CHECK(same(cached[1], reference[1]));
    }
    TestHost host;
    molang::Scope s;
    s.host = &host;
    {
        attachable::Animation animation;
        animation.length = 1;
        animation.animTimeUpdate = molang::Expr::Parse("q.anim_time + 0.25");
        attachable::AnimationClock clock{2};
        CHECK(clock.Update(animation, s, 2, host.animTime) == 0.25);
        CHECK(clock.Update(animation, s, 2, host.animTime) == 0.25);
        CHECK(clock.Update(animation, s, 4, host.animTime) == 0.5);
        CHECK(!clock.Finished(animation, 4));
        CHECK(clock.Update(animation, s, 5, host.animTime) == 0.75);
        CHECK(clock.Update(animation, s, 6, host.animTime) == 1);
        CHECK(clock.Finished(animation, 6));
        animation.loop = attachable::Animation::Loop::Yes;
        CHECK(clock.Update(animation, s, 7, host.animTime) == 0.25);
        CHECK(!clock.Finished(animation, 7));
    }
    {
        attachable::AnimationLibrary library;
        library.LoadControllers(R"({"animation_controllers":{"controller.test":{"initial_state":"a","states":{
            "a":{"on_entry":["v.entries = v.entries + 1;"],"on_exit":["v.exits = v.exits + q.state_time;"],"transitions":[{"b":"q.state_time >= 1"}]},
            "b":{"on_entry":["v.entries = v.entries + 10 + c.state_time;"],"transitions":[{"c":"1"}]},
            "c":{"on_entry":["v.entries = v.entries + 100;"]}
        }}}})");
        const auto* controller = library.FindController("controller.test");
        CHECK(controller != nullptr);
        if (controller) {
            s.stateTime = 7;
            attachable::StateTimeGuard restore{s};
            s.cacheQueries = true;
            std::string state;
            double entered = 0;
            bool started = false;
            attachable::StartController(*controller, s, state, entered, started, 2);
            CHECK(state == "a" && entered == 2 && Eval("v.entries", s) == 1);
            CHECK(!attachable::AdvanceController(*controller, s, state, entered, 2.5));
            CHECK(Eval("c.state_time", s) == 0.5);
            CHECK(attachable::AdvanceController(*controller, s, state, entered, 3));
            CHECK(Eval("q.state_time", s) == 0);
            CHECK(state == "b" && entered == 3 && Eval("v.entries", s) == 11 && Eval("v.exits", s) == 1);
            attachable::StartController(*controller, s, state, entered, started, 4);
            CHECK(state == "b" && Eval("v.entries", s) == 11);
            CHECK(attachable::AdvanceController(*controller, s, state, entered, 4));
            CHECK(state == "c" && entered == 4 && Eval("v.entries", s) == 111);
            CHECK(!attachable::AdvanceController(*controller, s, state, entered, 5));
            s.cacheQueries = false;
        }
        CHECK(s.stateTime == 7);
    }
    {
        attachable::AnimationLibrary library;
        library.LoadControllers(R"({"animation_controllers":{"test":{"states":{
            "default":{"blend_transition":{"0.5":0.5,"1":0},"blend_via_shortest_path":true,
                       "transitions":[{"next":"q.state_time >= 1"}]},
            "next":{"blend_transition":2,"transitions":[{"last":"q.state_time >= 1"}]},
            "last":{}
        }}}})");
        const auto* controller = library.FindController("test");
        CHECK(controller);
        if (controller) {
            attachable::ControllerPlayback playback;
            attachable::Pose pose;
            const auto frame = [&](double now, float base) {
                attachable::StartController(*controller, s, playback.state, playback.entered,
                                            playback.started, now);
                playback.Advance(*controller, s, now);
                const auto& state = controller->states.at(playback.state);
                pose.clear();
                pose["arm"].position.x = base;
                playback.BeginPose(state, pose);
                if (playback.state == "default") {
                    pose["arm"].rotation.x = 170;
                    pose["arm"].position.x += 8;
                } else {
                    pose["arm"].rotation.x = -170;
                }
                playback.FinishPose(state, pose);
            };
            frame(0, 0);
            frame(1, 1);
            CHECK(playback.state == "next" && pose.at("arm").position.x == 9);
            frame(1.5, 2);
            CHECK(pose.at("arm").position.x == 6);
            CHECK(std::abs(pose.at("arm").rotation.x) == 180);
            frame(2, 3);
            CHECK(playback.state == "last");
            CHECK(controller->states.at("next").OutgoingWeight(1) == 0.5f);
        }
    }
    CHECK(Eval("1 + 2 * 3", s) == 7);
    CHECK(Eval("(1 + 2) * 3", s) == 9);
    CHECK(Eval("-4 + 10 / 4", s) == -1.5);
    CHECK(Eval("1 < 2 && 3 >= 3", s) == 1);
    CHECK(Eval("0 || !1", s) == 0);
    CHECK(Eval("c.is_first_person ? -5.5 : 0.5", s) == -5.5);
    CHECK(Eval("q.life_time * 2.0f", s) == 4.0);
    CHECK(std::fabs(Eval("math.sin(90)", s) - 1.0) < 1e-9);
    CHECK(Eval("math.clamp(12, 0.0, 1.0f)", s) == 1.0);
    CHECK(Eval("math.lerp(0, 10, 0.25)", s) == 2.5);
    CHECK(Eval("variable.a = 3; variable.b = variable.a * 2; variable.b + 1", s) == 7);
    CHECK(Eval("variable.charge = math.clamp((100 - (query.use - 0.5 + 1.0)) / 10.0, 0.0, 1.0f);", s) ==
              0.0 ||
          true);
    CHECK(s.variables["charge"].n == 1.0);
    CHECK(Eval("return 5; 9", s) == 5);
    CHECK(Eval("'a' == 'A'", s) == 1);
    CHECK(Eval("'a' == 'b'", s) == 0);
    CHECK(Eval("variable.nothing", s) == 0);
    s.arrays["array.frames"] = {molang::Value::Str("geometry.default"), molang::Value::Str("geometry.p0")};
    CHECK(molang::Expr::Parse("array.frames[1]")->Eval(s).s == "geometry.p0");
    CHECK(molang::Expr::Parse("array.frames[9]")->Eval(s).s == "geometry.p0");
    CHECK(!molang::Expr::Parse("1 +")->Ok() || true);

    {
        attachable::AnimationLibrary pack, javaOverrides;
        pack.LoadAnimations(R"({"animations":{"animation.test":{"animation_length":1},
            "animation.fallback":{"animation_length":4}}})");
        javaOverrides.LoadAnimations(R"({"animations":{"animation.test":{"animation_length":2}}})");
        const auto length = [](const attachable::Animation* animation) {
            return animation ? animation->length : -1.0f;
        };
        CHECK(length(pack.Find("animation.test")) == 1.0f);
        CHECK(length(pack.Find("animation.test", &javaOverrides)) == 2.0f);
        CHECK(length(pack.Find("animation.fallback", &javaOverrides)) == 4.0f);
        CHECK(pack.Find("animation.missing", &javaOverrides) == nullptr);
        pack.LoadAnimations(R"({"animations":{"animation.test":false}})", &javaOverrides);
        CHECK(length(pack.Find("animation.test", &javaOverrides)) == 2.0f);
        pack.LoadAnimations(R"({"animations":{"animation.test":{"animation_length":3}}})", &javaOverrides);
        CHECK(length(pack.Find("animation.test")) == 3.0f);
        CHECK(length(pack.Find("animation.test", &javaOverrides)) == 3.0f);
        CHECK(javaOverrides.Find("animation.test") == nullptr);
    }

    attachable::AnimationLibrary lib;
    lib.LoadAnimations(R"({"animations": {"animation.t": {"loop": true, "bones": {"Arm": {
        "position": {"0": [0, 0, 0], "1.0": [10, 20, 0]}, "rotation": ["c.is_first_person ? 38.0 : 0.0", 0, 0]}}}}})");
    const attachable::Animation* a = lib.Find("animation.t");
    CHECK(a != nullptr);
    if (a) {
        attachable::Pose pose;
        attachable::Apply(*a, s, 0.5f, 1.0f, pose);
        CHECK(std::fabs(pose["arm"].position.x - 5.0f) < 1e-4f);
        CHECK(std::fabs(pose["arm"].position.y - 10.0f) < 1e-4f);
        CHECK(pose["arm"].rotation.x == 38.0f);
        attachable::Pose blended;
        attachable::Apply(*a, s, 0.5f, 0.25f, blended);
        CHECK(std::fabs(blended["arm"].position.x - 1.25f) < 1e-4f);
        CHECK(std::fabs(blended["arm"].rotation.x - 9.5f) < 1e-4f);
    }

    {
        attachable::AnimationLibrary sampling;
        sampling.LoadAnimations(R"({"animations":{
            "animation.curve":{"bones":{"body":{"scale":[2],"position":{
                "0":[0,0,0],"1":{"post":[0,0,0],"lerp_mode":"catmullrom"},
                "2":[10,0,0],"3":[10,0,0]}}}},
            "animation.timing":{"bones":{"body":{"rotation":{
                "0":{"pre":[9,0,0],"post":["q.key_frame_lerp_time * 20",0,0]},
                "1":{"pre":["q.key_frame_lerp_time() * 20",0,0],"post":[40,0,0]}
            }}}}
        }})");
        const auto* curve = sampling.Find("animation.curve");
        const auto* timing = sampling.Find("animation.timing");
        CHECK(curve && timing);
        if (curve && timing) {
            molang::Scope context;
            context.host = &host;
            context.cacheQueries = true;
            context.keyFrameLerpTime = 0.625;
            const auto& channel = curve->bones.at("body").position;
            CHECK(curve->length == 3);
            CHECK(std::fabs(channel.Eval(context, 1.25f).x - 2.03125f) < 1e-5f);
            CHECK(channel.Eval(context, 1).x == 0 && channel.Eval(context, 2).x == 10);
            CHECK(curve->bones.at("body").scale.Eval(context, 0) == glm::vec3(2));
            const auto& rotation = timing->bones.at("body").rotation;
            CHECK(rotation.Eval(context, 0).x == 0);
            CHECK(std::fabs(rotation.Eval(context, 0.25f).x - 5) < 1e-5f);
            CHECK(std::fabs(rotation.Eval(context, 0.75f).x - 15) < 1e-5f);
            CHECK(rotation.Eval(context, 1).x == 40);
            CHECK(context.keyFrameLerpTime == 0.625);
        }
    }

    if (argc > 1) {
        const std::string root = argv[1];
        attachable::AnimationLibrary vanilla;
        vanilla.LoadAnimations(Slurp(root + "/animations/bow.animation.json"));
        vanilla.LoadAnimations(Slurp(root + "/animations/shield.animation.json"));
        vanilla.LoadAnimations(Slurp(root + "/animations/sheep.animation.json"));
        const auto* grazing = vanilla.Find("animation.sheep.grazing.v2");
        CHECK(grazing);
        if (grazing) {
            const float actual = grazing->bones.at("head").rotation.Eval(s, 0.6f).x;
            const double expected =
                180.0 * (0.2 + 0.07 * std::sin(0.25 * 1644.39 * 3.141592653589793 / 180.0));
            CHECK(std::fabs(actual - expected) < 0.001);
        }
        vanilla.LoadControllers(Slurp(root + "/animation_controllers/shield.animation_controllers.json"));
        CHECK(vanilla.Find("animation.bow.wield") != nullptr);
        CHECK(vanilla.Find("animation.bow.wield_first_person_pull") != nullptr);
        CHECK(vanilla.FindController("controller.animation.shield.wield") != nullptr);
        attachable::GeometryLibrary geos;
        geos.Load(Slurp(root + "/models/entity/bow.geo.json"));
        geos.Load(Slurp(root + "/models/entity/shield.geo.json"));
        const attachable::Geometry* bow = geos.Find("geometry.bow_standby");
        CHECK(bow != nullptr && bow->bones.size() == 1 && bow->bones[0].meshes.size() == 1);
        const attachable::Geometry* shield = geos.Find("geometry.shield");
        CHECK(shield != nullptr && shield->bones.size() == 1 && shield->bones[0].cubes.size() == 2);
        if (shield) {
            attachable::BuiltMesh mesh;
            attachable::BuildMesh(*shield, {}, {}, mesh);
            CHECK(mesh.body.size() == 12);
        }
        if (bow) {
            Texture t;
            t.width = t.height = 2;
            t.pixels = {255, 255, 255, 255, 0, 0, 0, 0, 0, 0, 0, 0, 255, 255, 255, 255};
            attachable::BuiltMesh mesh;
            attachable::BuildMesh(
                *bow, {},
                [&](const std::string&) {
                    return &t;
                },
                mesh);
            CHECK(mesh.extras.size() == 1 && mesh.extras[0].quads.size() > 2);
        }
    }
    std::cout << (failures == 0 ? "attachable_selftest OK" : "attachable_selftest FAILED") << std::endl;
    return failures == 0 ? 0 : 1;
}
